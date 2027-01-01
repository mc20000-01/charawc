#!/bin/sh
# Install charaWC into ~/.config/charawc.
#
#   ./install.sh              copy the binaries and write the session entry
#   ./install.sh --uninstall  remove them again
#
# Everything charaWC needs lives under one directory:
#
#   ~/.config/charawc/config.lua       your configuration
#   ~/.config/charawc/built/           charawc, charactl, charabar, charanotif, charavault
#   ~/.config/charawc/built/charavault-extension/  load this unpacked in Chromium/Helium
#   ~/.config/charawc/log/             session and run logs
#   ~/.config/charawc/charawc.desktop  session entry
#
# A login manager will not read the session entry from here. To offer charaWC
# at login, copy it to /usr/share/wayland-sessions yourself:
#
#   sudo cp ~/.config/charawc/charawc.desktop /usr/share/wayland-sessions/
set -eu

ROOT=$(cd -- "$(dirname -- "$0")" && pwd -P)
CONFIG_DIR=${XDG_CONFIG_HOME:-$HOME/.config}/charawc
BUILT=$CONFIG_DIR/built
DESKTOP=$CONFIG_DIR/charawc.desktop
SESSION=$BUILT/charawc-session

EXT_ID=logeeoblomiiofbaclaalcgaclcpcllj
NATIVE_MANIFEST=org.charawc.charavault.json
CFG_BASE=${XDG_CONFIG_HOME:-$HOME/.config}
DATA_BASE=${XDG_DATA_HOME:-$HOME/.local/share}
APPS_DIR=$DATA_BASE/applications

if [ "${1:-}" = "--uninstall" ]; then
	rm -rf -- "$BUILT"
	rm -f -- "$DESKTOP"
	rm -f -- "$APPS_DIR/charavault.desktop"
	rm -f -- "$CFG_BASE/chromium/NativeMessagingHosts/$NATIVE_MANIFEST" \
		"$CFG_BASE/net.imput.helium/NativeMessagingHosts/$NATIVE_MANIFEST"
	echo "removed $BUILT, $DESKTOP, $APPS_DIR/charavault.desktop and the charaVault native messaging manifests"
	echo "your config.lua, ~/.config/charavault and ~/.local/share/charavault were left alone"
	exit 0
fi
if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
	sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'
	exit 0
fi

# Always install from the latest sources, not from a stale build.
if [ "${CHARAWC_NO_BUILD:-0}" != 1 ]; then
	if ! env -u PKG_CONFIG_PATH -u LD_LIBRARY_PATH "$ROOT/build.sh"; then
		echo "install.sh: build failed" >&2
		exit 1
	fi
fi

for binary in src/charawc/charawc src/charawc/charactl src/charabar/charabar src/charanotif/charanotif src/charavault/charavault; do
	if [ ! -x "$ROOT/$binary" ]; then
		echo "install.sh: $binary is missing; run ./build.sh first" >&2
		exit 1
	fi
done

# Emptied rather than added to: $ORIGIN/lib is searched first, so a library
# left behind by an earlier build (a bundled libspng that the system now
# provides, say) would shadow the one meant to be used.
rm -rf -- "$BUILT/lib"
mkdir -p "$BUILT" "$BUILT/lib" "$CONFIG_DIR/log"
install -m 755 "$ROOT/src/charawc/charawc"  "$BUILT/charawc"
install -m 755 "$ROOT/src/charawc/charactl" "$BUILT/charactl"
install -m 755 "$ROOT/src/charabar/charabar" "$BUILT/charabar"
install -m 755 "$ROOT/src/charanotif/charanotif" "$BUILT/charanotif"
install -m 755 "$ROOT/src/charavault/charavault" "$BUILT/charavault"
rm -rf -- "$BUILT/charavault-extension"
mkdir -p "$BUILT/charavault-extension"
cp -R -- "$ROOT/src/charavault/extension/." "$BUILT/charavault-extension/"

# Native messaging host for the Chromium/Helium charaVault extension. The
# extension ID comes from the fixed key in extension/manifest.json.
cat > "$BUILT/$NATIVE_MANIFEST" <<NATIVE_HOST
{
  "name": "org.charawc.charavault",
  "description": "charaVault native messaging bridge",
  "path": "$BUILT/charavault",
  "type": "stdio",
  "allowed_origins": ["chrome-extension://$EXT_ID/"]
}
NATIVE_HOST
chmod 644 "$BUILT/$NATIVE_MANIFEST"
for hostdir in "$CFG_BASE/chromium/NativeMessagingHosts" "$CFG_BASE/net.imput.helium/NativeMessagingHosts"; do
	mkdir -p "$hostdir"
	install -m 644 "$BUILT/$NATIVE_MANIFEST" "$hostdir/$NATIVE_MANIFEST"
