#!/usr/bin/env python3
"""IS-05 master_enable of the MXL Senders, on the mock backend (no hardware, no hugepages).

usage: sender_switch.py <image> | --local <directory with mxl-st2110-gateway and tools/>

Pattern writers -> egress group -> mock network -> ingest group. Senders of the ingest group are switched off and
on: the flow on the disk, IS-05, IS-04, the status API and the metric must agree, and the other senders must not
lose a grain. Also: null and foreign ids, a disabled group, a scheduled "off", a new format, a restart, a kill.
SENDER_SWITCH_UHD=1 uses 2160p50 for the sender that is switched. The test files are left in the work directory.
"""

import glob
import json
import os
import re
import signal
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

LOCAL = sys.argv[2] if sys.argv[1] == "--local" else None
IMAGE = None if LOCAL else sys.argv[1]
PORT = int(os.environ.get("SENDER_SWITCH_PORT", "18230"))
UHD = os.environ.get("SENDER_SWITCH_UHD") == "1"
WIDTH, HEIGHT = (3840, 2160) if UHD else (1920, 1080)
HISTORY = os.environ.get("SENDER_SWITCH_HISTORY_NS", "1000000000")
work = tempfile.mkdtemp(prefix="mxlgw-switch-", dir=os.environ.get("SENDER_SWITCH_ROOT", "/dev/shm"))
root, config, domain = work + "/mxl", work + "/config", work + "/mxl/gw"
SRC = "aaaaaaaa-0000-4000-8000-000000000001"
FLOW = {n: f"aaaaaaaa-0000-4000-8000-00000000001{i}" for i, n in enumerate(("V1", "V2", "A", "ANC"))}
UID = {n: f"bbbbbbbb-0000-4000-8000-0000000000{i:02d}" for i, n in enumerate(
    ("SRC", "SRC V1", "SRC V2", "SRC A", "SRC ANC", "CAM", "CAM V1", "CAM V2", "CAM A", "CAM ANC"))}
failed, running, containers = [], [], []


def http(path, method="GET", body=None, port=PORT, headers=None):
    request = urllib.request.Request(f"http://127.0.0.1:{port}{path}", method=method, headers={"Content-Type": "application/json", **(headers or {})},
                                     data=None if body is None else json.dumps(body).encode())
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=15) as reply:
            return reply.status, reply.read().decode()
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode()
    except OSError:
        return 0, ""


def get(path):
    return json.loads(http(path)[1])


def wait_for(check, seconds, step=0.05):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        try:
            if check():
                return True
        except (ValueError, KeyError, StopIteration):
            pass
        time.sleep(step)
    return False


def expect(what, ok, detail=""):
    print(("ok      " if ok else "FAILED  ") + what + ("" if ok else f": {detail}"), flush=True)
    if not ok:
        failed.append(what)


