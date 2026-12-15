#!/bin/sh
# Update the charaWC build tree and restart the running session.
#
#   ./update.sh            update, rebuild, reinstall, restart charaWC
#   ./update.sh --nr       update only, skip the restart
#
# Upstream force-pushes main, so a plain pull can report divergent branches.
# Rebase the local commits (including these theme/restart changes) onto the
# fetched branch instead of resetting them away.

set -eu

ROOT=$(cd -- "$(dirname -- "$0")" && pwd -P)
cd "$ROOT"

CONFIG_DIR=${XDG_CONFIG_HOME:-$HOME/.config}/charawc
LOGDIR=$CONFIG_DIR/log
LOG=$LOGDIR/update.log
mkdir -p -- "$LOGDIR"

say() {
	msg="update.sh: $*"
	printf '%s %s\n' "$(date -Iseconds)" "$msg" >> "$LOG"
	printf '%s\n' "$msg"
}

run_logged() {
	status_file=$(mktemp) || {
		say "couldn't create a temporary file" >&2
		return 1
	}
	{ "$@" 2>&1; printf '%s\n' "$?" > "$status_file"; } | tee -a "$LOG"
	status=$(cat -- "$status_file" 2>/dev/null || echo 1)
	rm -f -- "$status_file"
	[ -n "$status" ] || status=1
	return "$status"
}

# Find the running charaWC and the TTY it's on so run.sh can relaunch onto
# the same VT it was already using.
say "starting (root: $ROOT, args: ${*:-none})"
say "previous commit: $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"

RESTART=1
[ "${1:-}" = "--nr" ] && RESTART=0

say "fetching main"
if ! run_logged git fetch origin main; then
	say "fetching origin/main failed" >&2
	exit 1
fi
if ! run_logged git checkout main; then
	say "checking out main failed" >&2
	exit 1
fi
if ! run_logged git rebase origin/main; then
	say "rebasing onto origin/main failed; local commits were left in place" >&2
	git rebase --abort >/dev/null 2>&1 || true
	exit 1
fi
say "now at commit $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"

say "updating submodules"
if ! run_logged git submodule sync --recursive ||
   ! run_logged git submodule update --init --recursive --force; then
	say "updating submodules failed" >&2
	exit 1
fi

say "building"
if ! run_logged ./build.sh; then
	say "build.sh failed. It hides meson's real error (>/dev/null)," >&2
	say "so rerun the failing step directly to see it, e.g.:" >&2
	say "cd src/neuswc && meson setup --reconfigure build --prefix=\"$ROOT/prefix\" --buildtype=release" >&2
	exit 1
fi

say "installing"
if ! run_logged ./install.sh; then
	say "install.sh failed" >&2
	exit 1
fi

if [ "$RESTART" -eq 0 ]; then
	say "update only: restart skipped (--nr)"
	exit 0
fi

PID=$(pgrep -x charawc | head -n1 || true)
if [ -z "$PID" ]; then
	say "charawc is not running; nothing to restart"
	exit 0
fi

# The compositor may have been started from a login shell that does not have
# its runtime variables. Read what it knows from /proc before falling back.
comp_env() {
	tr '\0' '\n' < "/proc/$PID/environ" 2>/dev/null |
		sed -n "s/^$1=//p" | head -n1
}
RUNTIME=$(comp_env XDG_RUNTIME_DIR)
[ -n "$RUNTIME" ] || RUNTIME=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
X11_DISPLAY=$(comp_env DISPLAY)
X11_XAUTHORITY=$(comp_env XAUTHORITY)

if [ ! -x "$ROOT/src/charawc/charactl" ]; then
	say "charactl is missing; not killing the running session" >&2
	exit 1
fi

# charaWC creates the socket after exec, so it may be missing from
# /proc/$PID/environ. Find the compositor's control socket directly.
SOCKET=""
COMP_WAYLAND=$(comp_env WAYLAND_DISPLAY)
if [ -n "$COMP_WAYLAND" ] && [ -S "$RUNTIME/charawc-$COMP_WAYLAND.sock" ]; then
	SOCKET=$RUNTIME/charawc-$COMP_WAYLAND.sock
fi
if [ -z "$SOCKET" ]; then
	SOCKET=$(ls -t "$RUNTIME"/charawc-*.sock 2>/dev/null | head -n1 || true)
	case ${SOCKET:-} in
		"$RUNTIME"/charawc-*.sock) [ -S "$SOCKET" ] || SOCKET="" ;;
		*) SOCKET="" ;;
	esac
fi
if [ -z "$SOCKET" ]; then
	say "couldn't find the control socket in $RUNTIME; the running session was left alone" >&2
	exit 1
fi
say "running charaWC pid $PID, socket $SOCKET"

# The login shell's tty is its controlling terminal, not necessarily the VT
# swc-launch gave the compositor. Ask the parent swc-launch for its -t value.
TTY_PATH=""
PARENT_PID=$(awk '/^PPid:/{print $2; exit}' "/proc/$PID/status" 2>/dev/null || true)
if [ -n "$PARENT_PID" ] && [ -r "/proc/$PARENT_PID/cmdline" ]; then
	parent_cmd=$(tr '\0' ' ' < "/proc/$PARENT_PID/cmdline" 2>/dev/null || true)
	tty_arg=$(printf '%s\n' "$parent_cmd" |
		sed -n 's/.*[[:space:]]-t[[:space:]]\{1,\}\([^[:space:]]\{1,\}\).*/\1/p')
	case $tty_arg in
		/dev/tty[0-9]*) TTY_PATH=$tty_arg ;;
	esac
