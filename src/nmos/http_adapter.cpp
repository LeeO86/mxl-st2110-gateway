// SPDX-License-Identifier: MIT
#include "nmos/http_adapter.hpp"

#include <algorithm>
#include <cctype>
#include <memory>
#include <vector>

#include "cpprest/http_utils.h"
#include "nmos/api_utils.h"
#include "nmos/server.h"
#include "nmos/slog.h"
#include "util/logging.hpp"

namespace mxlgw::nmosnode
{
    namespace
    {
        class Gate final : public slog::base_gate
        {
        public:
            bool pertinent(slog::severity level) const override
            {
                // more_info always: nmos-cpp's access log (one line per HTTP response) has that level, and
                // IS-05 changes are logged from it (logConnectionChange); the rest is filtered in log()
                return level >= slog::severities::more_info;
            }
            void log(slog::log_message const& message) const override
            {
                auto const level = message.level();
                if (level < slog::severities::info)
                {
                    logConnectionChange(message);
                    if (!log::enabled(log::Level::Trace))
                    {
                        return;
                    }
                }
                else if (level < slog::severities::warning && !log::enabled(log::Level::Debug))
                {
                    return;
                }
                // DNS-SD browsing repeats the same message every second while no registry is found.
                if (!_repeats.allow(message.str()))
                {
                    return;
                }
                auto lvl = level >= slog::severities::error ? log::Level::Error : level >= slog::severities::warning ? log::Level::Warn : log::Level::Debug;
                // nmos-cpp reports this on every discovery round, also with DNS-SD off and a static registry.
                if (message.str().rfind("Did not discover a suitable Registration API via DNS-SD", 0) == 0)
                {
                    lvl = log::Level::Debug;
                }
                log::write(lvl, "external_log", {{"component", "nmos"}, {"message", message.str()}});
            }

        private:
            // Who changed a connection: the IS-05 activation itself (nmos_activation) runs later and no
            // longer knows the request, so the client address is logged here, from nmos-cpp's access log
            // line for each PATCH/POST to the Connection API. The path holds the sender or receiver id.
            static void logConnectionChange(slog::log_message const& message)
            {
                auto const categories = nmos::get_categories_stash(message.stream());
                if (std::find(categories.begin(), categories.end(), nmos::categories::access) == categories.end())
                {
                    return;
                }
                auto const method = nmos::get_http_method_stash(message.stream());
                auto const path = utility::us2s(nmos::get_request_uri_stash(message.stream()).path());
                if ((method != web::http::methods::PATCH && method != web::http::methods::POST) || path.rfind("/x-nmos/connection/", 0) != 0)
                {
                    return;
                }
                log::info("nmos_request", {{"method", utility::us2s(method)},
                                           {"path", path},
                                           {"status", nmos::get_status_code_stash(message.stream())},
                                           {"client", utility::us2s(nmos::get_remote_address_stash(message.stream(), U("-")))}});
            }

            mutable log::RateLimiter _repeats{std::chrono::seconds(60)};
        };

        ops::HttpRequest toRequest(web::http::http_request& req)
        {
            ops::HttpRequest r;
            r.method = req.method();
            auto const uri = req.request_uri();
            r.path = ops::percentDecode(uri.path());
            r.query = uri.query();
            for (auto const& h : req.headers())
            {
                auto name = h.first;
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                r.headers[name] = h.second;
            }
            if (r.method != "GET" && r.method != "HEAD")
            {
                try
                {
                    r.body = req.extract_string(true).get();
                }
                catch (std::exception const&)
                {
                    r.body.clear();
                }
            }
            return r;
        }

        using namespace web::http::experimental::listener::api_router_using_declarations;

        constexpr std::size_t maxBodyBytes = 1024 * 1024;

        /// Answers in place of the handlers. VERIFIED: microsoft/cpprestsdk@v2.10.19
        /// Release/src/http/listener/http_server_asio.cpp handle_body, do_response — an answer is sent when the
        /// reading of the body has ended, and a body stream closed with an error ends it. What follows on the connection is the rest of the body, so it must close.
        void refuse(http_request const& req, int status, std::string const& message)
        {
            auto const error = ops::HttpResponse::error(status, message);
            http_response res(static_cast<web::http::status_code>(status));
            res.headers().add(web::http::header_names::connection, U("close"));
            res.set_body(error.body, error.contentType);
            req.reply(res);
            req._get_impl()->outstream().close(std::make_exception_ptr(web::http::http_exception(message)));
        }

