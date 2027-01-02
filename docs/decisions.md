# Decisions

Owner decisions, deviations from `SPECIFICATION.md` and implementation choices that a reader of the spec would not expect. Each entry: date, context, decision, consequence. Section numbers refer to the spec (Draft 1.2).

## Owner decisions (2026-10-01)

Answers to the questions raised while reviewing Draft 1.0 / 1.1. They are folded into Draft 1.2; listed here with their consequences.

| Id | Context | Decision | Consequence |
|---|---|---|---|
| C1 | `node.http_port` 8080 collides with mxl-decklink under host networking | Keep 8080; solve co-location at deployment level (env override, Compose port mapping, reverse proxy) | `MXLGW_HTTP_PORT` alias; `node.public_address` / `public_port` feed nmos-cpp's `proxy_map`; preflight warns about sibling ports; fabrics examples use 8090 |
| C2 | Environment variables were bootstrap-only | Precedence **env > file > default** for every scalar of `node`, `nic`, `ptp`, `mxl` (mxl-decklink model) | Env-set keys are read-only in the UI, rejected by `/api` with a per-field error, never written back (also not generated ids) |
| C3 | BCP-007-03 says reject an inaccessible `mxl_domain_id`; mxl-fabrics-agent `MIRROR_MODE=on-demand` creates the mirror only after activation | Accept the unknown domain, log `mxl_domain_unknown` (rate-limited), wait | Deliberate deviation from BCP-007-03 (R11); the receiver's `mxl_domain_id` constraint is `{}`; BCP-007-03-01 does not exercise it; documented in `docs/conformance.md` |
| C4 | Fixed 500 ms polling for missing flows | Backoff 500 ms → 2 s (5 s until 1.1.4), ±10 % jitter, while `master_enable` | `util::Backoff`; `mxl_st2110_gateway_mxl_flow_not_found_total` counts attempts |
| C5 / Q8 | Flow id only from the essence uid kept the id across format changes | Flow id = UUIDv5(essence uid, `"flow:" + canonical format`) | A format edit mints a new flow; NMOS is updated before the new writer commits (§7.3) |
| C6 | Config id vs. existing `domain_def.json` | `domain_def.json` wins; the adopted id is written back to the config | Replaced for a configured id by "Domain id mismatch ends the start" (2026-12-29) |
| C7 | Host MXL root path | `/Volumes/mxl` like the siblings; each container maps it to its own path | Identity always comes from `domain_def.json`, never from a path |
| Q1 | RTP timestamp of egress essences | Transmit time `T(i) + output_delay` for every essence (lip-sync by the common delay) | Verified in the loopback test: ingest index = source index + 2 grains, A/V misalignment 0 samples |
| Q2 | Default output delay | Two grains | `output_delay_ns: null` = 2 × cadence; minimum one grain + largest read offset + 2 ms |
| Q3 | Data missing at the deadline | Black / silence / empty ANC; per group `missing_data: "repeat"` | Repeat copies the last good grain once; audio and ANC are never repeated |
| Q4 | 720p | Dropped from v1 | Size rule 1920×1080 or 3840×2160 |
| Q5 | PTP on 2022-7 | Patches 0001–0003; PTP on both ports with BMCA across them | See "MTL patches" below |
| Q6 | MAC / link for NMOS interfaces and metrics | DPDK ethdev API (`rte_eth_macaddr_get`, `rte_eth_link_get_nowait`); kernel backend: sysfs | `src/mtl/ethdev.cpp` is the only TU that sees DPDK headers |
| Q7 | `enabled` and first start | Without saved state the gateway stages and activates its defaults: ST 2110 legs from `defaults.legs` and MXL Senders enabled, MXL Receivers `auto`/`null` and disabled; with saved state (`resume_connections`) `state/connections.json` is restored | Runs stand-alone without a controller; disabled groups register no resources |
| Q9 | Garbage collection at start | Only the gateway's own stale flows; domain-wide only with `gc_on_start` | `removeStaleFlows` tests the writer lock with `flock(LOCK_EX\|LOCK_NB)` |
| Q10 | ANC of interlaced formats | Field rate; MTL's 20-packet / 8-bit UDW limits accepted | ANC grain rate = 2 × frame rate for interlaced groups |
| Q11 | Delivery | One full implementation on the branch, then fixes | — |
| Q12 | Hardware tests | Stay manual | `docs/acceptance.md`, `docs/performance.md` are templates to fill on the E810 hosts |
| Q13 | nmos-testing registry | Mock registry over multicast DNS-SD, no registry container | `tests/integration/nmos-testing.sh` needs avahi-daemon on the host |

## Implementation decisions and deviations

### 2026-10-01 — DPDK built with `-Dplatform=generic`
- Context: MTL's `script/build_dpdk.sh` builds for `-march=native` of the build host.
- Decision: same steps (MTL DPDK patches, meson) but `-Dplatform=generic` (also in §14.1).
- Consequence: the image runs on any x86-64 host; MTL keeps its runtime SIMD dispatch. Only `src/mtl/ethdev.cpp` is compiled with DPDK's pkg-config flags.

### 2026-10-01 — DPDK drivers that need rdma-core are not built
- Context: the deps stage has `libibverbs` (pulled in by `libpcap-dev`), so DPDK built the mlx4/mlx5/mana drivers; the runtime image has no rdma-core (§14.1) and DPDK's EAL refuses to start when one PMD plugin cannot be loaded (`libmana.so.1: cannot open shared object file`, found by the kernel-backend loopback test on the runtime image).
- Decision: `-Ddisable_drivers=common/mlx5,net/mlx4,net/mlx5,net/mana,compress/mlx5,crypto/mlx5,regex/mlx5,vdpa/mlx5`; the runtime installs `libatomic1` (net/sfc); the runtime stage fails the image build if any shipped binary or PMD plugin has an unresolved library.
- Consequence: only Intel and other self-contained PMDs are in the image, which is all MTL needs on an E810.

### 2026-10-01 — Test-only `mock` media backend
- Context: unit tests, the whole-application tests and the NMOS conformance run need a gateway without DPDK, hugepages or packets. §17.2 names only `dpdk` and `kernel`.
- Decision: `nic.backend = "mock"`: no network; TX sessions deliver frames to RX sessions of the same process whose group address and port match, at the frame's transmit time (`CLOCK_TAI`). It is in the schema and flagged test-only in preflight, the UI and the `/readyz` warnings.
- Consequence: `tests/unit/test_pipeline.cpp` and `test_application.cpp` run real MXL flows through ingest and egress without a NIC; `smoke.sh` needs no hugepages. The conformance run uses the kernel backend as §7.7 asks.

### 2026-10-01 — A cleanly stopped writer deletes its flow (`no_signal`, reason `flow_removed`)
- Context: §5.8 expects a stopped source to leave the flow in place so the reader sees "no new grains". In MXL v1.1.0 readers open flows read-only without a lock (`lib/internal/src/Instance.cpp:135`, `SharedMemory.cpp:56`), so the last writer's clean release deletes the flow directory.
- Decision: when a flow that was attached disappears, the essence goes to `no_signal` (reason `flow_removed`), keeps retrying with backoff and re-attaches when the flow is re-created. A flow that never existed stays `waiting_for_flow`.
- Consequence: matches §19 item 13 ("`no_signal`, not `error`"); `late-flow.sh` checks the sequence.

