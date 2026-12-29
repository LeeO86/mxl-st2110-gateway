// SPDX-License-Identifier: MIT
#include "group/ingest_essence.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>

#include <mxl/flow.h>

#include "codec/anc8331.hpp"
#include "codec/audioconv.hpp"
#include "mxlbridge/domainscan.hpp"
#include "mxlbridge/flowdef.hpp"
#include "mxlbridge/writer.hpp"
#include "timing/rtpclock.hpp"
#include "util/cpuset.hpp"
#include "util/heartbeat.hpp"
#include "util/logging.hpp"
#include "util/threading.hpp"

namespace mxlgw::group
{
    namespace
    {
        constexpr std::size_t slotCount = 8;
        constexpr auto workerPoll = std::chrono::milliseconds(20);
        constexpr std::int64_t noSignalAfterNs = 1'000'000'000;
        constexpr std::uint64_t noIndex = ~std::uint64_t{0};
        // How far behind the last committed grain an incomplete frame may be to count as "handed over late by MTL":
        // MTL keeps at most two frames open (ST_VIDEO_RX_REC_NUM_OFO).
        constexpr std::uint64_t lateIncompleteWindow = 2;
        // Switching a sender off waits this long for a frame that MTL still writes into an open grain (25 frames/s: 40 ms each).
        constexpr auto openGrainWait = std::chrono::milliseconds(200);

        // The payload type the sender's SDP announced; the essence's configured one without an SDP.
        int payloadTypeFor(RtpTarget const& target, int configured)
        {
            return target.payloadType > 0 ? target.payloadType : configured;
        }

        std::int64_t steadyNs()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        config::EssenceCommon const& commonOf(config::Group const& g, config::EssenceType type, std::size_t index)
        {
            switch (type)
            {
                case config::EssenceType::Video: return g.video.at(index);
                case config::EssenceType::Audio: return g.audio.at(index);
                case config::EssenceType::Anc: return g.anc.at(index);
            }
            return g.video.at(index);
        }
    }

    /// One pending video frame between acquire() (lcore) and the worker.
    struct IngestEssence::Slot
    {
        std::atomic<std::uint64_t> tag{0};
        SlotKind kind = SlotKind::Empty;
        std::uint64_t index = 0;
        std::int64_t originTai = 0;
        bool parityCorrected = false;
        mxlGrainInfo info{};
        std::uint8_t* payload = nullptr;
    };

    /// The essence's MXL writer (GrainWriter for video/ANC, SampleWriter for audio).
    class IngestEssence::Writer
    {
    public:
        std::unique_ptr<mxlbridge::GrainWriter> grains;
        std::unique_ptr<mxlbridge::SampleWriter> samples;
        std::uint32_t grainCount() const { return grains ? grains->grainCount() : 0; }
    };

    /// Parks the worker outside next() so the control thread can change sessions and writers; the
    /// worker never holds _mutex while it blocks for a frame, so the wait is at most one poll interval.
    class IngestEssence::Quiesce
    {
    public:
        Quiesce(IngestEssence& self, std::unique_lock<std::mutex>& lock)
            : _self(self)
        {
            ++_self._quiesce;
            _self._cv.wait(lock, [&] { return !_self._inNext; });
        }
        ~Quiesce()
        {
            --_self._quiesce;
            _self._cv.notify_all();
        }
        Quiesce(Quiesce const&) = delete;
        Quiesce& operator=(Quiesce const&) = delete;

    private:
        IngestEssence& _self;
    };

    IngestEssence::IngestEssence(IngestSpec spec, media::MediaBackend& backend, std::shared_ptr<mxlbridge::Instance> domain)
        : _spec(std::move(spec))
        , _backend(backend)
        , _domain(std::move(domain))
        , _state({{"group", _spec.group.label}, {"essence", commonOf(_spec.group, _spec.type, _spec.index).label}, {"direction", "ingest"}})
    {
        auto const& common = commonOf(_spec.group, _spec.type, _spec.index);
        _uid = common.uid;
        _label = common.label;
        _ids = essenceIds(_spec.group, _spec.type, _spec.index);
        _flowDef = flowDefinition(_spec.nodeId, _spec.group, _spec.type, _spec.index, mxlbridge::nmosVersion(media::hostTaiNs()));
        switch (_spec.type)
        {
            case config::EssenceType::Video:
            {
                auto const& f = _spec.group.video.at(_spec.index).format;
                _grainRate = f.grainRate();
                _fieldParity = f.interlaced();
                auto const lines = static_cast<std::uint32_t>(f.linesPerGrain());
                _writerOptions = mxlbridge::writerOptions(lines, lines);
                _slots = std::make_unique<Slot[]>(slotCount);
                _scratch.resize(f.grainBytes());
                break;
            }
            case config::EssenceType::Audio:
            {
                auto const& f = _spec.group.audio.at(_spec.index).format;
                _grainRate = {f.sampleRate, 1};
                auto const n = static_cast<std::uint32_t>(f.samplesPerBlock());
                _writerOptions = mxlbridge::writerOptions(n, n);
                break;
            }
            case config::EssenceType::Anc:
            {
                auto const& f = _spec.group.anc.at(_spec.index).format;
                _grainRate = f.grainRate();
                _fieldParity = f.interlace != config::Interlace::Progressive;
                _writerOptions = mxlbridge::writerOptions(static_cast<std::uint32_t>(config::ancGrainBytes), static_cast<std::uint32_t>(config::ancGrainBytes));
                break;
            }
        }
        _thread = std::thread([this] { run(); });
    }

