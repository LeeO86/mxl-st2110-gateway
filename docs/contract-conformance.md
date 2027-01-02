# Media function contract: conformance

Status of `mxl-st2110-gateway` against the media function contract, version 1.0 (27 December 2026), requirement by requirement. The NMOS test suites are a different topic: see [`conformance.md`](conformance.md).

**Status:** *met* = there is evidence that was looked at for this table. *gap* = not met, or only partly, or nobody has checked it yet (the text says which). *n/a* = cannot apply, with the reason.

**Evidence:** a file, a test or a setting. "CI" means the test runs in `.github/workflows/ci.yaml` on every pull request. "Lab" means a manual run on the `mock` backend as uid 1000 (no NIC), December 2026. Nothing in this table was run on a DPDK port for this review; hardware results are in [`acceptance.md`](acceptance.md).

Class: **gateway** (ST 2110 to and from MXL), permanent or per production.

## Open gaps in short

| Id | Gap |
|---|---|
| MF-SEC-1 | With the `dpdk` backend the container runs as root for its whole life (VFIO device nodes). No drop of rights. |
| MF-SEC-2 | `dpdk` backend with all other capabilities dropped: not tested. |
| MF-SEC-3 | Read-only root file system: not tested. |
| MF-RT-1, -3, -4, MF-OBS-7 | Real-time priorities are always tried, there is no switch, no warning and no metric when they are refused; no file capability on the binary. |
| MF-TIM-3, MF-OBS-6 | A kernel TAI offset of 0 is a preflight warning, not an error, and not a metric. The offset is not compared with the real TAI−UTC value. |
| MF-TIM-5 | The delay is documented as settings, not as measured numbers; no histogram for video. |
| MF-RES-1, -6, MF-MXL-10 | No measured CPU and memory table, no shared-memory budget per flow. |
| MF-STA-1 | No `STATE_DIR`; the state directory is the directory of `MXLGW_CONFIG`. |
| MF-REL-7 | Examples use private addresses (`10.x`), not the documentation ranges. |
| MF-REL-8 | Release notes are the changelog section plus tag and digest; MXL commit, platform work and hardware test state are not a fixed part. |
| MF-HLT-4 | Probe time under full load not measured. Idle HTTP connections up to the hard limit of open files take `/livez` and `/readyz` away while they stay open (no receive time-out, no connection limit in the HTTP server). |
| MF-SHD-5 | Not tested (start after SIGKILL). |

## 1.5 Conformance

| Id | Status | Evidence |
|---|---|---|
| MF-CON-1 | gap | see the list above |
| MF-CON-2 | met | this table |
| MF-CON-3 | met | deviations from a SHOULD are named in their row |
| MF-CON-4 | met | this file, linked from the README |

## 2 Configuration

| Id | Status | Evidence |
|---|---|---|
| MF-CFG-1 | met (scalars) | every scalar of `node`, `nic`, `ptp`, `mxl` has a variable (`docs/configuration.md`). Groups and essences are in the file or the UI only: they are operator state |
| MF-CFG-2 | met | `docs/configuration.md` "Precedence"; `tests/unit/test_env.cpp` |
| MF-CFG-3 | met | README "Configuration": unknown variables are ignored |
| MF-CFG-4 | met | exit 78 naming the variable; `tests/integration/smoke.sh` (CI) |
| MF-CFG-5 | met | `docs/configuration.md` and README "Settings" (generated, `tools/gen_config_docs.py --check` in CI). Restart: one rule, not per row: groups apply live, `node`/`nic`/`ptp`/`mxl` need a restart |
| MF-CFG-6 | met | standard names are canonical, older names are aliases (README "Configuration"). History: see MF-MXL-9 |
| MF-CFG-7 | met | the configuration holds no secrets (TLS uses file paths) |
| MF-CFG-8 | gap (not verified) | needs no internet to start (smoke test runs with `--network none` writers and a local registry). Whether the HTTP client reads proxy variables was not checked |
| MF-CFG-9 | met | environment-set keys win and are never written to the file; `tests/integration/lifecycle.sh` (ids, label, address from the environment after a restart, CI) |

## 3 MXL domains and flows