### 2026-10-01 — MTL patches: opt-in flags instead of changed defaults
- Context: §5.5 proposed `ptp_domain = -1` for "accept any domain" and one patch for dual-port BMCA.
- Decision: 0002 adds `MTL_FLAG_PTP_DOMAIN_FILTER` (bit 56) plus `uint8_t ptp_domain`; without the flag MTL behaves as upstream. 0003 is split into `MTL_FLAG_PTP_BMCA` (57, BMCA on Announce, parent re-selection) and `MTL_FLAG_PTP_DUAL_PORT` (58, PTP instances on both ports, the selected one steers the PHC). Feature macros `MTL_HAS_PTP_STATUS`, `MTL_HAS_PTP_DOMAIN_FILTER`, `MTL_HAS_PTP_DUAL_PORT` let the gateway build against an unpatched MTL.
- Consequence: the patches are upstreamable as independent features (`docs/upstream/mtl-ptp-status.md`); bits 56–58 must be re-checked on every `MTL_REF` bump (R7).

### 2026-10-01 — MTL RX queue budget from the configuration
- Context: every MTL RX queue allocates about 6.6 MB of mbufs; the default queue count exhausted the mempool on small hugepage pools.
- Decision: `queueBudget()` sizes `rx_queues_cnt` / `tx_queues_cnt` with MTL's `st_rx/tx_sessions_queue_cnt()` from the configured sessions plus a headroom of 4 sessions per essence type and direction (1 on the kernel backend) for groups added live.
- Consequence: sessions beyond the headroom fail to start (`ingest_receiver_failed` / `egress_sender_failed`, essence state `error` on ingest) until a restart re-sizes the queues.

### 2026-10-01 — Kernel-backend tests need a second network namespace
- Context: with both veth ends in one namespace the kernel drops the multicast as martian (source address is local).
- Decision: the ingest side of `loopback.sh` / `late-flow.sh` runs in the network namespace of a helper container.
- Consequence: tests need `sudo` for `ip`/`nsenter`; documented in `tests/integration/lib.sh`.

### 2026-10-01 — Loopback test: bad audio blocks only when MTL's own counters explain them
- Context: on the kernel-socket backend one MTL scheduler issues ~200 000 `sendto` calls per second for the two video legs and reads the legs' sockets one after the other. On a loaded 4-vCPU runner MTL occasionally misses an audio frame's transmit time and drops it (`*_DROP_WHEN_LATE`, counted in `mxl_st2110_gateway_tx_late_frames_total`), or loses a packet on both legs (its "unrecovered (lost on both)" statistic), which `mxl-verify` sees as a bad audio block. The kernel backend has no pacing guarantees (§17.2, R8).
- Decision: `loopback.sh` accepts bad audio blocks only if late audio frames plus twice the both-legs-lost audio packets of the same window cover them (one lost 1 ms packet can touch two verify blocks); video, ANC, offsets and A/V alignment must always be exact.
- Consequence: the test stays strict about the gateway's data path while tolerating the test backend's scheduling; on DPDK hardware late frames and unrecovered packets must be zero (`docs/performance.md`).
- Addendum: the same rule covers video — invalid video grains (the ingest marks frames with lost packets invalid) are accepted only up to the incomplete, dropped and late video frames the gateways counted in the window; bars, frame counters and timecode must be exact. The rule lives in `tests/integration/lib.sh` (`verify_media`) and is used by `loopback.sh` and `late-flow.sh`.
- Addendum (2026-10-03): a ~150 ms stall of the ingest on a loaded runner (all three essences logged `source_clock_drift` at once) outlasted the 100 ms of audio frame buffers, and MTL dropped 28 blocks before st30p saw them. MTL counts those in `stat_slot_get_frame_fail` (per packet and leg), not in st30p's `stat_frames_dropped`, so the gateway exported no drop and the test failed with an allowance of 0. The gateway now adds those drops to `mxl_st2110_gateway_rx_frames_total{result="dropped"}` (audio as blocks: packets ÷ (packets per block × legs), rounded up; video once per frame), and `verify_media` credits twice the ingest audio blocks dropped in the window, as for both-legs-lost packets. On DPDK hardware they must be zero, like the other counters.

### 2026-10-01 — Kernel backend: MTL scheduler as a sleeping thread; patch 0004
- Context: the first CI run on GitHub's 4-vCPU runners lost most of the loopback media: two gateways each pinned a busy-polling MTL lcore, which left two CPUs for the veth softirqs, the ingest and egress workers, the pattern writers and the verifier. Ingest audio dropped blocks because its worker drained the 16 MTL frame buffers too late, video lost ~3 % of its packets on both legs.
- Decision: on the test-only kernel backend MTL runs its scheduler with `MTL_FLAG_TASKLET_THREAD | MTL_FLAG_TASKLET_SLEEP` (an ordinary thread that sleeps when idle). That exposed a lost-wakeup race in MTL's scheduler sleep (1 s stalls under load), fixed by `patches/mtl/0004-sch-sleep-lost-wakeup.patch`. Audio RX sessions keep 100 ms of frame buffers (at least 16) instead of a fixed 16 on every backend. The `dpdk` backend keeps pinned busy-polling lcores.
- Consequence: the loopback passes on this 4-vCPU VM with two CPUs saturated by other processes; patch 0004 is an upstream candidate.

### 2026-10-01 — Egress groups: one grain rate for video and ANC
- Context: one worker per group reads one grain of every discrete essence per cadence period (§3.6, §5.7). The spec does not forbid mixing rates within a group.
- Decision: semantic rule — all video and ANC essences of an egress group have the same grain rate (field rate for interlaced). Audio is independent (blocks of `block_us`). Ingest groups may mix rates.
- Consequence: per-field error `/groups/<g>/video|anc/<i>/rate`.

### 2026-10-01 — Q14 (no owner answer): SDP errors
- Context: nmos-cpp turns exceptions from its own capability check into HTTP 500.
- Decision (conservative): parse the SDP without nmos-cpp's caps check; the gateway's `validate_staged` maps a format mismatch to 400 with the list of differences; a syntactically malformed SDP stays 500 as nmos-cpp does.
- Consequence: recorded as open question O-1.

### 2026-10-01 — Receivers' group-hint role gets an " Input" suffix
- Context: §7.2 tags every Source, Flow, Sender and Receiver with `<group>:<Role> <n>`, so an essence's Receiver and Sender share a role. AMWA IS-04-01 test_23 requires roles to be unique within a group across Senders and Receivers, and §7.7 requires IS-04-01 to pass with zero failures.
- Decision (conservative, open question O-5): Sources, Flows, Senders and the MXL `flow_def.json` keep `<group>:<Role> <n>`; Receivers use `<group>:<Role> <n> Input` (e.g. `CAM 1:Video 1 Input`).
- Consequence: controllers still see one group per gateway group; the Sender and Receiver of an essence are distinguishable by role. Flow ids and resource ids are unchanged.

