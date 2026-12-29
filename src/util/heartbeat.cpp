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
        thread_local Heartbeat* ofThisThread = nullptr;
    }

    Heartbeat::Heartbeat(std::string name)
        : _name(std::move(name))
        , _last(steadyNs())
    {
        std::lock_guard const lock{registryMutex};
        registry.insert(this);
        ofThisThread = this;
    }

    Heartbeat::~Heartbeat()
    {
        std::lock_guard const lock{registryMutex};
        registry.erase(this);
        ofThisThread = nullptr;
    }

    void Heartbeat::beat() noexcept
    {
        _last.store(steadyNs(), std::memory_order_relaxed);
    }

    Heartbeat::Pause::Pause() noexcept
        : _heartbeat(ofThisThread)
    {
        if (_heartbeat != nullptr)
        {
            _heartbeat->_pauses.fetch_add(1);
        }
    }

    Heartbeat::Pause::~Pause()
    {
        if (_heartbeat != nullptr)
        {
            _heartbeat->beat();
            _heartbeat->_pauses.fetch_sub(1); // after the beat: stuck() never sees the old time without the pause
        }
    }

    std::vector<std::string> Heartbeat::stuck(std::chrono::nanoseconds limit)
    {
        std::vector<std::string> names;
        auto const now = steadyNs();
        std::lock_guard const lock{registryMutex};
        for (auto const* h : registry)
        {
            if (h->_pauses.load() == 0 && now - h->_last.load(std::memory_order_relaxed) > limit.count())
            {
                names.push_back(h->_name);
            }
        }
        return names;
    }
}
