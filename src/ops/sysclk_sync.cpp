// SPDX-License-Identifier: MIT
#include "ops/sysclk_sync.hpp"

#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

#include <time.h>

#include "util/logging.hpp"

namespace mxlgw::ops
{
    SysclkSync::SysclkSync()
        : SysclkSync([](timex& tx) { return ::clock_adjtime(CLOCK_REALTIME, &tx); })
    {}

    SysclkSync::SysclkSync(Adjtime adjtime)
        : _adjtime(std::move(adjtime))
    {}

    void SysclkSync::update(bool locked)
    {
        if (locked)
        {
            write(true);
        }
        else if (_marked)
        {
            write(false);
        }
    }

    void SysclkSync::release()
    {
        if (_marked)
        {
            write(false);
        }
    }

    bool SysclkSync::write(bool synced)
    {
        // Read the status first: the leap bits stay as they are (another writer may have set them).
        timex now{};
        timex tx{};
        tx.modes = ADJ_STATUS | ADJ_MAXERROR | ADJ_ESTERROR;
        // Not synchronised: what the kernel itself sets when it gives up (NTP_PHASE_LIMIT, 16 s).
        tx.maxerror = synced ? 0 : 16000000;
        tx.esterror = synced ? 0 : 16000000;
        bool ok = _adjtime(now) >= 0;
        if (ok)
        {
            tx.status = (now.status & (STA_INS | STA_DEL)) | (synced ? 0 : STA_UNSYNC);
            ok = _adjtime(tx) >= 0;
        }
        if (!ok)
        {
            if (!_failedLogged)
            {
                _failedLogged = true;
                log::warn("sysclk_sync_failed", {{"error", std::strerror(errno)}});
            }
            return false;
        }
        _failedLogged = false;
        if (synced != _marked)
        {
            log::info("sysclk_sync", {{"synchronised", synced}});
        }
        _marked = synced;
        return true;
    }
}