| Id | Status | Evidence |
|---|---|---|
| MF-MXL-1 | met | scan every 2 s below `MXL_DOMAIN_SCAN_PATH`; mirror domains with the origin's id: `tests/integration/late-flow.sh` (CI); lab: a domain removed and created again is found |
| MF-MXL-2 | met | `lifecycle.sh` (CI) |
| MF-MXL-3 | met | `tests/unit/test_bootstrap.cpp` (`domain_id_mismatch`, never overwritten); `docs/decisions.md` "Domain id mismatch" |
| MF-MXL-4 | met | writers only in configured own domains; `mirror-*` paths are refused (preflight `domain`) |
| MF-MXL-5 | met | `domain_def.json` and `options.json` are never overwritten (AGENTS.md hard rule, unit tests) |
| MF-MXL-6 | met | no `hostIPC` in the examples; `lifecycle.sh` runs without it |
| MF-MXL-18 | met | garbage collection only on own domains (`src/mxlbridge`); clean-up only where `domain_def.json` carries the gateway's id |
| MF-MXL-7 | met | `video/v210`, `audio/float32`, `video/smpte291`. No `video/v210a` (no key in ST 2110-20 here) |
| MF-MXL-8 | met | the flow id comes from the essence uid and the format (SPECIFICATION §7.3): a format change is a new flow. README "Configuration" |
| MF-MXL-9 | met, name differs | `MXL_OUTPUT_DOMAIN_HISTORY_DURATION_NS` (per domain, older than the standard name); default = MXL's default. `MXL_HISTORY_DURATION_NS` is not read |
| MF-MXL-10 | gap | one flow per ingest essence is documented, the bytes per flow are not |
| MF-MXL-11 | met | `src/group/ingest_essence.cpp`: `writerOptions(n, n)` with the samples of one audio block |
| MF-MXL-12 | met | lab table below; `late-flow.sh` (CI) |
| MF-MXL-13 | met | `mxl_st2110_gateway_mxl_read_timeouts_total`, `…_mxl_late_reads_total`, `…_mxl_grains_invalid_total`, `…_mxl_flow_not_found_total` per essence |
| MF-MXL-14 | met | `read_offset_grains` / `read_offset_ns` per essence, `MXL_READ_OFFSET_GRAINS` / `MXL_READ_OFFSET_MS` as default; limited to the history of the flow (`tests/unit/test_pipeline.cpp`) |
| MF-MXL-15 | met | `docker/Dockerfile` `MXL_REVISION`, checked against the clone |
| MF-MXL-16 | n/a | a matter of the installation |
| MF-MXL-17 | met | changelog 1.0.15 names the MXL change on its own |

MF-MXL-12, lab, mock backend, 1080p50 video + 2 channel audio + ANC, the same flow ids each time. "Back after" is the time from the moment all three flows exist again until the gateway reads them.

| Case | Back after (video / audio / ANC) | While away | Counted |
|---|---|---|---|
| a) writer paused 5 s (stopped process, flows stay) | 0.5 / 0.3 / 0.3 s | `no_signal` | read timeouts |
| b) writer stopped, flows deleted, back after 5 s | 0.9 / 0.2 / 0.8 s (4.0–4.6 s before the 2 s retry limit) | `no_signal`, then `waiting_for_flow` | flow not found |
| c) flows deleted and created again at once | 0.2 / 0.2 / 0.2 s | `no_signal` | timeouts, flow not found |
| d) writer killed, files left, new writer after 5 s | 0.2 / 0.2 / 0.2 s | `no_signal` | read timeouts |
| e) whole domain removed and created again | 1.1 / 0.8 / 0.6 s | `waiting_for_flow` (domain not found) | flow not found |
| f) flows replaced by a rename while read (new inode) | 1.0 / 1.0 / 1.0 s | no gap seen | `mxl_flow_recreated` log |
| g) `master_enable` false, source replaced, true | 0.2 / 0.2 / 0.2 s | `idle` | — |
| h) IS-05 activation with unchanged parameters | 0.2 s, reading went on | — | — |
| i) the last grains of the old video flow were invalid, then replaced | 1.8 / 1.8 / 1.5 s | `no_signal` | invalid grains (3), timeouts |
| j) replaced by a 25p flow for 6 s, then 50p again | 1.2 / 0.2 / 1.1 s | video and ANC `error` (`format_mismatch`), audio goes on | timeouts, flow not found |
| k) replaced by a 1280×720 flow for 6 s, then 1080p again | 0.9 / 0.8 / 0.8 s | video `error` (`format_mismatch`) | timeouts, flow not found |
| l) flows away for 10 s | 0.3 / 1.4 / 1.7 s | `no_signal` | flow not found |
| m) whole domain away for 10 s | 0.2 / 0.9 / 1.1 s | `waiting_for_flow` | flow not found |
| n) re-route between domains `cam10` and `cam1` (one directory name starts with the other), four times | reads the right domain each time | — | — |

