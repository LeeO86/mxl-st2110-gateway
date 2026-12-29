// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "config/config.hpp"
#include "group/essence_state.hpp"
#include "mtl/backend.hpp"
#include "util/uuid.hpp"

namespace mxlgw::group
{
    /// IS-05 /active of an rtp.mcast Receiver (ingest) or Sender (egress).
    struct RtpTarget
    {
        bool masterEnable = false;
        std::vector<media::LegAddress> legs; // leg.enabled = rtp_enabled
        std::string inactiveReason;          // essence state reason while disabled, else "receiver_inactive"
        int payloadType = 0;                 // RTP Receiver: a=rtpmap of the active SDP (0 = the essence's payload_type)
        bool operator==(RtpTarget const& o) const
        {
            return masterEnable == o.masterEnable && legs == o.legs && inactiveReason == o.inactiveReason && payloadType == o.payloadType;
        }
    };

    /// IS-05 /active of an MXL Sender (ingest).
    struct MxlSenderTarget
    {
        bool masterEnable = false;
    };

    /// IS-05 /active of an MXL Receiver (egress); `auto` is resolved before it gets here (§7.4).
    struct MxlReceiverTarget
    {
        bool masterEnable = false;
        std::optional<util::Uuid> domainId;
        std::optional<util::Uuid> flowId;
        std::string inactiveReason; // essence state reason while disabled, else "receiver_inactive"
        bool operator==(MxlReceiverTarget const& o) const
        {
            return masterEnable == o.masterEnable && domainId == o.domainId && flowId == o.flowId && inactiveReason == o.inactiveReason;
        }
    };

    /// Resolved domain of an enabled MXL Receiver (`mxl_st2110_gateway_mxl_reader_info`, §12.1).
    struct ReaderInfo
    {
        util::Uuid domainId;
        std::string domainPath;
        std::string domainKind; // configured | discovered | mirror
        util::Uuid flowId;
    };

    /// Bucket upper bounds of `mxl_st2110_gateway_ingest_worker_loop_seconds` (§12.1), in ns.
    inline constexpr std::array<std::int64_t, 12> workerLoopBoundsNs{10'000,    25'000,    50'000,    100'000,    250'000,    500'000,
                                                                     1'000'000, 2'500'000, 5'000'000, 10'000'000, 25'000'000, 100'000'000};
    /// Observations per bucket of workerLoopBoundsNs; the last one counts those above every bound.
    using WorkerLoopBuckets = std::array<std::uint64_t, workerLoopBoundsNs.size() + 1>;

    /// Bucket upper bounds of `mxl_st2110_gateway_ingest_audio_commit_age_seconds`, in ns.
    inline constexpr std::array<std::int64_t, 12> audioAgeBoundsNs{250'000,   500'000,    1'000'000,  2'000'000,  3'000'000,  5'000'000,
                                                                   7'500'000, 10'000'000, 15'000'000, 20'000'000, 50'000'000, 100'000'000};
    /// The same for `mxl_st2110_gateway_ingest_video_commit_age_seconds`: a frame is sent over a whole frame time.
    inline constexpr std::array<std::int64_t, 12> videoAgeBoundsNs{5'000'000,  10'000'000, 15'000'000, 20'000'000, 25'000'000,  30'000'000,
                                                                   35'000'000, 40'000'000, 45'000'000, 60'000'000, 100'000'000, 200'000'000};
    using CommitAgeBuckets = std::array<std::uint64_t, audioAgeBoundsNs.size() + 1>;

    /// Point-in-time view of one essence for /api/status and /metrics.
    struct EssenceSnapshot
    {
        util::Uuid groupUid;
        std::string groupLabel;
        util::Uuid uid;
        std::string label;
        config::EssenceType type = config::EssenceType::Video;
        config::Direction direction = config::Direction::Ingest;
        EssenceStatus state;
        util::Uuid flowId; // ingest: MXL flow written; egress: staged flow (nil if none)

        // ingest
        bool receiverActive = false; // ST 2110 RX
        bool senderActive = false;   // MXL writer
        bool senderEnabled = false;  // IS-05 master_enable of the MXL Sender
        media::SessionStats rx;
        std::uint64_t grainsWritten = 0;
        std::uint64_t samplesWritten = 0;
        std::uint64_t writeErrors = 0;
        std::uint64_t writerResyncs = 0;
        // Interlaced: fields written one grain index later so that the first field is on an even index.
        std::uint64_t fieldParityCorrected = 0;
        std::uint64_t framesDropped = 0; // gateway-side drops (busy writer, no slot)
        std::optional<std::int64_t> originAgeNs;
        WorkerLoopBuckets workerLoop{}; // worker busy time per iteration (outside its wait for the next frame)
        std::int64_t workerLoopNs = 0;  // sum of those times
        // Ingest: TAI at each MXL commit minus the TAI of the end of the audio block / the origin time of the video frame.
        bool haveCommitAge = false;
        CommitAgeBuckets commitAge{};
        std::int64_t commitAgeNs = 0;    // sum
        std::int64_t commitAgeMaxNs = 0; // largest of the last 10 to 20 s

        // egress
        bool mxlReceiverActive = false;
        bool rtpSenderActive = false;
        media::SessionStats tx;
        std::uint64_t grainsRead = 0;
        std::uint64_t readTimeouts = 0;
        std::uint64_t missingSamples = 0; // audio: samples that were not there in time or were skipped
        std::uint64_t lateReads = 0;
        std::uint64_t grainsInvalid = 0;
        std::uint64_t grainsShort = 0; // video grains smaller than the format needs: egress replaces them, ingest drops them
        std::uint64_t flowNotFound = 0;
        std::uint64_t txDropped = 0;
        std::optional<double> readLagGrains;
        std::optional<std::int64_t> leadNs;
        std::optional<ReaderInfo> reader;
        std::int64_t readOffsetNs = 0;
    };

    struct GroupSnapshot
    {
        util::Uuid uid;
        std::string label;
        config::Direction direction = config::Direction::Ingest;
        bool enabled = true;
        std::string domain;
        std::int64_t outputDelayNs = 0;
        std::vector<EssenceSnapshot> essences;
    };
}
