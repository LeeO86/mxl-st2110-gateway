// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

#include "config/config.hpp"
#include "group/essence_state.hpp"
#include "group/flow_identity.hpp"
#include "group/pipeline_types.hpp"
#include "mtl/backend.hpp"
#include "mxlbridge/instance.hpp"
#include "nmos/ids.hpp"
#include "timing/rtpclock.hpp"

namespace mxlgw::group
{
    /// Everything an ingest essence needs to know about its place in the configuration.
    struct IngestSpec
    {
        util::Uuid nodeId;
        config::Group group;
        config::EssenceType type = config::EssenceType::Video;
        std::size_t index = 0; // position within the group's list of this type
        std::string appCpus;   // optional worker affinity (nic.app_cpus)
    };

    /// Builds the IS-04 Flow body / flow_def.json of an essence (shared with the NMOS layer).
    nlohmann::json flowDefinition(util::Uuid const& nodeId, config::Group const& group, config::EssenceType type, std::size_t index,
                                  std::string const& version);
    /// "<group label>:<Role> <n>" (BCP-002-01, §7.2).
    std::string groupHint(config::Group const& group, config::EssenceType type, std::size_t index);
    ids::EssenceIds essenceIds(config::Group const& group, config::EssenceType type, std::size_t index);

    /// ST 2110 -> MXL for one essence (§3.4): MTL RX session + MXL FlowWriter + one worker thread.
    /// setReceiver()/setSender() are called from the control thread only.
    class IngestEssence : private media::VideoRxHandler
    {
    public:
        IngestEssence(IngestSpec spec, media::MediaBackend& backend, std::shared_ptr<mxlbridge::Instance> domain);
        ~IngestEssence() override;
        IngestEssence(IngestEssence const&) = delete;
        IngestEssence& operator=(IngestEssence const&) = delete;

        void setReceiver(RtpTarget const& target);
        void setSender(MxlSenderTarget const& target);
        /// Reads the RX session's MTL statistics for snapshot() (§3.6). Only from GroupManager's stats thread under the
        /// manager's lock, which also serialises setReceiver() and the destructor, the only writers of the sessions.
        void pollStats();
        EssenceSnapshot snapshot() const;
        util::Uuid const& uid() const { return _uid; }
        util::Uuid const& flowId() const { return _ids.flow; }
        nlohmann::json const& flowDef() const { return _flowDef; }

    private:
        enum class SlotKind : int
        {
            Empty,
            Grain,   // converted directly into an opened grain
            Copy,    // converted into scratch; worker opens + copies
            Reject,  // index not after the last committed one
            Discard, // no writer
            Short,   // the opened grain is smaller than the format: cancelled, converted into scratch
        };
        struct Slot;
        class Writer;
        class Quiesce;

        std::uint8_t* acquire(media::FrameMeta const& meta, std::uint64_t& tag) noexcept override;
        void run();
        void processVideo(media::FrameMeta const& meta);
        /// Counts and logs (rate-limited) a grain of the writer's flow that is smaller than the format.
        void noteShortGrain(std::size_t grainSize);
        /// Counts and logs (rate-limited) a field whose timestamp gave the wrong parity (fieldIndex shifted it).
        void noteParityCorrected(std::uint64_t index, bool secondField);
        /// Logs once per RX session when an interlaced stream never sets F = 1 (the parity guard then stays off).
        void noteFieldBit(bool secondField);
        void processAudio(media::AudioBlock const& block);
        void processAnc(media::AncReceived const& anc);
        /// Creates the flow and its writer (a large flow takes many frames) without _mutex; nullptr with `error` set on failure.
        std::unique_ptr<Writer> createWriter(std::string& error) const;
        void installWriterLocked(std::unique_ptr<Writer> writer);
        void openWriterLocked();
        /// Closes the gate and moves the writer to _retired; finishRetiredLocked() releases it.
        void retireWriterLocked();
        /// Control thread: stops the writing and takes the flow off the disk, outside _mutex.
        void releaseWriter(std::unique_lock<std::mutex>& lock);
        void finishRetiredLocked(bool force);
        void publishLocked();
        void noteOrigin(std::int64_t originTai);
        void noteCommitAge(std::int64_t ageNs);
        void noteRejected();
        void updateStateLocked();
        std::size_t grainBytes() const;

