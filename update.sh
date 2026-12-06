#!/bin/sh
# Update the charaWC build tree and restart the running session.
#
#   ./update.sh            update, rebuild, reinstall, restart charaWC
#   ./update.sh --nr       update only, skip the restart
#
# Upstream force-pushes main, so this always resets to origin/main instead
# of merging or rebasing - a normal `git pull` will hit "divergent branches"
# forever against a rewritten history.

paru

set -eu

ROOT=$(cd -- "$(dirname -- "$0")" && pwd -P)
cd "$ROOT"

RESTART=1
[ "${1:-}" = "--nr" ] && RESTART=0

echo "==> fetching main"
git fetch origin main
git checkout main
git reset --hard origin/main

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
		echo "==> this charaWC predates in-place restart; restarting the old way"
		;;
	*)
		echo "update.sh: couldn't ask charaWC to restart; the session was left running" >&2
		[ -n "$restart_output" ] && echo "  $restart_output" >&2
		exit 1
		;;
	esac
fi

kill "$PID"
# give swc-launch a moment to release the VT/DRM master before we grab it again
sleep 1

export WLD_DRM_DUMB=1
TTY="$TTY_PATH" "$ROOT/run.sh" &
disown
