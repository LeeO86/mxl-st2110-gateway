// SPDX-License-Identifier: MIT
// MTL session statistics -> SessionStats (no MTL instance needed).
#include <doctest/doctest.h>

#include "mtl/mtl_internal.hpp"

using namespace mxlgw::media;

TEST_CASE("mtl rx stats: complete = handed over - incomplete, and it never falls")
{
    st_rx_user_stats c{};
    std::uint64_t seen = 0;
    // 100 frames handed to the application, 30 of them incomplete (MTL: stat_frames_corrupted).
    c.stat_frames_received = 100;
    c.stat_frames_corrupted = 30;
    c.stat_frames_dropped = 2;
    auto s = mtlimpl::rxStats(c, seen);
    CHECK(s.framesIncomplete == 30);
    CHECK(s.framesComplete == 70);
    CHECK(s.framesDropped == 2);
    // The next frame is incomplete: "complete" stays.
    c.stat_frames_received = 101;
    c.stat_frames_corrupted = 31;
    s = mtlimpl::rxStats(c, seen);
    CHECK(s.framesIncomplete == 31);
    CHECK(s.framesComplete == 70);
    // MTL reads the two counters one after the other; a frame in between makes the difference one too small.
    c.stat_frames_received = 101;
    c.stat_frames_corrupted = 32;
    CHECK(mtlimpl::rxStats(c, seen).framesComplete == 70);
    c.stat_frames_received = 110;
    CHECK(mtlimpl::rxStats(c, seen).framesComplete == 78);
}