done

# Launcher entry for charaVault, beside the charaWC Config Editor entry.
# The built-in app launcher reads .desktop files from ~/.local/share/applications.
mkdir -p "$APPS_DIR"
case $BUILT in
	"$HOME"/*)
		EXEC_VAULT="sh -c \"~/${BUILT#"$HOME"/}/charavault\""
		;;
	*)
		EXEC_VAULT="\"$BUILT/charavault\""
		;;
esac
cat > "$APPS_DIR/charavault.desktop" <<VAULT_DESKTOP
[Desktop Entry]
Type=Application
Name=charaVault
Comment=Password manager, Vaultwarden sync and fake security key
Exec=$EXEC_VAULT
Icon=$BUILT/charavault-extension/icons/icon128.png
Terminal=false
Categories=Utility;Security;
Keywords=charavault;vault;passwords;vaultwarden;passkey;security key;keepassxc;
VAULT_DESKTOP
chmod 644 "$APPS_DIR/charavault.desktop"
# Keep the Config Editor visible too when its binary exists and has no entry yet.
if [ -x "$HOME/.local/bin/charawc-editor" ] && [ ! -f "$APPS_DIR/charawc-editor.desktop" ]; then
	cat > "$APPS_DIR/charawc-editor.desktop" <<'EDITOR_DESKTOP'
[Desktop Entry]
Type=Application
Name=charaWC Config Editor
Comment=Live-edit ~/.config/charawc/config.lua
Exec=sh -c "~/.local/bin/charawc-editor"
Icon=preferences-system
Terminal=false
Categories=Settings;System;
Keywords=charawc;config;lua;wayland;compositor;
EDITOR_DESKTOP
	chmod 644 "$APPS_DIR/charawc-editor.desktop"
fi

# charawc links against libraries that exist only in this tree's ./prefix, and
# its runpath looks beside itself first. Without copying them, moving or
# cleaning the build tree would break an installed session at the loader.
copied=0
while IFS= read -r lib; do
	[ -n "$lib" ] || continue
	install -m 755 -- "$(readlink -f -- "$lib")" "$BUILT/lib/$(basename -- "$lib")"
	copied=$((copied + 1))
done <<EOF
$(LD_LIBRARY_PATH="$ROOT/prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ldd "$ROOT/src/charawc/charawc" 2>/dev/null |
  sed -n "s|.* => \($ROOT/prefix/lib/.*\) (0x[0-9a-f]*)\$|\1|p")
EOF
# Fallback: copy any unresolved build-tree libs that exist in prefix.
for name in libswc.so libspng.so libspng.so.0; do
	lib="$ROOT/prefix/lib/$name"
	[ -f "$lib" ] || continue
	dest="$BUILT/lib/$(basename -- "$lib")"
	[ -f "$dest" ] && continue
	install -m 755 -- "$(readlink -f -- "$lib")" "$dest"
	copied=$((copied + 1))
done
if [ "$copied" -eq 0 ]; then
	echo "install.sh: warning: no build-tree libraries were found to copy;" >&2
	echo "  the installed session may depend on $ROOT staying in place" >&2
fi

# A login manager cannot run the compositor directly: charaWC needs swc-launch
# for the VT and DRM master, a session bus, and an environment free of the
# greeter's display variables. The session script does that, and resolves the
# binaries from its own location.
cat > "$SESSION" <<'SESSION_SCRIPT'
#!/bin/sh
# Login entry point for charaWC. Written by install.sh; a .desktop entry in
# /usr/share/wayland-sessions points a display manager at this file.
set -eu

self=$0
case $self in
	*/*) ;;
	*) self=$(command -v -- "$self") ;;
esac
built=$(cd -- "$(dirname -- "$self")" && pwd -P)
charawc=$built/charawc
# Logs live beside the configuration, not in the home directory.
logdir=$(dirname -- "$built")/log
log=$logdir/session.log
mkdir -p -- "$logdir"

# charaWC starts charabar/charanotif by name.
PATH="$built:$PATH"
export PATH
export XDG_CURRENT_DESKTOP=charaWC
export XDG_SESSION_DESKTOP=charawc
export DESKTOP_SESSION=charawc
export XDG_SESSION_TYPE=wayland