        IngestSpec _spec;
        media::MediaBackend& _backend;
        std::shared_ptr<mxlbridge::Instance> _domain;
        util::Uuid _uid;
        std::string _label;
        ids::EssenceIds _ids;
        nlohmann::json _flowDef;
        std::string _writerOptions;
        util::Rational _grainRate;
        bool _fieldParity = false;              // interlaced video/ANC: the first field goes on an even grain index (fieldIndex)
        timing::FieldParity _videoParity;       // MTL lcore only (acquire); reset with each RX session
        timing::FieldParity _ancParity;         // worker only; reset with each RX session
        std::uint64_t _fieldsWithoutSecond = 0; // worker only: fields of this RX session before the first F = 1
        bool _secondFieldSeen = false;          // worker only
        StateHolder _state;

        // Control/worker shared state (guarded by _mutex).
        mutable std::mutex _mutex;
        std::condition_variable _cv;
        bool _stop = false;
        bool _inNext = false; // worker is blocked in the session's next() without holding _mutex
        int _quiesce = 0;     // control thread wants the worker parked
        RtpTarget _receiver;
        bool _senderEnabled = false;
        std::unique_ptr<media::VideoRxSession> _videoRx;
        std::unique_ptr<media::AudioRxSession> _audioRx;
        std::unique_ptr<media::AncRxSession> _ancRx;
        std::unique_ptr<Writer> _writer;
        std::unique_ptr<Writer> _retired;
        std::uint64_t _retiredUntilTag = 0;
        bool _controlReleases = false; // the control thread waits in releaseWriter(): the worker leaves _retired to it
        std::string _writerError;
        std::int64_t _lastFrameSteadyNs = 0;
        bool _framesSeen = false; // since the RX session was created
        std::uint64_t _consecutiveRejects = 0;
        bool _drift = false;
        bool _reopenPending = false;

        // Snapshot cache (never blocks on the worker's poll).
        mutable std::mutex _snapMutex;
        media::SessionStats _rxStats;
        bool _rxActive = false;
        bool _writerActive = false;
        bool _senderOn = false;

        // Real-time handoff (MTL lcore <-> worker), video only.
        std::unique_ptr<Slot[]> _slots;
        std::vector<std::uint8_t> _scratch;
        std::atomic<std::uint64_t> _nextTag{1};
        std::uint64_t _expectedTag = 1;
        std::atomic<Writer*> _gateWriter{nullptr};
        std::atomic<int> _gateUsers{0};
        std::atomic<bool> _grainOpen{false};
        std::atomic<std::uint64_t> _lastCommitted{~std::uint64_t{0}};

        // Counters (relaxed atomics, read by snapshot()).
        std::atomic<std::uint64_t> _grainsWritten{0};
        std::atomic<std::uint64_t> _samplesWritten{0};
        std::atomic<std::uint64_t> _writeErrors{0};
        std::atomic<std::uint64_t> _grainsShort{0};
        std::chrono::steady_clock::time_point _shortLogged{}; // worker only
        std::atomic<std::uint64_t> _parityCorrected{0};
        std::chrono::steady_clock::time_point _parityLogged{}; // worker only
        std::atomic<std::uint64_t> _writerResyncs{0};
        std::atomic<std::uint64_t> _framesDropped{0};
        std::atomic<std::int64_t> _originAgeNs{0};
        std::atomic<bool> _haveOriginAge{false};
        std::array<std::atomic<std::uint64_t>, workerLoopBoundsNs.size() + 1> _loopBuckets{};
        std::atomic<std::int64_t> _loopNs{0};
        std::array<std::atomic<std::uint64_t>, audioAgeBoundsNs.size() + 1> _ageBuckets{};
        std::atomic<std::int64_t> _ageNs{0};
        std::atomic<std::int64_t> _ageMaxNs{0};     // current 10 s window
        std::atomic<std::int64_t> _ageMaxPrevNs{0}; // previous window
        std::atomic<bool> _haveCommitAge{false};
        std::int64_t _ageWindowStartNs = 0; // worker only

        std::thread _thread;
    };
}