No crash and no restart in any case; the looped-back output kept its rate of 50 frames per second. While the source is away the sender sends black, silence and empty ANC (`missing_data: black`, the default). `missing_data: repeat` is an option per group and repeats the last good picture: do not use it where a frozen picture must not look live.

## 4 Time

| Id | Status | Evidence |
|---|---|---|
| MF-TIM-1 | met | AGENTS.md hard rule; indices through the MXL time functions (`src/timing`) |
| MF-TIM-2 | met | see MF-CLS-5 |
| MF-TIM-3 | gap | preflight `tai-offset` warns when the kernel offset is 0 (`src/ops/preflight.cpp`); it is not compared with the real value, it is not an error and not a metric. `/readyz` `clock_mismatch` covers MTL time against host TAI only |
| MF-TIM-4 | met | an egress group sends all essences from one time base (sync group, SPECIFICATION §5.7) |
| MF-TIM-5 | gap (partly) | `output_delay_ns` and read offsets are documented; metrics `ingest_origin_age_ns`, `ingest_audio_commit_age_seconds`, `egress_lead_ns`. No measured table |

## 5 NMOS

| Id | Status | Evidence |
|---|---|---|
| MF-NMOS-1 | met | nmos-testing IS-04-01, IS-05-01, IS-05-02 (CI, `conformance.md`) |
| MF-NMOS-2 | met | BCP-007-03-01 (CI), with one recorded deviation (MF-NMOS-23) |
| MF-NMOS-3 | met | `lifecycle.sh`: ids from the seed, the same after a restart (CI); `tests/unit/test_ids.cpp` |
| MF-NMOS-4 | met | ids come from the essence `uid`, not from position or label (SPECIFICATION §7.3, unit tests) |
| MF-NMOS-5 | met | `lifecycle.sh` second instance with another seed |
| MF-NMOS-6 | met | `lifecycle.sh` |
| MF-NMOS-7 | met | `lifecycle.sh` (registry content); lab: tags on node and device of both NMOS nodes |
| MF-NMOS-8 | met | group hint `<group>:<Role> <n>` on every sender and receiver (lab, IS-04-01) |
| MF-NMOS-9 | met | labels are the essence labels (`<group> V`, `<group> A`, …), README "Concepts" |
| MF-NMOS-10 | met | group hints are unique per device (IS-04-01 checks it) |
| MF-NMOS-11 | gap (not verified) | a group edit rebuilds the group and its resources; that the registry sees the new label at once was not checked here. The UI has no warning |
| MF-NMOS-12 | met, documented | ports come from the groups in the configuration file (operator state); they can be planned once the file is known |
| MF-NMOS-13 | met | README "Running on the platform"; `lifecycle.sh` |
| MF-NMOS-14 | met | default `false`; `lifecycle.sh` runs without D-Bus and Avahi |
| MF-NMOS-15 | met | new step in `lifecycle.sh` (CI); lab: registry stopped and started empty, registered again after 2 s, media went on |
| MF-NMOS-16 | met | `lifecycle.sh`: IP literals in href and endpoints |
| MF-NMOS-17 | met | same test |
| MF-NMOS-18 | n/a | no public browser URL |
| MF-NMOS-19 | met | `lifecycle.sh` (CI): after a group edit from 50p to 25p the IS-04 flow, the sender's `flow_id`, IS-05 `mxl_flow_id`, its constraints and the flow on disk agree. A PATCH with `auto` on a sender resolves to the flow it writes (lab) |
| MF-NMOS-20 | met | nmos-cpp `sr-ctrl`; IS-05-01 (CI) |
| MF-NMOS-21 | met | lab cases g and h |
| MF-NMOS-22 | met | IS-05-02 (CI); `lifecycle.sh` (CI) compares `subscription` and `/active` of every Sender and Receiver of both nodes after a group edit (they disagreed there until this was fixed). A receiver enabled without a `sender_id` is active on both (lab) |
| MF-NMOS-23 | met | a domain or flow that is not there yet is accepted and waited for (`late-flow.sh`, `conformance.md`) |
| MF-NMOS-24 | met | `state/connections.json`; `lifecycle.sh` (planned restart); lab: restart, all six essences running again without a PATCH. Not tested with SIGKILL |
| MF-NMOS-25 | met | the gateway is no controller |
| MF-NMOS-26 | met | a PATCH that does not fit is a 400; a stale saved route comes up disabled (`lifecycle.sh`) |
| MF-NMOS-27 | gap (not verified) | not measured during the start |

