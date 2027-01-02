# Changelog

All notable changes to this project are documented here. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/); versions follow [Semantic Versioning](https://semver.org/). Metric names and labels (`docs/metrics.md`), the configuration schema (`schema/gateway-config.schema.json`), the environment variables (`docs/configuration.md`, README "Settings"), the REST API (`/api/v1`) and the exit codes are public interfaces: every change to them is listed here, breaking changes bump the schema version or the major version.

## [Unreleased]

### Changes to know before the update

- **A reverse proxy must pass `Host` or `X-Forwarded-Host` as the browser sent it**, with a port other than 80 and 443. A change in `/api` from a page whose `Origin` is neither of them is answered with 403; `Origin: null` too. Requests without an `Origin` (scripts, probes) work as before.
- `/api`, `/admin`, `/metrics` and the probes no longer send CORS headers, so a page of another site cannot read them. `/x-nmos` keeps CORS. A browser that opens an `/api` address now shows plain JSON, without nmos-cpp's HTML view.
- **A request body has at most 1 MiB** (413 above that), on all ports and also for `/x-nmos`.
- **A read offset longer than the history of the flow is limited to what the flow still holds**, with the warning `mxl_read_offset_limited`. The output delay does not change.
- `MXL_CLEANUP_ON_EXIT=true` removes only the files of MXL and the gateway from its domains. When there are other files, they and the directory stay, with the warning `mxl_domain_directory_kept`.

### Fixed

- Checks of a `flow_def.json`: whole numbers, a rate above 0, at most 64 KiB. Otherwise the flow is `format_mismatch`; the gateway tries again and goes on by itself when the file is right. A `domain_def.json` above 64 KiB is skipped.
- A request is handled when its whole body is there; an incomplete one is answered with 400.
- `/livez` and all other routes answer while other clients are still sending their requests.

## [1.2.0] - 2026-12-30

MXL Senders can be switched off and on one by one, and lost or unknown streams are easier to see. Please read the changes below before the update.

Tested on an Intel E810 with ST 2022-7: receive, senders off and on, unknown streams, one leg on a wrong port, stop, and one hour without loss. Not tested: a real link failure, and sending with one leg down.

Known limit, not new: an IS-05 change of one ST 2022-7 leg costs one video frame, see README "Limitations".

### Changes to know before the update

- **Another domain id ends the start.** If the output directory has a `domain_def.json` with another id than the configured one (`MXL_OUTPUT_DOMAIN_ID`, `MXLGW_MXL_DOMAIN_<NAME>_ID` or `mxl.domains[].id`), the gateway stops with exit 78 (`domain_id_mismatch`) and writes nothing. Before, it logged an error and used the id of the file. Without a configured id, or with an id that only comes from `NMOS_SEED`, nothing changes. Before the update, look for `domain_id_mismatch` in the log of 1.1.5. Validating, saving or importing a configuration with such an id is refused with the reason.
- **`MXL_HISTORY_DURATION_NS` is read now**, as a second name of `MXL_OUTPUT_DOMAIN_HISTORY_DURATION_NS`. A value that was ignored before now works. A value that is not a whole number, a value below 1000000 (1 ms, also 0), or both names with different values, ends the start with exit 78. The history of a domain that already exists does not change (its `options.json` wins).
- **An empty variable means "not set"** for every setting. Before, an empty value was an error for some settings and cleared the value of the file for others. To clear a value, change the file.
- **A sender that a controller switched off stays off**, also after the group was disabled and enabled again. The state file has the same format as in 1.1.5. After a downgrade to 1.1.5 the sender stays off as well, but 1.1.5 switches it on when its group is disabled and enabled; a new update takes over what 1.1.5 saved.
- **Two groups or essences may have the same label.** 1.1.5 and older refuse such a file with exit 78: rename one before a downgrade.
- **No more moving image tags `1.1` and `1`.** They stay where they are and get no new versions; use the full version or the digest. `latest` still moves.
- **A host kernel with a wrong TAI offset is now an error in the log** (`timing_untrusted`) and a warning in `/readyz`, not only when the offset is 0. The gateway starts and stays ready as before.
- **The example addresses changed.** The examples in `config/examples`, `deploy/k8s` and `docker` use documentation addresses (`192.0.2.x`, `198.51.100.x`, `203.0.113.x`, `233.252.0.x`). Files you copied before are not affected; put your own addresses in before you use the new ones.

### Added

- MXL Senders can be switched off and on with IS-05 `master_enable` without a side effect on others. Off: the flow goes from the domain; the ST 2110 receive session and all other senders go on. On: the same flow id is back, usually within 0.6 s. The UI shows "off by NMOS", `/api/v1/status` has `sender_enabled` per ingest essence, the log has `sender_enabled` / `sender_disabled` with the sender and the client address.
- Metric `mxl_st2110_gateway_sender_enabled{…, sender}`: 1 on, 0 switched off.
- Metric `mxl_st2110_gateway_input_missing_samples_total{…, input}`: audio samples per channel that an MXL Receiver did not get in time.
- `/livez` answers 503 with the thread names when a media thread made no progress for 10 s (log `media_thread_stuck`). A missing input, registry or controller never does that, and neither does a unicast destination that does not answer.
- Metrics `mxl_st2110_gateway_ingest_video_commit_age_seconds` (histogram) and `mxl_st2110_gateway_ingest_video_commit_age_max_seconds`: how old a picture is when it becomes readable in MXL.
- Metrics `mxl_st2110_gateway_tx_leg_packets_total` and `mxl_st2110_gateway_tx_leg_bytes_total`: what went out on each ST 2022-7 leg. `/api/v1/status` has them as `legs` per egress essence.
- Metric `mxl_st2110_gateway_timing_trusted`: 1 when the kernel's TAI offset is right (37 s).
- Metric `mxl_st2110_gateway_realtime_active`: 0 when the system refused the real-time priority of a media thread; the log says it once (`realtime_refused`).
- `docs/acceptance.md`: how to test the E810 without root.
- Warning `duplicate_label` in the log, in `/readyz` and in the UI.
- The image has a list of the third-party software with versions and license texts: `/usr/share/doc/mxl-st2110-gateway/THIRD_PARTY_LICENSES.md`. The label `org.opencontainers.image.licenses` is now `MIT AND LicenseRef-Intel-ice-DDP`, because Intel's firmware package for the E810 has its own licence.
- Metric `mxl_st2110_gateway_nic_rx_unknown_stream_packets_total` (per port): UDP packets for a media port that no receiver takes (unknown destination address or port). `/api/status` shows it as `rx_unknown_stream` per port, and the log has one warning `rx_unknown_stream` per minute at most while it rises. Before, such a stream was only visible in the debug log. Needs the new MTL patch `0013-cni-unmatched-udp-counter.patch`.
- `/readyz` body: `"nmos_registered"` (only with a registry configured) and the warnings `nmos_registration_lost` / `st2110_nmos_registration_lost`.
- `docs/contract-conformance.md`: the media function contract, requirement by requirement, with status and evidence.

### Fixed

- `null` for `mxl_domain_id` or `mxl_flow_id` of an MXL Sender means its own ids, like `auto`; `/active` shows them. Before, `/active` showed `null`.
- A scheduled activation of an MXL Sender is no longer lost when its group is disabled and enabled before it is due.
- After a change of a group, IS-04 `subscription.active` of its senders and receivers was `false` until the next activation, although they were enabled.
- About a thousand open HTTP connections that send nothing took `/livez` and `/readyz` away while they stayed open: the process ran with the usual soft limit of 1024 open files, and the HTTP server could not accept the probe. In Kubernetes that restarts a running gateway. The gateway now raises its soft limit to the hard limit at start. It is not a full cure: the HTTP server still has no receive time-out and no connection limit, so with as many idle connections as the hard limit allows the probes stop again (`docs/contract-conformance.md`, MF-HLT-4). Give the container a hard `nofile` limit well above 1024 (the usual defaults are).
- Clean stop with `MXL_CLEANUP_ON_EXIT=true`: no more warning `mxl_domain_cleanup_skipped` ("no valid domain_def.json") after the domain was removed. The clean-up ran a second time on the directory it had just removed.
- A configuration change on a full disk answers HTTP 507 (was 501), and nothing changes. Another system error answers 500 with the reason.
- `mxl_st2110_gateway_mxl_write_errors_total` counts an incomplete video frame again when it has the same timestamp as the last written one. Only MTL's late hand-over, exactly one frame behind, is not a write error.

### Changed

- A release image is only built after all unit and integration tests passed on the tagged commit. Tags that are not `vX.Y.Z` are refused, and the check that a version was not published before no longer passes when the registry cannot be asked.
- `/readyz` needs each NMOS node with a configured registry to have been registered **once since the start**, no longer at every moment. A registry that is lost later keeps 200 (media goes on, and one registry failure no longer takes the gateway out of service); it shows as `"nmos_registered": false`, a warning in the body, and `mxl_st2110_gateway_nmos_registered` 0. A probe that needs "registered now" must read the body or the metric.
- An MXL Receiver whose flow is missing retries at least every 2 s (was 5 s). A source that was removed and came back with the same flow id was read again only 4.0–4.6 s after its writer started; now 0.2–0.9 s (mock backend).
- Release workflow: a version tag is refused **before** the image is built when `CHANGELOG.md` has no section for it, or when `deploy/k8s` or `docker/docker-compose.yaml` name another image tag. Before, a forgotten section was only noticed after the image was pushed, and that tag could not be used again.
- README: the section about running on the platform has a shorter title; its link anchor is now `#running-on-the-platform`.

## [1.1.5] - 2026-12-28

Corrected receive counters, and very deep JSON is refused. No settings change; dashboards and alerts on the three metrics below may show other values.

### Changed

- `mxl_st2110_gateway_nic_rx_missed_total` is now only the packets the NIC dropped because its RX queue was full. Before, it was the sum of two different MTL counters; the second one has its own metric now, `mxl_st2110_gateway_nic_rx_nombuf_total`.
- JSON with more than 64 nested arrays or objects is refused: HTTP 400 on the web API, exit 78 for a configuration file. A flow or domain definition of another program is ignored like any other invalid file.
- The Compose and Kubernetes examples use the `1.1.5` image.

### Fixed

- `mxl_st2110_gateway_rx_frames_total`: `result="incomplete"` counted every incomplete frame twice, and `result="complete"` was too small and could fall. Both are now right for video, audio and ANC, and `complete` never falls while a receiver runs.
- `mxl_st2110_gateway_mxl_write_errors_total`: an incomplete video frame no longer counts as an MXL write error. With ST 2022-7 and packet loss on both legs, MTL hands such a frame over after the next complete one, when MXL has already marked its grain invalid. Readers see an invalid grain, as before. A complete frame that comes too late is still a write error.

### Added

- Metric `mxl_st2110_gateway_nic_rx_nombuf_total` (per port): RX buffer allocations that failed. `/api/status` shows it as `rx_nombuf` per port.

## [1.1.4] - 2026-12-04

### Added

- `nic.dedicated_sys_lcore` (`MXLGW_NIC_DEDICATED_SYS_LCORE`) and `nic.rx_separate_video_lcore` (`MXLGW_NIC_RX_SEPARATE_VIDEO_LCORE`), both default `false`: MTL's system tasks (PTP, ARP) and the RX video sessions each get lcores of their own (MTL `MTL_FLAG_DEDICATED_SYS_LCORE`, `MTL_FLAG_RX_SEPARATE_VIDEO_LCORE`), so audio and TX video share the remaining lcore without them. Each takes one more lcore (`nic.lcore_count`). On the platform, 125 µs audio sent with TSC pacing shared one scheduler with PTP (up to 2.3 ms per pass, around PTP sync timeouts) and the RX video packet path (up to 0.7 ms per pass): no packet was lost, but packets left in bursts of up to 13 with gaps of 1–5 ms, and a receiver saw blocks up to 9.6 ms late. `mtl_init` logs both settings.

### Changed

- The Compose and Kubernetes examples use the `1.1.4` image.

## [1.1.3] - 2026-12-03

### Added

- Metrics `mxl_st2110_gateway_ingest_audio_commit_age_seconds` (histogram) and `mxl_st2110_gateway_ingest_audio_commit_age_max_seconds` (gauge, the largest of the last 10 to 20 s), per audio ingest essence: TAI at each MXL commit minus the TAI of the end of the block, so how late a reader of the flow can first read those samples. `ingest_origin_age_ns` is the value of the last block at scrape time, so a burst of late blocks (MTL handing over a backlog in microseconds) never showed; a mixer reading the flow saw 7–13 ms spikes while that gauge read about 1 ms. The dashboard has a panel for both.

### Changed

- Audio threads run above video: audio ingest workers and the audio egress worker at `SCHED_FIFO` 30 (were 10 and 20), video and ANC stay at 10 (ingest) and 20 (egress). All media workers share the two `app_cpus`, and `SCHED_FIFO` does not preempt at equal priority, so an audio block (microseconds of work) waited for a whole video frame. On the platform the audio ingest threads waited about 3.3 s per 10 s in total (about 470 µs per block), while the video egress workers held both app CPUs for 3–6 ms every 20 ms; a mixer reading the flow saw 7–13 ms spikes.
- The Compose and Kubernetes examples use the `1.1.3` image.

## [1.1.2] - 2026-12-03

### Fixed

- `ptp.mode = builtin_phc2sys`: the kernel reported the host clock as not synchronised although it was (adjtimex `TIME_ERROR`, status `STA_UNSYNC`, maxerror 16 s; node-exporter `node_timex_sync_status` 0, alert `NodeClockNotSynchronising`). MTL's first step (`clock_settime`) makes the kernel mark the clock unsynchronised, and nothing cleared it. Now, while MTL's phc2sys is locked, the gateway clears `STA_UNSYNC` and sets maxerror and esterror to 0 every 2 s, as linuxptp `phc2sys` does (`sysclk_set_sync`). It sets `STA_UNSYNC` again when the lock is lost and when the gateway stops. Only the status and the two error values are written (never the time, the frequency or the TAI offset); the leap bits stay as they are. New log events `sysclk_sync` (`synchronised` true/false, on each change) and `sysclk_sync_failed` (once until a write works again).

### Changed

- The Compose and Kubernetes examples use the `1.1.2` image.

## [1.1.1] - 2026-12-01

### Added

- Log event `nmos_request`: one line per PATCH or POST to the IS-05 Connection API, with the client's address (`client`), `method`, `path` (holds the sender or receiver id) and the response `status`. `nmos_activation` runs later and cannot say who asked, so after an outside change (e.g. a controller re-import) the source was hard to find.

### Changed

- The Compose and Kubernetes examples use the `1.1.1` image.

## [1.1.0] - 2026-12-01

`ptp.mode = builtin_phc2sys` works on E810: tested on hardware with dual-port PTP (8 Syncs/s), the host clock stays within about 0.15 µs of the 2110 network, starts with one clean step, and a switch between the two PTP legs moves it by less than 0.6 µs.

### Changed

- `ptp.mode = builtin_phc2sys`: the wall clock now stays UTC. MTL steers `CLOCK_REALTIME` to PTP time minus the grandmaster's UTC offset and sets the kernel TAI offset to that UTC offset (37 s), so `CLOCK_TAI` is PTP time, as with ptp4l + `phc2sys -w` (new MTL patch `0011-phc2sys-utc.patch`, `MTL_FLAG_PHC2SYS_UTC`). Before, the wall clock showed TAI (37 s ahead) and the kernel TAI offset had to be 0; other software on the host that sets the TAI offset to 37 s then made `CLOCK_TAI` 37 s ahead. The preflight check `tai-offset` no longer refuses to start in this mode; it only reports the value.
- The Compose and Kubernetes examples use the `1.1.0` image.

### Fixed

- Built-in PTP (`builtin`, `builtin_phc2sys`), new MTL patch `0010-ptp-correction-field-fixes.patch`:
  - the Sync's correctionField was ignored; only the Follow_Up's was used. A transparent clock that writes the residence time into the Sync made MTL's time late by that time. Both are now added.
  - a negative correctionField was read as a huge positive value, so that sample was dropped.
  - the average used to bridge a missed Sync was twice too big (a value was added twice).
  With boundary clocks only (correction 0) nothing changes.
- `ptp.mode = builtin_phc2sys`, found in the first test on E810 hardware (new MTL patch `0012-ptp-phc2sys-servo-fixes.patch`):
  - the host clock swung by up to ±650 µs for about a minute after the start: MTL's PI servo was tuned per Sync, not per second, and almost undamped. It now uses linuxptp's default gains and starts from the frequency already in effect.
  - MTL's own time (`mxl_st2110_gateway_clock_mtl_minus_host_tai_ns`) jumped by up to +700 µs while the clocks were steady: MTL still applied its software rate correction on top of the steered NIC clock. Off in this mode now.
  - the host clock ran about 1 µs behind MTL's clock: MTL took the middle of a three-register read as the read time, but the E810 returns the first register's value.
  - `mxl_st2110_gateway_ptp_errors_total{kind="result"}` grew by several per second: the outlier limit was 2–5 times the average offset, which the servo drives to about 0. It is now at least 10 µs.
  - after a missed Sync the host clock swung by up to 170 µs for 10–15 s, a few times in 10 min (second test): in this mode MTL fed outlier results (up to about 1 ms off) into the servo, which kicked the NIC clock's frequency. Outliers are now dropped once the servo is locked, and the host clock is steered only while the NIC clock's servo is locked (also avoids a 220 µs step at the start).
  - at the start the NIC clock swung by up to 1.6 ms for about 15 s, and the host clock followed it (third test): the servo's first frequency guess came from two Syncs only 125 ms apart, so a little noise made it far off. The guess is gone; the servo starts from the frequency in effect. The host clock now waits until the NIC clock is within 1 µs for a second (8 Syncs in a row), then makes one step.
- `mxl_st2110_gateway_clock_mtl_minus_host_tai_ns` in `builtin_phc2sys` swung by up to −29 µs while the clocks were steady: MTL's `mtl_ptp_read_time()` answers from a 10 ms cache whose start point can be stale. In this mode the gateway now reads the NIC clock directly (`mtl_ptp_read_time_raw()`) and corrects for the E810 returning the first of three register reads (the metric was about −1.3 µs off).
- `phc2sys_locked` in `/status` (`builtin_phc2sys`) was never true: with dual-port PTP the gateway took the value of the last port (R), which does not steer the host clock while P is selected; it now takes the selected port's. Also, MTL's rule wanted the host clock within 300 ns for 101 samples in a row. Now it is true while the host clock was within 1 µs for 8 samples in a row (a second), and false again after one sample off by more.
- `ptp.mode = builtin_phc2sys`: MTL never steered the NIC clock's frequency, only stepped its time at every Sync, because the code that calls `rte_eth_timesync_adjust_freq` is built only when `MTL_HAS_DPDK_TIMESYNC_ADJUST_FREQ` is defined, and only an old MTL DPDK patch for igc defines it. On an E810 whose clock runs a few ppm off, the offset stayed at a few hundred ns between Syncs and MTL never reported a lock. New MTL patch `0009-ptp-phc2sys-steer-nic-frequency.patch` defines it (DPDK 26.07 and the ice PMD have the function): in `builtin_phc2sys` MTL's PI servo now steers the E810 clock's frequency. With dual-port PTP the servos now run on whichever port is selected; before, they ran only on port P, so with port R selected the host clock was not steered at all. `builtin` and `external` are unchanged. First E810 hardware test (with 0011): MTL locked, offsets ±30 ns; it showed the servo problems fixed in 0012.

## [1.0.22] - 2026-11-29

Built-in PTP locks with PTP over UDP (L4) on an E810 PF.

### Fixed

- `ptp.mode` `builtin` / `builtin_phc2sys` with PTP over UDP/IPv4 (L4) on an E810 PF: PTP never locked, the log showed `PTP(0): t3 tx timestamp timeout` on every port every 10 s, offsets of about 100 ms and a negative path delay (a user report; the same symptom on our own hosts in 1.0.2). Cause: MTL read the Sync receive time (t2) with `rte_eth_timesync_read_rx_timestamp`, which in the ice PMD keeps the time only of L2 PTP packets (ethertype 0x88F7). With L4 PTP t2 was an old value, so about half the Delay_Req cycles were dropped (`t3` not after `t2`) and the rest gave wrong offsets. New MTL patch `0008-ptp-rx-hw-timestamp.patch`: the gateway turns on the NIC's RX timestamp for every packet (`MTL_FLAG_ENABLE_HW_TIMESTAMP`) and MTL takes t2 from the Sync packet's own timestamp, for L2 and L4. A timestamp that is not in the last 100 ms of the NIC clock is not used (fallback to the old way, MTL logs `rx hw timestamp not usable for t2` every 10 s). Only with built-in PTP and when every media port is a PF; `ptp.mode = external`, VFs and the kernel backend are unchanged. A NIC without the RX timestamp offload ignores the flag. Side effect: MTL's media RX timestamps (`receive_timestamp`, used to unwrap RTP timestamps on ingest) are now the NIC's receive time instead of the time MTL handled the packet, microseconds earlier; nothing else changes. MTL logs at start which t2 source each port uses (`ptp_init(<port>), t2 from per-packet rx timestamp`). Not yet verified on E810 hardware with L4 PTP (the lab has none).

### Added

- `mxl_st2110_gateway_ptp_errors_total{kind="t3_timeout"}`: Delay_Req cycles dropped because no valid TX timestamp (t3) came in time (MTL's `t3 tx timestamp timeout`, from patch 0008, updated every 10 s). Should stay flat; growing means PTP cannot measure the path delay.

### Changed

- The Compose and Kubernetes examples use the `1.0.22` image.

## [1.0.21] - 2026-11-10

The NMOS API versions of the ST 2110 node are configurable (for controllers that speak only IS-05 v1.0).

### Added

- New settings `node.is04_versions` / `MXLGW_NODE_IS04_VERSIONS` and `node.is05_versions` / `MXLGW_NODE_IS05_VERSIONS`: the IS-04 and IS-05 API versions the ST 2110 node offers, a list (environment: comma list, e.g. `MXLGW_NODE_IS05_VERSIONS=v1.0,v1.1`). Allowed: IS-04 `v1.0`–`v1.3`, IS-05 `v1.0`–`v1.2`. The defaults are as before (IS-04 `v1.3`; IS-05 `v1.1`, `v1.2`), so nothing changes unless you set them. Use it for a controller that speaks only an older version, e.g. VideoIPath with IS-05 v1.0 only. The ST 2110 device's controls (`urn:x-nmos:control:sr-ctrl/<version>`) follow the IS-05 list. With a static registry the ST 2110 node now registers at the highest IS-04 version in its list (was always v1.3); with DNS-SD the highest one it shares with the registry. An unknown version or an empty list is a configuration error at start (exit 78). The MXL node keeps IS-04 v1.3 and IS-05 v1.1, v1.2: MXL Senders and Receivers exist only from IS-04 v1.3 and IS-05 v1.2 on. An activation over IS-05 v1.0 works as over v1.1 (also with an SDP in `transport_file`, so the receiver takes the SDP's payload type, e.g. audio 98) and is restored after a restart. IS-05 v1.0 has no `/transporttype` endpoint.
- `/api/nmos` lists `is04_versions` and `is05_versions` of each node; the NMOS tab links to the highest of them.

### Changed

- The Compose and Kubernetes examples use the `1.0.21` image.

### Tests
- CI sets the kernel TAI offset (37 s) on the runner before the integration tests (`tests/integration/set_tai_offset.py`). The runner image of 2026-11-01 no longer sets it, so CLOCK_TAI equalled UTC and the loopback test saw every flow 37 s late (colour bars, counters and timecode failed). No change to the gateway.

## [1.0.20] - 2026-10-23

Two egress groups on one MXL flow both resume after its writer re-creates the flow; bottom-field-first is refused.

### Fixed

- An egress essence no longer gets the reader of a deleted flow back. MXL shares one reader per flow id within an `mxlInstance`, and all readers of a domain shared one instance. When a writer re-created a flow (a restart: same id, new files), each essence that read it released its reader on `MXL_ERR_FLOW_INVALID` and opened it again at once; with two egress groups on the same flow, the first to re-open got the reader the other still held, mapped on the deleted files (`(deleted)` in `/proc/<pid>/maps`), failed again and sent replacement data, and the two could keep handing that reader to each other. Now each reader notes the device and inode of the flow's `data` file when it opens, and one instance serves one file per flow: a reader of the new file opens in another instance of the domain (created when needed, closed with its last reader). Normally there is still one instance per domain, usually at most two after such a re-creation (each costs an inotify instance, `fs.inotify.max_user_instances`); readers are released before their instance. The flow listing of the UI (`/api/flows`) reads through the same rule. If no further instance can be created (`mxlCreateInstance` fails, e.g. `fs.inotify.max_user_instances` reached), the reader reports it instead of throwing: the egress essence goes to `error` / `instance_unavailable` (new reason; log `mxl_instance_failed`, at most every 30 s per flow), keeps sending replacement data and retries with the usual backoff; `/api/flows` shows no head for that flow.

### Changed

- **Breaking for this case only:** `interlace: interlaced_bff` (bottom field first) is refused on video and ANC essences of ingest and egress groups: a configuration error at start (exit 78) and a field error in the UI and `/api` ("interlaced_bff (bottom field first) is not supported; use interlaced_tff"). ST 2110-20 has no bff signalling for 1080i: egress sent the first field (the bottom lines) with F = 0, which a 1080i receiver takes as the top field, so the picture was one line off. The UI no longer offers bff, and no NMOS caps, flow or SDP of the gateway carries it. The schema is unchanged (no schema version bump); tff and progressive essences are not affected.
- An MXL flow with `interlace_mode` `interlaced_bff` is refused on egress with its own reason: essence `error` / `bff_unsupported` (was `format_mismatch`), log `flow_bff_unsupported` (was `flow_def_mismatch`); it is retried as before, so a tff flow under the same id is picked up. The IS-05 staging check and a re-used ingest flow name it: "interlace_mode interlaced_bff (bottom field first) is not supported".
- The Compose and Kubernetes examples use the `1.0.20` image.

## [1.0.19] - 2026-10-16

Interlaced field parity, following the shared convention of the MXL media functions (MXL `218ddaa`): an interlaced flow holds one field per grain, grain `2k` is the first field in time of TAI frame `k` and `2k + 1` the second; ANC of an interlaced video runs at the field rate with the same index. Progressive essences and groups are unchanged. Also: restored receivers keep the SDP's payload type.

### Fixed

- Restored receivers keep the SDP's payload type. After a restart (`node.resume_connections`) the saved activation of an RTP Receiver was restored without its SDP, so the receiver fell back to the essence's configured `payload_type` (audio 97, video 96, ANC 100). MTL drops every packet of another payload type before counting it, so a receiver whose sender uses another one (VideoIPath audio: 98) got 0 packets until a controller activated it again (seen on a test system with 1.0.17 and 1.0.18). The saved `transport_file` is now restored with the activation when it has data; the SDP's format is checked on restore as on a live PATCH. A saved transport file without data is left as it was; MXL Receivers never get one.
- Ingest puts the first field on an even grain index whatever the sender's RTP timestamps. It ignored the RFC 4175 F bit: a sender more than half a field off the ST 2059 frame grid (a fixed RTP offset, a device not aligned to 2059, an upstream gateway with an odd output delay) had its first fields written on odd indices, so every MXL reader wove fields of two frames (one-line shift, combing on motion). Now a field whose index parity does not match its F bit is written one grain later (one compare on the lcore; indices stay monotonic). This also covers a sender that stamps both fields alike: the second field goes to `2k + 1` instead of being rejected as not after the last one. The F bit is only trusted while the sender sets it: the shift applies from the first F = 1 of an RX session on and stops after five fields in a row without F = 1, so a sender that never sets F = 1 keeps the indices of its timestamps exactly as in 1.0.18 (no field is lost), and the gateway logs `field_bit_missing` once per RX session after 50 such fields. Interlaced ANC with field bits gets the same shift and guard, so it keeps the index of its video field. With MTL v26.09 a second field that repeats its first field's RTP timestamp is still dropped by MTL itself (it keys frames by timestamp), before the gateway sees it.
- Interlaced egress groups use an output delay of a whole number of frames. The RTP timestamp is the grain time plus the output delay; an odd number of fields put first fields (F = 0) on odd field slots, so an MXL ingest downstream mis-ordered the fields, and MTL user pacing sent every field one slot after its timestamp. The default is now rounded up to whole frames (1080i50 with a read offset of 2 fields: 62 ms → 80 ms; without a read offset it stays 40 ms; 1080i59.94: 33 366 667 ns). An explicit `output_delay_ns` is counted in fields (rounded to the nearest) and used as exactly that many fields (82 ms → 80 ms at 1080i50); its minimum is checked after that rounding.
- `missing_data: repeat` on an interlaced essence sends the last whole frame, each field with its own F bit. It repeated one field in both F = 0 and F = 1, which bobbed the frozen picture by one line at the frame rate. With no whole frame in the ring it falls back to the last good field.

### Changed

- **Breaking for this case only:** in an egress group with an interlaced video or ANC essence, an explicit `output_delay_ns` of an odd number of fields is now a configuration error (exit 78 at start, a field error in the UI and `/api`); the message names the two nearest whole-frame values. Such a configuration was accepted by 1.0.18 and sent first fields on odd field slots. The schema is unchanged (no schema version bump); progressive groups and unset values are not affected. `interlaced_bff` remains allowed.
- A saved SDP that no longer matches a changed essence configuration now comes up disabled after a restart (`restored_activation_disabled` in the log, essence reason `restore_rejected: …`), as it would be rejected on a live PATCH. Before, the SDP was not restored at all (see *Fixed*).

### Added

- `mxl_st2110_gateway_rx_wrong_payload_type_dropped_total` (essence labels, ingest): RTP packets MTL dropped because their payload type is not the receiver's (MTL `stat_pkts_wrong_pt_dropped`, per session, not per leg); `wrong_payload_type_dropped` in the essence status; on the dashboard's *Ingest* → *Packets per leg* panel. MTL's own notice about these drops is below the default log level, so a wrong payload type was silent before.
- `mxl_st2110_gateway_rx_field_parity_corrected_total` (essence labels, ingest): fields written one grain index later to keep the first field on an even index; `field_parity_corrected` in the essence status and the web dashboard; the log events `field_parity_corrected` (at most once per 10 s per essence) and `field_bit_missing` (once per RX session); on the dashboard's *Ingest* → *MXL writes* panel.
- The Compose and Kubernetes examples use the `1.0.19` image.

## [1.0.18] - 2026-10-16

### Fixed

- Egress no longer reads past an MXL video grain that is smaller than the essence format. The flow definition was checked when the reader attached, but not each grain's size, and the sender copies the format's bytes (`v210` at MXL's stride × one field when interlaced, else the frame) out of the grain. A grain smaller than that (another writer's layout, a definition that does not match its grains) could be read beyond its end. Now every video grain's `grainSize` is checked before it is read, and so is the last good grain that `missing_data: repeat` copies. A grain that is too small is never read: the essence sends the replacement (`missing_data`: black, or the last grain that fits) and counts it. The state is `error` with reason `grain_too_small` until a grain fits, and `mxl_grain_too_small` is logged at most once per 10 s per essence, with the grain size and the expected bytes. ANC grains were already parsed within their size.
- Ingest no longer writes past the end of a grain of a re-used flow. When the MXL flow already existed and its definition matched, MTL converted each frame straight into the opened grain with the format's size, whatever the grain's `grainSize`. Every opened grain is now checked on the lcore (one compare, no lock, no allocation); a grain that is too small is cancelled and not written, counted in `mxl_st2110_gateway_mxl_grains_short_total` and logged as `mxl_grain_too_small` (at most once per 10 s per essence).
- The video flow definition check compares the field order: an `interlaced_tff` essence no longer accepts an `interlaced_bff` flow, or the other way round (`format_mismatch`; for ingest a re-used flow, for egress the flow read and the IS-05 staging check). Before, any interlaced flow matched any interlaced essence. bff essences remain allowed but are not truly supported (`docs/decisions.md`).

### Added

- `mxl_st2110_gateway_mxl_grains_short_total` (essence labels, egress and ingest): video grains smaller than the format needs (egress: replaced and never read; ingest: not written); `grains_short` in the essence status; on the dashboard's "No data / invalid / too small / late reads" panel.
- The Compose and Kubernetes examples use the `1.0.18` image.

## [1.0.17] - 2026-10-14

### Added

- The path of MTL's v210 ↔ RFC 4175 converters is visible: `mxl_st2110_gateway_mtl_v210_converter{path}` (`avx512_vbmi2`, `avx512` or `scalar`; `unknown` for a SIMD level the gateway does not know), `mtl_v210_converter` in `/api/v1/nic` and `media` of `/api/v1/status`, and `, v210 converter <path>` on the `/statusz` mode line. MTL v26.09 has no AVX2 path for these converters, so a CPU with `mtl_simd{level="avx2"}` (e.g. an i9-9900K) converts in scalar code (lab Xeon: 0.16 instead of 0.046 core per 1080p50 stream and direction).
- The Compose and Kubernetes examples use the `1.0.17` image.

### Fixed

- `/statusz` showed `backend -`: it read the backend from `nic`, while the status has it under `media`. It now reads `media` (and `nic` as a fallback).

## [1.0.16] - 2026-10-14

### Added

- MTL's SIMD level is visible. The gateway logs it at start (`simd_level` in the `mtl_init` line), exports `mxl_st2110_gateway_mtl_simd{level="avx512"} 1`, and reports `mtl_simd_level` in `/api/v1/nic`, in `media` of `/api/v1/status`, and in `/statusz`. The value is MTL's `mtl_get_simd_level()` for this CPU: `none`, `avx2`, `avx512` or `avx512_vbmi2` (MTL's own name for the last one is `avx512_vbmi`). With the `mock` backend there is no MTL, so the metric is absent and the field is `null`. Nothing else changes.
- The Compose and Kubernetes examples use the `1.0.16` image.

## [1.0.15] - 2026-10-12

### Fixed

- No more segmentation fault in egress groups when an MXL reader is released while a group's sync group changes. The grain worker kept its MXL flow synchronization group on the domain's shared MXL instance. MXL removes a released reader from every sync group of its instance (`Instance::releaseReader`, under the instance mutex), but it creates and releases sync groups without that mutex, and a sync group has no lock of its own. When the audio worker (or another group's grain worker) released a reader (flow re-created or removed, route change, group stop) while the grain worker released or changed its sync group, MXL walked freed memory: SIGSEGV in `FlowSynchronizationGroup::removeReader`. CI hit it in the unit test `pipeline: egress audio sends one block per packet time ahead of its transmit time` while the group stopped. In the lab that test crashed about once in 60–240 runs, with MXL `v1.1.0` as well, so the MXL update did not cause it. The race exists inside one group since 1.0.8 (audio readers on their own worker), and between egress groups of one domain since 1.0.0. Each egress group's sync group now lives on a private MXL instance of the domain that holds no readers. This costs one more MXL instance per egress group: an inotify watcher thread and three file descriptors. New unit test: sync groups are created and released while another thread releases readers of the same domain. It crashed on every run with the group on the shared instance. Lab bench (kernel backend, 1080p25 and 14 audio essences, 4 sources): TX audio 1000 packets/s on all 14, RX video and 14 audio running with no incomplete or dropped frames, as with 1.0.14.

### Changed

- Built on MXL `release/v1.1` at `218ddaa` (was tag `v1.1.0`, `8f3f1096`), the revision the other media functions use. It adds the writer fix `b8ec4bb6` ("Reset validSlices when opening a new grain": a reused ring slot no longer shows the previous grain's slice count to slice-reading consumers) and the reader check `d66dcf3c` (`Instance::getFlowReader` checks the flow id). The shared-memory format is unchanged. Neither commit changes what the gateway does: it always commits complete grains, and MXL's C API already rejected invalid flow ids. `io.dmf.mxl.revision` is `218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7`.

## [1.0.14] - 2026-10-11

### Fixed

- The ingest workers no longer read MTL's session statistics. Every ingest worker (real time, pinned to the app CPUs) called `st20p/st30p/st40p_rx_get_session_stats` every 250 ms; the call spins on the session lock that MTL's scheduler holds while it serves the session, so the worker stalled for as long as the scheduler held it, and on a CPU shared with an MTL lcore until the kernel's real-time throttling stopped it. One stats thread (normal priority, no pinning of its own) now reads the statistics of every RX and TX session every 250 ms; the workers only count. The status API and `/metrics` show its last values (at most 250 ms old) and no longer call MTL themselves (1.0.8–1.0.13 read the TX statistics once per request). Metric names and meanings are unchanged. Lab (kernel backend, 1080p25 + 14 audio receivers, 2022-7, CPU load): RX video worker p99.9 busy time 1–5 ms → ≤ 50 µs, about one iteration per second above 100 µs → none; with the workers on the MTL lcores' CPUs 0 complete / 630–835 incomplete video frames and 460–480 dropped audio blocks per 20 s → all complete, none dropped. TX audio unchanged at 1000 packets/s with 0, 1, 3 and 4 active sources.

### Added

- `mxl_st2110_gateway_ingest_worker_loop_seconds` (histogram, essence labels): how long each ingest worker is busy per frame or audio block, outside its wait for the next one. A stalled real-time worker shows here before it costs frames. Grafana: *Ingest* → *Worker busy time p99.9*.

### Changed

- The Compose and Kubernetes examples use the `1.0.14` image.

## [1.0.13] - 2026-10-08

### Fixed

- No more segmentation fault (exit 139) when a sender starts while the NIC rate limiter paces TX (`nic.tx_pacing` `auto` or `rl` on an E810 PF). MTL sets the rate limiter for every new TX queue rate, and the ice PMD applies it by stopping and restarting the port. MTL's schedulers kept polling the port meanwhile and read DPDK's fast-path data while it was being rewritten (log before the crash: `ETHDEV: lcore N called rx_pkt_burst for not ready port P`). At start the saved IS-05 activations create the senders right away; more schedulers (`nic.sch_quota_mbs`) made the crash more likely, one scheduler made it rarer. MTL patch `0007-sch-pause-tm-commit.patch` marks the port for the restart: every scheduler finishes its current loop (bursts in flight end), then skips that port until the restart is done. Traffic on the restarting port stops for the restart, as before; the other port of a 2022-7 pair keeps running. `nic.tx_pacing = tsc` never restarts the port.

## [1.0.12] - 2026-10-08

### Fixed

- All MTL lcores carry schedulers again. Since 1.0.10 DPDK numbers the lcores from the lowest CPU and the main lcore is an app CPU, so lcore 0 is the first MTL lcore; MTL's scheduler search never handed out lcore 0, and with `nic.lcores` 1-3,9 only 3 schedulers existed (platform: with `nic.sch_quota_mbs` 5000 the fourth video session failed with `mt_sch_add_quota fail -12`). MTL patch `0006-sch-lcore-zero.patch`.

## [1.0.11] - 2026-10-08

### Added

- `nic.sch_quota_mbs` (`MXLGW_NIC_SCH_QUOTA_MBS`): the data quota of one MTL scheduler lcore in Mbit/s (MTL `data_quota_mbs_per_sch`). With MTL's default (about 12 TX or 8 RX 1080p sessions per lcore) all sessions of a gateway share one scheduler lcore and the other lcores stay idle; on the platform a gateway with 2 TX + 2 RX 1080p50 groups lost RX packets (`rx_missed`, 25 % incomplete frames) and sent late video frames on that one lcore. A 1080p50 session counts about 2700 (TX) or 4000 (RX); 5000 gives each video session its own lcore. 0 (default) keeps MTL's default. `mtl_init` logs `sch_quota_mbs`.

## [1.0.10] - 2026-10-08

### Fixed

- The gateway starts in a Kubernetes Guaranteed pod with exclusive CPUs (completes 1.0.9). MTL v26.09 passes `--remap-lcore-ids` to DPDK 25.11, which numbers the CPUs of the core list from 0, but gave `--main-lcore` the CPU number; the main lcore that 1.0.9 moves into the pod's CPUs (for example CPU 10) therefore failed with "Main lcore is not enabled for DPDK". MTL patch `0005-main-lcore-remap.patch` passes the renumbered id. With CPU 0 allowed (Burstable pod, bare host) nothing changes.

## [1.0.9] - 2026-10-08

### Fixed

- The gateway starts in a Kubernetes Guaranteed pod with exclusive CPUs (static CPU manager). MTL always puts its DPDK main lcore first in EAL's core list, CPU 0 unless set, and EAL pins its init thread there; with CPU 0 reserved and not in the pod's CPUs, EAL failed with `Cannot set affinity` and the gateway exited (`media_backend_failed`, CrashLoopBackOff). The main lcore is now the first app CPU of the affinity (else the first allowed CPU that is no MTL lcore); with CPU 0 allowed (Burstable pod, bare host) nothing changes. `mtl_init` logs `main_lcore`.

## [1.0.8] - 2026-10-08

### Fixed

- Egress audio sends exactly one packet per packet time. On the platform the four audio essences of a TX group sent ~850–900 packets/s instead of 1000 (fewer with more active MXL sources), and the receiving gateway wrote only 41.5–44 k samples/s with gaps. The group's single worker read all essences once per grain period, after the video, and only after the end of the period plus the group's largest read offset; with a read offset close to the output delay (a mirrored flow, 1.0.5 default output delay = one grain + read offset + 2 ms) the first audio blocks of every period reached MTL less than one block before their transmit time, behind the video conversion and the other essences' reads, and `st30p` drops a block that its transport picks up one block period after that time. Audio now has its own worker per egress group: once per block it hands each block to MTL when its data is due (block end + the essence's own read offset), at the latest with silence one block + 1 ms before its transmit time; reads never wait, so a late source only delays its own blocks.
- An audio sender no longer waits up to 1 ms per block for a free frame when MTL's queue is full; the block is counted as late and the worker goes on.
- The media workers no longer call MTL's session statistics. They spin on a lock that MTL's scheduler holds while it serves the session; a real-time worker on the scheduler's CPU could spin until the kernel's real-time throttling stopped it (lab: audio down to 160 packets/s). The status API and `/metrics` read them now.
- Late frames are counted once and no longer touch MTL's memory. MTL v26.09 also hands the `notify_frame_late` callback to its transport sessions, with the pipeline's context as argument: a frame the transport sent late incremented a field inside MTL's pipeline context, and a frame dropped as late was counted twice in `late_frames` / `mxl_st2110_gateway_tx_late_frames_total`. The callback is not registered any more; MTL's session statistics count the drops.

### Added

- `mxl-pattern-writer --audio-delay-us`: commits each audio block that much after its end; with `--block-us 20000` it behaves like a frame-based source that delivers 20 ms chunks late (tests).

### Changed

- The Compose and Kubernetes examples use the `1.0.8` image.

## [1.0.7] - 2026-10-07

### Fixed

- An RTP Receiver receives the payload type of its staged SDP (`a=rtpmap`). It listened for the essence's configured `payload_type`, and MTL drops packets with another payload type, so an SDP with another one received nothing: on the platform every routed VideoIPath audio stream (payload type 98, essences configured with 97) stayed `no_signal` / `no_packets` with 0 packets on both legs while the video of the same senders ran. The configured `payload_type` still applies to senders and to an activation without an SDP. A new payload type in an activation restarts the receiver; `ingest_receiver_started` logs the payload type in use.

### Changed

- The Compose and Kubernetes examples use the `1.0.7` image.

## [1.0.6] - 2026-10-06

### Fixed

- An ST 2110-20 sender is created with at most 8 frames, MTL's limit. The frame queue was the output delay in grains + 3 (up to 16), so an output delay above 100 ms at 50p (for example 120 ms, or the 1.0.5 default of 102 ms with `read_offset_grains` 4) made `st20p_tx_create` fail ("invalid framebuff_cnt 9, should in range [2:8]") and no video was sent; seen on the platform hardware.
- An egress essence whose ST 2110 sender cannot be created is `error` with reason `egress_sender_failed`. It showed `running` (the MXL read side) while no video was sent. The creation is retried after 1 s, doubling up to 30 s, instead of on every grain period.

### Changed

- Validation: in an egress group with video, the effective `output_delay_ns` must be at most the largest read offset + 5 grains (100 ms at 50p beyond the read offset); a grain waits that long in the sender. The default (two grains, at least one grain + the largest read offset + 2 ms) always fits; a configuration with a larger explicit value is rejected instead of sending no video.
- The Compose and Kubernetes examples use the `1.0.6` image.

## [1.0.5] - 2026-10-06

### Changed

- An egress group without `output_delay_ns` uses at least one grain + its largest read offset + 2 ms (default still two grains). A read offset alone, as mirrored flows need (§5.7), made every grain late: on the platform a TX essence reading a mirror of another gateway's ingest flow counted only read timeouts until `output_delay_ns` was also set. A read offset change that changes this default rebuilds the group instead of applying live.
- The Compose and Kubernetes examples use the `1.0.5` image.

### Fixed

- A disable (`master_enable: false`) is always accepted. The MXL flow format check and the SDP check ran on the staged flow or SDP also when the receiver was switched off, so a route that no longer fit (for example a 16-channel flow on a 2-channel essence routed under 1.0.2) could only be disabled by clearing its transport parameters.
- A saved Receiver activation that the current staging checks reject comes up staged disabled after a restart, logged as `restored_activation_disabled` with the reason and shown as essence state `idle` with reason `restore_rejected: …`. It came up enabled, with the essence in `error`.

## [1.0.4] - 2026-10-06

### Changed

- The Compose and Kubernetes examples use the `1.0.4` image.

### Fixed

- A connection restored after a restart (`node.resume_connections`) keeps its `sender_id` (receivers) or `receiver_id` (senders) in IS-05 `/active`. The saved activation had it, but only `master_enable` and the transport parameters were staged again, so `/active` said `null` and a controller no longer showed the route (seen on the platform after a gateway restart).

## [1.0.3] - 2026-10-06

### Changed

- The Compose and Kubernetes examples use the `1.0.3` image.

### Fixed

- Domain discovery accepts a `domain_def.json` with only an `id`. `label`, `description` and `tags` (required by BCP-007-03) are optional when reading: absent they are `""` and `{}`, present they must have the schema's type. mxl-test-player 1.0.3, mxl-color-corrector 1.0.4 and mxl-fabrics-agent 1.0.2 mirrors write no `description` or `tags`; the gateway skipped those domains (`mxl_domain_skipped`, "missing required field 'description'") and their egress stayed in `waiting_for_flow` with `domain_not_found`. A configured domain whose existing file lacks these fields is adopted instead of failing with `mxl_domain_def_invalid`.

## [1.0.2] - 2026-10-06

Checked on the platform's hosts (Dell Precision 3930, E810-XXV on vfio-pci, NVM 5.01, DDP 1.3.59.0): with `nic.tx_pacing = tsc` the host whose E810 failed the rate-limiter test starts without `Failed to add lan txq` or a stack dump and is ready; the other host is ready with `auto`. Both run `ptp.mode = external`.

### Changed

- The Compose and Kubernetes examples use the `1.0.2` image.

### Added

- `nic.tx_pacing` (`MXLGW_NIC_TX_PACING`): MTL's TX pacing, `auto` (default, unchanged behaviour), `rl` or `tsc`. On an E810 PF (E810-XXV, NVM 5.01, 8 TX queues) the rate-limiter test of `auto` restarts the port, the restart fails with ice `Failed to add lan txq` and a stack dump, and MTL falls back to TSC; in one of two runs `mtl_init` still failed. `tsc` skips the rate limiter. Ignored by the kernel backend. The `mtl_init` log line shows the value.

### Fixed

- The entrypoint no longer warns `entrypoint_memlock` when the process has `CAP_IPC_LOCK`, which lifts the memlock limit for DPDK (mlock and VFIO DMA mappings). Without the capability the warning stays.
- README troubleshooting: `Failed to add lan txq` (use `nic.tx_pacing = tsc`) and `PTP(0): t3 tx timestamp timeout` (use `ptp.mode = external` with a TAI-disciplined host clock).

## [1.0.1] - 2026-10-04

### Changed

- The Compose and Kubernetes examples use the `1.0.1` image.

### Fixed

- Container workflow: `git-<sha7>` is written only by the push to `main`, so the release build and the nightly or manual rebuilds of the same commit no longer move it (the `v1.0.0` build had moved `git-151df45`); a release build fails when its `X.Y.Z` tag already exists.
- `mxl_st2110_gateway_rx_frames_total{result="dropped"}` now includes the video frames and audio blocks MTL discards when the ingest worker falls behind and no frame buffer is free (`stat_slot_get_frame_fail`); before, such drops reached only MTL's log ("back-pressure: framebuff pool empty"). Name and labels are unchanged.
- Integration tests (`loopback.sh`, `late-flow.sh`): bad audio blocks are also explained by ingest audio blocks the gateway counted as dropped in the same window (a stall on a loaded CI runner had dropped 28 blocks that no counter showed).

## [1.0.0] - 2026-10-03

First stable release: SPECIFICATION.md 1.3 — the implementation of Draft 1.2 plus the platform guideline G1–G14. The settings, APIs, metrics and behaviour below are a stable contract; a breaking change needs 2.0.0.

### Platform guideline G1–G14

| # | Requirement | Status | How |
|---|---|---|---|
| G1 | configuration: env > file > defaults, invalid → 78, one settings table, state under `/config`, no secrets logged | met | standard names canonical, `MXLGW_*` aliases, alias conflicts exit 78; README "Settings"; state only beside `MXLGW_CONFIG`; no secrets in the file |
| G2 | MXL domains: `MXL_DOMAIN_SCAN_PATH`, `MXL_OUTPUT_DOMAIN_DIR`/`_ID` created if missing, id mismatch → error, own domain only, `history_duration` | met | output domain = first configured domain; `domain_id_mismatch` error, file never overwritten; `MXL_OUTPUT_DOMAIN_HISTORY_DURATION_NS` |
| G3 | NMOS identity: `NMOS_SEED` → UUIDv5 ids, `NMOS_LABEL`, `NMOS_TAGS`, BCP-002 hints | met | seed namespace for nodes, devices, sources, flows, senders, receivers and the output domain id; tags on nodes and devices |
| G4 | registry: `NMOS_REGISTRY_*`, `NMOS_QUERY_*`, `NMOS_DNS_SD` default false, no Avahi/D-Bus | met | static registry, query address/port reported; DNS-SD off → nmos-cpp `pri`/`highest_pri` = `no_priority` |
| G5 | IP literals only from `NMOS_HOST_ADDRESS` (default first non-loopback IPv4) | met | `href_mode` addresses; validated IPv4; default-route interface, else first non-loopback; old names as aliases |
| G6 | every port by env, two instances per host, bind failure → 75 | met | `NMOS_PORT`, `WEB_PORT`, `MXLGW_NODE_ST2110_HTTP_PORT`; listeners verified after open → exit 75 |
| G7 | `/livez`, `/readyz` (registered when a registry is configured), `/metrics` prefix `mxl_st2110_gateway_` | met | per-node registration readiness, `shutting_down`; metric prefix renamed |
| G8 | SIGTERM: media stop, MXL release, deregister, optional own-domain cleanup, exit 143 within `SHUTDOWN_TIMEOUT_S` | met | ordered shutdown, DELETE of every resource (node last), `MXL_CLEANUP_ON_EXIT`, watchdog |
| G9 | IS-05/BCP-007-03: active `mxl_domain_id`/`mxl_flow_id`, staged PATCH, `master_enable=false`, connection survives restart | met | nmos-testing BCP-007-03-01; restart persistence in `lifecycle.sh` |
| G10 | `GET /api/v1/config/export`, `POST /api/v1/config/import` restore the configuration | met | `/api/v1/*` aliases of every route; import `?restart=true`; no secrets in the file |
| G11 | image: GHCR tags, uid 1000, OCI labels + `io.dmf.mxl.revision`, examples on existing tags | met | `USER 1000:1000` (DPDK deployments `0:1000`, documented); pinned `MXL_REVISION`; examples use `1.0.0` |
| G12 | k8s example: standard env, probes, grace period > timeout, MXL hostPath, writable `/config`, no `hostIPC`, minimal caps | met | `deploy/k8s/deployment.yaml` (host network allowed for the gateway) |
| G13 | docs: settings table, ports, exit codes, API list, platform section; CHANGELOG; SPEC matches the code | met | README, SPECIFICATION.md 1.3, this file |
| G14 | unit tests; integration test start → ready → SIGTERM → deregistered, own domain removed; CI green | met | new unit/app tests; `tests/integration/lifecycle.sh` in the CI matrix |

### Added

- **Gateway:** one process with the MTL instance, one MXL instance per domain and two nmos-cpp nodes — the **MXL node** (MXL Senders/Receivers, `NMOS_PORT`, registers with the MXL registry) and the **ST 2110 node** (RTP Senders/Receivers, `NMOS_PORT + 1`, own optional registry); the admin UI, REST API, metrics and health on the MXL node's port or on `WEB_PORT`.
- **Ingest (ST 2110 → MXL):** ST 2110-20 video converted into real `video/v210` grains (never RFC 4175 wire data), ST 2110-30 L16/L24 → `audio/float32` (1–64 channels, 1 ms / 125 µs), ST 2110-40 → `video/smpte291` (RFC 8331), ST 2022-7 merge with per-leg counters. MXL grain index = RTP timestamp mapped to TAI.
- **Egress (MXL → ST 2110):** one worker and MXL sync group per group, `output_delay_ns` (default two grains), read offsets per receiver, black / silence / empty ANC or `repeat` when data is missing, narrow/linear/wide pacing, ST 2022-7 sending.
- **MXL domains:** bootstrap with the tmpfs check, `domain_def.json` adopt/create with id write-back, `options.json` only when missing, own-flow garbage collection; discovery of sibling and mxl-fabrics-agent mirror domains under `mxl.scan_path`; MXL Receivers that wait for flows and domains with backoff (`waiting_for_flow`, `no_signal`, `flow_removed`) and resume automatically; optional removal of the own domains on SIGTERM.
- **NMOS:** IS-04 v1.3, IS-05 v1.1/v1.2, BCP-002-01 group hints, BCP-004-01 receiver capabilities, BCP-007-03 MXL Senders/Receivers (unknown domains accepted and waited for, owner decision C3), SDP generation and validation (format mismatch → 400), connection persistence (`state/connections.json`), live group add/edit/remove; seed-derived ids, node/device tags, IP-literal hrefs, static registry or DNS-SD, deregistration on shutdown.
- **PTP:** MTL patches 0001 (status API with per-Announce GM tracking), 0002 (domain filter) and 0003 (BMCA, PTP on both 2022-7 ports with selection); clock supervision MTL − host `CLOCK_TAI`.
- **Configuration schema v1** (`schema_version: 1`) with descriptions and defaults; precedence environment > file > default. Backends `dpdk`, `kernel` (test-only) and `mock` (test-only). With the dpdk backend and `nic.lcores` unset, MTL lcores and worker CPUs come from the CPU affinity (Kubernetes cpuset).
- **Environment variables** — platform standard names (canonical) and their aliases:

  | Variable | Setting | Aliases (still valid) |
  |---|---|---|
  | `NMOS_SEED` | `node.seed` | `MXLGW_NODE_SEED` |
  | `NMOS_LABEL` | `node.label` | `MXLGW_NODE_LABEL` |
  | `NMOS_TAGS` | `node.tags` (JSON object) | `MXLGW_NODE_TAGS` |
  | `NMOS_PORT` | `node.http_port` | `MXLGW_NODE_HTTP_PORT`, `MXLGW_HTTP_PORT` |
  | `WEB_PORT` | `node.web_port` | `MXLGW_NODE_WEB_PORT` |
  | `NMOS_HOST_ADDRESS` | `node.host_address` | `MXLGW_NODE_HOST_ADDRESS`, `MXLGW_NODE_PUBLIC_ADDRESS` |
  | `NMOS_REGISTRY_ADDRESS`, `NMOS_REGISTRY_PORT` | `node.registry.address`, `.port` | `MXLGW_NODE_REGISTRY_ADDRESS`, `MXLGW_NODE_REGISTRY_PORT` |
  | `NMOS_QUERY_ADDRESS`, `NMOS_QUERY_PORT` | `node.registry.query_address`, `.query_port` | `MXLGW_NODE_REGISTRY_QUERY_ADDRESS`, `_QUERY_PORT` |
  | `NMOS_DNS_SD` | `node.registry.dns_sd` | `MXLGW_NODE_REGISTRY_DNS_SD` |
  | `SHUTDOWN_TIMEOUT_S` | `node.shutdown_timeout_s` | `MXLGW_NODE_SHUTDOWN_TIMEOUT_S` |
  | `MXL_DOMAIN_SCAN_PATH` | `mxl.scan_path` | `MXLGW_MXL_SCAN_PATH` |
  | `MXL_OUTPUT_DOMAIN_DIR`, `MXL_OUTPUT_DOMAIN_ID`, `MXL_OUTPUT_DOMAIN_HISTORY_DURATION_NS` | first configured domain | `MXLGW_MXL_DOMAIN_<NAME>_PATH`, `_ID`, `_HISTORY_DURATION_NS` |
  | `MXL_CLEANUP_ON_EXIT` | `mxl.cleanup_on_exit` | `MXLGW_MXL_CLEANUP_ON_EXIT` |

  Every other scalar setting is `MXLGW_` + the upper-snake JSON path, e.g. `MXLGW_NODE_ST2110_HTTP_PORT`, `MXLGW_NODE_ST2110_REGISTRY_ADDRESS`, `MXLGW_NIC_LCORE_COUNT` (README "Settings"). The aliases `MXLGW_LOG_LEVEL`, `MXL_READ_OFFSET_GRAINS`, `MXL_READ_OFFSET_MS` remain.
- **New configuration keys:** `node.seed`, `node.tags`, `node.web_port`, `node.host_address`, `node.shutdown_timeout_s`, `node.registry.dns_sd`, `node.registry.query_address`, `node.registry.query_port`, `node.st2110.{enabled,label,http_port,host_address,registry}`, `nic.lcore_count`, `mxl.cleanup_on_exit`. Deprecated but valid: `node.public_address` (alias of `node.host_address`), `node.management_addresses`, `node.registry.mode`.
- **REST API** (every route also under `/api/v1/…`): `/api/status`, `/api/config` with ETag/If-Match, `/api/config/export`, `/api/config/import` (`keep_ids`, `restart`), `/api/config/validate`, `/api/schema`, `/api/groups`, `/api/nic`, `/api/ptp`, `/api/domains`, `/api/flows`, `/api/nmos` (both nodes), `/api/preflight`, `/api/logs`, `/api/restart`; health endpoints `/livez`, `/readyz`, `/statusz`.
- **Exit codes:** 0 (normal, restart requested), 1 (runtime failure), 75 (a port cannot be bound), 78 (configuration or environment error), 130/143 (SIGINT/SIGTERM after the graceful shutdown).
- **Admin web UI** (Vue 3, single embedded file): dashboard, groups (create by counts, edit, duplicate, delete), NMOS (both nodes), network, PTP, MXL (domains, flow browser, receivers), configuration (export/import, changed-on-disk resolution, preflight, logs).
- **Metrics** (`docs/metrics.md`, prefix `mxl_st2110_gateway_`): `build_info`, `ready`, `restart_required`, `ptp_*`, `clock_mtl_minus_host_tai_ns`, `nic_*`, `essence_state`, `rx_*`, `ingest_origin_age_ns`, `mxl_*`, `tx_*`, `egress_lead_ns`, `nmos_registered{node}`, `nmos_activations_total`. PTP series exist only while MTL runs PTP.
- **Monitoring:** generated Grafana 11 dashboard, Prometheus scrape example, Kubernetes `ServiceMonitor`.
- **Logging:** JSON lines (or text), stable event names, MTL/DPDK output redirected through a lock-free ring, last 500 lines in `/api/logs`.
- **Preflight** (`--preflight`, at start and `/api/preflight`): hugepages, vfio, PCI binding, capabilities, MXL domains, scan path, TAI offset, ports, lcores.
- **Tools:** `mxl-pattern-writer` (v210 bars with frame counter, tones, timecode ANC) and `mxl-verify`.
- **Image and deployment:** Dockerfile (webui, deps, build, fuzz, runtime stages; E810 DDP package bundled), runs as uid/gid 1000, labels `org.opencontainers.image.source`/`revision`/`licenses` and `io.dmf.mxl.revision`; Compose files (single host, mxl-fabrics-agent host A/B) and Kubernetes manifests with the standard variables, image `1.0.0`, no DNS-SD mounts.
- **CI:** lint, unit tests in the image build, MTL patch check, web tests, 60 s libFuzzer per parser, integration tests (smoke, platform lifecycle with a mock registry, kernel-backend loopback with leg loss, late flow with a mirror domain, AMWA nmos-testing on both nodes); container publishing to GHCR (`git-<sha7>`, `nightly-dev`, `X.Y.Z`, `X.Y`, `X`, `latest`) and GitHub releases.

### Changed (compared with the pre-release `nightly-dev` / `git-*` builds)

- **Two NMOS nodes:** the RTP Senders/Receivers moved to the ST 2110 node on `NMOS_PORT + 1` (disable with `MXLGW_NODE_ST2110_ENABLED=false`); it has no registry unless `MXLGW_NODE_ST2110_REGISTRY_ADDRESS` (or DNS-SD) is set. Receiver group hints lost the ` Input` suffix.
- **Metrics:** the prefix is `mxl_st2110_gateway_` instead of `mxlgw_`; `nmos_registered` has a `node` label.
- **Registry:** DNS-SD is off unless `NMOS_DNS_SD=true` (or the deprecated `registry.mode: "dns-sd"` in the file); the registration port defaults to 3210; `mode: "static"` still requires `address`. The minimal configuration written on first start no longer contains `registry.mode`. D-Bus/Avahi mounts are only needed with DNS-SD.
- **Readiness:** registration is required only for a node whose registry is configured; new reasons `st2110_nmos_not_registered`, `shutting_down`.
- **Addresses:** hrefs and `api.endpoints` carry the host address only (before: every interface address when `management_addresses` was empty); `node.public_address`/`MXLGW_NODE_PUBLIC_ADDRESS` and `management_addresses` must be announceable IPv4 literals (a host name now exits 78).
- **Environment:** two variables of one setting with different values exit 78 (before, the canonical name won silently).
- **Shutdown:** SIGTERM exits 143 (SIGINT 130) instead of 0, after deregistering; a port that cannot be bound exits 75 instead of 1 (the preflight only warns about a port in use).
- **MXL domains:** a `domain_def.json` id mismatch is logged as an error (was a warning); the gateway sets `umask 002`.
- **Image:** runs as uid/gid 1000; DPDK deployments run the container as `0:1000`.

### Fixed

- MTL patch 0004: lost wakeup in MTL's scheduler sleep (1 s stalls under load).
- Kernel backend: MTL's scheduler runs as a sleeping thread instead of a pinned busy-polling lcore, so the CI loopback works on small runners; audio RX keeps 100 ms of frame buffers.
- nmos-cpp swallows listener errors: a port in use no longer looks open (exit 75).
- Integration tests: Avahi start on systemd hosts, promtool image pull output no longer counted as lint findings.

### Platform notes

- Run the container as root (uid 0, gid 1000) with the dpdk backend; see README "Users and permissions".
- Reserve `NMOS_PORT` and `NMOS_PORT + 1` per gateway; expose `NMOS_PORT + 1` to the facility's ST 2110 controller.
- Point the ST 2110 node at the facility's ST 2110 registry with `MXLGW_NODE_ST2110_REGISTRY_ADDRESS`/`_PORT` if it should register.