### 2026-10-01 — DNS-SD inside the container needs nss-mdns and the host's avahi sockets
- Context: nmos-cpp built against the Avahi compatibility library browses and resolves through the host's avahi-daemon (D-Bus), but resolves the registry's `.local` host name with the system `getaddrinfo` ("Using getaddrinfo, got no addresses for host"), which needs `libnss-mdns` and `/run/avahi-daemon/socket`.
- Decision: the runtime image installs `libnss-mdns`; the Compose files, the Kubernetes Deployments and the nmos-testing script mount `/run/dbus` and `/run/avahi-daemon` from the host (as mxl-decklink documents).
- Consequence: DNS-SD registry discovery works under host networking with the host's Avahi; without Avahi on the host use `node.registry.mode = "static"`.
- Addendum (first GitHub run): on AppArmor hosts (Ubuntu runners) dbus-daemon refuses D-Bus clients confined by Docker's `docker-default` profile, which has no D-Bus rules; nmos-cpp reports `DNSServiceBrowse reported error: -65553` (`kDNSServiceErr_Refused`). The Compose files run the gateway with `security_opt: ["apparmor=unconfined"]`, the Kubernetes manifests with `appArmorProfile: {type: Unconfined}`, the nmos-testing script likewise when AppArmor is enabled. The container stays unprivileged with only `IPC_LOCK` and `SYS_NICE`; a custom AppArmor profile allowing `dbus send … peer=(name=org.freedesktop.Avahi)` is the stricter alternative. The `DNSServiceCreateConnection … -65544` error logged at start comes from nmos-cpp's address-record registration, which Avahi's compatibility layer does not support; it is harmless.

### 2026-10-01 — PTP series only when MTL runs PTP
- Context: with `ptp.mode = external` or the kernel backend MTL has no PTP instance; exporting `mxl_st2110_gateway_ptp_locked 0` showed a red "UNLOCKED".
- Decision: all `mxl_st2110_gateway_ptp_*` series are absent in that case; the dashboard shows "external / no MTL PTP".
- Consequence: alert rules should use `absent()` only together with the configured mode.

### 2026-10-01 — Imports are blocked after a hand edit
- Context: §9.2 blocks "UI saves" while the file changed on disk; §9.4 does not say whether an import is such a save.
- Decision: `POST /api/config/import` returns 409 like every other write until the operator restarts or overwrites.
- Consequence: an import can never silently discard a hand edit.

### 2026-10-01 — nmos-cpp CMake package workarounds
- Context: nmos-cpp at `fe30384` installs a CMake package whose config misses `find_dependency(websocketpp)` and references `include/third_party`, which `cmake --install` does not create.
- Decision: `cmake/MxlgwDependencies.cmake` calls `find_package(websocketpp)` first; the Dockerfile copies `Development/third_party/{jwt-cpp,nlohmann}` into `/opt/nmos-cpp/include/third_party`.
- Consequence: drop both when nmos-cpp fixes its package.

### 2026-10-01 — Single-port HTTP with nmos-cpp
- Superseded in part on 2026-10-03: the ST 2110 node has its own port and `node.web_port` can move the gateway routes to a separate listener; without `web_port` the routes stay on the MXL node's port as described here.
- Context: §10 wants every route on `node.http_port`.
- Decision: mount the gateway router on nmos-cpp's node listener (`server.api_routers[{{}, node_port}]`) after removing nmos-cpp's catch-all handler, then re-add it (VERIFIED in `src/nmos/http_adapter.hpp`). Setup mode uses a bare cpprest listener with the same router.
- Consequence: `/x-nmos/…` stays nmos-cpp's; the gateway routes never shadow it.

### 2026-10-01 — The Kubernetes fabrics scenario is a self-contained kustomization
- Context: §15.2 asks for `deploy/k8s/fabrics/` as an overlay of `deploy/k8s/`; kustomize refuses an overlay inside its own base directory (cycle).
- Decision: `deploy/k8s/fabrics/kustomization.yaml` defines both gateways itself (node A ingest, node B egress); the SR-IOV ConfigMap stays in the base.
- Consequence: changes to `deploy/k8s/deployment.yaml` must be mirrored in `fabrics/gateway-*.yaml`; both pass kubeconform in CI.