## 6 Network and ports

| Id | Status | Evidence |
|---|---|---|
| MF-NET-1 | met | `NMOS_PORT`, `NMOS_PORT + 1` (`MXLGW_NODE_ST2110_HTTP_PORT`), `WEB_PORT`; no WebSocket port |
| MF-NET-2 | met | `lifecycle.sh` second instance; lab on ports 44000/44001 |
| MF-NET-3 | met | `lifecycle.sh` (CI): a taken port exits 75. nmos-cpp does not report a failed bind, so the gateway looks for its own listening socket on each port after opening (`util::processListensOn`). Lab: port taken on IPv4 (any address or one address) gives exit 75 for `NMOS_PORT` and for `NMOS_PORT + 1`, in setup mode and with a configuration. Not an error: another process that listens on the same port number on IPv6 only. The gateway then holds the IPv4 port and answers itself on every address it announces (IPv4 literals) |
| MF-NET-4 | met, with reason | host network is needed for DPDK ports and documented; the test backends run on a container network (`smoke.sh`) |
| MF-NET-5 | n/a | no optional control listeners |
| MF-NET-6 | n/a | no internal listeners |
| MF-NET-7 | met, SHOULD not met | no plain HTTP, no other ports. The UI uses absolute paths (`/api/…`), so it needs its own host name and does not work under a sub-path |
| MF-NET-8 | n/a | no uploads besides the configuration document |

## 7 Health and exit codes

| Id | Status | Evidence |
|---|---|---|
| MF-HLT-1 | met (partly) | `/livez` depends on nothing outside the process (`src/ops/webapi.cpp`). It does not look at the media engine: a stalled MTL is seen in `/readyz` and the metrics, not in `/livez` |
| MF-HLT-2 | met | `src/ops/health.cpp`, `tests/unit/test_ops.cpp`, `lifecycle.sh` (CI); lab: never registered → 503 `nmos_not_registered`; registry lost later → 200, `"nmos_registered": false`, metric 0. Note: `/readyz` can be 200 up to about a second before the ST 2110 node API answers and before the output flows exist on disk (measured 0.1–1.0 s on the mock backend) |
| MF-HLT-3 | met | waiting flows and missing sources do not count (`late-flow.sh`). PTP lock and the clock offset are the gateway's own time reference; `ptp.require_lock=false` switches that off |
| MF-HLT-4 | gap | Not measured under full media load. Idle connections: the gateway raises its soft limit of open files to the hard limit at start, so about 1200 open connections that send nothing no longer take `/livez` away where the hard limit is higher than 1024 (lab: soft 1024, hard 65536: health answers; `tests/unit/test_util.cpp`). Still open: the HTTP server (cpprestsdk, through nmos-cpp) has no receive time-out for a request and no upper limit of connections. With as many idle connections as the hard limit allows (lab: hard limit 1024) `/livez` and `/readyz` do not answer until they close; the process and the media go on, and it recovers by itself |
| MF-HLT-5 | met | `/livez` answers during DPDK initialisation, `/readyz` is 503 until MTL is up |
| MF-HLT-6 | met | README "Exit codes"; `lifecycle.sh`, `smoke.sh`. Also 1 (runtime failure) and 130 (SIGINT) |

## 8 Shutdown

| Id | Status | Evidence |
|---|---|---|
| MF-SHD-1 | met | `lifecycle.sh` (CI); lab: 1.6 s, exit 143, both nodes deleted, own domain removed |
| MF-SHD-2 | met | `lifecycle.sh`: a sibling domain stays; `tests/unit/test_domainscan.cpp`: only MXL's files are removed; lab: the source domain stayed |
| MF-SHD-3 | n/a | no child processes |
| MF-SHD-4 | met | deregistration takes at most 3 s; a watchdog ends the process after the timeout. Lab: stop without a registry |
| MF-SHD-5 | gap (not verified) | stale own flows are removed at start by design; a start after SIGKILL was not tested here |
| MF-SHD-6 | met | no hand-over between two instances |

## 9 State, library and runtime data

