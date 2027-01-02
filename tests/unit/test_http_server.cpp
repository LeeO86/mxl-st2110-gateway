// SPDX-License-Identifier: MIT
// The HTTP server of the gateway routes, over real connections.
#include <doctest/doctest.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "nmos/node_api.hpp"
#include "ops/http.hpp"

using namespace mxlgw;

namespace
{
    constexpr std::size_t limit = 1024 * 1024;

    /// Bound to port 0 and closed again: a port that is free now.
    int freePort()
    {
        int const fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        socklen_t size = sizeof(a);
        REQUIRE(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0);
        REQUIRE(::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &size) == 0);
        ::close(fd);
        return ntohs(a.sin_port);
    }

    struct Client
    {
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);

        explicit Client(int port)
        {
            timeval const timeout{5, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(static_cast<std::uint16_t>(port));
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            REQUIRE(::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0);
        }
        ~Client() { ::close(fd); }
        Client(Client const&) = delete;
        Client& operator=(Client const&) = delete;

        /// False when the server closed the connection.
        bool send(std::string const& text) const
        {
            std::size_t done = 0;
            while (done < text.size())
            {
                auto const n = ::send(fd, text.data() + done, text.size() - done, MSG_NOSIGNAL);
                if (n <= 0)
                {
                    return false;
                }
                done += static_cast<std::size_t>(n);
            }
            return true;
        }

        /// Everything until the server closes, or until `end` was received.
        std::string receive(std::string const& end = {}) const
        {
            std::string all;
            char buffer[4096];
            while (end.empty() || all.find(end) == std::string::npos)
            {
                auto const n = ::recv(fd, buffer, sizeof(buffer), 0);
                if (n <= 0)
                {
                    break;
                }
                all.append(buffer, static_cast<std::size_t>(n));
            }
            return all;
        }
    };

    struct Server
    {
        ops::Router routes;
        std::atomic<int> handled{0};
        std::atomic<std::size_t> bodyBytes{0};
        int port = freePort();
        std::unique_ptr<nmosnode::HttpServer> server;

        Server()
        {
            routes.add("GET", "/livez", [](ops::HttpRequest const&) { return ops::HttpResponse::text("ok"); });
            routes.add("POST", "/api/echo",
                       [this](ops::HttpRequest const& r)
                       {
                           ++handled;
                           bodyBytes = r.body.size();
                           return ops::HttpResponse::json({{"type", r.header("content-type").value_or("none")}});
                       });
            server = nmosnode::createHttpServer(port, {}, routes);
            server->start();
        }
        ~Server() { server->stop(); }
    };

    std::string post(std::string const& headers)
    {
        return "POST /api/echo HTTP/1.1\r\nHost: gw\r\nContent-Type: application/json\r\n" + headers + "\r\n";
    }
}

