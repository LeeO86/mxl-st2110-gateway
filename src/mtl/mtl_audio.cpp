// SPDX-License-Identifier: MIT
// ST 2110-30 PCM with MTL st30p (§6.2).
#include <algorithm>
#include <cstdint>

#include "mtl/mtl_sessions.hpp"

namespace mxlgw::media::mtlimpl
{
    namespace
    {
        constexpr std::int64_t rxBufferNs = 100'000'000;

        enum st30_fmt fmtOf(int bitDepth)
        {
            return bitDepth == 16 ? ST30_FMT_PCM16 : ST30_FMT_PCM24;
        }

        enum st30_ptime ptimeOf(int ptimeUs)
        {
            return ptimeUs == 125 ? ST30_PTIME_125US : ST30_PTIME_1MS;
        }

        std::uint32_t blockBytes(config::AudioFormat const& f)
        {
            return static_cast<std::uint32_t>(f.samplesPerBlock() * f.channels * f.bytesPerSample());
        }

        class AudioRx final : public AudioRxSession
        {
        public:
            AudioRx(Context const& ctx, AudioParams params)
                : _ctx(ctx)
                , _params(std::move(params))
            {
                st30p_rx_ops ops{};
                ops.name = _params.name.c_str();
                ops.priv = this;
                fillRxPort(ctx, ops.port, _params.legs, _params.payloadType);
                ops.fmt = fmtOf(_params.format.bitDepth);
                ops.channel = static_cast<std::uint16_t>(_params.format.channels);
                ops.sampling = ST30_SAMPLING_48K;
                ops.ptime = ptimeOf(_params.format.ptimeUs);
                // §6.2: framebuff_size = block_us worth of samples (an integer multiple of the packet size).
                ops.framebuff_size = blockBytes(_params.format);
                // MTL drops a block when no frame buffer is free, so the pool covers rxBufferNs of blocks to
                // ride out a late ingest worker (a few KiB each).
                ops.framebuff_cnt = static_cast<std::uint16_t>(
                    std::clamp<std::int64_t>((rxBufferNs + _params.format.blockUs * 1000 - 1) / (_params.format.blockUs * 1000), 16, 512));
                ops.flags = ST30P_RX_FLAG_BLOCK_GET | ST30P_RX_FLAG_RECEIVE_INCOMPLETE_FRAME;
                _handle = st30p_rx_create(ctx.mt, &ops);
                if (_handle == nullptr)
                {
                    throw std::runtime_error("st30p_rx_create failed for " + _params.name);
                }
                st30p_rx_set_block_timeout(_handle, 20'000'000);
            }

            ~AudioRx() override
            {
                release();
                st30p_rx_free(_handle);
            }

            std::optional<AudioBlock> next(std::chrono::nanoseconds timeout) override
            {
                if (timeout != _timeout)
                {
                    _timeout = timeout;
                    st30p_rx_set_block_timeout(_handle, static_cast<std::uint64_t>(std::max<std::int64_t>(1, timeout.count())));
                }
                _current = st30p_rx_get_frame(_handle);
                if (_current == nullptr)
                {
                    return std::nullopt;
                }
                AudioBlock b;
                b.meta.rtpTimestamp = _current->rtp_timestamp;
                b.meta.receiveTai = static_cast<std::int64_t>(_current->receive_timestamp);
                b.meta.complete = _current->status == ST_FRAME_STATUS_COMPLETE || _current->status == ST_FRAME_STATUS_RECONSTRUCTED;
                b.meta.pktsTotal = _current->pkts_total;
                b.meta.pktsRecv = {_current->pkts_recv[0], _current->pkts_recv[1]};
                b.pcm = static_cast<std::uint8_t const*>(_current->addr);
                auto const frameBytes = static_cast<std::size_t>(_params.format.channels * _params.format.bytesPerSample());
                b.samples = frameBytes > 0 ? _current->data_size / frameBytes : 0;
                return b;
            }

            void release() override
            {
                if (_current != nullptr)
                {
                    st30p_rx_put_frame(_handle, _current);
                    _current = nullptr;
                }
            }

            bool updateSource(std::vector<LegAddress> const& legs) override
            {
                auto src = rxSource(_ctx, legs);
                return st30p_rx_update_source(_handle, &src) == 0;
            }

            SessionStats stats() const override
            {
                st30_rx_user_stats s{};
                if (st30p_rx_get_session_stats(_handle, &s) != 0)
                {
                    return {};
                }
                auto out = rxStats(s.common, _completeSeen);
                // VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 lib/src/st2110/st_rx_audio_session.c:267-273,479-499 —
                // a block that finds no free frame buffer (the worker is more than rxBufferNs behind) is dropped before st30p
                // sees it, so st30p's stat_frames_dropped stays 0; every packet of it, on every leg, counts once in
                // stat_slot_get_frame_fail.
                auto const& f = _params.format;
                auto const packetsPerBlock = static_cast<std::uint64_t>(std::max(1, f.samplesPerBlock() / std::max(1, f.samplesPerPacket()))) *
                                             std::max<std::size_t>(1, _params.legs.size());
                out.framesDropped += (s.stat_slot_get_frame_fail + packetsPerBlock - 1) / packetsPerBlock;
                return out;
            }