| Id | Status | Evidence |
|---|---|---|
| MF-STA-1 | gap (name) | all state is in the directory of `MXLGW_CONFIG` (default `/config`); there is no `STATE_DIR` |
| MF-STA-2 | met | no library, no runtime data |
| MF-STA-3 | met | README: `gateway.json`, `gateway.json.bak`, `state/connections.json` |
| MF-STA-4 | met | read at start |
| MF-STA-5 | met | `src/util/fs.cpp`: temporary file, fsync, rename, fsync of the directory |
| MF-STA-6 | met, with a note | the file can hold addresses (`node.host_address`, NIC addresses, PCI): the environment wins, and they are needed on a host without the variables |
| MF-STA-7 | met | one schema version (1) so far, so nothing to migrate; a file with an unknown version is refused with a clear error and not changed (`tests/unit/test_schema.cpp`) |
| MF-STA-8, -9, -10 | n/a | no library |
| MF-STA-11 | met | lab: `/config` full, import refused ("No space left on device"), the old `gateway.json` unchanged, no temporary file left, the gateway went on. The HTTP status of that error is 501, which is the wrong code |
| MF-STA-12 | met, documented | saved connections are restored (`node.resume_connections`, default on): this is what MF-NMOS-24 asks for |
| MF-STA-13 | n/a | no secrets |

## 10 Export and import

| Id | Status | Evidence |
|---|---|---|
| MF-EXP-1 | met | `GET /api/v1/config/export`. The active connections (`state/connections.json`) are not part of it |
| MF-EXP-2 | met | `POST /api/v1/config/import` |
| MF-EXP-3 | met | the import replaces the file; applied by a restart (README "Configuration") |
| MF-EXP-4 | met | no secrets |
| MF-EXP-5 | n/a | no media files |

## 11 API and user interface

| Id | Status | Evidence |
|---|---|---|
| MF-API-1 | met | `/api/v1/…`, README "Admin UI and REST API". No OpenAPI document |
| MF-API-2 | met, SHOULD not met | the UI polls; no WebSocket, so no slow client can block anything |
| MF-API-3 | met | all state comes from the server |
| MF-API-4 | n/a | no API token (README "Limitations": management network only) |
| MF-API-5 | met | `/api/v1/status`, `mxl_st2110_gateway_build_info` |

## 12 Observability

| Id | Status | Evidence |
|---|---|---|
| MF-OBS-1 | met | lab: `/metrics` read and parsed; `tests/integration/check-metrics.sh` (`promtool`) exists but no CI job calls it |
| MF-OBS-2 | met | prefix `mxl_st2110_gateway_` |
| MF-OBS-3 | met | AGENTS.md rule, changelog |
| MF-OBS-4 | met | labels: group, essence, direction, leg, port, node, result |
| MF-OBS-5 | met | `mxl_st2110_gateway_build_info` |
| MF-OBS-6 | gap | see MF-TIM-3. `clock_mtl_minus_host_tai_ns` and `ptp_locked` exist |
| MF-OBS-7 | gap | no metric |
| MF-OBS-8 | met | per essence: incomplete frames, lost packets per leg, write errors, late frames, read timeouts, late reads, invalid grains, flow not found |
| MF-OBS-11 | met | lab: 47 metric names, each with a `# TYPE` line; histograms have the `+Inf` bucket, `_sum` and `_count`; whole numbers are written exactly up to 10^15 (`src/ops/metrics.cpp`) |
| MF-OBS-9 | met | MTL statistics are read by one stats thread, `/metrics` only reads its copy (decision 2026-10-11) |
| MF-OBS-10 | met | JSON lines on stdout with `level`; `log::RateLimiter` |

## 13 Previews, 14 Widgets, 15 Tally

| Id | Status | Evidence |
|---|---|---|
| MF-PRV-1 … -8 | n/a | the gateway shows no video and plays no audio |
| MF-WID-1 … -12 | n/a | no widgets; `/widgets` is 404 |
| MF-TAL-1 … -6 | n/a | no tally |
| MF-TAL-7 | met | one MXL Receiver feeds one ST 2110 Sender of the same essence, and one ST 2110 Receiver feeds one MXL Sender (README "Concepts") |

## 16 Resources, real time and security

