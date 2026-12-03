// SPDX-License-Identifier: MIT
#pragma once

#include <functional>

#include <sys/timex.h>

namespace mxlgw::ops
{
    /// ptp.mode = builtin_phc2sys: tells the kernel whether CLOCK_REALTIME is synchronised, as linuxptp
    /// phc2sys does (clockadj.c sysclk_set_sync). MTL steps the clock with clock_settime, and the kernel
    /// then marks it unsynchronised (STA_UNSYNC, maxerror 16 s); MTL never clears that, so
    /// node-exporter and adjtimex users saw the host as not synchronised although it was.
    ///
    /// While MTL's phc2sys is locked, every update() writes status = only the leap bits (STA_INS,
    /// STA_DEL, kept as they are), maxerror 0 and esterror 0. The kernel adds 500 µs to maxerror per
    /// second, so the 2 s housekeeping keeps it at or below about 1 ms. When the lock goes away, and at
    /// release(), STA_UNSYNC is set again. Only ADJ_STATUS, ADJ_MAXERROR and ADJ_ESTERROR are used:
    /// never the TAI offset, the time or the frequency (those belong to MTL).
    class SysclkSync
    {
    public:
        /// clock_adjtime(CLOCK_REALTIME, ...); returns the clock state or -1 with errno. Replaced in tests.
        using Adjtime = std::function<int(timex&)>;

        SysclkSync();
        explicit SysclkSync(Adjtime adjtime);

        /// Called with MTL's phc2sys_locked; writes on every call while locked.
        void update(bool locked);
        /// The gateway stops steering: marks the clock unsynchronised if this object marked it synchronised.
        void release();
        /// True after the last write said "synchronised".
        bool marked() const { return _marked; }

    private:
        bool write(bool synced);

        Adjtime _adjtime;
        bool _marked = false;
        bool _failedLogged = false;
    };
}
