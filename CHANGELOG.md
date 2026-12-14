# Changelog

## 2026-12-13
- `charawc` tiling: added the `scrolling` (niri-style) layout, with per-column widths, horizontal wheel scrolling and scroll-to-focus. Layouts switch at runtime without losing a window's order, weight, floating geometry or tiling membership. New `tiling.scrolling.width`, `tile_scrolling` and `tile_scrolling_toggle` commands; `niri` is accepted as an alias, and the toggle returns to the layout the workspace had before.
- `charawc`: added a built-in login screen (`login.enabled`), drawn by the compositor over the loaded wallpaper and backed by PAM. It holds every client, bar, service and binding until authentication succeeds; no external locker or greeter is involved.
- `charawc`: added the `lock` action, which locks a running session behind the same prompt, hiding windows while applications keep running, and shows them again after authentication.
- `charawc`: added `--gen-config`, which writes a configuration using the connected monitors and an installed terminal.
- `neuswc`: added `swc_overlay_image_show()`/`swc_overlay_image_hide()` for a compositor-drawn full-screen image.
- `charabar`: the clock now shows a 12-hour time by default (`%I:%M %p`); the starter configuration and documentation use the same format.

## 2026-12-12
- `charabar`: added `battery`, `brightness`, and `session` modules (sysfs-backed battery/backlight status, session menu with lock/logout/restart/reload/login command hook).
- `charabar`/config: added `bar.battery`, `bar.brightness`, and `bar.session` config fields; expanded default bar module layout.
- `charawc` config schema: accepts `bar.battery`, `bar.brightness`, and `bar.session`.
- `charanotif`: use `Sarasa Mono J Nerd Font 10` for notification text rendering.
- Fonts: normalized config examples/docs to use `Sarasa Mono J Nerd Font` consistently.
