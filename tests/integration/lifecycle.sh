#!/usr/bin/env bash
# Platform lifecycle (platform guideline G1-G12, SPECIFICATION.md §7.1, §10, §14.4): no hardware, no hugepages.
#
#   tests/integration/lifecycle.sh mxlgw:dev
#
# A gateway on the mock backend, configured only through the platform's standard environment variables,
# as uid 1000 without D-Bus/Avahi: start -> registered with a (mock) static registry -> ready; ids from
# NMOS_SEED; IP literals and NMOS_TAGS in the registry; only MXL resources in the MXL registry, the ST 2110
# node on its own port; a second instance on other ports; a taken port exits 75; an active MXL Receiver
# survives a restart; SIGTERM -> exit 143 within SHUTDOWN_TIMEOUT_S, every resource deleted from the
# registry and the own output domain removed (MXL_CLEANUP_ON_EXIT=true), a sibling domain untouched.
source "$(dirname "$0")/lib.sh"

IMAGE="${1:?usage: lifecycle.sh <image>}"
need docker curl python3 ip
WORK="$(mktemp -d /tmp/mxlgw-lifecycle.XXXXXX)"
on_exit "as_root rm -rf '$WORK'"
NMOS_PORT=18200
ST2110_PORT=$((NMOS_PORT + 1))
REG_PORT=18210
BASE="http://127.0.0.1:$NMOS_PORT"
REG="http://127.0.0.1:$REG_PORT"
SEED="prod1-gw"
GW="$IT_PREFIX-lifecycle"

# ---- image: uid 1000 and OCI labels (G11)
user=$(docker image inspect -f '{{.Config.User}}' "$IMAGE")
[[ "$user" == "1000:1000" ]] || fail "image user is '$user', expected 1000:1000"
labels=$(docker image inspect -f '{{json .Config.Labels}}' "$IMAGE")
python3 - "$labels" <<'PY' || fail "image labels: $labels"
import json, re, sys
l = json.loads(sys.argv[1])
assert re.fullmatch(r"[0-9a-f]{40}", l.get("io.dmf.mxl.revision", "")), "io.dmf.mxl.revision"
assert l.get("org.opencontainers.image.source", "").startswith("https://github.com/"), "source"
assert l.get("org.opencontainers.image.licenses") == "MIT AND LicenseRef-Intel-ice-DDP", "licenses"
assert "org.opencontainers.image.revision" in l, "revision"
PY
pass "image runs as 1000:1000 with the OCI and io.dmf.mxl.revision labels"
docker run --rm --network none --entrypoint sh "$IMAGE" -c 'cd /usr/share/doc/mxl-st2110-gateway && test -s ubuntu-packages.txt &&
    texts=$(sed -n "s/.*| .\(licenses\/[^ ]*txt\). |$/\1/p" THIRD_PARTY_LICENSES.md) && test -n "$texts" && ls -l $texts' >/dev/null || fail "licence list or a licence text is missing"
pass "licence list and texts are in the image"

# ---- mock registry
python3 "$(dirname "$0")/mock_registry.py" --port "$REG_PORT" &
REG_PID=$!
on_exit "kill $REG_PID"
wait_until 10 "mock registry" http_ok "$REG/x-nmos/registration/v1.3"

# ---- MXL root with another function's domain next to ours
make_mxl_root "$WORK/mxl" 256m
mkdir -p "$WORK/mxl/other-function"
echo '{"id": "b2b2b2b2-0000-4000-8000-00000000b002", "label": "other", "description": "", "tags": {}}' >"$WORK/mxl/other-function/domain_def.json"

