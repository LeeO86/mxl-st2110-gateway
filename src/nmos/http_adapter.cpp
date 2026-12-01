// SPDX-License-Identifier: MIT
#include "nmos/http_adapter.hpp"

#include <algorithm>
#include <cctype>

#include "cpprest/http_utils.h"
#include "nmos/api_utils.h"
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
    }

    slog::base_gate& nmosGate()
    {
        static Gate gate;
        return gate;
    }

    void mountGatewayRoutes(web::http::experimental::listener::api_router& api, ops::Router const& routes, nmos::settings const& settings,
                            slog::base_gate& gate, bool replaceFinallyHandler)
    {
        using namespace web::http::experimental::listener::api_router_using_declarations;
        if (replaceFinallyHandler)
        {
            api.pop_back();
        }
        auto handler = [&routes](http_request req, http_response res, utility::string_t const&, route_parameters const&) -> pplx::task<bool>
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
            if (request.method == "HEAD")
            {
                res.headers().set_content_type(response->contentType);
            }
            else
            {
                res.set_body(response->body, response->contentType);
            }
            return pplx::task_from_result(true);
        };
        for (auto const& prefix : routes.mounts())
        {
            api.mount(prefix, handler);
        }
        if (replaceFinallyHandler)
        {
            nmos::add_api_finally_handler(api, nmos::experimental::get_hsts(settings), gate);
        }
    }
}