        private:
            Context _ctx;
            AudioParams _params;
            st30p_rx_handle _handle = nullptr;
            mutable std::uint64_t _completeSeen = 0;
            st30_frame* _current = nullptr;
            std::chrono::nanoseconds _timeout{20'000'000};
        };

        class AudioTx final : public AudioTxSession
        {
        public:
            AudioTx(Context const& ctx, AudioParams params)
                : _ctx(ctx)
                , _params(std::move(params))
            {
                st30p_tx_ops ops{};
                ops.name = _params.name.c_str();
                ops.priv = this;
                fillTxPort(ctx, ops.port, _params.legs, _params.payloadType);
                ops.fmt = fmtOf(_params.format.bitDepth);
                ops.channel = static_cast<std::uint16_t>(_params.format.channels);
                ops.sampling = ST30_SAMPLING_48K;
                ops.ptime = ptimeOf(_params.format.ptimeUs);
                ops.framebuff_size = blockBytes(_params.format);
                ops.framebuff_cnt = queueDepth(_params.queueDepth, 64, 512);
                // VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 include/st30_pipeline_api.h:28-62 — st30p has no
                // USER_TIMESTAMP flag; with USER_PACING the RTP timestamp follows the pacing TAI
                // (lib/src/st2110/st_tx_audio_session.c:331-341), i.e. T(s) + output_delay (§5.4, Q1).
                // VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 lib/src/st2110/pipeline/st30_pipeline_tx.c:101-150 — with
                // DROP_WHEN_LATE a block that the transport picks up one block period (frame_period = 1 / frames_per_sec) after
                // its pacing time is dropped: a block must reach MTL ahead of its transmit time, which the egress audio
                // worker ensures (§5.7). No BLOCK_GET: acquire() never waits (st30p_tx_get_frame returns NULL at once).
                ops.flags = ST30P_TX_FLAG_USER_PACING | ST30P_TX_FLAG_DROP_WHEN_LATE;
                // No notify_frame_late: MTL v26.09 hands it to the transport session with the pipeline's own context as
                // priv (lib/src/st2110/pipeline/st30_pipeline_tx.c, ops_tx.priv = ctx), so a late frame in the transport
                // called it with a foreign pointer. Frames dropped as late are in the session stats (stat_frames_dropped).
                _handle = st30p_tx_create(ctx.mt, &ops);
                if (_handle == nullptr)
                {
                    throw std::runtime_error("st30p_tx_create failed for " + _params.name);
                }
            }

            ~AudioTx() override
            {
                if (_current != nullptr)
                {
                    st30p_tx_put_frame_abort(_handle, _current);
                }
                st30p_tx_free(_handle);
            }

            std::uint8_t* acquire() override
            {
                if (_current != nullptr)
                {
                    return static_cast<std::uint8_t*>(_current->addr);
                }
                _current = st30p_tx_get_frame(_handle);
                return _current == nullptr ? nullptr : static_cast<std::uint8_t*>(_current->addr);
            }

            void send(std::int64_t transmitTai) override
            {
                if (_current == nullptr)
                {
                    return;
                }
                _current->tfmt = ST10_TIMESTAMP_FMT_TAI;
                _current->timestamp = static_cast<std::uint64_t>(transmitTai);
                _current->data_size = blockBytes(_params.format);
                st30p_tx_put_frame(_handle, _current);
                _current = nullptr;
            }

            bool updateDestination(std::vector<LegAddress> const& legs) override
            {
                auto dst = txDestination(_ctx, legs);
                return st30p_tx_update_destination(_handle, &dst) == 0;
            }

            SessionStats stats() const override
            {
                st30_tx_user_stats s{};
                if (st30p_tx_get_session_stats(_handle, &s) != 0)
                {
                    return {};
                }
                return txStats(s.common);
            }

        private:
            Context _ctx;
            AudioParams _params;
            st30p_tx_handle _handle = nullptr;
            st30_frame* _current = nullptr;
        };
    }

    std::unique_ptr<AudioRxSession> createAudioRx(Context const& ctx, AudioParams const& params)
    {
        return std::make_unique<AudioRx>(ctx, params);
    }

    std::unique_ptr<AudioTxSession> createAudioTx(Context const& ctx, AudioParams const& params)
    {
        return std::make_unique<AudioTx>(ctx, params);
    }
}
