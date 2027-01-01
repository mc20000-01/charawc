# charaWC

A small Wayland compositor for Linux, built on
[neuswc](https://github.com/paddle1407/neuswc) and
[neuwld](https://github.com/paddle1407/neuwld).

- Windows float, and are moved, resized and maximized from the keyboard or the mouse.
- Tiling, when you want it: master and stack, columns, rows, grid, monocle, or
  a niri-style scrolling layout, per workspace, with gaps and fences you can
  drag. Layouts switch at runtime without losing a window's place or share,
  and floating stays a keystroke away for the windows that want it.
- A built-in login screen: the wallpaper is loaded, then charaWC shows its own
  PAM-backed prompt and starts nothing -- no bar, services, applications or
  key bindings -- until the password is accepted. The same prompt can lock a
  running session on demand. It is part of the compositor, not an external
  locker or greeter.
- `charawc --gen-config` writes a configuration for the machine it is run on,
  with the connected monitors and an installed terminal filled in.
- One Lua configuration file, reloaded in place with Super+Shift+R.
  An updated binary can be re-execed with `charactl restart` (or
  Super+Ctrl+R) without ending the swc-launch session; monitors keep their
  workspaces, windows their geometry and tiling place, and clients that
  cannot reconnect are started again. Each VSCode window is relaunched in a
  window of its own. See [CONFIG.md](CONFIG.md#restarting-after-an-update)
  for what is restored and what cannot be.
- Screenshots open an action menu with copy, save, copy and save, mouse drag,
  and combinations of those actions, using Lucide icons.
- `charactl`, a control client that drives the running session from the shell.
- `charabar`, a status bar configured through the same configuration file.
- `charavault`, a companion password manager for the desktop: a local
  KeepassXC-style encrypted vault, Vaultwarden-compatible sync, a
  Chromium/Helium extension for autofill, and a fake WebAuthn security key.
- Monitors can be plugged in and out while running, and listed, turned on or
  off, moved or switched to another mode with `wlr-randr` or `kanshi`
  (wlr-output-management). Running `wlr-randr` also looks for monitors again,
  in case one was plugged in without the kernel saying so.
- Screen locking, idle notification, clipboard and primary selection,
  drag and drop, themed cursor shapes, window activation and input methods,
  so ordinary desktop programs work.
- Touch screens, through wl_touch: a finger moves the focus and raises the
  window it lands on, and touch events reach the program underneath.
  Absolute devices are calibrated to the output libinput associates with
  them (the udev `WL_OUTPUT` property), falling back to the first screen.
- Drawing tablets, through zwp_tablet_manager_v2: pen pressure, tilt,
  distance, rotation, slider and wheel, tool cursor surfaces, and the
  tablet's express-key pad with its buttons, rings, strips, dials, mode
  groups and mode switching, so applications such as Krita and GIMP can
  draw.

Configuration is documented in [CONFIG.md](CONFIG.md).

## Development checks

`./check.sh` explicitly runs the desktop build, charawc configuration and
layout tests, neuwld DRM dispatch checks, and neuswc rendering/input/protocol
checks. It also compiles the CPU-only drawing library and the framebuffer
compositor configuration. `./build.sh` compiles without running tests.

The library tests are registered with Meson and can be run independently
with `meson test -C src/neuwld/build --print-errorlogs` or
`meson test -C src/neuswc/build --print-errorlogs` after configuring their
build directories. The GitHub workflow runs the complete checks for pushes
and pull requests.

The session harness also runs against the live compositor:
`src/charawc/test/restart_harness.sh` takes a `charactl snapshot`, then checks
that every window's workspace, geometry, tiling and mode state can be applied
and that each recorded process would be started. It rewrites process IDs
before exercising relaunch, so nothing is started and the running session is
not restarted.

## Dependencies

Build tools: a C11 compiler, `make`, `meson`, `ninja`, `pkg-config`,
`wayland-scanner` and `wayland-protocols` >= 1.49 (charabar needs
`staging/ext-workspace/ext-workspace-v1.xml`, which older releases lack).

Libraries:

```
wayland  pixman  libxkbcommon  libdrm  libinput  libudev
libgbm  libEGL  libGLESv2  libXcursor  libX11  fontconfig  freetype
cairo  pangocairo  librsvg  libpam  libsystemd  lua >= 5.2
```

On Void Linux:

```sh
xbps-install base-devel meson ninja pkg-config wayland-devel \
    wayland-protocols pixman-devel libxkbcommon-devel libdrm-devel \
    libinput-devel eudev-libudev-devel libgbm-devel libglvnd-devel \
    libXcursor-devel libX11-devel fontconfig-devel freetype-devel cairo-devel \
    pango-devel librsvg-devel linux-pam-devel systemd-devel lua52-devel
```

At runtime charaWC also needs `elogind` or `systemd` to provide
`XDG_RUNTIME_DIR`, `xkeyboard-config` for keymaps, and a terminal emulator —
the starter configuration binds Super+Return to [foot](https://codeberg.org/dnkl/foot).
The bar and compositor also call these helper programs when the matching
feature is used: `rofi` (session menu), `wpctl` (volume module),
`notify-send` (configuration error notice), `loginctl` (session lock) and
`charactl` (restart, reload and quit).

Optional: `dbus` for desktop portals and a polkit agent, PipeWire for audio,
`xorg-server-xwayland` for X11 clients, and libspng for PNG wallpapers.

The companion app `charavault` also needs GTK3, libcurl, json-c, OpenSSL and
libargon2; importing `.kdbx` files uses `keepassxc-cli` at runtime.

## Install

```sh
git clone --recurse-submodules https://github.com/mc20000-01/charawc.git
cd charawc
./build.sh
```

`swc-launch` opens the DRM device and switches VTs, so it must be setuid root:

```sh
sudo install -m 4755 -o root -g root \
    src/neuswc/build/launch/swc-launch /usr/local/bin/swc-launch
```

Then install the binaries and session entry into `~/.config/charawc`:

```sh
./install.sh
```

To offer charaWC at login, copy the session entry where your display manager
looks for it:

```sh
sudo cp ~/.config/charawc/charawc.desktop /usr/share/wayland-sessions/
```

`build.sh` stages everything into `./prefix`. Nothing is written outside this
tree and `~/.config/charawc`, apart from the two commands above.

## Running

Log out and pick charaWC from your display manager, or start it from the build
tree on a spare VT without installing:

```sh
./run.sh                 # /dev/tty2 by default
TTY=/dev/tty3 ./run.sh
```

The configuration is checked before the VT switches, so a mistake in
`config.lua` never leaves you on a blank console. Logs are written to
`~/.config/charawc/log/`. Both `./run.sh` and `./install.sh` rebuild first,
so they always use the latest sources; set `CHARAWC_NO_BUILD=1` to skip that.

A first run writes a starter `~/.config/charawc/config.lua`. To generate one
for this machine instead -- connected monitors placed left to right, and an
installed terminal bound to Super+Return -- run `charawc --gen-config`. Check
either without starting a session with `charawc -C`.

## charaVault (password manager and security key)

`charavault` is a small companion app built by `build.sh` and installed into
`~/.config/charawc/built/charavault` by `install.sh`. `install.sh` also writes
`~/.local/share/applications/charavault.desktop`, so the built-in app launcher
lists charaVault beside the charaWC Config Editor entry.

- **Local vault**: entries and passkeys live in
  `~/.local/share/charavault/vault.enc`, encrypted with Argon2id from your
  local vault password. The app settings are in
  `~/.config/charavault/config.json` (mode 0600).
- **Background and autologin**: `charavault --background` starts only the
  socket server with no window; `charavault --autologin` unlocks the local
  vault at start and syncs with Vaultwarden; `charavault --background
  --autologin` starts headless and unlocked. `--password-file PATH` reads the
  local vault password from the first line of a file. `charavault
  --save-login` (or the unlock-screen checkbox "Save login data to
  login.json for autologin") writes `~/.config/charavault/login.json` (mode
  0600) with `server`, `email`, `vault_password`, `vw_password`,
  `totp_secret`, and optional `vw_client_id` / `vw_client_secret` for a
  Vaultwarden API key. Autologin reads `CHARAVAULT_PASSWORD`, then
  `--password-file`, then `login.json` for the local password, and
  `CHARAVAULT_VW_PASSWORD`, then `login.json` for the Vaultwarden password.
  The app **Settings** dialog sets `"autologin": true/false` in
  `config.json`: when true, the app and `--background` try to unlock from the
  saved login data on start; when false, the app asks for the password. The
  same dialog sets `"sync_interval_minutes"` (default 15, 0 = off): while
  unlocked and synced, charaVault syncs again every that many minutes; the
  last successful sync time is saved as `"last_sync"` and shown in the socket
  `status` reply. The dialog can also save the current login data now. The unlock screen has an
  "Open Vaultwarden in browser" button; log in there and the extension can
  offer to save the Vaultwarden login (also updating `login.json` when the
  site host matches the Vaultwarden server).
- **Authenticator keys (TOTP)**: entries can hold a 6-digit authenticator
  key as a base32 secret or `otpauth://totp/...` URI. Use **Add
  Authenticator** in the app (or the TOTP field in Edit Entry); the details
  pane shows the live code and **Copy TOTP** copies it. In the extension
  popup use **+ Auth key** to paste a string or URI, **Upload QR image**,
  or **Use camera** to scan a QR code. On web pages the content script looks
  for visible `otpauth://totp/...` strings and QR-code images with QR/TOTP
  hints and shows an "+ Auth key" button to add the key; entries with a key
  show a live code button in the popup. On login pages the extension finds
  one-time code boxes (single input or 6 separate digit boxes), shows a
  "CV code" button near them, fills the code on click, and fills it
  automatically on focus when exactly one site key exists. The popup has a
  **Fill Code** button for entries with an authenticator key.
- **SSH key unlock**: charaVault can also unlock with an SSH private key
  instead of the master password. In **Settings** set the SSH private key
  file and click **Enable / update SSH key unlock** while the vault is
  unlocked; the master password is encrypted with a key derived from an SSH
  signature and saved to `~/.config/charavault/ssh_unlock.json` (mode 0600).
  The unlock screen then has an **Unlock with SSH key** button. From a shell:
  `charavault --enable-ssh-unlock --ssh-key PATH` sets it up and
  `charavault --verify-ssh-unlock --ssh-key PATH` tests it. If `login.json`
  has no saved password, autologin also tries SSH key unlock.
- **Site domains**: logins are saved with a wildcard site URL like
  `*.example.com/*` (the base domain, any subdomain, any path). Matching for
  fill, save prompts, authenticator keys, and sync uses the base domain, so
  `mail.example.com`, `accounts.example.com`, and `example.com` match each
  other.
- **Vaultwarden sync**: on the unlock screen set the server
  (`https://passwords.sdisk.us`), email, and the Vaultwarden master password
  (if it differs from the local vault password). If `login.json` has
  `vw_client_id` and `vw_client_secret` (an API key created under Account ->
  Security -> Keys), sync logs in with OAuth 2.0 client credentials
  (`grant_type=client_credentials`, `scope=api`) instead of the password
  login; the master password is only used locally to decrypt the account
  key. The app uses the Bitwarden PBKDF2/Argon2id KDF, V1 `2.iv|ct|mac` and
  V2 COSE/XAES-256-GCM encryption (`7.` strings and sealed `data` ciphers),
  `/api/sync`, and `/api/ciphers` create/update/delete, with the
  `Bitwarden-Client-Version` header. A refresh token is kept in the config
  file for password logins; 2FA codes can be entered on the unlock screen.
  Only personal login ciphers are synced (organization ciphers are skipped).
  Local entries are uploaded on sync; matching local and server logins are
  merged instead of duplicated. Duplicate logins with the same site domain,
  username, and password are compressed to one entry: extra local copies are
  removed on unlock/sync, duplicate uploads are skipped, and extra remote
  copies are queued for deletion on sync. Entries for different sites that
  share a username and password are kept separate.
- **Import KeepassXC**: from a shell,
  `charavault --import ~/Config/keepassxc/Passwords.kdbx --vault-password PW --keepass-password KEY`,
  or set `CHARAVAULT_VAULT_PASSWORD` / `CHARAVAULT_KEEPASS_PASSWORD`. `.kdbx`
  is exported with `keepassxc-cli export -f csv`; a `.csv` export can also be
  imported directly. The command prints a text check and sample entries.
- **Chromium/Helium extension**: `install.sh` copies the extension to
  `~/.config/charawc/built/charavault-extension` and installs the native
  messaging manifest for Chromium and Helium. Load the folder unpacked at
  `chrome://extensions` (Developer mode -> Load unpacked). The popup lists
  entries matching the active tab and fills or copies them. On every HTTP/HTTPS
  page the content script looks for username and password boxes: focus one to
  see a small "CV" button near it, click it for a fill panel (entries for the
  site first, with search), or submit a login form to get a popup that offers
  to save a new login or update an existing password. Keep `charavault`
  running and unlocked for fill/save to work. After rebuilding, reload the
  extension in `chrome://extensions` and restart the running charaVault app.
- **Fake security key**: the extension's "Fake security key" toggle uses
  `chrome.webAuthenticationProxy` to answer WebAuthn create/get requests with
  P-256 passkeys stored in the local vault. Chromium must call the extension
  through the proxy; `/dev/uhid` is root-only, so no USB HID device is
  emulated. The popup shows the passkey count.

## Mapping a touchscreen or pen display to a monitor

Absolute devices are placed on the monitor libinput associates with them. To
name that monitor, give the device's input nodes a `WL_OUTPUT` property in
udev; libinput reports it and charaWC uses the connector of the same name.
Without it, the device is stretched over the first screen.

Create `/etc/udev/rules.d/99-charawc-tablet.rules`. Match the device by name,
or by vendor and product id; the rule applies to every event node of that
device, so a pen display's pen, touch and pad nodes all follow it:

```udev
# Wacom Cintiq 16 (056a:0378) is the monitor on DisplayPort 2.
SUBSYSTEM=="input", KERNEL=="event*", \
  ATTRS{id/vendor}=="056a", ATTRS{id/product}=="0378", ENV{WL_OUTPUT}="DP-2"

# A touchscreen on the built-in panel, matched by its kernel name.
SUBSYSTEM=="input", KERNEL=="event*", \
  ATTRS{name}=="ELAN2514:00 04F3:2ED0", ENV{WL_OUTPUT}="eDP-1"
```

The connector name must be exactly the one charaWC sees; `wlr-randr` lists
them. Reload the rules and re-plug the device, then check the property:

```sh
sudo udevadm control --reload
sudo udevadm trigger --subsystem-match=input
udevadm info /dev/input/event7 | grep WL_OUTPUT
```

libinput reads the property when it opens the device, so unplug and replug it
(or restart the session) after adding the rule. If a monitor's connector name
changes, the `WL_OUTPUT` value has to follow it.

## Building without libspng

libspng decodes PNG wallpapers and nothing else. `build.sh` uses a system
`spng` when pkg-config finds one and the bundled submodule otherwise, so
usually there is nothing to do. To drop it entirely:

```sh
PNG=0 ./build.sh
```

`appearance.wallpaper.background` is then used on its own, and a configured
wallpaper path is ignored with a warning rather than failing the session.

## Repository layout

| path | what it is |
| --- | --- |
| `src/charawc` | the compositor and `charactl` |
| `src/charabar` | the status bar |
| `src/neuswc` | fork of [swc](https://github.com/michaelforney/swc), the compositor library |
| `src/neuwld` | fork of [wld](https://github.com/michaelforney/wld), the drawing library |
| `src/libspng` | [libspng](https://github.com/randy408/libspng), optional |

The subprojects are git submodules pinned to known-good commits, so update with
`git pull --recurse-submodules`.

## License

charaWC is MIT licensed; see [LICENSE](LICENSE). The subprojects keep their own
licenses — neuswc and neuwld are MIT, Copyright (c) Michael Forney; libspng is
BSD 2-Clause, Copyright (c) Randy.