    IngestEssence::~IngestEssence()
    {
        {
            std::unique_lock lock{_mutex};
            ++_quiesce;
            _stop = true;
        }
        _cv.notify_all();
        _thread.join();
        std::unique_lock lock{_mutex};
        // Sessions first: once MTL has freed its frames no conversion can target a grain any more.
        _videoRx.reset();
        _audioRx.reset();
        _ancRx.reset();
        if (_writer)
        {
            log::info("mxl_writer_stopped", {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}});
        }
        retireWriterLocked();
        finishRetiredLocked(true);
    }

    std::size_t IngestEssence::grainBytes() const
    {
        return _spec.type == config::EssenceType::Video ? _spec.group.video.at(_spec.index).format.grainBytes() : 0;
    }

    void IngestEssence::setReceiver(RtpTarget const& target)
    {
        std::unique_lock lock{_mutex};
        Quiesce const quiesce(*this, lock);
        bool const wasActive = _receiver.masterEnable;
        bool const legsChanged = !(_receiver.legs == target.legs);
        int const configured = commonOf(_spec.group, _spec.type, _spec.index).payloadType;
        bool const payloadTypeChanged = payloadTypeFor(_receiver, configured) != payloadTypeFor(target, configured);
        _receiver = target;
        if (!target.masterEnable)
        {
            if (wasActive)
            {
                _videoRx.reset();
                _audioRx.reset();
                _ancRx.reset();
                finishRetiredLocked(true);
                log::info("ingest_receiver_stopped", {{"group", _spec.group.label}, {"essence", _label}});
            }
            updateStateLocked();
            publishLocked();
            return;
        }
        bool const haveSession = _videoRx || _audioRx || _ancRx;
        if (haveSession && payloadTypeChanged)
        {
            // MTL fixes a session's payload type when it creates it: a new one needs a new session.
            _videoRx.reset();
            _audioRx.reset();
            _ancRx.reset();
            finishRetiredLocked(true);
        }
        else if (haveSession && legsChanged)
        {
            bool ok = false;
            if (_videoRx)
            {
                ok = _videoRx->updateSource(target.legs);
            }
            else if (_audioRx)
            {
                ok = _audioRx->updateSource(target.legs);
            }
            else if (_ancRx)
            {
                ok = _ancRx->updateSource(target.legs);
            }
            log::info("ingest_source_updated", {{"group", _spec.group.label}, {"essence", _label}, {"ok", ok}});
            if (ok)
            {
                return;
            }
            _videoRx.reset();
            _audioRx.reset();
            _ancRx.reset();
            finishRetiredLocked(true);
        }
        if (_videoRx || _audioRx || _ancRx)
        {
            return;
        }
        try
        {
            switch (_spec.type)
            {
                case config::EssenceType::Video:
                {
                    auto const& e = _spec.group.video.at(_spec.index);
                    media::VideoRxParams p{_label, e.format, payloadTypeFor(target, e.payloadType), target.legs};
                    _expectedTag = _nextTag.load();
                    _videoParity.reset();
                    _videoRx = _backend.createVideoRx(p, *this);
                    break;
                }
                case config::EssenceType::Audio:
                {
                    auto const& e = _spec.group.audio.at(_spec.index);
                    _audioRx = _backend.createAudioRx({_label, e.format, payloadTypeFor(target, e.payloadType), target.legs});
                    break;
                }
                case config::EssenceType::Anc:
                {
                    auto const& e = _spec.group.anc.at(_spec.index);
                    _ancParity.reset();
                    _ancRx = _backend.createAncRx({_label, e.format, payloadTypeFor(target, e.payloadType), target.legs});
                    break;
                }
            }
            _lastFrameSteadyNs = steadyNs();
            _framesSeen = false;
            _fieldsWithoutSecond = 0;
            _secondFieldSeen = false;
            log::info("ingest_receiver_started", {{"group", _spec.group.label},
                                                  {"essence", _label},
                                                  {"payload_type", payloadTypeFor(target, commonOf(_spec.group, _spec.type, _spec.index).payloadType)}});
        }
        catch (std::exception const& ex)
        {
            log::error("ingest_receiver_failed", {{"group", _spec.group.label}, {"essence", _label}, {"error", ex.what()}});
            _state.set(EssenceState::Error, "rx_session_failed");
            return;
        }
        updateStateLocked();
        publishLocked();
        _cv.notify_all();
    }

    void IngestEssence::setSender(MxlSenderTarget const& target)
    {
        // The worker is not parked: the RX session goes on, and it takes frames without a writer meanwhile.
        std::unique_lock lock{_mutex};
        if (target.masterEnable == _senderEnabled && (_writer || !target.masterEnable))
        {
            return;
        }
        _senderEnabled = target.masterEnable;
        _writerError.clear();
        if (!target.masterEnable)
        {
            _reopenPending = false;
            releaseWriter(lock);
        }
        else if (_retired)
        {
            // MXL caches writers per flow id (Instance::createFlowWriter): wait until the old one is gone.
            _reopenPending = true;
        }
        else
        {
            lock.unlock();
            std::string error;
            auto writer = createWriter(error);
            lock.lock();
            _writerError = error;
            installWriterLocked(std::move(writer));
        }
        updateStateLocked();
        publishLocked();
    }

    void IngestEssence::openWriterLocked()
    {
        installWriterLocked(createWriter(_writerError));
    }

    void IngestEssence::installWriterLocked(std::unique_ptr<Writer> writer)
    {
        if (!writer)
        {
            return;
        }
        _lastCommitted.store(noIndex);
        _consecutiveRejects = 0;
        _writer = std::move(writer);
        _gateWriter.store(_writer.get(), std::memory_order_seq_cst);
        log::info("mxl_writer_started", {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}, {"domain", _domain->path()}});
    }

    std::unique_ptr<IngestEssence::Writer> IngestEssence::createWriter(std::string& error) const
    {
        error.clear();
        try
        {
            auto w = std::make_unique<Writer>();
            std::vector<std::string> mismatch;
            nlohmann::json existing;
            if (_spec.type == config::EssenceType::Audio)
            {
                w->samples = std::make_unique<mxlbridge::SampleWriter>(_domain, _flowDef, _writerOptions);
                if (!w->samples->created())
                {
                    existing = w->samples->existingFlowDef();
                    mismatch = mxlbridge::compareAudio(existing, _spec.group.audio.at(_spec.index).format);
                }
            }
            else
            {
                w->grains = std::make_unique<mxlbridge::GrainWriter>(_domain, _flowDef, _writerOptions);
                if (!w->grains->created())
                {
                    existing = w->grains->existingFlowDef();
                    mismatch = _spec.type == config::EssenceType::Video ? mxlbridge::compareVideo(existing, _spec.group.video.at(_spec.index).format)
                                                                        : mxlbridge::compareAnc(existing, _spec.group.anc.at(_spec.index).format);
                }
            }
            if (!mismatch.empty())
            {
                // §8.4: an existing flow is never re-used silently with a different format.
                log::error("flow_def_mismatch",
                           {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}, {"differences", mismatch}});
                error = "flow_def_mismatch";
                return nullptr;
            }
            return w;
        }
        catch (std::exception const& ex)
        {
            log::error("mxl_writer_failed", {{"group", _spec.group.label}, {"essence", _label}, {"error", ex.what()}});
            error = "writer_failed";
            return nullptr;
        }
    }

    void IngestEssence::retireWriterLocked()
    {
        if (!_writer)
        {
            return;
        }
        // Close the gate: no new grain is opened on the lcore, then wait for an acquire() in progress.
        _gateWriter.store(nullptr, std::memory_order_seq_cst);
        while (_gateUsers.load(std::memory_order_seq_cst) != 0)
        {
            std::this_thread::yield();
        }
        _retired = std::move(_writer);
        // MTL may still convert into the open grain (get_frame): keep the mapping alive until the
        // worker has seen every frame issued so far.
        _retiredUntilTag = _videoRx && _grainOpen.load() ? _nextTag.load() : 0;
    }

    void IngestEssence::releaseWriter(std::unique_lock<std::mutex>& lock)
    {
        if (!_writer)
        {
            return;
        }
        log::info("mxl_writer_stopped", {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}});
        retireWriterLocked();
        _controlReleases = true;
        bool const returned = _cv.wait_for(lock, openGrainWait, [&] { return _expectedTag >= _retiredUntilTag; });
        _controlReleases = false;
        std::unique_ptr<Writer> old;
        if (returned)
        {
            if (_grainOpen.exchange(false) && _retired->grains)
            {
                _retired->grains->cancel();
            }
            old = std::move(_retired);
        }
        publishLocked();
        lock.unlock();
        if (old)
        {
            old.reset();
        }
        else
        {
            // The signal stopped in the middle of a frame and MTL keeps that frame: the mapping stays until the frame
            // comes back, but the flow is off the disk now.
            std::error_code ec;
            std::filesystem::remove_all(mxlbridge::flowDirPath(_domain->path(), _ids.flow), ec);
            log::info("mxl_flow_removed_open_grain", {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}});
        }
        lock.lock();
    }

    void IngestEssence::finishRetiredLocked(bool force)
    {
        if (!_retired)
        {
            return;
        }
        if (force || !_videoRx || _expectedTag >= _retiredUntilTag)
        {
            if (_grainOpen.exchange(false) && _retired->grains)
            {
                _retired->grains->cancel();
            }
            _retired.reset();
            if (_reopenPending && _senderEnabled && !_stop)
            {
                _reopenPending = false;
                openWriterLocked();
            }
        }
    }

    void IngestEssence::publishLocked()
    {
        std::lock_guard const lock{_snapMutex};
        _rxActive = _receiver.masterEnable;
        _writerActive = _writer != nullptr;
        _senderOn = _senderEnabled;
    }

    void IngestEssence::pollStats()
    {
        // MTL's stats calls spin on a lock its scheduler holds while it serves the session: never on the worker.
        auto const stats = _videoRx ? _videoRx->stats() : _audioRx ? _audioRx->stats() : _ancRx ? _ancRx->stats() : media::SessionStats{};
        std::lock_guard const lock{_snapMutex};
        _rxStats = stats;
    }

    std::uint8_t* IngestEssence::acquire(media::FrameMeta const& meta, std::uint64_t& tag) noexcept
    {
        // REAL-TIME context: no locks, no allocation, no synchronous logging.
        auto const t = _nextTag.fetch_add(1, std::memory_order_relaxed);
        tag = t;
        auto& slot = _slots[t % slotCount];
        auto const ref = meta.receiveTai != 0 ? meta.receiveTai : media::hostTaiNs();
        slot.originTai = timing::unwrapRtp(meta.rtpTimestamp, timing::videoClockHz, ref);
        slot.index = timing::timestampToIndex(_grainRate, slot.originTai);
        slot.parityCorrected = false;
        if (_fieldParity)
        {
            // Shared convention: the first field (F = 0) on an even index, whatever the sender's RTP offset.
            // VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 lib/src/st2110/st_rx_video_session.c:1577,1667,877 —
            // meta.second_field is the F bit of the field's packets, set before query_ext_frame (pipeline/st20_pipeline_rx.c:208).
            // Guarded: only while the sender sets F = 1 (one that never does keeps its timestamps' indices).
            auto const index = _videoParity.index(slot.index, meta.secondField);
            slot.parityCorrected = index != slot.index;
            slot.index = index;
        }
        slot.payload = nullptr;

        _gateUsers.fetch_add(1, std::memory_order_seq_cst);
        auto* writer = _gateWriter.load(std::memory_order_seq_cst);
        std::uint8_t* dst = _scratch.data();
        if (writer == nullptr || !writer->grains)
        {
            slot.kind = SlotKind::Discard;
        }
        else if (auto const last = _lastCommitted.load(std::memory_order_acquire); last != noIndex && slot.index <= last)
        {
            slot.kind = SlotKind::Reject;
        }
        else if (!_grainOpen.exchange(true, std::memory_order_acq_rel))
        {
            if (writer->grains->open(slot.index, slot.info, slot.payload) == MXL_STATUS_OK)
            {
                if (slot.info.grainSize < _scratch.size())
                {
                    // An existing flow whose grains are smaller than the format (it passed the definition check):
                    // the backend writes _scratch.size() bytes, so it converts into scratch and the grain is dropped.
                    // Cancelling only resets the writer's index (no lock, no allocation).
                    writer->grains->cancel();
                    _grainOpen.store(false, std::memory_order_release);
                    slot.payload = nullptr;
                    slot.kind = SlotKind::Short;
                }
                else
                {
                    slot.kind = SlotKind::Grain;
                    dst = slot.payload;
                }
            }
            else
            {
                _grainOpen.store(false, std::memory_order_release);
                slot.kind = SlotKind::Reject;
            }
        }
        else
        {
            slot.kind = SlotKind::Copy;
        }
        slot.tag.store(t, std::memory_order_release);
        _gateUsers.fetch_sub(1, std::memory_order_seq_cst);
        return dst;
    }

    void IngestEssence::noteOrigin(std::int64_t originTai)
    {
        auto const age = media::hostTaiNs() - originTai;
        _originAgeNs.store(age, std::memory_order_relaxed);
        _haveOriginAge.store(true, std::memory_order_relaxed);
        // §5.6: outside [-history/2, +history/2] the source is not locked to our time base.
        std::int64_t historyNs = 200'000'000;
        if (_writer && _writer->grains && _grainRate.num > 0)
        {
            historyNs = static_cast<std::int64_t>(_writer->grains->grainCount()) * 1'000'000'000LL * _grainRate.den / _grainRate.num;
        }
        bool const drift = age > historyNs / 2 || age < -historyNs / 2;
        if (drift != _drift)
        {
            _drift = drift;
            if (drift)
            {
                log::warn("source_clock_drift", {{"group", _spec.group.label}, {"essence", _label}, {"origin_age_ns", age}});
            }
        }
    }

    void IngestEssence::noteRejected()
    {
        _writeErrors.fetch_add(1, std::memory_order_relaxed);
        ++_consecutiveRejects;
        std::uint64_t limit = 10;
        if (_writer && _writer->grains)
        {
            limit = std::max<std::uint64_t>(limit, _writer->grains->grainCount());
        }
        else if (_writer && _writer->samples && _spec.type == config::EssenceType::Audio)
        {
            auto const n = static_cast<std::uint64_t>(std::max(1, _spec.group.audio.at(_spec.index).format.samplesPerBlock()));
            limit = std::max<std::uint64_t>(limit, _writer->samples->bufferLength() / 2 / n);
        }
        if (_consecutiveRejects >= limit && _writer)
        {
            // §5.6: timestamps jumped backwards and stayed behind for a whole history — re-create the writer.
            log::warn("mxl_writer_resync",
                      {{"group", _spec.group.label}, {"essence", _label}, {"flow_id", _ids.flow.toString()}, {"rejected", _consecutiveRejects}});
            _writerResyncs.fetch_add(1, std::memory_order_relaxed);
            _reopenPending = true;
            retireWriterLocked();
            finishRetiredLocked(false);
            _consecutiveRejects = 0;
        }
    }

    void IngestEssence::noteShortGrain(std::size_t grainSize)
    {
        auto const count = _grainsShort.fetch_add(1, std::memory_order_relaxed) + 1;
        auto const now = std::chrono::steady_clock::now();
        if (count == 1 || now - _shortLogged >= std::chrono::seconds(10))
        {
            _shortLogged = now;
            log::warn("mxl_grain_too_small", {{"group", _spec.group.label},
                                              {"essence", _label},
                                              {"flow_id", _ids.flow.toString()},
                                              {"grain_size", grainSize},
                                              {"expected_bytes", _scratch.size()},
                                              {"grains_short", count}});
        }
    }

    void IngestEssence::noteParityCorrected(std::uint64_t index, bool secondField)
    {
        auto const count = _parityCorrected.fetch_add(1, std::memory_order_relaxed) + 1;
        auto const now = std::chrono::steady_clock::now();
        if (count == 1 || now - _parityLogged >= std::chrono::seconds(10))
        {
            _parityLogged = now;
            log::warn("field_parity_corrected", {{"group", _spec.group.label},
                                                 {"essence", _label},
                                                 {"flow_id", _ids.flow.toString()},
                                                 {"index", index},
                                                 {"second_field", secondField},
                                                 {"field_parity_corrected", count}});
        }
    }

    void IngestEssence::noteFieldBit(bool secondField)
    {
        constexpr std::uint64_t logAfterFields = 50; // one second at 1080i50
        if (secondField)
        {
            _secondFieldSeen = true;
            return;
        }
        if (!_secondFieldSeen && ++_fieldsWithoutSecond == logAfterFields)
        {
            log::warn("field_bit_missing", {{"group", _spec.group.label},
                                            {"essence", _label},
                                            {"fields", _fieldsWithoutSecond},
                                            {"detail", "interlaced stream without F = 1: field parity is taken from the timestamps"}});
        }
    }

    void IngestEssence::processVideo(media::FrameMeta const& meta)
    {
        auto const t = meta.tag;
        // Frames the backend dropped after acquire(): cancel a grain left open for them.
        for (auto u = _expectedTag; u < t && t - u < slotCount; ++u)
        {
            auto& skipped = _slots[u % slotCount];
            if (skipped.tag.load(std::memory_order_acquire) == u && skipped.kind == SlotKind::Grain)
            {
                auto* w = _retired ? _retired.get() : _writer.get();
                if (w != nullptr && w->grains)
                {
                    w->grains->cancel();
                }
                _grainOpen.store(false, std::memory_order_release);
                _framesDropped.fetch_add(1, std::memory_order_relaxed);
            }
        }
        _expectedTag = std::max(_expectedTag, t + 1);
        auto& slot = _slots[t % slotCount];
        if (slot.tag.load(std::memory_order_acquire) != t)
        {
            _framesDropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        noteOrigin(slot.originTai);
        if (_fieldParity)
        {
            noteFieldBit(meta.secondField);
        }
        if (slot.parityCorrected)
        {
            noteParityCorrected(slot.index, meta.secondField);
        }
        auto const flags = meta.complete ? 0u : static_cast<std::uint32_t>(MXL_GRAIN_FLAG_INVALID);
        // VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 lib/src/st2110/st_rx_video_session.c:1211-1222 — a frame with
        // missing packets stays in its slot until the slot is needed again. An ST 2022-7 session has two slots, so MTL hands
        // such a frame over only when the frame after next starts: behind its complete successor.
        // VERIFIED: dmf-mxl/mxl@218ddaa lib/internal/src/PosixDiscreteFlowWriter.cpp:97-113 — opening the successor marked the
        // skipped grain invalid, so readers already see this frame as an invalid grain. Nothing is left to write, and it is
        // not an MXL write error. (The frame is counted by the session: rx_frames_total{result="incomplete"}.)
        auto const rejected = [&]
        {
            auto const last = _lastCommitted.load(std::memory_order_acquire);
            if (meta.complete || last == noIndex || slot.index > last || last - slot.index >= lateIncompleteWindow)
            {
                noteRejected();
            }
        };
        switch (slot.kind)
        {
            case SlotKind::Grain:
            {
                auto* w = _retired ? _retired.get() : _writer.get();
                if (w == nullptr || !w->grains)
                {
                    _grainOpen.store(false, std::memory_order_release);
                    break;
                }
                auto info = slot.info;
                info.flags = flags;
                info.validSlices = info.totalSlices; // VERIFIED: dmf-mxl/mxl@v1.1.0 lib/include/mxl/flow.h:126-148 — complete when validSlices == totalSlices
                auto const status = w->grains->commit(info);
                _grainOpen.store(false, std::memory_order_release);
                if (status == MXL_STATUS_OK && w == _writer.get())
                {
                    _lastCommitted.store(slot.index, std::memory_order_release);
                    _grainsWritten.fetch_add(1, std::memory_order_relaxed);
                    _consecutiveRejects = 0;
                }
                else if (status != MXL_STATUS_OK)
                {
                    _writeErrors.fetch_add(1, std::memory_order_relaxed);
                }
                break;
            }
            case SlotKind::Copy:
            {
                if (!_writer || !_writer->grains || _grainOpen.exchange(true, std::memory_order_acq_rel))
                {
                    _framesDropped.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                auto const last = _lastCommitted.load(std::memory_order_acquire);
                if (last != noIndex && slot.index <= last)
                {
                    _grainOpen.store(false, std::memory_order_release);
                    rejected();
                    break;
                }
                mxlGrainInfo info{};
                std::uint8_t* payload = nullptr;
                auto status = _writer->grains->open(slot.index, info, payload);
                if (status == MXL_STATUS_OK && info.grainSize < _scratch.size())
                {
                    _writer->grains->cancel();
                    _grainOpen.store(false, std::memory_order_release);
                    noteShortGrain(info.grainSize);
                    break;
                }
                if (status == MXL_STATUS_OK)
                {
                    std::memcpy(payload, _scratch.data(), _scratch.size());
                    info.flags = flags;
                    info.validSlices = info.totalSlices;
                    status = _writer->grains->commit(info);
                }
                _grainOpen.store(false, std::memory_order_release);
                if (status == MXL_STATUS_OK)
                {
                    _lastCommitted.store(slot.index, std::memory_order_release);
                    _grainsWritten.fetch_add(1, std::memory_order_relaxed);
                    _consecutiveRejects = 0;
                }
                else
                {
                    noteRejected();
                }
                break;
            }
            case SlotKind::Reject: rejected(); break;
            case SlotKind::Short: noteShortGrain(slot.info.grainSize); break;
            case SlotKind::Discard:
            case SlotKind::Empty: break;
        }
        if (_controlReleases)
        {
            _cv.notify_all();
        }
        else
        {
            finishRetiredLocked(false);
        }
    }

    void IngestEssence::processAudio(media::AudioBlock const& block)
    {
        auto const& f = _spec.group.audio.at(_spec.index).format;
        auto const ref = block.meta.receiveTai != 0 ? block.meta.receiveTai : media::hostTaiNs();
        auto const first = timing::unwrapRtpTicks(block.meta.rtpTimestamp, f.sampleRate, ref);
        noteOrigin(timing::taiOfTicks(first, f.sampleRate));
        if (!_writer || !_writer->samples || first < 0 || block.pcm == nullptr)
        {
            return;
        }
        auto& w = *_writer->samples;
        auto const bytesPerFrame = static_cast<std::size_t>(f.channels * f.bytesPerSample());
        std::size_t done = 0;
        while (done < block.samples)
        {
            auto const count = std::min(block.samples - done, std::max<std::size_t>(1, w.maxWriteLength()));
            auto const end = static_cast<std::uint64_t>(first) + done + count;
            mxlMutableWrappedMultiBufferSlice slices{};
            // VERIFIED: dmf-mxl/mxl@v1.1.0 lib/include/mxl/flow.h:474-488 — OpenSamples addresses the `count` samples ENDING at `index`.
            auto status = w.open(end, count, slices);
            if (status == MXL_STATUS_OK)
            {
                codec::ChannelSlices dst;
                for (int i = 0; i < 2; ++i)
                {
                    dst.fragments[i].pointer = slices.base.fragments[i].pointer;
                    dst.fragments[i].size = slices.base.fragments[i].size;
                }
                dst.stride = slices.stride;
                dst.count = slices.count;
                codec::pcmToFloat(block.pcm + done * bytesPerFrame, count, f.channels, f.bitDepth, dst);
                status = w.commit();
            }
            if (status != MXL_STATUS_OK)
            {
                noteRejected();
                return;
            }
            _samplesWritten.fetch_add(count, std::memory_order_relaxed);
            _consecutiveRejects = 0;
            done += count;
        }
        // What a reader of the flow sees: how long after the end of the block it became readable.
        noteCommitAge(media::hostTaiNs() - timing::taiOfTicks(first + static_cast<std::int64_t>(block.samples), f.sampleRate));
    }

    void IngestEssence::noteCommitAge(std::int64_t ageNs)
    {
        auto const bucket = std::lower_bound(audioAgeBoundsNs.begin(), audioAgeBoundsNs.end(), ageNs) - audioAgeBoundsNs.begin();
        _ageBuckets[static_cast<std::size_t>(bucket)].fetch_add(1, std::memory_order_relaxed);
        _ageNs.fetch_add(ageNs, std::memory_order_relaxed);
        // The largest age per 10 s window; the snapshot shows the larger of this and the last window, so a
        // scrape every 15 s still sees every spike.
        auto const now = steadyNs();
        if (now - _ageWindowStartNs >= 10'000'000'000LL)
        {
            _ageMaxPrevNs.store(_ageMaxNs.load(std::memory_order_relaxed), std::memory_order_relaxed);
            _ageMaxNs.store(ageNs, std::memory_order_relaxed);
            _ageWindowStartNs = now;
        }
        else if (ageNs > _ageMaxNs.load(std::memory_order_relaxed))
        {
            _ageMaxNs.store(ageNs, std::memory_order_relaxed);
        }
        _haveAudioAge.store(true, std::memory_order_relaxed);
    }

    void IngestEssence::processAnc(media::AncReceived const& anc)
    {
        auto const ref = anc.meta.receiveTai != 0 ? anc.meta.receiveTai : media::hostTaiNs();
        auto const origin = timing::unwrapRtp(anc.meta.rtpTimestamp, timing::videoClockHz, ref);
        noteOrigin(origin);
        if (anc.droppedPackets > 0)
        {
            _framesDropped.fetch_add(anc.droppedPackets, std::memory_order_relaxed);
        }
        if (!_writer || !_writer->grains)
        {
            return;
        }
        auto index = timing::timestampToIndex(_grainRate, origin);
        if (_fieldParity)
        {
            noteFieldBit(anc.frame.field == codec::AncField::Field2);
        }
        if (_fieldParity && anc.frame.field != codec::AncField::Unspecified)
        {
            // The same rule and guard as video, so ANC keeps the index of its video field. A frame without field
            // bits (F = 0b00) keeps its timestamp's index.
            bool const second = anc.frame.field == codec::AncField::Field2;
            auto const shifted = _ancParity.index(index, second);
            if (shifted != index)
            {
                index = shifted;
                noteParityCorrected(index, second);
            }
        }
        auto body = codec::serialiseGrain(anc.frame, config::ancGrainBytes);
        if (!body)
        {
            _writeErrors.fetch_add(1, std::memory_order_relaxed);
            body = codec::serialiseGrain(codec::AncFrame{anc.frame.field, {}}, config::ancGrainBytes);
        }
        // A data grain has 4096 one-byte slices; it is always committed complete (§6.3).
        auto const status = _writer->grains->write(index, *body, 0);
        if (status == MXL_STATUS_OK)
        {
            _grainsWritten.fetch_add(1, std::memory_order_relaxed);
            _consecutiveRejects = 0;
        }
        else
        {
            noteRejected();
        }
    }

    void IngestEssence::updateStateLocked()
    {
        if (!_writerError.empty())
        {
            _state.set(EssenceState::Error, _writerError);
            return;
        }
        if (!_receiver.masterEnable)
        {
            _state.set(EssenceState::Idle, _receiver.inactiveReason.empty() ? "receiver_inactive" : _receiver.inactiveReason);
            return;
        }
        if (!(_videoRx || _audioRx || _ancRx))
        {
            _state.set(EssenceState::Error, "rx_session_failed");
            return;
        }
        if (!_framesSeen || steadyNs() - _lastFrameSteadyNs > noSignalAfterNs)
        {
            _state.set(EssenceState::NoSignal, "no_packets");
            return;
        }
        if (!_senderEnabled)
        {
            _state.set(EssenceState::Idle, "sender_inactive");
            return;
        }
        if (_drift)
        {
            _state.set(EssenceState::Degraded, "source_clock_drift");
            return;
        }
        _state.set(EssenceState::Running);
    }

    void IngestEssence::run()
    {
        util::setThreadName("ingest-" + _label.substr(0, 8));
        if (!_spec.appCpus.empty())
        {
            if (auto const cpus = util::parseCpuList(_spec.appCpus))
            {
                util::pinToCpus(*cpus);
            }
        }
        // Audio above every video worker (video ingest 10, video egress 20): an audio block takes
        // microseconds, but at equal priority it waited for a whole video frame (SCHED_FIFO does not
        // preempt), up to the 3-6 ms the video egress takes every 20 ms on the shared app CPUs.
        util::tryRealtime(_spec.type == config::EssenceType::Audio ? 30 : 10);
        std::unique_lock lock{_mutex}; // before the heartbeat: the control thread may already create a session under it
        util::Heartbeat alive{"ingest " + _spec.group.label + " / " + _label};
        auto lastState = steadyNs();
        while (!_stop)
        {
            alive.beat();
            auto* video = _videoRx.get();
            auto* audio = _audioRx.get();
            auto* anc = _ancRx.get();
            if (_quiesce > 0 || (video == nullptr && audio == nullptr && anc == nullptr))
            {
                // Parked: wait_for() returns only with _mutex, which the control thread holds during a session call.
                util::Heartbeat::Pause const pause;
                _cv.wait_for(lock, std::chrono::milliseconds(200));
                continue;
            }
            _inNext = true;
            lock.unlock();
            std::optional<media::FrameMeta> frame;
            std::optional<media::AudioBlock> block;
            std::optional<media::AncReceived> data;
            if (video != nullptr)
            {
                frame = video->next(workerPoll);
            }
            else if (audio != nullptr)
            {
                block = audio->next(workerPoll);
            }
            else
            {
                data = anc->next(workerPoll);
            }
            auto const woke = steadyNs();
            lock.lock();
            _inNext = false;
            if (_quiesce > 0)
            {
                _cv.notify_all();
            }
            // The control thread waits for !_inNext and needs _mutex, so the sessions are unchanged here.
            bool const got = frame || block || data;
            if (frame)
            {
                processVideo(*frame);
                video->release();
            }
            else if (block)
            {
                processAudio(*block);
                audio->release();
            }
            else if (data)
            {
                processAnc(*data);
            }
            auto const now = steadyNs();
            if (got)
            {
                _lastFrameSteadyNs = now;
                _framesSeen = true;
                if (_state.get().state != EssenceState::Running)
                {
                    updateStateLocked();
                }
            }
            if (now - lastState > 250'000'000)
            {
                updateStateLocked();
                publishLocked();
                lastState = now;
            }
            // Busy time of this iteration: everything after the wait for the next frame (§12.1).
            auto const busy = steadyNs() - woke;
            auto const bucket = std::lower_bound(workerLoopBoundsNs.begin(), workerLoopBoundsNs.end(), busy) - workerLoopBoundsNs.begin();
            _loopBuckets[static_cast<std::size_t>(bucket)].fetch_add(1, std::memory_order_relaxed);
            _loopNs.fetch_add(busy, std::memory_order_relaxed);
        }
    }

    EssenceSnapshot IngestEssence::snapshot() const
    {
        EssenceSnapshot s;
        s.groupUid = _spec.group.uid;
        s.groupLabel = _spec.group.label;
        s.uid = _uid;
        s.label = _label;
        s.type = _spec.type;
        s.direction = config::Direction::Ingest;
        s.state = _state.get();
        s.flowId = _ids.flow;
        {
            std::lock_guard const lock{_snapMutex};
            s.receiverActive = _rxActive;
            s.senderActive = _writerActive;
            s.senderEnabled = _senderOn;
            s.rx = _rxStats;
        }
        s.grainsWritten = _grainsWritten.load(std::memory_order_relaxed);
        s.samplesWritten = _samplesWritten.load(std::memory_order_relaxed);
        s.writeErrors = _writeErrors.load(std::memory_order_relaxed);
        s.grainsShort = _grainsShort.load(std::memory_order_relaxed);
        s.fieldParityCorrected = _parityCorrected.load(std::memory_order_relaxed);
        s.writerResyncs = _writerResyncs.load(std::memory_order_relaxed);
        s.framesDropped = _framesDropped.load(std::memory_order_relaxed);
        if (_haveOriginAge.load(std::memory_order_relaxed))
        {
            s.originAgeNs = _originAgeNs.load(std::memory_order_relaxed);
        }
        for (std::size_t i = 0; i < s.workerLoop.size(); ++i)
        {
            s.workerLoop[i] = _loopBuckets[i].load(std::memory_order_relaxed);
        }
        s.workerLoopNs = _loopNs.load(std::memory_order_relaxed);
        if (_haveAudioAge.load(std::memory_order_relaxed))
        {
            s.haveAudioAge = true;
            for (std::size_t i = 0; i < s.audioAge.size(); ++i)
            {
                s.audioAge[i] = _ageBuckets[i].load(std::memory_order_relaxed);
            }
            s.audioAgeNs = _ageNs.load(std::memory_order_relaxed);
            s.audioAgeMaxNs = std::max(_ageMaxNs.load(std::memory_order_relaxed), _ageMaxPrevNs.load(std::memory_order_relaxed));
        }
        return s;
    }
}
