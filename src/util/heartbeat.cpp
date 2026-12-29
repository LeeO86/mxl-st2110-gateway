// SPDX-License-Identifier: MIT
#include "util/heartbeat.hpp"

#include <mutex>
#include <set>

namespace mxlgw::util
{
    namespace
    {
        std::int64_t steadyNs()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        std::mutex registryMutex;
        std::set<Heartbeat*> registry;
    }

    Heartbeat::Heartbeat(std::string name)
        : _name(std::move(name))
        , _last(steadyNs())
    {
        std::lock_guard const lock{registryMutex};
        registry.insert(this);
    }

    Heartbeat::~Heartbeat()
    {
        std::lock_guard const lock{registryMutex};
        registry.erase(this);
    }

    void Heartbeat::beat() noexcept
    {
        _last.store(steadyNs(), std::memory_order_relaxed);
    }

    std::vector<std::string> Heartbeat::stuck(std::chrono::nanoseconds limit)
    {
        std::vector<std::string> names;
        auto const now = steadyNs();
        std::lock_guard const lock{registryMutex};
        for (auto const* h : registry)
        {
            if (now - h->_last.load(std::memory_order_relaxed) > limit.count())
            {
                names.push_back(h->_name);
            }
        }
        return names;
    }
}