### 2026-10-01 — Pins only in the Dockerfile and `ci.yaml`
- Context: AGENTS.md hard rule.
- Decision: CMake reports the pins it is given (`-DMXLGW_PIN_*`, passed by the Dockerfile build stage) and defaults to `unknown`; `nmos-testing.sh` reads `NMOS_TESTING_REF` from `ci.yaml`; `container.yaml` uses the Dockerfile defaults; a CI step compares both files.
- Consequence: a local CMake build reports `unknown` pins in `mxl_st2110_gateway_build_info` (MXL's own version is read at runtime).

### 2026-10-01 — MXL's own log output
- Context: §13 redirects MTL and DPDK logs into the gateway's JSON stream. MXL v1.1.0 logs through its private spdlog instance.
- Decision: not redirected; its level follows `MXL_LOG_LEVEL`.
- Consequence: rare MXL warnings appear as plain lines on stderr.

### 2026-10-01 — Fuzzing the SDP path through an uninstrumented nmos-cpp
- Context: nmos-cpp is built once with gcc in the deps stage; libFuzzer coverage comes only from instrumented code.
- Decision: `fuzz-sdp` instruments the gateway code and sanitizes the whole process; nmos-cpp's parser runs uninstrumented (crashes and aborts are still found, coverage guidance is weaker).
- Consequence: acceptable for §18 ("never crashes"); a dedicated nmos-cpp fuzz build would need a second nmos-cpp compilation.

### 2026-10-03 — Platform guideline G1–G14: two NMOS nodes in one process
- Context: the platform's MXL registry must not hold the gateway's ST 2110 resources (RTP Senders/Receivers), but a single nmos-cpp node registers everything in its model with one registry.
- Decision: the process runs two nmos-cpp nodes. The **MXL node** (`node.http_port` = `NMOS_PORT`) holds the Sources/Flows/MXL Senders of ingest groups and the MXL Receivers of egress groups and registers with `node.registry`. The **ST 2110 node** (`node.st2110.http_port`, default `NMOS_PORT + 1`) holds the RTP Receivers of ingest groups and the Sources/Flows/RTP Senders of egress groups, with its own `node.st2110.registry` (none by default) and `node.st2110.enabled` (default true). Ids: MXL node = `node.id` or UUIDv5(seed namespace, `"node"`); ST 2110 node = UUIDv5(MXL node id, `"st2110-node"`) or UUIDv5(seed namespace, `"st2110-node"`); each node has its own device, UUIDv5(node id, `"device"`).
- Consequence: an extra listening port (inside the platform's `P`/`P+1` reservation); controllers find RTP resources on the ST 2110 node. Each device now holds either the Receiver or the Sender of an essence, so the BCP-002-01 hints are `<group>:<Role> <n>` again for both (resolves O-5). nmos-testing runs IS-04/IS-05 against both nodes.

### 2026-10-03 — Standard environment names, aliases and conflicts
- Context: G1 requires the platform's names; deployed configurations use the `MXLGW_*` names.
- Decision: the platform names are canonical (`NMOS_*`, `MXL_*`, `WEB_PORT`, `SHUTDOWN_TIMEOUT_S`), the old names stay as aliases. Two variables of one setting with different values are a configuration error (exit 78) instead of "canonical wins".
- Consequence: no silent precedence between an old deployment variable and a new platform variable.

### 2026-10-03 — IP literals only, default host address
- Context: G5: hrefs, `api.endpoints`, IS-05 hrefs and SDP must carry IP literals from `NMOS_HOST_ADDRESS`, default "the first non-loopback IPv4". With host networking on a Kubernetes node the first interface is often a CNI bridge.
- Decision: `node.host_address` (aliases `MXLGW_NODE_HOST_ADDRESS`, `MXLGW_NODE_PUBLIC_ADDRESS`, file key `public_address`) must be an announceable IPv4 literal (no hostname, `0.0.0.0`, `127/8`, link-local, multicast). Default: the deprecated `management_addresses[0]` if set, else the IPv4 of the default-route interface, else the first non-loopback, non-link-local IPv4 (`src/util/net.cpp`). nmos-cpp runs with `href_mode = 2` (addresses) and `host_addresses` = the host address (plus deprecated management addresses). The SDP origin is the media port IP (nmos-cpp `get_origin_address`).
- Consequence: a deployed `public_address` hostname now fails with exit 78 (listed in the CHANGELOG); the default-route rule is a refinement of "first non-loopback" (open question O-7).

### 2026-10-03 — DNS-SD off by default
- Context: G4: `NMOS_DNS_SD` default false; off disables browsing and mDNS; no Avahi/D-Bus.
- Decision: `node.registry.dns_sd` (default null = true only for the deprecated `mode: "dns-sd"`). Off: nmos-cpp `pri` = `highest_pri` = `lowest_pri` = `no_priority` (VERIFIED in `src/nmos/node.cpp`); nmos-cpp connects to the DNS-SD daemon lazily, so nothing touches D-Bus. `node.registry.port` defaults to 3210; the query address/port are reported only (the gateway does not query).
- Consequence: a configuration without `registry` no longer waits for DNS-SD. The minimal configuration and the examples no longer contain `mode: "dns-sd"`; files that do keep DNS-SD.

### 2026-10-03 — Readiness and registration
- Context: G7: `/readyz` 200 only when serving and, with a registry configured, registered.
- Decision: registration is required per node when its registry is configured (`dns_sd` or an address); reasons `nmos_not_registered` (MXL node) and `st2110_nmos_not_registered`. `shutting_down` while stopping.
- Consequence: a node without a registry (peer to peer) is ready; before, the default DNS-SD made every gateway without a registry permanently not ready.

### 2026-10-03 — Seed-derived ids
- Context: G3: `NMOS_SEED` → UUIDv5 for every id and the default output domain id.
- Decision: seed namespace = UUIDv5(URL namespace, `"urn:x-mxl-st2110-gateway:seed:" + seed`). Essence id namespace = UUIDv5(seed namespace, essence `uid`) instead of the `uid` (all §7.3 derivations unchanged on top of it). Domain id without a configured one = UUIDv5(seed namespace, `"mxl-domain:" + name`). With a seed nothing is generated or written back (`node.id` is ignored with the warning `node_id_ignored`).
- Consequence: the same production seed and configuration give the same ids on any host; another seed gives other ids. Without a seed nothing changes.

### 2026-10-03 — Domain id mismatch
- Context: G2: an existing `domain_def.json` with another id must be an error and never be overwritten; §8.3 (owner decision C6) let the file win with a warning and wrote its id back.
- Decision: `domain_id_mismatch` is logged as an **error**, the file is kept and its id used; the write-back of C6 stays for ids that are neither from the environment nor from the seed.
- Consequence: the gateway still starts (the domain's identity is its file); the error is visible on every start while the id comes from the environment or the seed.

### 2026-10-03 — Shutdown, deregistration and cleanup
- Context: G8: SIGTERM → stop media and release MXL, deregister, optionally remove only the own output domain, exit 143 within `SHUTDOWN_TIMEOUT_S` (default 10).
- Decision: order: control thread stopped, groups removed (MTL sessions stopped, writers/readers released), every node resource erased (children first, the node last) so nmos-cpp's registration thread sends the DELETEs, waiting at most min(3 s, timeout/2) for the node's own DELETE, listeners closed, MXL instances and MTL released, then with `mxl.cleanup_on_exit` the configured domains removed — only if their `domain_def.json` carries the gateway's id, no other process holds a writer lock on a flow, the directory holds no nested domain and it is not the MXL root. A watchdog in `main.cpp` exits after `SHUTDOWN_TIMEOUT_S`. Exit 143 (SIGTERM) / 130 (SIGINT); `/api/restart` and import `?restart=true` still exit 0 and never remove domains.
- Consequence: a rolling update with cleanup enabled re-creates the domain (same id) on start; readers in other functions see the flows disappear during the restart.

### 2026-10-03 — Exit 75 for listeners
- Context: G6: a port that cannot be bound → exit 75.
- Decision: `nmosnode::ListenError` from the MXL node, the ST 2110 node and the web/setup listener → `EX_TEMPFAIL` (75). Other runtime failures keep exit 1.
- Consequence: orchestrators can tell port collisions from configuration errors (78).

### 2026-10-03 — Image user and labels
- Context: G11: uid 1000 (root only where hardware needs it), OCI labels incl. `io.dmf.mxl.revision`.
- Decision: `USER 1000:1000` (the base image's `ubuntu` user), `/config` owned by 1000. DPDK deployments run as `0:1000` because VFIO group device nodes are root-owned; group 1000 plus `umask 002` keep MXL files writable for the uid-1000 media functions. `MXL_REVISION` is a pin next to `MXL_REF` (Dockerfile + `ci.yaml`), checked against the cloned commit, and becomes `io.dmf.mxl.revision`; `VCS_REF` → `org.opencontainers.image.revision`.
- Consequence: setup mode and the mock backend run as uid 1000 (smoke and lifecycle tests); the kernel-backend tests run as `0:1000` (hugetlbfs).

### 2026-10-03 — CPUs from the affinity
- Context: platform scan: `nic.lcores`/`app_cpus` fixed in the configuration instead of following the kubelet cpuset.
- Decision: dpdk backend with `nic.lcores` unset: the first `nic.lcore_count` (default 4) CPUs of `sched_getaffinity`, keeping at least one for the gateway's threads; `nic.app_cpus` unset: the rest. kernel/mock backends keep MTL's own choice.
- Consequence: no NUMA preference for derived lcores (set `nic.lcores` explicitly for that).

### 2026-10-03 — Release v1.0.0 before the hardware acceptance
- Context: Phase 9 ties `v1.0.0` to the §19 hardware acceptance; the owner asked to release `v1.0.0` once G1–G14 are met.
- Decision: the owner's request wins; the open hardware items stay listed in `docs/acceptance.md` (O-4).
- Consequence: `v1.0.0` is a stable configuration/API/metrics contract; hardware findings are fixed in `1.x` releases.

### 2026-10-06 — TX pacing selectable
- Context: first run on the platform's E810-XXV hosts (NVM 5.01, ice PMD, DPDK 26.07, 8 TX queues): with MTL's `auto` pacing the rate-limiter test restarted the port, the restart failed (`Failed to add lan txq`, stack dump). After MTL's fallback to TSC, `mtl_init` failed in one run and started in another (card moved to another slot).
- Decision: `nic.tx_pacing` = `auto` (default, unchanged) | `rl` | `tsc`, passed as `mtl_init_params.pacing`; the kernel backend keeps `auto`.
- Consequence: such hosts run with `tsc` (software pacing, no NIC rate limiter); the cause in the ice PMD stays open. Only the host whose E810 came up in single VLAN mode failed; the other one (double VLAN mode, same NVM and DDP) passed the rate-limiter test with `auto`.

### 2026-10-06 — domain_def.json: only the id is required
- Context: on the platform the gateway skipped every domain written by mxl-test-player 1.0.3, mxl-color-corrector 1.0.4 and mxl-fabrics-agent 1.0.2 (`mxl_domain_skipped`, "missing required field 'description'"), so egress stayed in `waiting_for_flow`. Their `domain_def.json` has `id` and `label` but no `description` or `tags`, which BCP-007-03's schema requires. The other media functions read such files.
- Decision: reading needs only `id`; `label` and `description` default to `""`, `tags` to `{}`. A field that is present must still have the schema's type. The gateway's own `domain_def.json` keeps all four fields.
- Consequence: discovery finds domains of every writer, also files that already sit on a host's tmpfs (they are never rewritten). The writers are fixed separately.

### 2026-10-06 — Output delay follows the read offset; stale routes come up disabled (1.0.5, owner OK)
- Context: on the platform a TX essence reading a mirror of another gateway's ingest flow timed out on every grain: read offset 0 with the replication lag of 2–3 grains. With `read_offset_grains` 4 the default output delay of two grains was still too short; the "one grain + largest read offset + 2 ms" minimum was only checked for an explicit `output_delay_ns`. A route made under 1.0.2 (a 16-channel flow on a 2-channel essence) was restored after an upgrade and stayed enabled in `error`, and even a disable PATCH was rejected by the format check.
- Decision: unset `output_delay_ns` = max(two grains, one grain + largest read offset + 2 ms); a read offset change that changes it rebuilds the group (the media sessions size their buffers from the output delay). A saved Receiver activation that the current staging checks reject comes up staged disabled (`restored_activation_disabled`, essence reason `restore_rejected: …`). The staging checks run only when `master_enable` is true.
- Consequence: setting only a read offset is enough for mirrored flows; an explicit `output_delay_ns` keeps its meaning. A disable always succeeds.

### 2026-10-06 — Video sender queue within MTL's 8 frames (1.0.6)
- Context: on the platform hardware every ST 2110 video sender failed once `output_delay_ns` reached 120 ms at 50p (also the 1.0.5 default of 102 ms with `read_offset_grains` 4): the frame queue was ceil((output delay + one grain) / grain) + 2 = 9, MTL accepts 2–8 (`ST20_FB_MAX_COUNT`), `st20p_tx_create` failed every few seconds and the essence still showed `running`.
- Decision: the video queue is capped at 8 (ANC and audio have no MTL maximum). A grain is read one grain + the largest read offset after its timestamp and has been sent one grain after its transmit time, so it waits output delay − read offset; validation allows at most 5 grains of that in groups with video (one more in transmission, two spare). The queue size does not depend on the read offset, so a live read-offset change needs no rebuild. A failed sender sets essence `error` / `egress_sender_failed` over the read-side state and is retried with a backoff (1 s → 30 s).
- Consequence: read offset 4 with the default output delay works; 120 ms with read offset 4 works again; 120 ms with read offset 0 is rejected by validation.

### 2026-10-08 — Egress audio per block on its own worker (1.0.8)
- Context: on the platform's ST 2110 loop test (1080p50, four audio essences at 1 ms, one source a fabrics mirror with a read offset) the TX audio essences sent ~850–900 packets/s instead of 1000, the same on all four, fewer with more active sources; the receiver wrote 41.5–44 k samples/s. One worker per group read every essence once per grain period, video first, after the period end plus the group's largest read offset, and waited per audio block up to the period deadline (`T(i) + output delay − 1 ms`). With the 1.0.5 default output delay (one grain + read offset + 2 ms) that leaves 1–2 ms between reading a period and the transmit time of its first block; `st30p` with `DROP_WHEN_LATE` drops a block its transport picks up one block period (1 ms) after its pacing time, so the first blocks of every period were lost behind the video conversion and the other essences' reads. The worker also called MTL's session stats, which spin on a lock MTL's scheduler holds (lab, worker and scheduler on one CPU: worker at 82 % CPU, audio 160 packets/s), and acquired audio frames with a 1 ms wait per block. The `notify_frame_late` callback reached MTL's transport sessions with the pipeline's context as argument (MTL bug).
- Decision: a second worker per egress group owns the audio readers and senders and wakes once per block (half a block after the block boundary): every block is handed to MTL when its data is due (block end + the essence's own read offset) or, still missing at one block + 1 ms before its transmit time, with silence; reads are non-blocking (`mxlFlowReaderGetSamplesNonBlocking`), frames are taken without waiting (`st30p` without `BLOCK_GET`), blocks whose transmit time passed are skipped and counted late. Audio readers are not in the sync group. MTL stats are read by `snapshot()` (status API, metrics) under a session mutex; the workers create and free sessions under it. `notify_frame_late` is not registered; late drops come from `stat_frames_dropped`.
- Consequence: an on-time block reaches MTL about output delay − read offset − 1 ms ahead (38 ms at 50p without a read offset), independent of video and of the other essences; a source later than its read offset costs only its own blocks' lead, and silence only when it misses the give-up time. One more real-time thread per egress group with audio (~1000 wakeups/s, 1–5 % of a core on the lab). The spec's "all readers in one sync group" (§5.7) is narrowed to video/ANC.

### 2026-10-11 — MTL session statistics on one stats thread (1.0.14)
- Context: 1.0.8 took the TX statistics off the egress workers, but every ingest worker still called `st20p/st30p/st40p_rx_get_session_stats` every 250 ms on its real-time thread. VERIFIED: OpenVisualCloud/Media-Transport-Library@v26.09 `lib/src/st2110/st_rx_video_session.c:4622` — the call takes the session's `rte_spinlock` that the scheduler holds in `rvs_pkt_rx_tasklet_handler` (`:3516`, `try_get`) for a whole tasklet pass, so the caller spins for the rest of that pass, or as long as the scheduler is preempted holding it. On the platform an RX gateway has 1080p50 2022-7 video and up to 16 audio receivers. Lab before the fix (kernel backend over veth, 1080p25 + 14 audio receivers, 2022-7; FIFO hogs 2 ms/20 ms on the RX lcores, busy hogs on the RX app CPUs, 5 ms/20 ms on the TX app CPU): the RX video worker spent 1–5 ms in some iterations (p99.9), about one per second above 100 µs; with the workers on the lcores' CPUs (no `app_cpus`) it stalled for more than 100 ms, the scheduler starved and every video frame was incomplete.
- Decision: `GroupManager` runs one stats thread (normal priority, no pinning of its own; it inherits the control side's CPUs) that reads the statistics of every RX and TX session every 250 ms under the manager's lock (which serialises it with session changes on the control thread; the egress `_sessionMutex` still covers the TX sessions its workers create and free) and keeps them for `snapshot()`. Ingest workers only count; the status API and `/metrics` no longer call MTL (1.0.8–1.0.13 read the TX statistics on every request), so the number of MTL calls no longer depends on how many clients poll. New histogram `mxl_st2110_gateway_ingest_worker_loop_seconds` (busy time per worker iteration, outside the wait for the next frame) to see such stalls.
- Consequence: lab after the fix, same loads: RX video worker p99.9 ≤ 50 µs, nothing above 100 µs; with the workers on the lcores' CPUs all video frames complete and no audio block dropped (before: 0 complete, 630–835 incomplete, 460–480 dropped audio blocks per 20 s). TX audio 1000 packets/s with 0, 1, 3, 4 sources before and after. Session counters in the status API and `/metrics` are up to 250 ms old. The stats thread holds an MTL session lock only for a `memcpy`; MTL's scheduler skips (`try_get`) a session whose lock is taken, so a stats thread preempted at that moment delays that one session — rare (4 short reads per session and second) and not seen in the lab runs.

### 2026-10-12 — Egress sync group on a private MXL instance; MXL `release/v1.1` at `218ddaa` (1.0.15)
- Context: 1.0.15 moves MXL from `v1.1.0` to `release/v1.1` at `218ddaa`, the revision of the other media functions (writer fix `b8ec4bb6`, reader check `d66dcf3c`). The first CI run crashed in `pipeline: egress audio sends one block per packet time…` (SIGSEGV after ~15 s, while the test stopped its egress group). Lab, debug build: about 1 crash in 60–240 runs, with `218ddaa` and with `v1.1.0`, so the update did not cause it. Stack: audio worker `EgressGroup::runAudio` → `detach` → `mxlReleaseFlowReader` → `Instance::releaseReader` → `FlowSynchronizationGroup::removeReader`, after the grain worker had released its sync group. VERIFIED: dmf-mxl/mxl@218ddaa `lib/internal/src/Instance.cpp:145-165` — releasing a reader's last reference calls `removeReader` on every sync group of that instance (under the instance mutex); `:439-455` — `createFlowSynchronizationGroup`/`releaseFlowSynchronizationGroup` change that list without the mutex; `FlowSynchronizationGroup.cpp` has no lock. The grain worker's group lived on the domain's shared instance, so every reader release on another thread (the group's audio worker, another egress group's grain worker) could walk a group that was being released, re-ordered or changed. A tight loop (one thread creates and releases sync groups, another opens and releases a reader of the same instance) crashes within a second on `v1.1.0` and `218ddaa`.
- Decision: `mxlbridge::SyncGroup` opens its own `mxlInstance` on the group's domain path and creates the sync group there. That instance has no readers or writers, so no `releaseReader` ever walks the group; the group is touched only by its grain worker. Readers of any instance can be added (VERIFIED earlier, `flow.cpp:702-730`); the worker already removes a reader from the group before it releases it. No change in MXL.
- Consequence: one more MXL instance per egress group: an inotify watcher thread (epoll, idle) and three file descriptors. They count against the host's per-user inotify instance limit (default 128). The audio pacing test ran 359 times in the lab without a crash after the fix. Lab bench (kernel backend, 1080p25 + 14 audio essences, 4 sources, 20 s): TX audio 1000.1 packets/s on all 14 with no missing block, RX video 493 complete / 0 incomplete / 0 dropped, 14 RX audio essences running with none dropped, RX worker p99.9 ≤ 25 µs — the same as 1.0.14. The MXL race remains for other MXL users that share an instance between threads; worth an upstream issue (sync group list without the instance mutex).

### 2026-10-16 — Grain size checks; exact field order; bff is not truly supported (1.0.18)
- Context: MXL `218ddaa` stores an interlaced flow as one field per grain; nothing ties a flow's grain size to its `flow_def.json`. Egress copied `grainBytes()` out of each grain and ingest let MTL write `grainBytes()` into each opened grain without looking at `grainSize`. `compareVideo` only told interlaced from progressive. The mxl-multiviewer specification requires of writers that grain 2k is the first field of frame k.
- Decision: egress checks every video grain's `grainSize` before reading it (replacement data, `error` / `grain_too_small`); ingest checks every opened grain on the lcore with one compare and cancels a short one (`mxlFlowWriterCancelGrain` only resets the writer's index, `PosixDiscreteFlowWriter.cpp:131-135`). Both count `mxl_st2110_gateway_mxl_grains_short_total`. `compareVideo` compares `interlace_mode` exactly. `interlaced_bff` stays allowed in the configuration (owner's call).
- Consequence: bff essences are not truly supported. Egress sends grain 2k (the first field in time, the bottom lines for bff) with the ST 2110-20 F bit 0, which a 1080i receiver takes as the top field, so the picture is one line off; ST 2110-20 has no bff signalling for 1080i. Not changed: with MTL v26.09 user pacing (`st_tx_video_session.c:710-713`) a first field always goes on an even field slot, so an output delay of an odd number of fields shifts every video field by one slot against audio and ANC; on the owner's list.

### 2026-10-16 — Interlaced field parity: ingest F bit, whole-frame output delay, pair repeat (1.0.19)
- Context: the shared convention of the MXL media functions (owner, 2026-10-16, MXL `218ddaa`): an interlaced flow stores one field per grain, grain `2k` is the first field in time of TAI frame `k`, `2k + 1` the second; writers must put the first field on an even index because readers cannot detect a violation; ANC of an interlaced video runs at the field rate with the same index as its video field. The interlace audit of 2026-10-16 found three gaps here: ingest ignored the F bit (`meta.secondField`), so a sender more than half a field off the TAI frame grid wrote first fields on odd indices, and a sender stamping both fields alike lost every second field (`index ≤ last`); an egress output delay of an odd number of fields (the default with a read offset of 2 fields at 1080i50 is 62 ms ≈ 3 fields) put F = 0 on odd field slots for the next MXL ingest and made MTL user pacing send each field one slot late; `missing_data: repeat` sent one field in both F slots.
- Decision: ingest compares the index parity with the F bit on the lcore and, if they differ, moves the field one index later (`timing::fieldIndex`, guarded, see below; forward keeps indices monotonic; no lock, no allocation; the worker counts `mxl_st2110_gateway_rx_field_parity_corrected_total` and logs `field_parity_corrected` at most every 10 s). ANC with field bits gets the same shift, ANC without them (F = `0b00`) keeps its index. Interlaced egress groups use a whole number of frames as output delay: the default is rounded up, an explicit value is counted in fields rounded to the nearest (like MXL and MTL) and an odd count is a validation error (exit 78 at start; the message names the nearest valid values). `repeat` keeps the last whole frame (`2k`, `2k + 1`) and sends the field of matching parity. ANC was already declared and indexed at the field rate (`AncFormat::grainRate()`, `ancFlowDef`, ingest index, MXL Receiver caps), as the convention now requires; no change. `interlaced_bff` stays allowed (owner's call).
- Consequence: a source with an RTP offset is correct in MXL but about one field later than its timestamps; the metric shows such senders. Without a guard a non-compliant sender that never sets F = 1 would lose every second field (both fields map to the even index, the second is rejected as `index ≤ last`), a regression against 1.0.18. Hence the guard (`timing::FieldParity`, review of PR #28): a saturating `uint8` counts the fields since the last F = 1 (255 at the start of an RX session); the shift applies only while it is ≤ 4. Such a sender keeps its timestamps' indices as before and is logged once per session (`field_bit_missing`, after 50 fields). The first field of a session comes before any F = 1 and is not corrected. VERIFIED (MTL v26.09 `st_rx_video_session.c:1170-1173,1634-1639,1335-1342`): MTL keys RX frames by RTP timestamp, so a second field with the same timestamp as its completed first field is dropped by MTL as redundant before the gateway sees it; the same-timestamp handling therefore only helps backends that deliver both fields (the mock does). An interlaced egress group whose explicit `output_delay_ns` is an odd number of fields no longer starts; one with an even number that is not exact is used as exactly that many fields (e.g. 82 ms → 80 ms at 1080i50). Progressive groups are unchanged.

### 2026-10-22 — Bottom field first is refused (1.0.20)
- Context: 1.0.18 and 1.0.19 kept `interlaced_bff` allowed (owner's call) although it is not truly supported (entry of 2026-10-16 above): egress sends grain `2k`, for bff the bottom lines, with the ST 2110-20 F bit 0, which a 1080i receiver takes as the top field, so the picture is one line off; ST 2110-20 has no bff signalling for 1080i.
- Decision (owner, 2026-10-22): refuse bff. The configuration validation rejects `interlace: interlaced_bff` on video and ANC essences of ingest and egress groups ("interlaced_bff (bottom field first) is not supported; use interlaced_tff"); hence no flow, SDP or NMOS caps of the gateway (Senders, Flows, MXL and RTP Receiver caps) carries bff. An MXL flow whose `flow_def.json` says `interlaced_bff` is refused on egress with its own reason (`error` / `bff_unsupported`, log `flow_bff_unsupported`; retried like a mismatch), by the IS-05 staging check (400, "interlace_mode interlaced_bff (bottom field first) is not supported"), and as a re-used ingest flow (`flow_def_mismatch`). The UI no longer offers bff. The schema enum is unchanged (no schema version bump), as for the odd output delay in 1.0.19.
- Consequence: breaking for this case only: a configuration with a bff essence no longer starts (exit 78). tff and progressive are unchanged.

### 2026-10-23 — One MXL data file per flow and instance (1.0.20)
- Context: audit of all MXL readers. Readers used one `mxlInstance` per domain (`InstanceRegistry`). MXL `218ddaa` caches one reader per flow id and instance and only adds a reference on a further open (`Instance.cpp:121-143`); the reader is dropped when its last reference goes. When a writer deleted and re-created a flow, each egress essence got `MXL_ERR_FLOW_INVALID`, released its reader and opened it again at once. With two egress groups on the same flow, the first to re-open got the reader still held by the other, mapped on the deleted files, and failed again; the two could keep handing the stale reader to each other. Same cause and fix as mxl-srt-gateway 1.4.3 and mxl-audio-mixer 1.4.1.
- Decision: every reader stats the flow's `data` file (device, inode; MXL itself compares the inode, `PosixDiscreteFlowReader.cpp:244-255`) before it opens, and `InstanceRegistry::claimFlow` hands it an instance of the domain that reads this file of the flow already, else one that does not read the flow, else a new instance. So an instance never serves two files of one flow, and a new open never gets a reader of a deleted file. The claim is held by the reader and released after its MXL reader; an extra instance goes with its last reader. Not a fresh instance per open (the other repos' choice): each `mxlInstance` costs an inotify instance and a watcher thread, counted against the per-user `fs.inotify.max_user_instances` (default 128) that all containers of uid 1000 on a host share, and a gateway can have well over 100 egress essences. Writers and the sync groups' private instances are unchanged.
- Consequence: normally one instance per domain; one more when a re-created flow is opened while its old file is still read. The extra instance stays as long as readers opened in it (it is then the readers' instance, the old one is free for the next re-open) and closes with its last reader, so a domain has as many instances as files of one flow were read at the same time, usually two at most. If the further instance cannot be created (inotify instances exhausted), the reader returns an error instead of throwing (review of PR #30: an exception from `mxlCreateInstance` would have reached a worker thread uncaught, `std::terminate`): egress `error` / `instance_unavailable`, retried. A reader whose flow is re-created between the stat and the open records the older file; at worst a later reader opens one more instance. Tests: two egress groups on one flow, a reader that still holds the old flow (the other group in the race) and a writer that re-creates it three times: both groups resume and no `(deleted)` mapping stays in `/proc/self/maps` (without the fix the groups never resume); a reader-level test shows the stale reader with a plain instance and none through the registry.

### 2026-11-10 — NMOS API versions of the ST 2110 node selectable

- **Context:** a controller (VideoIPath) speaks only IS-05 v1.0. The gateway offered IS-04 v1.3 and IS-05 v1.1, v1.2 on both nodes, fixed in `src/nmos/node.cpp`. nmos-cpp supports IS-04 v1.0–v1.3 and IS-05 v1.0–v1.2.
- **Decision:** `node.is04_versions` / `node.is05_versions` (`MXLGW_NODE_IS04_VERSIONS` / `MXLGW_NODE_IS05_VERSIONS`), defaults as before, apply to the ST 2110 node only. The MXL node keeps IS-04 v1.3 / IS-05 v1.1, v1.2, because nmos-cpp lists MXL Senders/Receivers only from IS-04 v1.3 (`node_resources.cpp` l.552-557) and IS-05 v1.2 (`connection_api.cpp` l.91): a shared list without them would hide every MXL resource. A static registry is used at the highest configured IS-04 version (`registry_version`), so the node never registers at a version its own Node API does not offer.
- **Consequence:** the ST 2110 node can offer IS-05 v1.0 alone. The names keep the requested `node.*` form although only the ST 2110 node uses them; a separate MXL node list can follow if it is ever needed.

### 2026-12-03 — `builtin_phc2sys`: the gateway marks the host clock synchronised

Context: MTL's phc2sys steps `CLOCK_REALTIME` with `clock_settime` at start; the kernel then sets `STA_UNSYNC` and maxerror 16 s (`ntp_clear`) and MTL never clears them, so `adjtimex` reported `TIME_ERROR` on hosts that were within 0.2 µs of PTP. linuxptp `phc2sys` clears them on every update (`clockadj.c` `sysclk_set_sync`).
Decision: done in the gateway, not as an MTL patch: the housekeeping thread (every 2 s) reads `phc2sys_locked` from the status API (patch 0001) and calls `clock_adjtime(CLOCK_REALTIME)` with only `ADJ_STATUS | ADJ_MAXERROR | ADJ_ESTERROR` (`src/ops/sysclk_sync.cpp`). No MTL rebuild, testable with a fake `clock_adjtime`, and the MTL servo is untouched.
Consequence: maxerror reaches about 1 ms between writes (the kernel adds 500 µs per second) instead of 0.5 ms with linuxptp's 1 s updates. A step by MTL sets `STA_UNSYNC` for at most 2 s. At shutdown and on lock loss the clock is marked unsynchronised again.

### 2026-12-27 — Readiness needs one registration, not a registration at every moment

Context: `/readyz` was 503 whenever a node with a configured registry was not registered (2026-10-03). One registry failure then took every gateway out of service (no web access behind a readiness-gated proxy) while its media went on.
Decision: a node must have been registered once since the start. After that a lost registry is the warning `nmos_registration_lost` / `st2110_nmos_registration_lost` and `"nmos_registered": false` in the body; the status stays 200. `"nmos_registered"` is only in the body when a registry is configured, and is true only when every node with a registry is registered. `mxl_st2110_gateway_nmos_registered` is unchanged.
Consequence: a probe that needs "registered now" reads the body or the metric, not the status code.

### 2026-12-27 — Missing flows are retried at least every 2 s (was 5 s)

Context: §5.8 and C4 said backoff 500 ms → 5 s. Measured on the mock backend: a source that was removed and came back with the same flow id was read again 4.0–4.6 s after its writer started, because the retry had reached 5 s. Other media functions resume within about 3 s.
Decision: the backoff cap is 2 s. Measured after the change: 0.2–0.9 s (same test). One open attempt of a missing flow is a `stat` and a short log line, so the load of the faster retry is small.
Consequence: SPECIFICATION C4, §5.8 and §17.1 changed from 5 s to 2 s. `mxl_st2110_gateway_mxl_flow_not_found_total` rises up to 2.5 times faster while a flow is missing.

### 2026-12-27 — Unknown UDP streams: counted by an MTL patch (0013)

Context: packets for a media port that no receiver takes go to MTL's system queue; MTL only logs the first packet of each such stream at INFO, which the gateway shows at debug level. A flood of them was invisible. MTL has no API for it.
Decision: patch 0013 adds one counter per port in MTL's detection path and `mtl_cni_unmatched_udp()`. The gateway exports it as `mxl_st2110_gateway_nic_rx_unknown_stream_packets_total{port}` and logs `rx_unknown_stream` (warning, at most once per minute per port) while it rises. Without the patch (`MTL_HAS_CNI_UNMATCHED_UDP` undefined) the metric stays 0.
Consequence: one more MTL patch to carry. Tested on an E810 in December 2026: the counter follows the rate of an unknown stream.

### 2026-12-29 — Domain id mismatch ends the start
- Context: an output directory whose `domain_def.json` has another id than the configured one may belong to another function. The gateway used it with an error in the log, so two functions could write and clean up one domain.
- Decision: exit 78 (`domain_id_mismatch`) before anything is written. An id that only comes from `node.seed` is a default nobody asked for; there the file still wins (entry of 2026-10-03).
- Consequence: an installation with a wrong `MXL_OUTPUT_DOMAIN_ID` that started before now stops with a clear reason.

### 2026-12-29 — A switched-off MXL Sender removes its flow
- Context: IS-05 `master_enable` false must stop the writing. Before, a media thread took part in the switch, null ids showed as null in `/active`, and a disabled group forgot the choice.
- Decision: the control thread creates and releases writers, outside the lock of the media path. It waits at most 200 ms for a grain MTL still fills, then removes the flow directory itself; MXL releases the memory when the frame ends. `null` for the ids means "auto". The state of the senders of a disabled group is kept.
- Consequence: the other senders lose nothing. Known limits: MXL creates and deletes flows under one lock per instance, so an egress receiver of the same domain that attaches at that moment waits for it (reading goes on). If the ST 2110 signal stopped in the middle of a frame, a sender that is switched on again gets its flow when the signal returns.

### 2026-12-29 — Late partial frames are not delivered
- Context: with ST 2022-7 and loss on both legs MTL hands an incomplete frame over behind its complete successor. An MTL patch could deliver the frames in time order, so that readers get the partial picture.
- Decision: no. The gateway does not write such a frame; the reader sees an invalid grain (`validSlices` 0). Exactly one grain behind the last written one is this case, everything else behind it counts as a write error, also a second frame with the same timestamp.
- Consequence: no media timing changed. One case still counts as a write error: an incomplete frame followed by a frame that was lost completely.

### 2026-12-29 — Timing and real-time state are visible
- Context: a wrong kernel TAI offset and refused real-time priorities were silent or only a preflight warning.
- Decision: `timing_trusted` compares the kernel's offset with 37 s, a constant in `src/ops/preflight.hpp`; a new leap second needs a release. The gateway starts anyway.
- Consequence: an alert on `mxl_st2110_gateway_timing_trusted == 0` is safe; with `builtin_phc2sys` it is 0 until MTL set the offset.

### 2026-12-29 — A label used twice is a warning
- Context: a duplicate group or essence label refused the whole configuration (exit 78), although ids, not labels, identify everything.
- Decision: warning `duplicate_label` in the log, `/readyz` and the UI.
- Consequence: a gateway before this version refuses such a configuration file.

### 2027-01-02 — Request bodies are limited in front of the routers; the gateway routes answer without nmos-cpp's finally handler
- Context: a limit for request bodies has to sit in front of the handlers of cpprestsdk 2.10.19. nmos-cpp's finally handler adds `Access-Control-Allow-Origin: *` to every answer.
- Decision: a first handler on every listener (`limitRequestBodies`) counts the body (1 MiB) and hands it on when it is complete, without waiting on a thread. A refused body ends the connection. The gateway routes reply themselves, so only `/x-nmos` keeps CORS.
- Consequence: the limit applies to the NMOS APIs too. A browser that opens an `/api` address shows plain JSON.

## Dependencies

| Dependency | Why | License |
|---|---|---|
| nlohmann/json (Ubuntu `nlohmann-json3-dev`) | JSON everywhere outside nmos-cpp; ordered JSON keeps the user's key order in `gateway.json` | MIT |
| OpenSSL libcrypto | SHA-1 for UUIDv5 (§7.3), SHA-256 ETags | Apache-2.0 |
| doctest 2.4.12 (vendored `third_party/doctest`) | unit tests, as mxl-decklink | MIT |
| Vue 3, Vite, `@vitejs/plugin-vue`, `vite-plugin-singlefile`, Vitest (dev, `web/`) | admin UI built into one embedded HTML file (§11.1) | MIT |
| `@vue/test-utils`, `happy-dom` (dev, `web/`) | component tests of the UI (banners, group create/edit/delete) without a browser (Phase 7) | MIT |
| Python `jsonschema`, `PyYAML` (CI/tooling only) | `tools/validate_configs.py` | MIT |
| clang compiler-rt (deps image) | libFuzzer + sanitizers for `tests/fuzz` | Apache-2.0 WITH LLVM-exception |

All other dependencies are the pinned ones of §2 (MTL, DPDK, MXL, nmos-cpp and their transitive dependencies). See `THIRD_PARTY_NOTICES.md`.

## Open questions

| Id | Question | Conservative choice taken |
|---|---|---|
| O-1 | Q14: should a malformed SDP also be a 400 (it is a client error) instead of nmos-cpp's 500? | 500 kept (nmos-cpp behaviour); format mismatch is 400 |
| O-2 | §15.2: does `CAP_IPC_LOCK` alone lift `RLIMIT_MEMLOCK` enough for vfio DMA pinning on the target containerd, or does the runtime need a memlock ulimit? (**VERIFY** on the cluster) | Resolved 2026-10-06 on the platform's E810 hosts: with `CAP_IPC_LOCK` and a memlock limit of 8 MiB MTL started on vfio-pci. The entrypoint now warns only without `CAP_IPC_LOCK` |
| O-3 | §12.1 names (`mxl_st2110_gateway_*_ns`) are a public interface, but Phase 6 asks that `/metrics` "passes `promtool check metrics`", whose lint rejects abbreviated units. Rename to base units (`_seconds`) before v1.0? | Names kept as specified; `check-metrics.sh` tolerates only that finding |
| O-4 | `docs/acceptance.md` §19 items 3–6, 10–12 and 14 need the E810 hosts, a grandmaster and the operator's controller (Q12: manual) | Templates in `docs/acceptance.md` / `docs/performance.md` |
| O-5 | §7.2 gives Senders and Receivers of an essence the same group-hint role, which IS-04-01 rejects. Which role naming does the owner prefer for Receivers? | Resolved 2026-10-03 by the two NMOS nodes: each device holds either the Receiver or the Sender of an essence, so both use `<group>:<Role> <n>` |
| O-6 | Should the ST 2110 node register with the MXL node's registry when no ST 2110 registry is configured? | No: it runs peer to peer unless `node.st2110.registry` is set (the platform forbids ST 2110 resources in the MXL registry) |
| O-7 | G5 says "default the first non-loopback IPv4"; on Kubernetes nodes the first interface is often a CNI bridge | Default-route interface first, then the first non-loopback, non-link-local address |
| O-8 | Is a domain id mismatch (G2 "log an error") fatal? | Yes for a configured id since 2026-12-29 (exit 78); not for the id derived from the seed |
| O-9 | Should `MXL_CLEANUP_ON_EXIT` also apply to `/api/restart` and import restarts? | No: only SIGTERM/SIGINT |
| O-10 | Can DPDK run as uid 1000 (VFIO device ownership from the security context, memlock without `CAP_IPC_LOCK`)? Untested without hardware | Examples run the gateway as `0:1000` |
| O-11 | Should `_ns` metric names move to base units before the v1.0 contract (O-3)? | Kept; a rename would be a 2.0 change |
