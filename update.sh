#!/bin/sh
# Update the charaWC build tree and restart the running session.
#
#   ./update.sh            update, rebuild, reinstall, restart charaWC
#   ./update.sh --nr       update only, skip the restart
#
# Upstream force-pushes main, so a plain pull can report divergent branches.
# Rebase the local commits (including these theme/restart changes) onto the
# fetched branch instead of resetting them away.

paru

set -eu

ROOT=$(cd -- "$(dirname -- "$0")" && pwd -P)
cd "$ROOT"

RESTART=1
[ "${1:-}" = "--nr" ] && RESTART=0

echo "==> fetching main"
git fetch origin main
git checkout main
if ! git rebase origin/main; then
	echo "update.sh: rebasing onto origin/main failed; local commits were left in place" >&2
	git rebase --abort >/dev/null 2>&1 || true
	exit 1
fi

echo "==> updating submodules"
git submodule sync --recursive
git submodule update --init --recursive --force

echo "==> building"
if ! ./build.sh; then
	echo "update.sh: build.sh failed. It hides meson's real error (>/dev/null)," >&2
	echo "  so rerun the failing step directly to see it, e.g.:" >&2
	echo "  cd src/neuswc && meson setup --reconfigure build --prefix=\"$ROOT/prefix\" --buildtype=release" >&2
	exit 1
fi

echo "==> installing"
./install.sh

[ "$RESTART" -eq 1 ] || exit 0

# Find the running charaWC and the TTY it's on so run.sh can relaunch onto
# the same VT it was already using.
PID=$(pgrep -x charawc | head -n1 || true)
if [ -z "$PID" ]; then
	echo "update.sh: charawc is not running; nothing to restart" >&2
	exit 0
fi

TTY_DEV=$(ps -o tty= -p "$PID" | tr -d ' ')
case $TTY_DEV in
	tty*) TTY_PATH=/dev/$TTY_DEV ;;
	*)
		echo "update.sh: couldn't determine charawc's tty; restart manually" >&2
		exit 1
		;;
esac

echo "==> restarting charawc on $TTY_PATH"
# The socket handover keeps the VT and the swc-launch session. Clients that
# support compositor handoff reconnect; the rest are started again from
# exec_once. Fall back to killing only when this shell cannot reach the
# control socket, or the running binary predates the restart command.
LEGACY=0
if [ -n "${WAYLAND_DISPLAY:-}" ]; then
	if [ ! -x "$ROOT/src/charawc/charactl" ]; then
		echo "update.sh: charactl is missing; not killing the running session" >&2
		exit 1
	fi
	if ! LD_LIBRARY_PATH="$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
	     "$ROOT/src/charawc/charawc" -C; then
		echo "update.sh: the configuration is invalid; the running session was left alone" >&2
		exit 1
	fi
	restart_status=0
	restart_output=$("$ROOT/src/charawc/charactl" restart 2>&1) ||
		restart_status=$?
	if [ "$restart_status" -eq 0 ]; then
		echo "charaWC re-execed in place; handoff-capable clients keep their windows"
		exit 0
	fi
	case $restart_output in
	*"unknown command: restart"*)
		# A session started before this update has no restart command yet.
		echo "==> this charaWC predates in-place restart; snapshotting it"
		LEGACY=1
		;;
	*)
		echo "update.sh: couldn't ask charaWC to restart; the session was left running" >&2
		[ -n "$restart_output" ] && echo "  $restart_output" >&2
		exit 1
		;;
	esac
fi

# The old binary cannot re-exec itself. Snapshot its windows and client
# processes, then let a detached helper end the old session and start the new
# one; the terminal this script runs in may die with the old compositor.
STATE=""
if [ "$LEGACY" -eq 1 ]; then
	STATE="${XDG_RUNTIME_DIR:-/tmp}/charawc-update-$PID.state"
	if ! "$ROOT/src/charawc/charactl" snapshot "$STATE" "$PID"; then
		echo "update.sh: couldn't snapshot the running session; it was left alone" >&2
		rm -f -- "$STATE"
		exit 1
	fi
	windows=$(grep -c '^window ' "$STATE" || true)
	echo "==> saved ${windows:-0} windows for the restart"
fi

LOG=${XDG_CONFIG_HOME:-$HOME/.config}/charawc/log/update-restart.log
mkdir -p -- "$(dirname -- "$LOG")"
if command -v setsid >/dev/null 2>&1; then
	nohup setsid sh -c '
		pid=$1; tty=$2; state=$3; root=$4
		kill "$pid" 2>/dev/null || true
		i=0
		while kill -0 "$pid" 2>/dev/null && [ "$i" -lt 100 ]; do
			sleep 0.1
			i=$((i + 1))
		done
		sleep 1
		if [ -n "$state" ]; then
			WLD_DRM_DUMB=1 TTY="$tty" CHARAWC_SESSION_STATE="$state" \
				CHARAWC_RESTORE_LEGACY=1 "$root/run.sh"
		else
			WLD_DRM_DUMB=1 TTY="$tty" "$root/run.sh"
		fi
	' sh "$PID" "$TTY_PATH" "$STATE" "$ROOT" >>"$LOG" 2>&1 &
else
	nohup sh -c '
		pid=$1; tty=$2; state=$3; root=$4
		kill "$pid" 2>/dev/null || true
		i=0
		while kill -0 "$pid" 2>/dev/null && [ "$i" -lt 100 ]; do
			sleep 0.1
			i=$((i + 1))
		done
		sleep 1
		if [ -n "$state" ]; then
			WLD_DRM_DUMB=1 TTY="$tty" CHARAWC_SESSION_STATE="$state" \
				CHARAWC_RESTORE_LEGACY=1 "$root/run.sh"
		else
			WLD_DRM_DUMB=1 TTY="$tty" "$root/run.sh"
		fi
	' sh "$PID" "$TTY_PATH" "$STATE" "$ROOT" >>"$LOG" 2>&1 &
fi
echo "==> restart continues in the background; log: $LOG"
exit 0