        /// A body without an announced length: counted while it is read, then given to the handlers as a whole.
        /// `done` instead of a chain of tasks: a body may come in very many small parts.
        void receiveChunked(http_request const& req, std::shared_ptr<std::string> const& body, pplx::task_completion_event<bool> const& done)
        {
            auto const part = std::make_shared<std::vector<std::uint8_t>>(64 * 1024);
            req.body()
                .streambuf()
                .getn(part->data(), part->size())
                .then(
                    [req, body, done, part](pplx::task<std::size_t> read)
                    {
                        std::size_t size = 0;
                        try
                        {
                            size = read.get();
                        }
                        catch (std::exception const&)
                        {
                            refuse(req, 400, "the request body is not complete");
                            done.set(false);
                            return;
                        }
                        if (body->size() + size > maxBodyBytes)
                        {
                            refuse(req, 413, "a request has at most 1 MiB");
                            done.set(false);
                            return;
                        }
                        if (size > 0)
                        {
                            body->append(part->begin(), part->begin() + static_cast<std::ptrdiff_t>(size));
                            receiveChunked(req, body, done);
                            return;
                        }
                        auto request = req; // the same request
                        bool const typed = request.headers().has(web::http::header_names::content_type);
                        request.set_body(*body);
                        if (!typed)
                        {
                            request.headers().remove(web::http::header_names::content_type);
                        }
                        done.set(true);
                    });
        }

        /// The first handler of every request; false = answered.
        pplx::task<bool> receiveBody(http_request req)
        {
            if (req.headers().has(web::http::header_names::transfer_encoding))
            {
                pplx::task_completion_event<bool> const done;
                receiveChunked(req, std::make_shared<std::string>(), done);
                return pplx::create_task(done);
            }
            if (req.headers().content_length() > maxBodyBytes)
            {
                refuse(req, 413, "a request has at most 1 MiB");
                return pplx::task_from_result(false);
            }
            return req.content_ready().then(
                [req](pplx::task<http_request> ready)
                {
                    try
                    {
                        ready.get();
                        return true;
                    }
                    catch (std::exception const&) // cut off: a part of a body is not handled
                    {
                        refuse(req, 400, "the request body is not complete");
                        return false;
                    }
                });
        }
    }

    void limitRequestBodies(nmos::server& server, slog::base_gate& gate)
    {
        for (auto& listener : server.http_listeners)
        {
            for (auto const& [address, api] : server.api_routers)
            {
                if (address.second == listener.uri().port())
                {
                    api_router limited;
                    limited.mount({}, [](http_request req, http_response, string_t const&, route_parameters const&) { return receiveBody(req); });
                    limited.mount({}, api);
                    nmos::support_api(listener, limited, gate); // in place of the handlers that make_api_listener set
                }
            }
        }
    }

    slog::base_gate& nmosGate()
    {
        static Gate gate;
        return gate;
    }

    void mountGatewayRoutes(web::http::experimental::listener::api_router& api, ops::Router const& routes, nmos::settings const& settings,
                            slog::base_gate& gate, bool replaceFinallyHandler)
    {
        if (replaceFinallyHandler)
        {
            api.pop_back();
        }
        auto const hsts = nmos::experimental::get_hsts(settings);
        auto handler = [&routes, hsts](http_request req, http_response res, utility::string_t const&, route_parameters const&) -> pplx::task<bool>
        {
            auto request = toRequest(req);
            auto response = routes.dispatch(request);
            if (!response)
            {
                return pplx::task_from_result(true); // not ours: nmos-cpp's finally handler answers 404
            }
            res.set_status_code(static_cast<web::http::status_code>(response->status));
            for (auto const& [name, value] : response->headers)
            {
                res.headers()[name] = value;
            }
            if (hsts)
            {
                res.headers().add(web::http::experimental::header_names::strict_transport_security, web::http::experimental::make_hsts_header(*hsts));
            }
            // nmos-cpp turns a HEAD request into GET and marks it.
            if (web::http::has_header_value(req.headers(), nmos::details::actual_method, methods::HEAD))
            {
                res.headers().set_content_type(response->contentType);
            }
            else
            {
                res.set_body(response->body, response->contentType);
            }
            // Not through nmos-cpp's finally handler, which adds CORS headers for any origin.
            req.reply(res);
            return pplx::task_from_result(false);
        };
        for (auto const& prefix : routes.mounts())
        {
            api.mount(prefix, handler);
        }
        if (replaceFinallyHandler)
        {
            nmos::add_api_finally_handler(api, hsts, gate);
        }
    }
}
