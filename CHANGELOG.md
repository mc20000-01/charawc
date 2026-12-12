# Changelog

## 2026-12-12
- `charabar`: added `battery`, `brightness`, and `session` modules (sysfs-backed battery/backlight status, session menu with lock/logout/restart/reload/login command hook).
- `charabar`/config: added `bar.battery`, `bar.brightness`, and `bar.session` config fields; expanded default bar module layout.
- `charawc` config schema: accepts `bar.battery`, `bar.brightness`, and `bar.session`.
- `charanotif`: use `Sarasa Mono J Nerd Font 10` for notification text rendering.
- Fonts: normalized config examples/docs to use `Sarasa Mono J Nerd Font` consistently.
