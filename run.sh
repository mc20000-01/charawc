#!/bin/sh
# Start charaWC from this build tree on a spare VT.
#
#   ./run.sh                 check the config, then launch on $TTY
#   ./run.sh -c other.lua    use another configuration file
#
# The configuration is checked before the VT switches, so a typo never leaves
# you on a blank console. Output goes to ~/.config/charawc/log/run.log.
set -eu

ROOT=$(cd -- "$(dirname -- "$0")" && pwd -P)
TTY=${TTY:-/dev/tty2}
# Logs live beside the configuration, not in the home directory.
LOGDIR=${XDG_CONFIG_HOME:-$HOME/.config}/charawc/log
LOG=$LOGDIR/run.log
mkdir -p -- "$LOGDIR"
# Keep the previous run for crash and restart diagnosis instead of truncating it.
[ -f "$LOG" ] && mv -f -- "$LOG" "$LOG.previous"
{
	printf '=== run.sh %s tty=%s' "$(date -Iseconds)" "$TTY"
	for arg in "$@"; do printf ' %s' "$arg"; done
	printf ' ===\n'
} > "$LOG"

# Rebuild first so run.sh always launches the latest sources.
if [ "${CHARAWC_NO_BUILD:-0}" != 1 ]; then
	if ! env -u PKG_CONFIG_PATH -u LD_LIBRARY_PATH "$ROOT/build.sh" >>"$LOG" 2>&1; then
		tail -n 40 "$LOG" >&2
		echo "run.sh: build failed; see $LOG" >&2
		exit 1
	fi
fi

CHARAWC=$ROOT/src/charawc/charawc
# charaWC launches charabar and charanotif by name, so the build tree goes
# on PATH. charanotif is built in its own directory, not beside charawc.
PATH=$ROOT/src/charawc:$ROOT/src/charabar:$ROOT/src/charanotif:$PATH
LD_LIBRARY_PATH=$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PATH LD_LIBRARY_PATH

if [ ! -x "$CHARAWC" ]; then
	echo "run.sh: $CHARAWC is missing; run ./build.sh first" >&2
	exit 1
fi
if ! command -v swc-launch >/dev/null; then
	echo "run.sh: swc-launch is not on PATH; see ./build.sh" >&2
	exit 1
fi

# Keep the usual home directory for charaWC and everything it starts.
cd "$HOME"

if ! "$CHARAWC" -C "$@" >>"$LOG" 2>&1; then
	cat "$LOG" >&2
	echo "run.sh: configuration check failed; the VT was not switched." >&2
	exit 1
fi
cat "$LOG"

# The pipe into tee would otherwise hide the exit status behind tee's own,
# so set -e never fired and run.sh reported success for a session that never
# started.
status_file=$(mktemp)
trap 'rm -f -- "$status_file"' EXIT INT TERM
{
	launch_status=0
	swc-launch -t "$TTY" -- "$CHARAWC" "$@" 2>&1 || launch_status=$?
	echo "$launch_status" >"$status_file"
} |
	tee -a "$LOG"
status=$(cat -- "$status_file" 2>/dev/null || echo 1)
[ -n "$status" ] || status=1
printf '%s run.sh: charaWC exited with status %s\n' "$(date -Iseconds)" "$status" >> "$LOG"
if [ "$status" -ne 0 ]; then
	echo "run.sh: charaWC exited with status $status; see $LOG" >&2
fi
exit "$status"