config() { # groups only: identity, ports, registry and domain come from the environment
    cat <<'EOF'
{
  "schema_version": 1,
  "nic": {"backend": "mock", "port_pairs": [{"name": "media", "primary": {"name": "media-p", "ip": "10.1.1.21", "netmask": "255.255.255.0"}}]},
  "ptp": {"mode": "external", "require_lock": false},
  "groups": [
    {"label": "CAM 1", "direction": "ingest", "domain": "main",
     "video": [{"label": "CAM 1 V", "width": 1920, "height": 1080, "rate": "50/1", "defaults": {"legs": [{"multicast": "239.1.1.1", "port": 20000}]}}],
     "audio": [{"label": "CAM 1 A", "channels": 2, "defaults": {"legs": [{"multicast": "239.1.1.2", "port": 20000}]}}],
     "anc": [{"label": "CAM 1 ANC", "defaults": {"legs": [{"multicast": "239.1.1.3", "port": 20000}]}}]},
    {"label": "PGM", "direction": "egress", "domain": "main",
     "video": [{"label": "PGM V", "width": 1920, "height": 1080, "rate": "50/1", "defaults": {"legs": [{"multicast": "239.10.0.1", "port": 20000}]}}]}
  ]
}
EOF
}
mkdir -p "$WORK/config" "$WORK/config2"
config >"$WORK/config/gateway.json"
config >"$WORK/config2/gateway.json"
chmod 0777 "$WORK/config" "$WORK/config2" # the image user (uid 1000) writes gateway.json and state/

TAGS='{"urn:x-platform:production":["prod1"],"urn:x-platform:function":["gw"]}'
run_gateway() { # <name> <config dir> <nmos port> <output domain> [extra docker args...]
    local name="$1" cfg="$2" port="$3" domain="$4"
    shift 4
    docker rm -f "$name" >/dev/null 2>&1 || true
    docker run -d --name "$name" --network host \
        -v "$cfg":/config -v "$WORK/mxl":/Volumes/mxl \
        -e NMOS_PORT="$port" \
        -e MXL_DOMAIN_SCAN_PATH=/Volumes/mxl \
        -e MXL_OUTPUT_DOMAIN_DIR="/Volumes/mxl/$domain" \
        -e SHUTDOWN_TIMEOUT_S=10 \
        "$@" "$IMAGE" >/dev/null
    IT_CONTAINERS+=("$name")
}
run_gateway "$GW" "$WORK/config" "$NMOS_PORT" "$SEED" \
    -e NMOS_SEED="$SEED" -e NMOS_LABEL="PROD1 GW" -e NMOS_TAGS="$TAGS" \
    -e NMOS_REGISTRY_ADDRESS=127.0.0.1 -e NMOS_REGISTRY_PORT="$REG_PORT" -e NMOS_DNS_SD=false \
    -e MXL_CLEANUP_ON_EXIT=true
IT_METRICS+=("lifecycle $BASE")

# ---- start -> registered -> ready (G4, G7)
wait_until 30 "/livez" http_ok "$BASE/livez"
wait_until 30 "/readyz 200 (registered with the static registry)" http_ok "$BASE/readyz"
pass "ready: registered with the static registry, no DNS-SD"

ids=$(python3 - "$SEED" <<'PY'
import sys, uuid
ns = uuid.uuid5(uuid.NAMESPACE_URL, "urn:x-mxl-st2110-gateway:seed:" + sys.argv[1])
print(uuid.uuid5(ns, "node"), uuid.uuid5(ns, "st2110-node"), uuid.uuid5(ns, "mxl-domain:main"))
PY
)
read -r NODE_ID ST2110_ID DOMAIN_ID <<<"$ids"
HOST_IP=$(ip -4 route get 1.1.1.1 | sed -n 's/.* src \([0-9.]*\).*/\1/p')
log "expected node $NODE_ID, ST 2110 node $ST2110_ID, domain $DOMAIN_ID, host address $HOST_IP"

# ---- the registry sees the MXL node only, with seed ids, IP literals and the tags (G3, G4, G5)
python3 - "$REG" "$NODE_ID" "$HOST_IP" "$NMOS_PORT" <<'PY' || fail "registry content"
import json, sys, urllib.request
reg, node_id, host_ip, port = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
q = lambda t: json.load(urllib.request.urlopen(f"{reg}/x-nmos/query/v1.3/{t}"))
nodes = q("nodes")
assert [n["id"] for n in nodes] == [node_id], f"nodes {[n['id'] for n in nodes]}"
n = nodes[0]
assert n["label"] == "PROD1 GW", n["label"]
assert n["href"] == f"http://{host_ip}:{port}/", n["href"]
hosts = {e["host"] for e in n["api"]["endpoints"]}
assert hosts == {host_ip}, hosts
assert n["tags"]["urn:x-platform:production"] == ["prod1"], n["tags"]
devices = q("devices")
assert len(devices) == 1 and devices[0]["node_id"] == node_id and devices[0]["tags"]["urn:x-platform:function"] == ["gw"], devices
assert devices[0]["label"].startswith("PROD1 GW"), devices[0]["label"]
for kind in ("senders", "receivers"):
    items = q(kind)
    assert items and all(i["transport"] == "urn:x-nmos:transport:mxl" for i in items), f"{kind}: {[i['transport'] for i in items]}"
    for i in items:
        assert i["tags"]["urn:x-nmos:tag:grouphint/v1.0"][0].split(":")[1] in ("Video 1", "Audio 1", "Data 1"), i["tags"]