class Process:
    """A program of the image, as a local process or as a container with the same paths."""

    def __init__(self, name, command, env=None):
        self.log = f"{work}/{name}.log"
        env = env or {}
        out = open(self.log, "ab")
        self.container = None
        if LOCAL:
            path = LOCAL + ("/" if command[0] == "mxl-st2110-gateway" else "/tools/") + command[0]
            self.process = subprocess.Popen([path, *command[1:]], env={**os.environ, **env}, stdout=out, stderr=out)
        else:
            self.container = f"mxlgw-it-switch-{name}-{len(containers)}"
            containers.append(self.container)
            args = [a for k, v in env.items() for a in ("-e", f"{k}={v}")]
            self.process = subprocess.Popen(["docker", "run", "--name", self.container, "--network", "host", "--user", f"{os.getuid()}:{os.getgid()}",
                                             "--cap-drop", "ALL", "--security-opt", "no-new-privileges", "-v", f"{work}:{work}", *args, IMAGE,
                                             *([] if command[0] == "mxl-st2110-gateway" else command)], stdout=out, stderr=out)
        running.append(self)

    def kill(self, number):
        if self.container:
            subprocess.run(["docker", "kill", "-s", str(int(number)), self.container], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
        else:
            self.process.send_signal(number)

    def wait(self, seconds=30):
        return self.process.wait(seconds)

    def stop(self, number=signal.SIGTERM):
        if self.process.poll() is None:
            self.kill(number)
            self.wait()
        return self.process.returncode


def gateway(**env):
    base = {"MXLGW_CONFIG": config + "/gateway.json", "NMOS_PORT": str(PORT), "NMOS_HOST_ADDRESS": "192.0.2.10", "NMOS_DNS_SD": "false",
            "MXL_DOMAIN_SCAN_PATH": root, "MXL_OUTPUT_DOMAIN_DIR": domain, "MXL_OUTPUT_DOMAIN_HISTORY_DURATION_NS": HISTORY,
            "NMOS_SEED": "sender-switch"}
    return Process("gateway", ["mxl-st2110-gateway"], {**base, **env})


def ready():
    return wait_for(lambda: http("/readyz")[0] == 200, 40, 0.2)


def video(name, address, big=False):
    return {"uid": UID[name], "label": name, "width": WIDTH if big else 1920, "height": HEIGHT if big else 1080, "rate": "50/1",
            "defaults": {"legs": [{"multicast": address, "port": 20000}]}}


def groups():
    def group(name, direction):
        audio = {"uid": UID[name + " A"], "label": name + " A", "channels": 2, "defaults": {"legs": [{"multicast": "233.252.0.3", "port": 20000}]}}
        anc = {"uid": UID[name + " ANC"], "label": name + " ANC", "defaults": {"legs": [{"multicast": "233.252.0.4", "port": 20000}]}}
        return {"uid": UID[name], "label": name, "direction": direction, "domain": "main",
                "video": [video(name + " V1", "233.252.0.1"), video(name + " V2", "233.252.0.2", True)], "audio": [audio], "anc": [anc]}
    return [group("SRC", "egress"), group("CAM", "ingest")]


def resource(kind, label):
    return next(item for item in get(f"/x-nmos/node/v1.3/{kind}") if item["label"] == label)


def staged_path(kind, label, api="v1.2"):
    return f"/x-nmos/connection/{api}/single/{kind}/{resource(kind, label)['id']}/staged"


def endpoint(label, name):
    return get(staged_path("senders", label)[:-len("staged")] + name)


def patch(kind, label, body):
    return http(staged_path(kind, label), "PATCH", body)


def switch(label, on, **leg):
    body = {"master_enable": on, "activation": {"mode": "activate_immediate"}}
    if leg:
        body["transport_params"] = [leg]
    return patch("senders", label, body)[0]


def essence(label):
    return next(e for g in get("/api/status")["groups"] for e in g["essences"] if e["label"] == label)


def metric(name, label):
    for line in http("/metrics")[1].splitlines():
        if line.startswith(name + "{") and f'essence="{label}"' in line:
            return float(line.split()[-1])
    return None


def flow_dir(label):
    return f"{domain}/{resource('senders', label)['flow_id']}.mxl-flow"


def written(label):
    e = essence(label)
    return e["grains_written"] + e["samples_written"]


def agree(when, label, on):
    """The disk, IS-05 /active and /staged, IS-04, status API and metric say the same."""
    wait_for(lambda: os.path.isdir(flow_dir(label)) == on and essence(label)["sender_active"] == on, 3)
    active, staged, sender = endpoint(label, "active"), endpoint(label, "staged"), resource("senders", label)
    seen = {"disk": os.path.isdir(flow_dir(label)), "active": active["master_enable"], "staged": staged["master_enable"],
            "IS-04": sender["subscription"]["active"], "status": essence(label).get("sender_enabled"),
            "metric": metric("mxl_st2110_gateway_sender_enabled", label) == 1}
    expect(f"{when}: {label} is {'on' if on else 'off'} everywhere", all(v is on for v in seen.values()), seen)
    params = active["transport_params"][0]
    with open(domain + "/domain_def.json") as text:
        ids = {"mxl_domain_id": json.load(text)["id"], "mxl_flow_id": sender["flow_id"]}
    expect(f"{when}: /active names the own ids", params == ids, f"{params} != {ids}")


def switched_on(when, label):
    before = written(label)
    start = time.monotonic()
    code = switch(label, True)
    ok = wait_for(lambda: written(label) > before, 5, 0.01)
    took = time.monotonic() - start
    expect(f"{when}: first grain within 1 s", code == 200 and ok and took < 1, f"{code}, {took:.2f} s")
    print(f"        ({took * 1000:.0f} ms)")


def verify(name, seconds, *flows):
    return Process(name, ["mxl-verify", "--domain", domain, "--duration-ms", str(int(seconds * 1000)), *flows])


def group_update(change):
    """PUT /api/groups/<CAM> with `change` applied to its configuration."""
    group = next(g for g in get("/api/config")["file"]["groups"] if g["uid"] == UID["CAM"])
    change(group)
    return http(f"/api/groups/{UID['CAM']}", "PUT", group)


def main():
    os.makedirs(root + "/src")
    os.makedirs(config)
    with open(root + "/src/domain_def.json", "w") as text:
        json.dump({"id": SRC, "label": "src", "description": "", "tags": {}}, text)
    with open(config + "/gateway.json", "w") as text:
        json.dump({"schema_version": 1, "node": {"label": "SWITCH"}, "ptp": {"mode": "external", "require_lock": False}, "groups": groups(),
                   "nic": {"backend": "mock", "port_pairs": [{"name": "media", "primary": {"name": "media-p", "ip": "192.0.2.21", "netmask": "255.255.255.0"}}]}},
                  text)
    writers = [Process("writer-1", ["mxl-pattern-writer", "--domain", root + "/src", "--video-flow", FLOW["V1"], "--audio-flow", FLOW["A"], "--anc-flow",
                                    FLOW["ANC"]]),
               Process("writer-2", ["mxl-pattern-writer", "--domain", root + "/src", "--video-flow", FLOW["V2"], "--width", str(WIDTH), "--height", str(HEIGHT)])]
    gw = gateway()
    expect("ready", ready())
    for name, flow in FLOW.items():
        code, text = patch("receivers", "SRC " + name, {"master_enable": True, "activation": {"mode": "activate_immediate"},
                                                       "transport_params": [{"mxl_domain_id": SRC, "mxl_flow_id": flow}]})
        expect(f"SRC {name} routed", code == 200, text)
    cams = ("CAM V1", "CAM V2", "CAM A", "CAM ANC")
    expect("every sender writes", wait_for(lambda: all(essence(c)["state"] == "running" and written(c) > 0 for c in cams), 20), [essence(c)["state"] for c in cams])
    for c in cams:
        agree("start", c, True)

    # ---- off, on, the same twice; ids and resources stay
    flow = resource("senders", "CAM V2")["flow_id"]
    before = {kind: sorted(r["id"] for r in get(f"/x-nmos/node/v1.3/{kind}")) for kind in ("senders", "flows", "sources")}
    for again in ("off", "off again"):
        expect(f"{again}: 200", switch("CAM V2", False) == 200)
        agree(again, "CAM V2", False)
    expect("off: the other senders stay on", all(os.path.isdir(flow_dir(c)) for c in cams if c != "CAM V2"))
    expect("off: sender, flow and source stay in NMOS",
           before == {kind: sorted(r["id"] for r in get(f"/x-nmos/node/v1.3/{kind}")) for kind in before})
    expect("off: still ready", http("/readyz")[0] == 200, http("/readyz"))
    switched_on("on", "CAM V2")
    expect("on again: 200", switch("CAM V2", True) == 200)
    agree("on", "CAM V2", True)
    expect("on: the same flow id", resource("senders", "CAM V2")["flow_id"] == flow)
    with open(gw.log) as text:
        events = re.findall(r'"event":"(sender_(?:en|dis)abled)"[^\n]*', text.read())
    expect("one log line per change", events == ["sender_disabled", "sender_enabled"], events)
    with open(gw.log) as text:
        expect("the log names the client", re.search(r'"client":"127\.0\.0\.1"[^\n]*"event":"sender_disabled"|"event":"sender_disabled"[^\n]*"client":"127\.0\.0\.1"', text.read()))

    # ---- the other senders lose nothing while one is switched; two readers on the switched flow
    time.sleep(1)
    lost = {c: (essence(c)["frames"], essence(c)["write_errors"]) for c in cams if c != "CAM V2"}
    readers = [verify(f"reader-{i}", 4, "--video-flow", flow, "--width", str(WIDTH), "--height", str(HEIGHT)) for i in (1, 2)]
    others = verify("others", 9, "--video-flow", resource("senders", "CAM V1")["flow_id"], "--audio-flow", resource("senders", "CAM A")["flow_id"], "--anc-flow",
                    resource("senders", "CAM ANC")["flow_id"])
    time.sleep(1.5)
    for _ in range(5):
        switch("CAM V2", False)
        expect("flow gone with two readers attached", wait_for(lambda: not os.path.isdir(f"{domain}/{flow}.mxl-flow"), 1.5))
        time.sleep(0.2)
        switched_on("switched during reading", "CAM V2")
        time.sleep(0.2)
    others.wait(60)
    with open(others.log) as text:
        report = json.loads(text.read())
    expect("the other senders lost no grain and no sample", others.process.returncode == 0, json.dumps(report)[:1500])
    for c, (frames, errors) in lost.items():
        now = essence(c)
        expect(f"{c}: no dropped frame, no write error", (now["frames"]["dropped"], now["write_errors"]) == (frames["dropped"], errors), now)
    for r in readers:
        r.wait(60)
    fresh = verify("fresh", 2, "--video-flow", flow, "--width", str(WIDTH), "--height", str(HEIGHT))
    expect("a new reader of the switched flow sees a clean picture", fresh.wait(60) == 0, open(fresh.log).read()[-800:])

    # ---- one after the other: audio and ANC
    for c in ("CAM A", "CAM ANC"):
        switch(c, False)
        agree("off", c, False)
        switched_on("on", c)
        agree("on", c, True)

    # ---- ids: null and auto mean the own ones, everything else is refused and changes nothing
    own = endpoint("CAM V2", "active")["transport_params"]
    for value in (None, "auto"):
        expect(f"{value}: accepted, switches off", switch("CAM V2", False, mxl_domain_id=value, mxl_flow_id=value) == 200)
        agree(f"off with {value}", "CAM V2", False)
        expect(f"{value}: accepted, switches on", switch("CAM V2", True, mxl_domain_id=value, mxl_flow_id=value) == 200)
        agree(f"on with {value}", "CAM V2", True)
    switch("CAM V2", True, **own[0])
    foreign = "cccccccc-0000-4000-8000-000000000001"
    sender = resource("senders", "CAM V2")["id"]
    path = staged_path("senders", "CAM V2")
    for key in ("mxl_domain_id", "mxl_flow_id"):
        unchanged = endpoint("CAM V2", "staged"), endpoint("CAM V2", "active")
        legs = {"transport_params": [{key: foreign}]}
        activations = {"immediate": {"activation": {"mode": "activate_immediate"}}, "staged only": {},
                       "scheduled": {"activation": {"mode": "activate_scheduled_relative", "requested_time": "1:0"}}}
        for how, activation in activations.items():
            expect(f"foreign {key}, {how}: 400", http(path, "PATCH", {**legs, **activation})[0] == 400)
        code, text = http("/x-nmos/connection/v1.2/bulk/senders", "POST", [{"id": sender, "params": legs}])
        codes = [item.get("code") for item in json.loads(text)] if code == 200 else [code]
        expect(f"foreign {key}, bulk: 400", codes == [400], f"{code} {text}")
        code = http(path.replace("/single/", "//single/"), "PATCH", legs)[0]
        expect(f"foreign {key}, // in the path: refused", code in (400, 404), code)
        time.sleep(1.2)
        expect(f"foreign {key}: /staged and /active unchanged", unchanged == (endpoint("CAM V2", "staged"), endpoint("CAM V2", "active")),
               (unchanged, endpoint("CAM V2", "staged")))

    # ---- receivers: null is accepted, off and on
    leg = {"transport_params": [{"mxl_domain_id": None, "mxl_flow_id": None}], "activation": {"mode": "activate_immediate"}}
    for on in (True, False):
        expect(f"receiver with null ids, master_enable {on}: 200", patch("receivers", "SRC ANC", {"master_enable": on, **leg})[0] == 200)
    patch("receivers", "SRC ANC", {"master_enable": True, "activation": {"mode": "activate_immediate"},
                                  "transport_params": [{"mxl_domain_id": SRC, "mxl_flow_id": FLOW["ANC"]}]})

    # ---- bulk off names the client too; a group edit keeps IS-04 in step
    http("/x-nmos/connection/v1.2/bulk/senders", "POST", [{"id": sender, "params": {"master_enable": False, "activation": {"mode": "activate_immediate"}}}])
    agree("bulk off", "CAM V2", False)

    # ---- off, then the group is disabled and enabled
    expect("group disabled", group_update(lambda g: g.update(enabled=False))[0] == 200)
    expect("group enabled", group_update(lambda g: g.update(enabled=True))[0] == 200)
    agree("off, group off and on", "CAM V2", False)
    agree("off, group off and on", "CAM V1", True)
    switched_on("on after the group came back", "CAM V2")

    # ---- a scheduled "off" with the group disabled and enabled before it fires
    patch("senders", "CAM V2", {"master_enable": False, "activation": {"mode": "activate_scheduled_relative", "requested_time": "3:0"}})
    group_update(lambda g: g.update(enabled=False))
    group_update(lambda g: g.update(enabled=True))
    expect("scheduled off: still on before its time", endpoint("CAM V2", "active")["master_enable"] is True)
    wait_for(lambda: endpoint("CAM V2", "active")["master_enable"] is False, 6)
    agree("scheduled off after the group came back", "CAM V2", False)

    # ---- a new format while the sender is off: stays off, a new flow when it is switched on
    old = flow_dir("CAM V2")
    code, text = group_update(lambda g: g["video"][1].update(rate="25/1"))
    expect("new format", code == 200, text)
    agree("new format while off", "CAM V2", False)
    agree("new format while off", "CAM V1", True)
    expect("new format: another flow id", flow_dir("CAM V2") != old)
    expect("on with the new format", switch("CAM V2", True) == 200)
    agree("on with the new format", "CAM V2", True)
    expect("old flow gone", not os.path.isdir(old))
    group_update(lambda g: g["video"][1].update(rate="50/1"))
    agree("format back", "CAM V2", True)

    # ---- no signal: the sender stays on
    writers[1].stop()
    wait_for(lambda: essence("CAM V2")["state"] == "no_signal", 5)
    time.sleep(1)
    agree("no signal", "CAM V2", True)

    # ---- restart: off stays off
    switch("CAM V2", False)
    agree("before the restart", "CAM V2", False)
    expect("stopped", gw.stop() == 143)
    gw = gateway()
    expect("ready with a sender off", ready(), http("/readyz"))
    wait_for(lambda: endpoint("CAM V1", "active")["master_enable"], 5)
    agree("after the restart", "CAM V2", False)
    agree("after the restart", "CAM V1", True)

    # ---- killed while on, started with the sender off: the old flow must go
    switch("CAM V2", True)
    agree("before the kill", "CAM V2", True)
    left = flow_dir("CAM V2")
    gw.stop(signal.SIGKILL)
    expect("a killed gateway leaves its flow", os.path.isdir(left))
    state = config + "/state/connections.json"
    with open(state) as text:
        saved = json.load(text)
    saved["resources"][sender]["active"]["master_enable"] = False
    with open(state, "w") as text:
        json.dump(saved, text)
    gw = gateway()
    expect("ready after the kill", ready())
    agree("started off after a kill", "CAM V2", False)
    expect("the flow of the killed gateway is gone", not os.path.isdir(left))
    gw.stop()

    # ---- another domain id in the output directory: exit 78, nothing written
    files = sorted(glob.glob(domain + "/**", recursive=True)), open(domain + "/domain_def.json").read()
    gw = gateway(MXL_OUTPUT_DOMAIN_ID="dddddddd-0000-4000-8000-000000000001")
    expect("another domain id: exit 78", gw.wait() == 78, gw.process.returncode)
    expect("another domain id: nothing written", files == (sorted(glob.glob(domain + "/**", recursive=True)), open(domain + "/domain_def.json").read()))


try:
    main()
finally:
    for p in running:
        p.stop()  # SIGTERM: the pattern writers take their flows off the disk
    for c in containers:
        subprocess.run(["docker", "rm", c], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    print("test files left in " + work)
print(f"failed: {len(failed)}" if failed else "sender switch: ok")
sys.exit(1 if failed else 0)