TEST_CASE("http server: a request body has at most 1 MiB")
{
    Server s;
    SUBCASE("exactly 1 MiB, and the connection stays open")
    {
        Client const c(s.port);
        for (int i = 1; i <= 2; ++i)
        {
            REQUIRE(c.send(post("Content-Length: " + std::to_string(limit) + "\r\n") + std::string(limit, 'x')));
            CHECK(c.receive("\"}").rfind("HTTP/1.1 200", 0) == 0);
            CHECK(s.handled == i);
            CHECK(s.bodyBytes == limit);
        }
    }
    SUBCASE("one byte more is refused (413) and the connection closes")
    {
        Client const c(s.port);
        REQUIRE(c.send(post("Content-Length: " + std::to_string(limit + 1) + "\r\n")));
        auto const part = post("Content-Length: 0\r\n");
        std::size_t sent = 0;
        while (sent + part.size() <= limit && c.send(part))
        {
            sent += part.size();
        }
        auto const answer = c.receive();
        CHECK(answer.rfind("HTTP/1.1 413", 0) == 0);
        CHECK(answer.find("HTTP/1.1", 1) == std::string::npos);
        CHECK(s.handled == 0);
    }
    SUBCASE("chunked")
    {
        std::string const part = "1000\r\n" + std::string(0x1000, 'x') + "\r\n";
        {
            Client const c(s.port);
            REQUIRE(c.send(post("Transfer-Encoding: chunked\r\n")));
            for (std::size_t sent = 0; sent < limit; sent += 0x1000)
            {
                REQUIRE(c.send(part));
            }
            REQUIRE(c.send("0\r\n\r\n"));
            auto const answer = c.receive("\"}");
            CHECK(answer.rfind("HTTP/1.1 200", 0) == 0);
            CHECK(answer.find("application/json\"}") != std::string::npos);
            CHECK(s.bodyBytes == limit);
        }
        Client const c(s.port);
        REQUIRE(c.send(post("Transfer-Encoding: chunked\r\n")));
        std::size_t sent = 0;
        while (sent < 64 * limit && c.send(part))
        {
            sent += 0x1000;
        }
        CHECK(sent < 64 * limit); // the server closed
        CHECK(s.handled == 1);
    }
    SUBCASE("chunked, small chunks")
    {
        Client const c(s.port);
        std::string text = post("Transfer-Encoding: chunked\r\n");
        for (int i = 0; i < 200'000; ++i)
        {
            text += "1\r\nx\r\n";
        }
        REQUIRE(c.send(text + "0\r\n\r\n"));
        CHECK(c.receive("\"}").rfind("HTTP/1.1 200", 0) == 0);
        CHECK(s.bodyBytes == 200'000);
    }
}

TEST_CASE("http server: a request is handled when its whole body is there")
{
    Server s;
    for (std::string const request : {post("Content-Length: 100\r\n") + "{}", post("Transfer-Encoding: chunked\r\n") + "2\r\n{}\r\n"})
    {
        Client const c(s.port);
        REQUIRE(c.send(request));
        ::shutdown(c.fd, SHUT_WR);
        CHECK(c.receive().find(" 200 ") == std::string::npos); // returns when the server closes
    }
    CHECK(s.handled == 0);
}

TEST_CASE("http server: /livez answers while many bodies are not complete")
{
    Server s;
    std::vector<std::unique_ptr<Client>> waiting;
    for (int i = 0; i < 200; ++i)
    {
        waiting.push_back(std::make_unique<Client>(s.port));
        REQUIRE(waiting.back()->send(post(i % 2 == 0 ? "Content-Length: 100\r\n" : "Transfer-Encoding: chunked\r\n")));
    }
    Client const c(s.port);
    REQUIRE(c.send("GET /livez HTTP/1.1\r\nHost: gw\r\n\r\n"));
    CHECK(c.receive("ok").rfind("HTTP/1.1 200", 0) == 0);
    CHECK(s.handled == 0);
    for (std::size_t i = 0; i < waiting.size(); ++i)
    {
        REQUIRE(waiting[i]->send(i % 2 == 0 ? std::string(100, 'x') : "0\r\n\r\n"));
        CHECK(waiting[i]->receive("\"}").rfind("HTTP/1.1 200", 0) == 0);
    }
    CHECK(s.handled == 200);
}

TEST_CASE("http server: the gateway routes have no CORS headers; HEAD has no body")
{
    Server s;
    auto const answer = [&](std::string const& request, std::string const& end)
    {
        Client const c(s.port);
        REQUIRE(c.send(request + " HTTP/1.1\r\nHost: gw\r\nOrigin: http://other\r\nConnection: close\r\n\r\n"));
        return c.receive(end);
    };
    auto const get = answer("GET /livez", "ok");
    CHECK(get.rfind("HTTP/1.1 200", 0) == 0);
    CHECK(get.find("Access-Control") == std::string::npos);
    auto const head = answer("HEAD /livez", "\r\n\r\n");
    CHECK(head.rfind("HTTP/1.1 200", 0) == 0);
    CHECK(head.find("Access-Control") == std::string::npos);
    CHECK(head.substr(head.find("\r\n\r\n")) == "\r\n\r\n");
}
