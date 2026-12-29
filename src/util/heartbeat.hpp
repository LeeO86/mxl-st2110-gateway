// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace mxlgw::util
{
    /// A media thread that must run says "alive" once per loop; /livez reports the threads that stopped doing so (§10).
    /// beat() is one relaxed atomic store, so it is fine on a real-time thread. Lives as long as the thread's loop.
    class Heartbeat
    {
    public:
        explicit Heartbeat(std::string name);
        ~Heartbeat();
        Heartbeat(Heartbeat const&) = delete;
        Heartbeat& operator=(Heartbeat const&) = delete;

        void beat() noexcept;

        /// The calling thread waits for something that may take long and is no fault: no alarm until the pause ends (then
        /// the time starts again). For session calls: MTL waits up to 60 s for the ARP answer of a unicast destination.
        /// Does nothing on a thread without a heartbeat. Pauses may be nested.
        class Pause
        {
        public:
            Pause() noexcept;
            ~Pause();
            Pause(Pause const&) = delete;
            Pause& operator=(Pause const&) = delete;

        private:
            Heartbeat* _heartbeat;
        };

        /// Names of the threads without a beat for longer than `limit`, without the paused ones.
        static std::vector<std::string> stuck(std::chrono::nanoseconds limit);

    private:
        std::string _name;
        std::atomic<std::int64_t> _last;
        std::atomic<int> _pauses{0};
    };
}