# This script takes over the VT it is given. Inside a running desktop it would
# fight the compositor already there for the VT and DRM master.
if [ -n "${WAYLAND_DISPLAY:-}" ] || [ -n "${DISPLAY:-}" ]; then
	echo "charawc-session is for a login manager, not a running desktop." >&2
	echo "Use run.sh in the build tree to start charaWC from here." >&2
	exit 1
fi

# A display manager can pass on variables from its greeter.
unset DISPLAY WAYLAND_DISPLAY SWC_LAUNCH_SOCKET SWC_LAUNCH_TTY

[ -f "$log" ] && mv -f -- "$log" "$log.previous"
: > "$log"
printf 'charaWC login session: %s\n' "$(date -Iseconds)" >> "$log"

if [ ! -x "$charawc" ]; then
	echo "charaWC is not installed at $charawc; run install.sh" | tee -a "$log" >&2
	exit 1
fi

# swc-launch is setuid root and lives outside the config directory. A login
# shell's PATH does not always include /usr/local/bin.
launch=$(command -v swc-launch 2>/dev/null || true)
for candidate in /usr/local/bin/swc-launch /usr/bin/swc-launch; do
	[ -n "$launch" ] && break
	[ -x "$candidate" ] && launch=$candidate
done
if [ -z "$launch" ]; then
	echo "swc-launch not found; see install.sh" | tee -a "$log" >&2
	exit 1
fi
# It opens the DRM device and switches VTs, so without the setuid bit it fails
# later and less clearly than it does here.
if [ ! -u "$launch" ]; then
	echo "$launch is not setuid root; see install.sh" | tee -a "$log" >&2
	exit 1
fi

if ! "$charawc" -C >> "$log" 2>&1; then
	echo "charaWC configuration check failed; see $log" >&2
	exit 1
fi

case ${XDG_VTNR:-} in
	''|*[!0-9]*) session_tty=$(tty 2>/dev/null || true) ;;
	*) session_tty=/dev/tty$XDG_VTNR ;;
esac
case $session_tty in
	/dev/tty[0-9]*) ;;
	*) session_tty= ;;
esac

cd "$HOME"
if [ -n "$session_tty" ]; then
	printf 'Login VT: %s\n' "$session_tty" >> "$log"
	exec dbus-run-session -- "$launch" -t "$session_tty" -- "$charawc" >> "$log" 2>&1
fi
# No VT to name -- a display manager that starts us off a pseudo-terminal --
# so let swc-launch find one itself rather than handing it something it
# cannot switch to.
printf 'Login VT: chosen by swc-launch\n' >> "$log"
exec dbus-run-session -- "$launch" -- "$charawc" >> "$log" 2>&1
SESSION_SCRIPT
chmod 755 "$SESSION"

# Keep the entry home-independent: when the session lives under $HOME, write
# the path with a leading ~ so the shell expands it at launch, rather than
# baking in an absolute path that breaks if the home directory moves.
# (Exec does not expand $HOME itself.)
case $SESSION in
	"$HOME"/*)
		exec_line="sh -c \"~/${SESSION#"$HOME"/}\""
		;;
	*)
		exec_line="\"$SESSION\""
		;;
esac

cat > "$DESKTOP" <<DESKTOP_ENTRY
[Desktop Entry]
Name=charaWC
Comment=charaWC Wayland compositor
Exec=$exec_line
Type=Application
DesktopNames=charaWC
DESKTOP_ENTRY
chmod 644 "$DESKTOP"

# charawc owns the starter configuration, so that a first run from the build
# tree seeds the same file this does. It never overwrites an existing one.
LD_LIBRARY_PATH="$BUILT/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$BUILT/charawc" --write-config

echo "installed into $CONFIG_DIR"
echo "charaVault:"
echo "  app launcher entry: $APPS_DIR/charavault.desktop"
echo "  run $BUILT/charavault"
echo "  load $BUILT/charavault-extension as an unpacked extension in Chromium/Helium"
echo "  (chrome://extensions -> Developer mode -> Load unpacked)"
echo
echo "swc-launch must be setuid root to start a session:"
echo "  sudo install -m 4755 -o root -g root \\"
echo "    $ROOT/src/neuswc/build/launch/swc-launch /usr/local/bin/swc-launch"
echo
echo "to offer charaWC at login:"
echo "  sudo cp $DESKTOP /usr/share/wayland-sessions/"