| Id | Status | Evidence |
|---|---|---|
| MF-SEC-1 | gap, with reason | image user 1000:1000; any uid works on the test backends (lab: uid of the lab user). `dpdk` backend: root with group 1000, because DPDK opens the root-owned VFIO device nodes; no drop of rights (README "Users and permissions", `decisions.md` O-10) |
| MF-SEC-2 | met for uid 1000, gap for dpdk | lab: `--cap-drop ALL --security-opt no-new-privileges`, uid 1000, mock backend: all tests of this table. `dpdk`: `IPC_LOCK`, `SYS_NICE`, `SYS_TIME` (only `builtin_phc2sys`) are documented with reasons; dropping all others as root is not tested |
| MF-SEC-3 | gap (not verified) | not tested with a read-only root file system |
| MF-SEC-4 | n/a | the gateway also writes |
| MF-SEC-5 | n/a | the only upload is the configuration document (validated against the schema, at most 1 MiB) |
| MF-RES-1 | gap | `performance.md` has the method and the targets, the results table is empty |
| MF-RES-2 | met | lcores and worker CPUs come from the affinity (`nic.lcores` unset); README, decision "CPUs from the affinity" |
| MF-RES-3 | n/a | no memory checks against the host |
| MF-RES-4 | met | MTL picks the SIMD level at run time (`mtl_simd_level` in `/api/v1/nic`) |
| MF-RES-5 | met | `deploy/k8s/deployment.yaml` (requests = limits, whole CPUs) |
| MF-RES-6 | gap | see MF-MXL-10 |
| MF-RT-1 | gap | workers always try `SCHED_FIFO`; no setting |
| MF-RT-2 | met | priorities 10, 20, 30 |
| MF-RT-3 | gap | no file capability on the binary; as uid 1000 the request is refused |
| MF-RT-4 | gap (partly) | it goes on with normal scheduling, but without a warning or a metric; the preflight warns about a missing `CAP_SYS_NICE` (dpdk backend) |
| MF-RT-5 | met by design | AGENTS.md rule for lcore callbacks; workers use preallocated buffers. Not proven by a test |
| MF-GPU-1 | met | no GPU is used |
| MF-GPU-2, -3 | n/a | no GPU |
| MF-CLS-1 | met | host network, devices, hugepages and capabilities are documented with reasons; all ports follow from `NMOS_PORT` and `WEB_PORT` |
| MF-CLS-2 | met | ids from the seed; `MXL_CLEANUP_ON_EXIT` default `false` |
| MF-CLS-3 | met | two NMOS nodes; the ST 2110 node never registers in the MXL registry (`lifecycle.sh`) |
| MF-CLS-4 | met | see MF-NMOS-3, -4, -9 |
| MF-CLS-5 | met | grain index from the RTP timestamp on the TAI time base (`loopback.sh`, CI, kernel backend) |
| MF-CLS-6 | n/a | not a replication agent |

## 17 Image, repository and release

| Id | Status | Evidence |
|---|---|---|
| MF-REL-1 | met | `.github/workflows/container.yaml` "Release tags are never moved" |
| MF-REL-2 | met | changelog header |
| MF-REL-3 | met | `docker/Dockerfile` labels; `lifecycle.sh` checks them |
| MF-REL-4 | met | `container.yaml` builds on a tag; CI runs on the commit |
| MF-REL-5 | met | `lifecycle.sh` (CI): start, ready, SIGTERM, deregistered, own domain removed, same ids after a restart |
| MF-REL-6 | met | README, `CHANGELOG.md`, `LICENSE`, `THIRD_PARTY_NOTICES.md`, `deploy/k8s`, `docker/docker-compose.yaml` |
| MF-REL-7 | gap | no secrets; the examples use private `10.x` addresses and `239.x` groups, not the documentation ranges |
| MF-REL-8 | gap (partly) | the release has the changelog section, tag, image and digest. MXL commit, platform work, update and rollback, hardware test state are written by hand when they matter |
| MF-REL-9 | n/a | a matter of the release process |

## 18 What the platform provides

MF-PLT-1 … -11 are requirements for the platform, not for the gateway. What the gateway needs from it is in the README ("Host preparation", "Running on the platform").

## Annex B checklist

| Step | Result |
|---|---|
| 1 exit 78 / 75 | CI (`smoke.sh`, `lifecycle.sh`) |
| 2 registry, label, tags, IP hrefs | CI (`lifecycle.sh`) |
| 3 same ids after a restart | CI (`lifecycle.sh`); not tested across an image update |
| 4 add, sort, rename a port | unit tests only |
| 5 source stopped and back; receiver killed and back | lab table above; receiver restart: planned stop only |
| 6 registry stopped, started empty | CI (`lifecycle.sh`), lab |
| 7 SIGTERM | CI (`lifecycle.sh`), lab |
| 8 SIGKILL and start | not tested |
| 9 state on another host | not tested |
| 10 non-root, read-only root, no capabilities | non-root and no capabilities: lab (mock backend). Read-only root: not tested. dpdk backend: root |
| 11 one hour under load | not done for this table |
| 12 metric names against the documentation | `tests/unit/test_app_core.cpp` holds the list; lab: `# TYPE` for all |