PY
pass "MXL registry: node $NODE_ID (seed), IP-literal href and endpoints, NMOS_TAGS, MXL Senders/Receivers only"

# ---- the ST 2110 node on its own port, not registered (§7.1)
[[ "$(json "http://127.0.0.1:$ST2110_PORT/x-nmos/node/v1.3/self" 'j["id"]')" == "$ST2110_ID" ]] || fail "ST 2110 node id"
[[ "$(json "http://127.0.0.1:$ST2110_PORT/x-nmos/node/v1.3/self" 'j["href"]')" == "http://$HOST_IP:$ST2110_PORT/" ]] || fail "ST 2110 node href"
transports=$(json "http://127.0.0.1:$ST2110_PORT/x-nmos/node/v1.3/senders" 'sorted({s["transport"] for s in j})')
[[ "$transports" == '["urn:x-nmos:transport:rtp"]' ]] || fail "ST 2110 node senders: $transports"
[[ "$(json "$BASE/api/nmos" 'j["st2110"]["registered"]')" == "False" ]] || fail "ST 2110 node reports a registration"
pass "ST 2110 node $ST2110_ID on :$ST2110_PORT with the RTP Senders/Receivers, not in the MXL registry"

# ---- seed-derived output domain, metrics prefix, /api/v1, no D-Bus (G2, G3, G7, G10)
[[ "$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["id"])' "$WORK/mxl/$SEED/domain_def.json")" == "$DOMAIN_ID" ]] ||
    fail "output domain id is not the seed-derived one"
[[ "$(metric "$BASE" 'mxl_st2110_gateway_nmos_registered{node="mxl"}')" == "1" ]] || fail "mxl_st2110_gateway_nmos_registered{node=\"mxl\"}"
[[ "$(metric "$BASE" 'mxl_st2110_gateway_nmos_registered{node="st2110"}')" == "0" ]] || fail "mxl_st2110_gateway_nmos_registered{node=\"st2110\"}"
[[ "$(json "$BASE/api/v1/status" 'j["node"]["id"]')" == "$NODE_ID" ]] || fail "/api/v1/status"
curl -fsS "$BASE/api/v1/config/export" | python3 -c 'import json,sys; j=json.load(sys.stdin); assert "seed" not in j["node"] if "node" in j else True' ||
    fail "environment values leaked into the exported file"
# Grep a saved copy: `docker logs | grep -q` fails under pipefail when grep exits early (SIGPIPE, 141).
docker logs "$GW" >"$WORK/gateway.log" 2>&1
if grep -qi "DNSService\|avahi\|dbus" "$WORK/gateway.log"; then
    fail "DNS-SD/D-Bus activity although NMOS_DNS_SD=false"
fi
pass "seed-derived output domain $DOMAIN_ID, metric prefix, /api/v1, no D-Bus/Avahi"

# ---- two instances on one host; a taken port exits 75 (G6)
run_gateway "$GW-2" "$WORK/config2" 18202 "$SEED-2" -e NMOS_SEED="$SEED-2"
wait_until 30 "second instance /readyz" http_ok "http://127.0.0.1:18202/readyz"
docker rm -f "$GW-2" >/dev/null
IT_CONTAINERS+=("$GW-3")
set +e
timeout 60 docker run --rm --name "$GW-3" --network host -v "$WORK/config2":/config -v "$WORK/mxl":/Volumes/mxl -e NMOS_PORT="$NMOS_PORT" \
    -e MXL_OUTPUT_DOMAIN_DIR="/Volumes/mxl/$SEED-3" "$IMAGE" >"$WORK/port-taken.log" 2>&1
rc=$?
set -e
[[ $rc -eq 75 ]] || { cat "$WORK/port-taken.log" >&2; fail "a taken port exited with $rc, expected 75"; }
pass "second instance on :18202 ready; a taken port exits 75"

# ---- an active MXL Receiver survives a restart (G9 SHOULD)
FLOW=00000000-0000-4000-8000-0000000000f1
SENDER=00000000-0000-4000-8000-0000000000f2
rid=$(nmos_id "$BASE" receivers "PGM V")
patch_staged "$BASE" receivers "$rid" "{\"sender_id\": \"$SENDER\", \"master_enable\": true, \"activation\": {\"mode\": \"activate_immediate\"},
  \"transport_params\": [{\"mxl_domain_id\": \"$DOMAIN_ID\", \"mxl_flow_id\": \"$FLOW\"}]}"
# the PATCH is logged with the client's address (nmos_request)
wait_until 10 "nmos_request logged with the client address" \
    bash -c "docker logs '$GW' 2>&1 | grep '\"event\":\"nmos_request\"' | grep '$rid/staged' | grep -q '\"client\":\"[0-9a-f.:]'"
docker restart -t 15 "$GW" >/dev/null
wait_until 30 "/readyz after the restart" http_ok "$BASE/readyz"
active=$(json "$BASE/x-nmos/connection/v1.2/single/receivers/$rid/active" '[j["master_enable"], j["transport_params"][0]["mxl_flow_id"], j["sender_id"]]')
[[ "$active" == "[true, \"$FLOW\", \"$SENDER\"]" ]] || fail "MXL Receiver /active after the restart: $active"
sid=$(nmos_id "$BASE" senders "CAM 1 V")
[[ "$(json "$BASE/x-nmos/connection/v1.2/single/senders/$sid/active" 'j["transport_params"][0]["mxl_domain_id"]')" == "$DOMAIN_ID" ]] ||
    fail "MXL Sender does not report the active mxl_domain_id"
pass "MXL Receiver connection restored after a restart; MXL Sender reports mxl_domain_id"

# ---- restored RTP Receivers keep the payload type of their SDP (1.0.19): MTL drops every other one.
# The configured payload types are 96 (video), 97 (audio) and 100 (ANC); the senders' SDPs say otherwise.
ST2110="http://127.0.0.1:$ST2110_PORT"
sdp_body() { # <label> <payload type>: an activation with the sender's SDP for that CAM 1 essence
    python3 - "$1" "$2" <<'PY'
import json, sys
label, pt = sys.argv[1], sys.argv[2]
media = {
    "CAM 1 V": ("video", "239.1.1.1", [f"a=rtpmap:{pt} raw/90000",
        f"a=fmtp:{pt} sampling=YCbCr-4:2:2; width=1920; height=1080; exactframerate=50; depth=10; TCS=SDR; colorimetry=BT709; PM=2110GPM; SSN=ST2110-20:2017; TP=2110TPN; "]),
    "CAM 1 A": ("audio", "239.1.1.2", [f"a=rtpmap:{pt} L24/48000/2", "a=ptime:1"]),
    "CAM 1 ANC": ("video", "239.1.1.3", [f"a=rtpmap:{pt} smpte291/90000", f"a=fmtp:{pt} VPID_Code=133; exactframerate=50"]),
}[label]
sdp = "\r\n".join(["v=0", "o=- 1443716955 1443716955 IN IP4 10.1.1.50", f"s={label}", "t=0 0",
    f"m={media[0]} 20000 RTP/AVP {pt}", f"c=IN IP4 {media[1]}/64", f"a=source-filter: incl IN IP4 {media[1]} 10.1.1.50", *media[2],
    "a=ts-refclk:ptp=IEEE1588-2008:08-00-11-FF-FE-21-E1-B0:127", "a=mediaclk:direct=0", ""])
print(json.dumps({"master_enable": True, "activation": {"mode": "activate_immediate"},
                  "transport_file": {"type": "application/sdp", "data": sdp}}))
PY
}
rx_started_with() { # <since> <essence> <payload type>: ingest_receiver_started logged with that payload type
    docker logs --since "$1" "$GW" 2>&1 | python3 -c '
import json, sys
essence, pt = sys.argv[1], int(sys.argv[2])
for line in sys.stdin:
    try:
        e = json.loads(line)
    except ValueError:
        continue
    if e.get("event") == "ingest_receiver_started" and e.get("essence") == essence and e.get("payload_type") == pt:
        sys.exit(0)
sys.exit(1)' "$2" "$3"
}
declare -A SDP_PT=(["CAM 1 V"]=98 ["CAM 1 A"]=98 ["CAM 1 ANC"]=101)
since=$(date -u +%Y-%m-%dT%H:%M:%SZ)
for label in "CAM 1 V" "CAM 1 A" "CAM 1 ANC"; do
    patch_staged "$ST2110" receivers "$(nmos_id "$ST2110" receivers "$label")" "$(sdp_body "$label" "${SDP_PT[$label]}")"
    wait_until 10 "$label receiver started with payload type ${SDP_PT[$label]}" rx_started_with "$since" "$label" "${SDP_PT[$label]}"
done
saved_sdp_has() { # <receiver id> <payload type>: the saved /active carries an SDP with that payload type
    as_root python3 -c '
import json, sys
a = json.load(open(sys.argv[1]))["resources"][sys.argv[2]]["active"]
sys.exit(0 if "a=rtpmap:" + sys.argv[3] + " " in ((a.get("transport_file") or {}).get("data") or "") else 1)' \
        "$WORK/config/state/connections.json" "$1" "$2"
}
for label in "CAM 1 V" "CAM 1 A" "CAM 1 ANC"; do
    wait_until 10 "$label activation saved" saved_sdp_has "$(nmos_id "$ST2110" receivers "$label")" "${SDP_PT[$label]}"
done
since=$(date -u +%Y-%m-%dT%H:%M:%SZ)
docker restart -t 15 "$GW" >/dev/null
wait_until 30 "/readyz after the restart" http_ok "$BASE/readyz"
for label in "CAM 1 V" "CAM 1 A" "CAM 1 ANC"; do
    wait_until 15 "restored $label receiver started with payload type ${SDP_PT[$label]}" rx_started_with "$since" "$label" "${SDP_PT[$label]}"
    rid_rtp=$(nmos_id "$ST2110" receivers "$label")
    [[ "$(json "$ST2110/x-nmos/connection/v1.2/single/receivers/$rid_rtp/active" 'j["transport_file"]["data"] is not None and j["master_enable"]')" == "True" ]] ||
        fail "$label: /active after the restart has no SDP or is disabled"
done
pass "restored RTP Receivers (video, audio, ANC) keep their SDP's payload type after a restart"

# ---- an activation without an SDP (transport_file data null) restores as before: the configured payload type
rid_v=$(nmos_id "$ST2110" receivers "CAM 1 V")
patch_staged "$ST2110" receivers "$rid_v" '{"master_enable": true, "activation": {"mode": "activate_immediate"},
  "transport_file": {"data": null, "type": null}, "transport_params": [{"multicast_ip": "239.1.1.1", "destination_port": 20000}]}'
saved_without_sdp() {
    as_root python3 -c '
import json, sys
a = json.load(open(sys.argv[1]))["resources"][sys.argv[2]]["active"]
sys.exit(0 if a.get("master_enable") and not (a.get("transport_file") or {}).get("data") else 1)' "$WORK/config/state/connections.json" "$1"
}
wait_until 10 "CAM 1 V activation without SDP saved" saved_without_sdp "$rid_v"
since=$(date -u +%Y-%m-%dT%H:%M:%SZ)
docker restart -t 15 "$GW" >/dev/null
wait_until 30 "/readyz after the restart" http_ok "$BASE/readyz"
wait_until 15 "restored CAM 1 V receiver started with the configured payload type 96" rx_started_with "$since" "CAM 1 V" 96
[[ "$(json "$ST2110/x-nmos/connection/v1.2/single/receivers/$rid_v/active" 'j["transport_file"].get("data") is None and j["master_enable"]')" == "True" ]] ||
    fail "CAM 1 V: /active after the restart is not the SDP-less activation"
pass "an RTP Receiver activated without an SDP restores with the configured payload type"

# ---- a saved route that no longer fits comes up disabled with the reason; a disable is always accepted
# A 720p flow of another function: its flow_def.json does not fit the 1080p receiver.
OTHER_DOMAIN=b2b2b2b2-0000-4000-8000-00000000b002
AFLOW=00000000-0000-4000-8000-0000000000f3
mkdir -p "$WORK/mxl/other-function/$AFLOW.mxl-flow"
cat >"$WORK/mxl/other-function/$AFLOW.mxl-flow/flow_def.json" <<EOF
{"id": "$AFLOW", "format": "urn:x-nmos:format:video", "media_type": "video/v210", "frame_width": 1280, "frame_height": 720,
 "grain_rate": {"numerator": 50, "denominator": 1}, "interlace_mode": "progressive", "label": "720p", "description": "", "tags": {}, "parents": []}
EOF
code=$(curl -sS --max-time 10 -o /dev/null -w '%{http_code}' -X PATCH -H 'Content-Type: application/json' \
    "$BASE/x-nmos/connection/v1.2/single/receivers/$rid/staged" \
    -d "{\"master_enable\": true, \"activation\": {\"mode\": \"activate_immediate\"}, \"transport_params\": [{\"mxl_domain_id\": \"$OTHER_DOMAIN\", \"mxl_flow_id\": \"$AFLOW\"}]}")
[[ "$code" == "400" ]] || fail "a 1080p MXL Receiver accepted a 720p flow ($code)"
# A route saved by an earlier version that did not check the format: written into the state while stopped.
docker stop -t 15 "$GW" >/dev/null
as_root python3 - "$WORK/config/state/connections.json" "$rid" "$OTHER_DOMAIN" "$AFLOW" <<'PY'
import json, sys
path, rid, domain, flow = sys.argv[1:]
doc = json.load(open(path))
active = doc["resources"][rid]["active"]
active["master_enable"] = True
active["transport_params"][0].update({"mxl_domain_id": domain, "mxl_flow_id": flow})
json.dump(doc, open(path, "w"))
PY
docker start "$GW" >/dev/null
wait_until 30 "/readyz after the restart with a stale route" http_ok "$BASE/readyz"
restore_rejected() { [[ "$(essence_field "$BASE" "PGM V" reason)" == restore_rejected:* ]]; }
wait_until 15 "essence reason restore_rejected" restore_rejected
[[ "$(json "$BASE/x-nmos/connection/v1.2/single/receivers/$rid/active" 'j["master_enable"]')" == "False" ]] ||
    fail "the stale route came up enabled"
# The log line can follow the status by a moment (stdout is flushed separately): wait for it.
restored_logged() { docker logs "$GW" 2>&1 | grep -q '"event":"restored_activation_disabled"'; }
wait_until 10 "restored_activation_disabled logged" restored_logged
# The staged flow still does not fit; switching the receiver off must be accepted anyway.
patch_staged "$BASE" receivers "$rid" '{"master_enable": false, "activation": {"mode": "activate_immediate"}}'
pass "a stale saved route comes up disabled with restore_rejected; a disable is accepted"

# ---- a group edit with a format change: IS-04 and IS-05 agree afterwards, for every Sender and Receiver
python3 - "$BASE" "http://127.0.0.1:$ST2110_PORT" "$WORK/mxl/$SEED" <<'PY' || fail "IS-04 / IS-05 after a group edit"
import json, os, sys, time, urllib.request
base, st2110, domain = sys.argv[1:4]
def get(url): return json.load(urllib.request.urlopen(url, timeout=5))
group = next(g for g in get(f"{base}/api/v1/config")["file"]["groups"] if g["label"] == "CAM 1")
group["video"][0]["rate"] = "25/1"
req = urllib.request.Request(f"{base}/api/v1/groups/{group['uid']}", json.dumps(group).encode(), {"Content-Type": "application/json"}, method="PUT")
urllib.request.urlopen(req, timeout=10)
time.sleep(2)
for node in (base, st2110):
    for kind, other in (("senders", "receiver_id"), ("receivers", "sender_id")):
        for r in get(f"{node}/x-nmos/node/v1.3/{kind}"):
            active = get(f"{node}/x-nmos/connection/v1.2/single/{kind}/{r['id']}/active")
            assert r["subscription"]["active"] == active["master_enable"], f"{kind} {r['label']}: IS-04 {r['subscription']}, IS-05 master_enable {active['master_enable']}"
            # IS-04 names the other end only while the connection is enabled
            want = active[other] if active["master_enable"] else None
            assert r["subscription"][other] == want, f"{kind} {r['label']}: IS-04 {r['subscription']}, IS-05 {other} {active[other]}"
sender = next(s for s in get(f"{base}/x-nmos/node/v1.3/senders") if s["label"] == "CAM 1 V")
flow = next(f for f in get(f"{base}/x-nmos/node/v1.3/flows") if f["id"] == sender["flow_id"])
assert flow["grain_rate"] == {"numerator": 25, "denominator": 1}, flow["grain_rate"]
params = get(f"{base}/x-nmos/connection/v1.2/single/senders/{sender['id']}/active")["transport_params"][0]
assert params["mxl_flow_id"] == sender["flow_id"], (params, sender["flow_id"])
on_disk = json.load(open(os.path.join(domain, sender["flow_id"] + ".mxl-flow", "flow_def.json")))
assert on_disk["grain_rate"] == {"numerator": 25, "denominator": 1}, on_disk["grain_rate"]
PY
pass "group edit 50p -> 25p: IS-04 subscription = IS-05 /active everywhere; flow, IS-05 flow id and the flow on disk agree"

# ---- the registry fails and comes back empty: /readyz stays 200 and says so, the node registers again
kill "$REG_PID"
registered() { [[ "$(json "$BASE/readyz" 'j["nmos_registered"]')" == "$1" ]]; }
wait_until 30 "/readyz nmos_registered false without the registry" registered False
http_ok "$BASE/readyz" || fail "/readyz is not 200 after the registry was lost: $(curl -s "$BASE/readyz")"
[[ "$(json "$BASE/readyz" '"nmos_registration_lost" in j["warnings"]')" == "True" ]] || fail "no nmos_registration_lost warning"
[[ "$(metric "$BASE" 'mxl_st2110_gateway_nmos_registered{node="mxl"}')" == "0" ]] || fail "nmos_registered metric is not 0"
python3 "$(dirname "$0")/mock_registry.py" --port "$REG_PORT" &
REG_PID=$!
on_exit "kill $REG_PID"
wait_until 30 "/readyz nmos_registered true with the new registry" registered True
[[ "$(json "$REG/x-nmos/query/v1.3/nodes" '[n["id"] for n in j]')" == "[\"$NODE_ID\"]" ]] || fail "the node is not in the new registry"
pass "registry lost: /readyz stays 200 with nmos_registered false; registered again with an empty registry"

# ---- SIGTERM: exit 143 within SHUTDOWN_TIMEOUT_S, deregistered, own domain removed (G8)
[[ -d "$WORK/mxl/$SEED" ]] || fail "output domain missing before the stop"
mark=$(python3 -c 'import time; print(time.time())')
start=$SECONDS
docker stop -t 15 "$GW" >/dev/null
elapsed=$((SECONDS - start))
rc=$(docker inspect -f '{{.State.ExitCode}}' "$GW")
[[ "$rc" == "143" ]] || fail "exit code $rc after SIGTERM, expected 143"
((elapsed <= 11)) || fail "shutdown took ${elapsed}s (SHUTDOWN_TIMEOUT_S=10)"
python3 - "$REG" "$mark" "$NODE_ID" <<'PY' || fail "registry after SIGTERM"
import json, sys, urllib.request
reg, mark, node_id = sys.argv[1], float(sys.argv[2]), sys.argv[3]
for t in ("nodes", "devices", "sources", "flows", "senders", "receivers"):
    left = json.load(urllib.request.urlopen(f"{reg}/x-nmos/query/v1.3/{t}"))
    assert not left, f"{t} still registered: {[r['id'] for r in left]}"
log = [r for r in json.load(urllib.request.urlopen(f"{reg}/_log")) if r["t"] >= mark and r["method"] == "DELETE"]
assert any(r.get("type") == "node" and r.get("id") == node_id for r in log), "no DELETE of the node"
assert log[-1].get("type") == "node", f"the node is not deleted last: {log[-1]}"
print(f"{len(log)} DELETEs", file=sys.stderr)
PY
[[ ! -e "$WORK/mxl/$SEED" ]] || fail "own output domain not removed (MXL_CLEANUP_ON_EXIT=true)"
[[ -s "$WORK/mxl/other-function/domain_def.json" ]] || fail "another function's domain was touched"
docker logs "$GW" >"$WORK/gateway.log" 2>&1
grep -q '"event":"nmos_deregistered"' "$WORK/gateway.log" || fail "no nmos_deregistered log event"
! grep -q '"event":"mxl_domain_cleanup_skipped"' "$WORK/gateway.log" || fail "the removed domain was cleaned up a second time"
pass "SIGTERM: exit 143 in ${elapsed}s, every resource DELETEd (node last), own domain removed, sibling domain kept"
pass "lifecycle"
