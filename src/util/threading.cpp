// SPDX-License-Identifier: MIT
#include "util/threading.hpp"

#include <atomic>
#include <cstring>

#include <pthread.h>
#include <sched.h>

#include "util/logging.hpp"

namespace mxlgw::util
{
    namespace
    {
        std::atomic<bool> realtimeAsked{false};
        std::atomic<bool> realtimeRefused{false};
    }

    void setThreadName(std::string const& name)
    {
        ::pthread_setname_np(::pthread_self(), name.substr(0, 15).c_str());
    }

    bool tryRealtime(int priority)
    {
        sched_param param{};
        param.sched_priority = priority;
        auto const error = ::pthread_setschedparam(::pthread_self(), SCHED_FIFO, &param);
        realtimeAsked.store(true);
        if (error != 0 && !realtimeRefused.exchange(true))
        {
            log::warn("realtime_refused", {{"error", std::strerror(error)},
                                           {"details", "media threads run with normal priority; give the container CAP_SYS_NICE or an rtprio limit"}});
        }
        return error == 0;
    }

    std::optional<bool> realtimeActive()
    {
        return realtimeAsked.load() ? std::optional<bool>{!realtimeRefused.load()} : std::nullopt;
    }

    bool pinToCpus(std::set<int> const& cpus)
    {
        if (cpus.empty())
        {
            return true;
        }
        cpu_set_t set;
        CPU_ZERO(&set);
        for (auto const cpu : cpus)
        {
            if (cpu >= 0 && cpu < CPU_SETSIZE)
            {
                CPU_SET(cpu, &set);
            }
        }
        return ::pthread_setaffinity_np(::pthread_self(), sizeof(set), &set) == 0;
    }
}