fi
if [ -z "$TTY_PATH" ]; then
	TTY_DEV=$(ps -o tty= -p "$PID" | tr -d ' ')
	case $TTY_DEV in
		tty*) TTY_PATH=/dev/$TTY_DEV ;;
	esac
fi
if [ -z "$TTY_PATH" ]; then
	say "couldn't determine charawc's tty; restart manually" >&2
	exit 1
fi

say "checking configuration"
LD_LIBRARY_PATH="$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
if ! run_logged env LD_LIBRARY_PATH="$LD_LIBRARY_PATH" \
     "$ROOT/src/charawc/charawc" -C; then
	say "the configuration is invalid; the running session was left alone" >&2
	exit 1
fi

say "asking charaWC on $TTY_PATH to restart"
restart_status=0
restart_output=$(CHARAWC_SOCKET="$SOCKET" \
	LD_LIBRARY_PATH="$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
	"$ROOT/src/charawc/charactl" restart 2>&1) || restart_status=$?
say "charactl restart status=$restart_status${restart_output:+ output=$restart_output}"
if [ "$restart_status" -eq 0 ]; then
	say "charaWC re-execed in place; handoff-capable clients keep their windows"
	exit 0
fi

LEGACY=0
case $restart_output in
*"unknown command: restart"*)
	# A session started before this update has no restart command yet.
	say "this charaWC predates in-place restart; snapshotting it"
	LEGACY=1
	;;
*)
	say "couldn't ask charaWC to restart; the session was left running" >&2
	exit 1
	;;
esac
[ "$LEGACY" -eq 1 ] || exit 1

# The old binary cannot re-exec itself. Snapshot its windows and client
# processes, then let a detached helper end the old session and start the new
# one; the terminal this script runs in may die with the old compositor.
STATE=${RUNTIME}/charawc-update-$PID.state
snapshot_status=0
snapshot_output=$(CHARAWC_SOCKET="$SOCKET" \
	LD_LIBRARY_PATH="$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
	DISPLAY="${X11_DISPLAY:-${DISPLAY:-}}" \
	XAUTHORITY="${X11_XAUTHORITY:-${XAUTHORITY:-}}" \
	"$ROOT/src/charawc/charactl" snapshot "$STATE" "$PID" 2>&1) ||
	snapshot_status=$?
[ -n "$snapshot_output" ] && printf '%s\n' "$snapshot_output" | tee -a "$LOG"
if [ "$snapshot_status" -ne 0 ]; then
	say "couldn't snapshot the running session; it was left alone" >&2
	rm -f -- "$STATE"
	exit 1
fi
windows=$(grep -c '^window ' "$STATE" || true)
say "saved ${windows:-0} windows for the restart to $STATE"

if command -v setsid >/dev/null 2>&1; then
	nohup setsid sh -c '
		pid=$1; tty=$2; state=$3; root=$4; log=$5
		stamp() { date -Iseconds; }
		echo "$(stamp) update.sh: helper: stopping charawc pid $pid for $tty" >> "$log"
		kill "$pid" 2>/dev/null || true
		i=0
		while kill -0 "$pid" 2>/dev/null && [ "$i" -lt 100 ]; do
			sleep 0.1
			i=$((i + 1))
		done
		sleep 1
		if [ -n "$state" ]; then
			echo "$(stamp) update.sh: helper: launching run.sh on $tty with $state" >> "$log"
			WLD_DRM_DUMB=1 TTY="$tty" CHARAWC_SESSION_STATE="$state" \
				CHARAWC_RESTORE_LEGACY=1 "$root/run.sh"
		else
			echo "$(stamp) update.sh: helper: launching run.sh on $tty" >> "$log"
			WLD_DRM_DUMB=1 TTY="$tty" "$root/run.sh"
		fi
		status=$?
		echo "$(stamp) update.sh: helper: run.sh exited with status $status" >> "$log"
	' sh "$PID" "$TTY_PATH" "$STATE" "$ROOT" "$LOG" >>"$LOG" 2>&1 &
else
	nohup sh -c '
		pid=$1; tty=$2; state=$3; root=$4; log=$5
		stamp() { date -Iseconds; }
		echo "$(stamp) update.sh: helper: stopping charawc pid $pid for $tty" >> "$log"
		kill "$pid" 2>/dev/null || true
		i=0
		while kill -0 "$pid" 2>/dev/null && [ "$i" -lt 100 ]; do
			sleep 0.1
			i=$((i + 1))
		done
		sleep 1
		if [ -n "$state" ]; then
			echo "$(stamp) update.sh: helper: launching run.sh on $tty with $state" >> "$log"
			WLD_DRM_DUMB=1 TTY="$tty" CHARAWC_SESSION_STATE="$state" \
				CHARAWC_RESTORE_LEGACY=1 "$root/run.sh"
		else
			echo "$(stamp) update.sh: helper: launching run.sh on $tty" >> "$log"
			WLD_DRM_DUMB=1 TTY="$tty" "$root/run.sh"
		fi
		status=$?
		echo "$(stamp) update.sh: helper: run.sh exited with status $status" >> "$log"
	' sh "$PID" "$TTY_PATH" "$STATE" "$ROOT" "$LOG" >>"$LOG" 2>&1 &
fi
say "restart continues in the background; log: $LOG"
exit 0
