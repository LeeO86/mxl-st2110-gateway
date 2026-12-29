#!/usr/bin/env bash
# IS-05 master_enable of the MXL Senders (SPECIFICATION.md §7.4), on the mock backend.
#
#   tests/integration/sender-switch.sh mxlgw:dev
#
# The test itself is sender_switch.py; its options are described there.
source "$(dirname "$0")/lib.sh"

IMAGE="${1:?usage: sender-switch.sh <image>}"
need docker python3

python3 -B "$(dirname "$0")/sender_switch.py" "$IMAGE" || fail "sender_switch.py"
pass "MXL Senders are switched off and on without a loss for the others"
