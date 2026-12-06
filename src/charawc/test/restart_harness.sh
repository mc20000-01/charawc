#!/bin/sh
# Run the restart harness against a snapshot taken from the running charaWC.
#
#   src/charawc/test/restart_harness.sh
#
# The snapshot is removed afterwards. Nothing is restarted and no recorded
# process is started: the harness rewrites the process IDs to dead ones before
# exercising relaunch.
set -eu

ROOT=$(cd -- "$(dirname -- "$0")/../../.." && pwd -P)
CHARACTL=$ROOT/src/charawc/charactl
HARNESS=$ROOT/src/charawc/test/session_test

PID=$(pgrep -x charawc | head -n1 || true)
if [ -z "$PID" ]; then
	echo "restart_harness: charaWC is not running" >&2
	exit 1
fi
if [ ! -x "$HARNESS" ]; then
	echo "restart_harness: run 'make test' in src/charawc first" >&2
	exit 1
fi

STATE=${XDG_RUNTIME_DIR:-/tmp}/charawc-restart-harness-$$.state
trap 'rm -f -- "$STATE" "$STATE.dead"' EXIT

"$CHARACTL" snapshot "$STATE" "$PID"
"$HARNESS" "$STATE"
