// SPDX-License-Identifier: MIT
#include <doctest/doctest.h>

#include <cerrno>
#include <vector>

#include "ops/sysclk_sync.hpp"

using mxlgw::ops::SysclkSync;

namespace
{
    // A fake kernel clock: keeps status, maxerror, esterror and the TAI offset like adjtimex does.
    struct FakeKernel
    {
        int status = STA_UNSYNC | STA_NANO;
        long maxerror = 16000000;
        long esterror = 16000000;
        int tai = 37;
        std::vector<unsigned> writes; // modes of each call that changed something
        bool fail = false;

        SysclkSync::Adjtime fn()
        {
            return [this](timex& tx)
            {
                if (fail)
                {
                    errno = EPERM;
                    return -1;
                }
                if (tx.modes != 0)
                {
                    writes.push_back(tx.modes);
                }
                if (tx.modes & ADJ_STATUS)
                {
                    status = (status & STA_NANO) | (tx.status & ~STA_NANO); // STA_NANO is read-only
                }
                if (tx.modes & ADJ_MAXERROR)
                {
                    maxerror = tx.maxerror;
                }
                if (tx.modes & ADJ_ESTERROR)
                {
                    esterror = tx.esterror;
                }
                if (tx.modes & ADJ_TAI)
                {
                    tai = static_cast<int>(tx.constant);
                }
                tx.status = status;
                tx.maxerror = maxerror;
                tx.esterror = esterror;
                tx.tai = tai;
                return (status & STA_UNSYNC) ? TIME_ERROR : TIME_OK;
            };
        }
    };
}

TEST_CASE("sysclk sync: locked clears STA_UNSYNC and the error estimates, keeps TAI and leap bits")
{
    FakeKernel k;
    k.status |= STA_INS;
    SysclkSync s(k.fn());
    s.update(true);
    CHECK(s.marked());
    CHECK((k.status & STA_UNSYNC) == 0);
    CHECK((k.status & STA_INS) != 0);
    CHECK((k.status & STA_NANO) != 0);
    CHECK(k.maxerror == 0);
    CHECK(k.esterror == 0);
    CHECK(k.tai == 37);
    REQUIRE(k.writes.size() == 1);
    CHECK(k.writes[0] == (ADJ_STATUS | ADJ_MAXERROR | ADJ_ESTERROR));
    // Every update while locked writes again (the kernel grows maxerror by 500 µs per second).
    k.maxerror = 1000;
    s.update(true);
    CHECK(k.maxerror == 0);
    CHECK(k.writes.size() == 2);
}

TEST_CASE("sysclk sync: losing the lock and release set STA_UNSYNC once")
{
    FakeKernel k;
    SysclkSync s(k.fn());
    s.update(false); // never marked: nothing to undo
    CHECK(k.writes.empty());
    s.update(true);
    s.update(false);
    CHECK_FALSE(s.marked());
    CHECK((k.status & STA_UNSYNC) != 0);
    CHECK(k.maxerror == 16000000);
    auto const n = k.writes.size();
    s.update(false);
    CHECK(k.writes.size() == n);
    s.update(true);
    s.release();
    CHECK((k.status & STA_UNSYNC) != 0);
    s.release();
    CHECK(k.writes.size() == n + 2);
}

TEST_CASE("sysclk sync: a refused call leaves the state unmarked")
{
    FakeKernel k;
    k.fail = true;
    SysclkSync s(k.fn());
    s.update(true);
    CHECK_FALSE(s.marked());
    k.fail = false;
    s.update(true);
    CHECK(s.marked());
}
