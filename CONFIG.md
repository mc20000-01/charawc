# charaWC

A small Wayland compositor built on [neuswc](src/neuswc) and
[neuwld](src/neuwld). Windows float, everything is configured from one Lua
file, and a control client drives the running session from the shell.

```
~/.config/charawc/config.lua       your configuration
~/.config/charawc/built/           charawc, charactl, charabar
~/.config/charawc/log/             session and run logs
~/.config/charawc/charawc.desktop  session entry
```

## Building

```sh
./build.sh          # builds libspng, neuwld, neuswc, charaWC and charabar
./install.sh        # copies the binaries into ~/.config/charawc
```

`swc-launch` needs to be setuid root to open the DRM device and switch VTs.
`install.sh` prints the exact command; it is the only file that has to leave
your home directory.

`install.sh` also writes `built/charawc-session`, the entry point a display
manager runs. It takes the VT through `swc-launch`, starts a session bus, and
checks the configuration before anything switches. To offer charaWC at login:

```sh
sudo cp ~/.config/charawc/charawc.desktop /usr/share/wayland-sessions/
```

Run from the build tree without installing:

```sh
./run.sh            # checks the config, then starts on /dev/tty2
TTY=/dev/tty3 ./run.sh
```

Logs are written under `~/.config/charawc/log/`: `session.log` from a login,
`run.log` from `run.sh`, and `update.log` from `update.sh`. The previous login
and run are kept as `session.log.previous` and `run.log.previous`. charaWC
logs timestamps and its startup, restart and shutdown reasons to `run.log`.

Check a configuration without starting anything:

```sh
charawc -C
charawc -C -c /path/to/config.lua
```

Write the starter configuration, if there is not one already:

```sh
charawc --write-config
```

`install.sh` does this for you. An existing `config.lua` is never overwritten.

### Generating a configuration for this machine

`--write-config` writes the same file everywhere. `--gen-config` looks at the
machine first: it lists the connected monitors in `/sys/class/drm`, reads each
one's preferred mode to place them left to right, and binds `mod+Return` to a
terminal that is actually installed (checking `foot`, `kitty`, `alacritty`,
`wezterm`, `ghostty`, `xterm` and `st`, in that order, or `$TERMINAL` when it
is a single command on `PATH`).

```sh
charawc --gen-config
charawc --gen-config -c ~/.config/charawc/config.lua
```

It also enables tiling with the scrolling layout and turns the built-in login
on, so the generated file describes the desktop this build is for. An existing
file is left alone. Review the `monitors` block afterwards if the session comes
up in a different arrangement than the file predicts.

## The configuration file

`config.lua` returns one table. Every setting is optional; anything you leave
out keeps its default. Unknown settings are an error, so a typo is reported
with its line instead of being ignored.

```lua
return {
    mod = "logo",

    appearance = {
        rings = {
            { width = 2, focused = "#fabd2f", unfocused = "#3c3836" },
        },
    },

    bindings = {
        { key = "mod+Return", spawn = { "foot" } },
        { key = "mod+q", action = "close" },
    },
}
```

### Settings at a glance

Every top-level key is optional. This is the whole file, with the default each
key falls back to:

| Key | Default | What it does |
| --- | --- | --- |
| `mod` | `"logo"` | Modifier that `mod+` means in a binding. See [Key bindings](#key-bindings). |
| `appearance` | built-in dark rings and titlebar off | Colours, borders, titlebars, titles, cursor and wallpaper. See [Borders](#borders), [Titlebars](#titlebars), [Window titles](#window-titles) and [Cursor and wallpaper](#cursor-and-wallpaper). |
| `bar` | disabled | Starts `charabar`. See [The bar](#the-bar). |
| `tiling` | disabled, master, 55%, 6px gaps | How workspaces tile. See [Tiling](#tiling). |
| `overview` | monitor scope, labels on | The packed window picker. See [Overview](#overview). |
| `input` | half-speed scrolling, 3-finger swipes | Wheel speed and touchpad swipe gestures. See [Input](#input). |
| `login` | disabled, PAM service `login` | The built-in login screen that holds the session before anything starts. See [Login](#login). |
| `bindings` | the built-in set | Keys and what they run. See [Key bindings](#key-bindings). |
| `rules` | none | Per-application geometry, ids and tiling. See [Rules](#rules). |
| `monitors` | the compositor's own layout | Connector positions. See [Monitors and workspaces](#monitors-and-workspaces). |
| `exec_once` | none | Commands started once when the session starts. See [Starting programs](#starting-programs). |
| `exec` | none | Commands run again on every configuration load. See [Starting programs](#starting-programs). |
| `env` | none | Environment for everything charaWC starts. See [Environment](#environment). |
| `raise_on_hover` | `false` | Whether hovering raises a window. See [Mouse](#mouse). |
| `fullscreen_follows_client` | `false` | Whether a client's named monitor wins. See [Monitors and workspaces](#monitors-and-workspaces). |

### What the file can use

Configuration is data, not a script that may run programs. Lua's base, `table`,
`string` and `math` libraries are available, and `os.getenv` reads a variable.
`io`, `dofile`, `loadfile`, `load` and `os.execute` are not. `require` resolves
only `palette`, from `palette.lua` beside `config.lua`, so colour hex values do
not have to be copied. Programs are started only from `exec` and `exec_once`.

### Applying a change: reload, not restart

`charactl reload` (or the `reload` action) re-reads `config.lua` without
disconnecting anything. Windows keep their places, workspaces and monitors
stay put, and the new appearance, bar values, bindings, rules, `env` and
`exec` commands take effect. `exec_once` is not run again, and tiling layouts
reset to what the file says while each workspace keeps whether it tiles.
Nothing here needs a restart.

A restart is only for loading a new binary: it disconnects clients and brings
the session back. `charactl restart` does it in place on the same VT, while
`update.sh` does it after building.

A configuration that fails to parse is reported and the running one is kept,
so a bad edit cannot take the session down; fix the file and reload again.

### Restarting after an update

`charactl restart` (or `mod+ctrl+r`) re-executes charaWC in place. The VT,
DRM master and Wayland socket stay alive, so the session does not log out and
the new binary is loaded on the same VT.

The Wayland protocol state cannot survive an exec. Clients are disconnected,
and clients that implement compositor handoff reconnect on their own; Qt
programs do this when `QT_WAYLAND_RECONNECT=1` is set, which charaWC sets by
default when the variable is absent.

Everything else comes from a snapshot written before the exec. It records
each monitor's workspace, and for every window its monitor, workspace,
floating geometry, tiling order and weights, and its fullscreen, maximized,
minimized, hidden, pinned and focused state, together with the command line
of the process that owns it. A client that does not reconnect is started
again, and its window is matched back by process ID and then by application
id and title. Monitors are matched by connector name, so workspaces stay on
the monitor they were on. `exec_once` services that survived are adopted
rather than started twice.

VSCode keeps all of its windows in one process, so recording that process
once would bring back one window out of many. Each VSCode window is recorded
separately and relaunched as its own `code --new-window`, one launch per
saved window.

Some clients cannot be restored exactly: Xwayland windows that do not expose
their process ID, applications that cannot be started from their original
command line, and multiple windows owned by one process that does not
restore its own windows. Apart from VSCode, those windows may come back in a
different place or not at all, and a client is free to choose its own size
when it reopens, so a recorded geometry is a request rather than a
guarantee. Use `charactl reload` for configuration changes that do not need
a new binary.

A configuration that does not parse stops the restart before any client is
disconnected. `update.sh` writes its steps and results to
`~/.config/charawc/log/update.log`. If the running charaWC predates in-place
restart, `update.sh` writes the same snapshot to
`$XDG_RUNTIME_DIR/charawc-update-<pid>.state` and runs the detached restart,
logging its output to the same `update.log`. That path also relaunches the
session's direct client processes because the old binary can neither re-exec
nor hand off its clients. If the snapshot or the restart cannot be reached,
the running session is left alone.

A restart loads `config.lua` again before it disconnects anything, so a broken
edit stops it early. `exec_once` commands are not run again for services that
survived; the ones the snapshot starts are the recorded client processes.
`env` applies to those relaunched clients and the new session, while `rules`
only decide where a returning window is placed when the snapshot has no record
for it.

At startup there is no running configuration to fall back on, so:

| On startup | charaWC does |
| --- | --- |
| No `config.lua` | Writes the starter one shown by `--write-config`, then loads it. |
| `config.lua` fails to parse | Reports the error and starts on the built-in defaults, including the default bindings, so the session always has a working `reload` and `quit`. |
| `config.lua` parses | Uses it. |

---

## Tiling

Windows float by default. Turning tiling on makes new windows take a share of
the workspace instead, and floating stays available either way: `tile` takes one
window out of the tiling and puts it back, and a rule can keep an application
out of it for good.

Tiling is per workspace. `enabled` is only where each workspace starts;
`tile_workspace` turns it on and off for the workspace in front of you, so a
floating session can tile the one workspace that wants it and leave the rest
alone.

```lua
tiling = {
    enabled = true,
    layout = "master",    -- master, columns, rows, grid, monocle or scrolling
    gaps = { inner = 6, outer = 6 },
    smart_gaps = true,    -- a workspace showing one window gets no gaps
    master = { count = 1, ratio = 55, side = "left" },
    scrolling = { width = 50 },  -- one column's share of the screen
    resize_step = 40,     -- pixels a keyboard resize moves a fence
    insert = "after_focus",
}
```

`gaps` may also be a single number, which sets both.

| Setting | |
| --- | --- |
| `enabled` | Whether a workspace starts out tiling. Default `false`; `tile_workspace` changes it per workspace at runtime. |
| `layout` | The layout every workspace starts on. Changed per workspace at runtime. |
| `gaps.inner` | Between neighbouring windows. |
| `gaps.outer` | Around the edge of the workspace. |
| `smart_gaps` | Drop both when a workspace is showing one window. Default `true`. |
| `master.count` | Windows in the master group. |
| `master.ratio` | The master group's share, as a percentage from 5 to 95. |
| `master.side` | `left`, `right`, `top` or `bottom`. |
| `scrolling.width` | Width of one scrolling column, as a percentage of the viewport. Default `50`. |
| `resize_step` | Pixels a `tile_resize_*` with no argument moves a fence. |
| `insert` | Where a new window lands: `after_focus`, `end` or `start`. |
| `drag_swaps` | Whether a mod+drag over another tiled window trades their places. Default `true`. |
| `focus_follows_relayout` | Whether a window sliding under a still pointer may take the focus. Default `false`. |

Each monitor's workspaces carry their own layout, master count and master
ratio, so two workspaces on one monitor can be arranged differently and
switching between them switches the arrangement too. Reloading puts them all
back to what this section says. Whether a workspace tiles is the session's, so
a reload leaves that where you put it.

### The layouts

```
 master             columns            rows
+------+------+    +----+----+----+   +-------------+
|      |  2   |    |    |    |    |   |      1      |
|      +------+    | 1  | 2  | 3  |   +-------------+
|  1   |  3   |    |    |    |    |   |      2      |
|      +------+    |    |    |    |   +-------------+
|      |  4   |    |    |    |    |   |      3      |
+------+------+    +----+----+----+   +-------------+

 grid               monocle
+------+------+    +-------------+
|  1   |  2   |    |             |
+------+------+    |      1      |   every window gets the whole
|  3   |  4   |    |             |   workspace, the focused one on top
+------+------+    +-------------+

 scrolling (niri-style)
+------+------+------+------+------+
|      |      |      |      |      |   the view shows two columns here;
|  1   |  2   |  3   |  4   |  5   |   the rest is to the right and the
|      |      |      |      |      |   wheel moves the view
+------+------+------+------+------+
        <---- one screen ---->
```

**master** is a master group beside a stack of everything else. `master.count`
windows are in the group, `master.ratio` is its share, and `master.side` decides
which edge it takes. With nothing in the stack the masters share the whole
workspace.

**columns** and **rows** give every window a full-height column or a full-width
row.

**grid** is as square as the count allows, filling rows from the top. An
incomplete last row stretches to fill.

**monocle** gives every window the whole workspace, one on top of another.
Focusing a window brings it to the front, so `focus_next` and `focus_prev` step
through them; so do `focus_left` and the rest, which have nothing to point at in
monocle and step through the order instead, wrapping at both ends.

**scrolling** (also accepted as `niri`) gives every window a column and lays
the columns out left to right. `scrolling.width` is how much of the screen one
column takes, 10 to 100 percent, default 50. A window of weight 1.0 gets that
share, and a window's share from `tile_resize_left`/`tile_resize_right` or from
another layout scales it, so a column can be wider or narrower than the default.
When the columns are wider than the viewport the content scrolls: the mouse
wheel over the workspace moves it 30 pixels per notch, a three-finger swipe
sideways moves it with the fingers and settles on the nearest column, focusing
a column with `focus_left`/`focus_right` brings it into view (centred when it
fits), and `tile_layout_next` back to
another layout keeps every window's weight and place. `tile_scrolling_toggle`
switches to scrolling and back to whichever layout the workspace had before,
so it can be bound as a one-key niri mode. Columns are not squeezed
to fit, so with one window the remaining space is left empty -- this is the one
layout that does not fill the workspace exactly. Vertical resizing does nothing
here; a column is full height.

### Sizes

Every window keeps its own share of whatever group it lands in, so opening and
closing windows never resizes the ones that stay. Resizing acts on the fence
between two windows: growing one takes the pixels from its neighbour and leaves
everything else where it was. A window that tells charaWC it has a minimum size
is not squeezed past it -- the fence stops there instead.

`tile_equalize` puts every window on the workspace back on equal terms.

### Using it

| | |
| --- | --- |
| `tile_workspace` | Turn this workspace's tiling on or off. |
| `tile` | Take a window out of the tiling, or put it back. |
| `focus_left` `focus_right` `focus_up` `focus_down` | Focus the window that way, carrying on to the next monitor when there is none on this one. Works for floating windows too. |
| `tile_move_left` and so on | Trade places with the window that way, or send it to the next monitor. |
| `tile_resize_left` and so on | Move the fence on that side outward, by `resize_step` or by a given number of pixels. |
| `tile_promote` | Send a window to the master slot, or swap it back. |
| `tile_swap` | Trade places with the focused window. |
| `tile_equalize` | Every window back to an equal share. |
| `tile_master` `tile_columns` `tile_rows` `tile_grid` `tile_monocle` `tile_scrolling` | Switch this workspace's layout. `scrolling` is the niri-style layout. |
| `tile_scrolling_toggle` | Toggle the niri-style layout, returning to the previous one. |
| `tile_layout_next` `tile_layout_prev` | Step through them. |
| `tile_master_count` | Change the master count by the given amount. |
| `tile_master_ratio` | Change the master ratio by the given percentage. |
| `get_tiling` | The layout, how many windows are tiled, the master settings, and whether the workspace tiles. |

A three-finger swipe up or down changes workspace, wrapping at the ends; a
shorter swipe does nothing.

With the mouse, on a tiled window:

- **mod + left drag** outlines the window under the pointer as it passes over;
  letting go there trades the two windows' places.
- **mod + right drag** moves the fences the window is against -- both of them
  when the drag starts near a corner.
- **dragging its own titlebar** takes it out of the tiling and leaves it under
  the pointer, so the drag carries straight on.

A tiled window's `maximize` lifts it out of the grid to fill the workspace and
drops it back into the same place afterwards. Going fullscreen does the same.
Neither disturbs the layout, and a client asking to be maximized on its own is
ignored while it is tiled -- otherwise applications that start maximized would
jump out of the grid before you saw them in it.

A workspace holds up to 256 tiled windows. Additional windows stay floating;
moving a tile to a full workspace also makes it float, with a log message.

---

## Overview

`overview` toggles a packed view of windows on the active monitor. The default
binding is **Mod+Tab**. Windows retain their geometry and state; the compositor
scales their latest available buffers, including retained frames from hidden
workspaces and minimized windows. Every eligible window is included, shrinking
to fit without a count cap or pagination.

```lua
overview = {
    scope = "monitor", -- "monitor" or "workspace"
    gaps = { inner = 8, outer = 30 },
    include_minimized = true,
    labels = true,
},
```

`monitor` includes all workspaces on the active monitor; `workspace` includes
only that monitor's current workspace. Other monitors keep their normal view.
Outer gaps must be at least 1 pixel, leaving background space to cancel. The
layout uses the monitor's usable area so the bar remains visible. With extreme
window counts or a tiny output, labels and gaps are reduced before any window
would be omitted. If even one pixel per window cannot fit, overview does not
open.

- Hover highlights a thumbnail. Left-click selects it, switches to its workspace,
  restores it if minimized, and focuses it.
- Right-click requests that the window close. The overview stays open while the
  client handles the request.
- Mod+Tab again selects the highlighted window. Open overview, hover a window,
  then press Mod+Tab to switch to it without clicking.
- Escape or left-clicking the overview background cancels and restores the
  previous focus when that window still exists and is visible.
- Arrows or hjkl move the selection. Tab / Shift+Tab cycle; Enter selects.

Overview captures input only while the pointer is on its monitor. Other monitors
remain usable: clicks, typing, scrolling, and shortcuts work normally, and their
workspace changes leave overview open. Returning to the overview monitor resumes
selection. One overview can be open at a time; Mod+Tab on another monitor leaves
the existing overview alone.

VT switching remains available. Session lock, VT deactivation, changes to the
overview monitor, configuration reload, and `charactl` mutations targeting that
monitor end the mode. Cancelling from another monitor preserves its focus.
For more than 64 windows, overview uses a regular grid with preserved aspect
ratios to bound the layout work. Every window remains selectable.
New windows join the layout; closed windows leave it. Minimized windows carry a
label, or a small marker when labels are disabled.

A custom bindings list replaces the defaults, so add this entry when using one:

```lua
{ key = "mod+Tab", action = "overview" },
```

## Borders

Borders are drawn as rings around the window, innermost first. Each ring has
its own thickness and its own colour for the focused and unfocused states.

```lua
appearance = {
    rings = {
        { width = 2, focused = "#fabd2f", unfocused = "#3c3836" },
        { width = 1, focused = "#1d2021", unfocused = "#1d2021" },
    },
}
```

| Setting | Values |
| --- | --- |
| `width` | `0` to `64` pixels |
| `focused` | `#RRGGBB` or `#AARRGGBB` |
| `unfocused` | `#RRGGBB` or `#AARRGGBB` |

Two rings are supported. Leaving `rings` out gives a single 2px ring.

Borders and titlebars are drawn outside a window's content, so a maximized
window leaves room for them. Turn either off to let a maximized window cover
the whole usable area instead:

```lua
appearance = {
    maximize = { borders = true, titlebar = true },
}
```

## Titlebars

Titlebars are off unless you turn them on.

```lua
appearance = {
    titlebar = {
        enabled = true,
        height = 24,
        padding = 8,
        title_position = "center",        -- left, center, right
        buttons = { "minimize", "fullscreen", "close", "pin" },
        buttons_style = "classic",        -- classic or circles
        buttons_position = "right",       -- left or right
        fullscreen_action = "maximize",   -- what the middle button does
        focused   = { background = "#1d2021", foreground = "#ebdbb2",
                      hover = "#32302f", pressed = "#504945" },
        unfocused = { background = "#141617", foreground = "#928374" },
    },
}
```

Up to four buttons, in the order given. `hover` and `pressed` apply to
`buttons_style = "classic"` on focused windows. With `buttons_style =
"circles"` the button colours come from `circle_colors`, which accepts
`preset = "macos"` or individual `close`, `minimize`, `fullscreen` and `pin`
colours.

Turn a titlebar off for one application with `titlebar = false` in a rule.

### Glass surfaces

Titlebar backgrounds, border rings and the bar all take `#AARRGGBB` colours.
Give the RGB part an alpha below `ff` and the surface becomes translucent: the
compositor blends the tint over the wallpaper and whatever is behind the
window. There is no blur pass, so the content behind stays sharp.

```lua
appearance = {
    titlebar = {
        focused = { background = "#d60c0c0e", foreground = "#efe7f2" },
        unfocused = { background = "#d6000000", foreground = "#be97c6" },
    },
    rings = {
        { width = 2, focused = "#b8dfb7eb", unfocused = "#b82a2633" },
    },
}
bar = { background = "#cc0c0c0e" }
```

An opaque `#RRGGBB` colour is still the default and is cheaper: it replaces
the pixels instead of blending them. The generated palette carries ready-made
values at `palette.glass.titlebar`, `.bar`, `.border` and `.highlight`, so a
whole glass session can be written without copying hex values:

```lua
local palette = require("palette")

return {
    appearance = {
        titlebar = {
            focused = { background = palette.glass.titlebar,
                        foreground = palette.roles.fg },
            unfocused = { background = palette.glass.titlebar,
                          foreground = palette.roles.fgMuted },
        },
        rings = {
            { width = 2, focused = palette.glass.border,
              unfocused = palette.roles.border },
        },
    },
    bar = {
        background = palette.glass.bar,
        foreground = palette.roles.fg,
        accent = palette.roles.accent,
        muted = palette.roles.fgMuted,
    },
}
```

Apply it with `charactl reload`; changing a colour does not need a restart.
An `#AARRGGBB` colour whose alpha is `ff` is opaque, so check the first two
digits after `#` when a surface is supposed to be glass.

### Window opacity

Window content can be faded as a whole, independently of the client's own
alpha and of the glass surfaces around it:

```lua
appearance = {
    opacity = 94,   -- 0 invisible, 100 opaque, the default
}
```

This fades the pixels a client draws; it does not blur them, and it does not
change the titlebar or border, which keep the alpha in their own colours. A
client that already draws translucent content keeps its alpha and the two
multiply. `charactl reload` applies a new value to every open window without
reconnecting anything. The cost is one extra blend per translucent window;
opaque windows take the same path as before.

### Pinning

The `pin` button keeps a window above the others, fullscreen ones included --
a terminal pinned over a fullscreen video stays visible instead of being
buried. Click it again to let go. The button shows the state: the pin stays
lit while it is holding, rather than only on hover.

Pinning is about stacking, not workspaces: a pinned window still belongs to
the workspace it is on. It also stays below the overlay layer, so a lock
screen still covers it.

`charactl pin <window>` toggles the same state, and `action = "pin"` binds it
to a key.

## Window titles

An optional line of text drawn on one edge of a window, independent of the
titlebar.

```lua
appearance = {
    font = "sans-serif:size=11",
    -- Glyphs the font above lacks, such as Nerd Font icons, are taken from
    -- this family. Set it to "" to draw the missing-glyph box instead.
    fontFallback = "Symbols Nerd Font Mono",
    title = {
        enabled = true,
        format = "%t",       -- %t title, %a app_id, %i window id, %w workspace
        edge = "top",        -- top, right, bottom, left
        align = "start",     -- start, center, end
        foreground = "#ebdbb2",
        background = "#1d2021",
        padding = 4,
        offset_x = 0,
        offset_y = 0,
    },
}
```

The fallback family is opened at the title font's pixel size, so the two
blend on one baseline. It applies to the title and titlebar text; the bar
itself is drawn by `charabar`, which relies on Pango's own fallback.

## Cursor and wallpaper

```lua
appearance = {
    cursor = { theme = "sand", size = 24 },
    wallpaper = {
        path = "~/pictures/wall.png",   -- PNG, up to 8192x8192
        mode = "fill",                  -- fill, fit or center
        background = "#1d2021",         -- shown where the image does not reach
    },
}
```

Relative paths are resolved against the configuration file. The cursor theme
is also exported to clients through `XCURSOR_THEME` and `XCURSOR_SIZE`.

The theme covers more than the arrow. charaWC implements `cursor-shape-v1`, so
a client that asks for a named cursor -- the I-beam over a text field, the
double arrow on a window edge -- is given that shape from your theme rather
than drawing one of its own. Every application's text cursor then looks the
same. A theme that is missing a shape falls back to the closest one it does
have, and only then to the client's own cursor.

## Window ids

Every window gets an automatic id written as `#1`, `#2`, and so on. A rule can
give an application a name instead, and further windows of the same name are
numbered: `term`, `term:2`, `term:3`.

Commands accept any of these, and `focused` for the focused window:

```sh
charactl close term        # the first terminal
charactl close term:2      # the second one
charactl close '#7'        # by automatic id
charactl close             # the focused window
```

`#` and `:` are reserved and cannot appear in a name.

## Rules

Rules match an application's `app_id` and apply when a window announces it.
One rule per `app_id`.

```lua
rules = {
    { app_id = "foot", id = "term" },
    { app_id = "mpv", id = "video", tiling = false, center = true,
      width = 1280, height = 720 },
    { app_id = "pavucontrol", tiling = false, titlebar = false,
      movable = true, resizable = false },
}
```

| Setting | Meaning |
| --- | --- |
| `app_id` | Application identifier to match. Required. |
| `id` | Name for the window, used by `charactl`. |
| `x`, `y` | Position. Both together, and not with `center`. |
| `width`, `height` | Size. Both together. |
| `center` | Centre on the monitor. |
| `tiling` | `false` keeps the application out of the tiling, `true` puts it in whatever the default is. Its size and position above then apply, as they do to any floating window. |
| `pinned` | `true` keeps the window above every other, fullscreen ones included — the same state the pin button sets. |
| `titlebar` | Titlebar for this application only. |
| `movable`, `resizable` | Allow dragging and resizing. Default `true`. |

## Key bindings

`mod` names the modifier that `mod+` refers to in every binding: `logo`
(also `super` or `win`), `alt`, `ctrl`, `shift`, or a combination such as
`ctrl+alt`.

A binding either starts a program or runs an action.

```lua
bindings = {
    { key = "mod+Return", spawn = { "foot" } },
    { key = "mod+d", spawn = { "fuzzel" } },

    { key = "mod+q", action = "close" },
    { key = "mod+f", action = "maximize" },
    { key = "mod+j", action = "focus_next" },
    { key = "mod+1", action = "workspace", args = { 1 } },
    { key = "mod+shift+1", action = "move_workspace", args = { 1 } },

    { key = "mod+b", action = "focus", window = "term" },
}
```

`args` holds the numeric arguments an action needs. `window` targets a
specific window; without it, actions apply to the focused one.

Key names come from xkbcommon: `Return`, `space`, `BackSpace`, `Tab`, `Escape`,
`F1`, `a`, `1`, and so on.

Leaving `bindings` out entirely gives a default set: `mod+Return` a terminal,
`mod+q` close, `mod+f` maximize, `mod+shift+f` fullscreen, `mod+m`/`mod+n`
minimize and restore, `mod+c` centre, `mod+h`/`mod+j`/`mod+k`/`mod+l`
focus left/down/up/right, `mod+1`..`mod+9`
workspaces, `mod+shift+r` reload, `mod+ctrl+r` restart, `mod+shift+e` quit.

## Input

```lua
input = {
    scroll_factor = 50,   -- percent of libinput's own speed
    swipe_fingers = 3,    -- 0 turns swipes off
    swipe_threshold = 90, -- pixels for a vertical swipe to change workspace
}
```

| Key | Default | What it does |
| --- | --- | --- |
| `scroll_factor` | `50` | Wheel and touchpad scrolling in percent of libinput's speed, 5 to 2000. `100` leaves it untouched. |
| `swipe_fingers` | `3` | Fingers a touchpad swipe needs; `0` disables gestures. |
| `swipe_threshold` | `90` | Pixels a vertical swipe must travel before it changes workspace. |

A swipe sideways on a niri (`scrolling`) workspace moves the columns with the
fingers and settles on the nearest one. A swipe up or down changes workspace
and wraps at the ends. A swipe shorter than `swipe_threshold` does nothing.

## Mouse

| Action | Binding |
| --- | --- |
| Move a window | `mod` + left drag, or drag its titlebar |
| Resize a window | `mod` + right drag |

Both drags act on the window under the pointer, and dragging a maximized
window gives up being maximized first. A window dropped on another monitor
belongs to that monitor, and to the workspace that monitor is showing.

On a tiled window the same two drags mean something else, because a tiled
window has nowhere free to be dragged to: a left drag outlines the window under
the pointer and trades their places when you let go, and a right drag moves the
fences the window is against. Dragging a tiled window's own titlebar takes it
out of the tiling and leaves it under the pointer, so the drag carries on.
See [Tiling](#tiling).

Focus follows the pointer, and each monitor remembers the window that was last
focused on it. Focus alone does not change the stacking order:

```lua
raise_on_hover = true,
```

brings a window to the front as the pointer enters it. It is off by default, so
that passing over a stack of windows does not shuffle it. Clicking a window
raises it either way, and so does picking one from a taskbar.

## Stacking

A window raised by hand stays raised. Leaving a workspace and coming back does
not restack anything, and neither does moving a window between monitors. A
window is brought to the front when it is opened, clicked, dragged, restored
from minimized, sent to the workspace already on screen, or activated from a
taskbar or dock.

## Monitors and workspaces

Each monitor has its own nine workspaces, so changing one monitor's workspace
leaves the others as they were.

Monitor positions are set by connector name:

```lua
monitors = {
    { name = "DP-1", x = 0, y = 0 },
    { name = "HDMI-A-1", x = 1920, y = 0 },
}
```

`charactl list_monitors` prints the connector names of the current outputs.

A window going fullscreen fills the monitor it is already on. Clients may name
a monitor of their own when they ask, but the one they name is usually just the
first monitor charaWC advertised rather than one you picked -- Unity games ask
for their "display 0" wherever their window happens to be -- so the request is
ignored by default. To take clients at their word:

```lua
fullscreen_follows_client = true,
```

## Starting programs

`exec_once` runs when the session starts. `exec` runs again on every reload.

```lua
exec_once = {
    { "wireplumber" },
    { argv = { "pipewire" }, ready_socket = "pipewire-0", stop_on_exit = true },
    { argv = { "/usr/libexec/xdg-desktop-portal", "-r" }, stop_on_exit = true },
    { argv = { "dbus-update-activation-environment", "--systemd",
               "WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP" }, wait = true },
}

exec = {
    { "sh", "-c", "charactl restore" },
}
```

A plain list of strings is a command. The table form takes extra controls, and
only in `exec_once`:

| Setting | Meaning |
| --- | --- |
| `argv` | The command. Required in the table form. |
| `wait` | Finish this command before starting the next. |
| `ready_socket` | Wait until this socket in `XDG_RUNTIME_DIR` accepts a connection. |
| `stop_on_exit` | Stop the program when charaWC exits. Required with `ready_socket` or `input_method`. |
| `input_method` | Trust this foreground service to use the privileged input-method protocol. Default `false`. |
| `timeout_ms` | How long to wait, 100 to 60000. Default 10000. |

Commands run in order. If one fails or times out, the rest are skipped and the
reason is logged.

Input methods can receive keyboard events and surrounding text, so only a
service explicitly marked `input_method = true` may bind that protocol. Use
its foreground mode in an `exec_once` table with `stop_on_exit = true`; only
the directly launched process is trusted, not daemonized descendants. For
example, pass the foreground option supported by your input-method program.
Screen locking also suspends input-method forwarding.

## Environment

`env` sets variables for everything charaWC starts: clients, Xwayland, the
bar and every `exec` command. It is applied before the session starts and
again on reload; a variable removed from the table is unset.

```lua
env = {
    QT_QPA_PLATFORMTHEME = "qt6ct",
    QT_STYLE_OVERRIDE = "kvantum",
    XCURSOR_THEME = "sand",
    XCURSOR_SIZE = "24",
},
```

Names use letters, digits and underscores, and cannot start with a digit.
`appearance.cursor` also exports `XCURSOR_THEME` and `XCURSOR_SIZE`; when
both name a cursor theme, the appearance setting wins.

## Desktop theme

`palette.json` is the single source for the desktop palette. `genTheme.py`
writes the GTK 3 and 4 CSS and settings, Kvantum and qt5ct/qt6ct themes,
fontconfig defaults, and `palette.lua`. Installing also applies the matching
gsettings values, grants Flatpak read-only access to the theme paths, and
backs up any file it replaces as `.bak`:

```sh
python3 genTheme.py --install
```

The icon theme is `sand`, installed to `~/.local/share/icons/sand`. It
inherits `breeze-dark` and overrides common actions, apps, devices, mimetypes,
places and status icons with Lucide outlines at stroke 1.75, drawn in the
palette foreground. The vendored Lucide subset and its ISC licence live in
`assets/lucide/`.

The same directory carries the `sand` cursor theme. `genTheme.py` draws 18
Xcursor shapes (arrow, text, hand, resize, zoom, copy, alias and so on) from
the palette foreground and background, renders them at 24 to 96 px with
`rsvg-convert`, and writes the Xcursor files itself. 62 standard cursor names
are symlinked to those shapes.

The same values are available to this file without copying hex codes:

```lua
local palette = require("palette")
return {
    appearance = {
        rings = { { width = 2, focused = palette.roles.accent,
                    unfocused = palette.roles.border } },
    },
}
```

`require` resolves only `palette`, from `palette.lua` beside `config.lua`.

## The bar

charabar is a separate program. Set `bar.enabled = true` and charaWC starts
and stops it with the session, passing the bar values it validated from `config.lua`.

charabar receives a snapshot of the validated bar section when it starts, so
charaWC restarts it on a reload whenever that section changes. A reload that
leaves the section alone leaves the running bar alone. Lua expressions are
therefore evaluated once per compositor load, including random values and
environment lookups. A manually started `charabar -c config.lua` still reads
that file directly.

Bar strings must be valid UTF-8. Font, clock format and empty-window text
allow up to 127 bytes each; workspace and other module formats allow 63.
Longer strings are reported during configuration validation.

```lua
bar = {
    enabled = true,
    position = "top",
    height = 28,
    background = "#1d2021",
    foreground = "#ebdbb2",
    accent = "#fabd2f",
    modules = {
        left = { "workspaces", "window" },
        right = { "network", "volume", "clock" },
    },
    clock = { format = "%a %d/%m/%Y  %I:%M %p", interval = 30 },
}
```

Available modules are `workspaces`, `window`, `taskbar`, `clock`, `cpu`,
`memory`, `network` and `volume`.

### Bar appearance

| Key | Meaning |
| --- | --- |
| `position` | `top` or `bottom` |
| `layer` | `top` keeps the bar above windows, `bottom` below them |
| `exclusive` | Whether windows are kept out of the bar's strip |
| `height` | Bar height in pixels |
| `padding` | Space between the bar's edge and the first module |
| `spacing` | Space between modules |
| `font` | Pango font description, e.g. `"MonaspiceRn Nerd Font Regular 10"` |
| `background`, `foreground` | Bar colours; an `#AARRGGBB` background makes the bar glass |
| `accent` | Used for the active workspace and similar highlights |
| `muted` | Used for text that should recede, such as inactive entries |

### Module options

Each module takes its own table. `interval` is in seconds, from 1 to 3600.
`volume` defaults to `0`, which stops it polling and refreshes it only when
charabar is sent `SIGUSR1` -- a keybind that changes the volume can tell it
about every change, and polling would fork a `wpctl` every interval to read
a number that had not moved. Set an interval to poll instead. The other
modules have no such mode and require at least 1. `clock` without an
`interval` is refreshed as often as its format can show a difference: once
a minute for `%H:%M` or `%I:%M`, once a second for a format with seconds in
it.

```lua
workspaces = { count = 9, format = "%n" },
clock      = { format = "%a %d/%m/%Y  %I:%M %p", interval = 30 },
memory     = { format = "mem %p%", interval = 2 },
volume     = { format = "vol %p%", format_muted = "Muted", interval = 0 },
network    = { format_online = "net", format_offline = "---", interval = 5 },
```

`%p` is the percentage a module reports; `%n` is the workspace number.

The taskbar has more, because it is the one module that has to fit an
unpredictable number of entries into whatever room the others leave:

| Key | Meaning |
| --- | --- |
| `max_length` | Characters per entry before the title is cut short |
| `scope` | `workspace`, `monitor` or `all` -- which windows are listed |
| `overflow` | `shrink`, `scroll` or `none` when there is not enough room |
| `min_width` | Entries stop narrowing here and start scrolling instead |
| `max_width` | Widest the strip may get; `0` means as wide as it can |
| `scroll_step` | Pixels the strip moves per wheel notch |

`clock.format` is a `strftime` format, so `%H:%M` is a 24-hour clock and
`%I:%M %p` a 12-hour one. The starter configuration and charabar's default
use the 12-hour form. Note that `%M` is the minute but `%m` is the month
number, `%h` is the abbreviated month name, not the hour, and `%p` inside a
clock format is AM/PM (outside one, in a module's own format, it is the
percentage that module reports). `interval` is
how often the clock is re-read, in seconds; keep it well under a minute for a
`%M` clock, or the minute on show can lag behind by nearly that long.

---

## charactl

`charactl` sends one command to the running compositor and prints the reply.
IPC connections time out after ten seconds without progress and are capped at
64 simultaneous clients; queued replies are bounded to 64 KiB per client.
Commands marked with a window take a selector first, defaulting to the focused
window.

```sh
charactl focus term
charactl move '#4' 40 0
charactl maximize term
charactl list_windows
```

### Windows

| Command | Arguments |
| --- | --- |
| `move` | `<window> <dx> <dy>` |
| `move_absolute` | `<window> <x> <y>` |
| `resize` | `<window> <dw> <dh>` |
| `resize_absolute` | `<window> <w> <h>` |
| `teleport` | `<window> <x> <y> <w> <h>` |
| `center` | `<window>` |
| `fullscreen` | `<window>` — toggles |
| `maximize` | `<window>` — toggles |
| `minimize` | `<window>` |
| `restore` | `[window]` — without one, the most recently minimized |
| `hide`, `show` | `<window>` — hide until explicitly shown or activated; show also restores its workspace/minimized state |
| `raise`, `lower` | `<window>` |
| `pin` | `<window>` — toggles staying above the others |
| `close` | `<window>` |

Geometry commands do not apply to a window that is fullscreen or maximized;
restore it first.

### Focus and workspaces

| Command | Arguments |
| --- | --- |
| `focus` | `<window>` |
| `focus_next`, `focus_prev` | — |
| `focus_left`, `focus_right`, `focus_up`, `focus_down` | — the window that way, on this monitor or the next |
| `unfocus` | — |
| `workspace` | `<1-9>` |
| `move_workspace` | `<window> <1-9>` |

### Tiling

| Command | Arguments |
| --- | --- |
| `tile_workspace` | — the active workspace's tiling on or off, taking the windows on it with it |
| `tile` | `<window>` — in or out of the tiling |
| `tile_move_left`, `tile_move_right`, `tile_move_up`, `tile_move_down` | `<window>` |
| `tile_resize_left`, `tile_resize_right`, `tile_resize_up`, `tile_resize_down` | `<window> [pixels]` — `resize_step` without one |
| `tile_promote` | `<window>` — to the master slot, or back |
| `tile_swap` | `<window>` — trades places with the focused one |
| `tile_equalize` | — |
| `tile_master`, `tile_columns`, `tile_rows`, `tile_grid`, `tile_monocle`, `tile_scrolling` | — |
| `tile_scrolling_toggle` | — on, or back to the previous layout |
| `tile_layout_next`, `tile_layout_prev` | — |
| `tile_master_count` | `<change>` |
| `tile_master_ratio` | `<percent>` |

### Screen

| Command | Arguments |
| --- | --- |
| `overview` | Toggle window overview on the active monitor. |
| `zoom` | `<percent>` — 100 is normal, 10 to 1000. Scales the monitor about its centre. |

Zoom is a magnifier over the whole screen: the pointer and the keyboard still
go where the windows really are, not where they are drawn. A panel or a status
bar keeps its real size, so the furniture around the desktop does not shrink
with it.

### Queries

| Command | Prints |
| --- | --- |
| `get_geometry` | `<window>` → `x y width height` |
| `get_pid` | `<window>` → process id |
| `get_title`, `get_app_id`, `get_id` | `<window>` |
| `get_focus` | id of the focused window |
| `get_workspace` | active workspace |
| `get_tiling` | active workspace's `layout`, tiled window count, `side count ratio`, and `on` or `off` |
| `get_screen_geometry` | active monitor's `x y width height` |
| `get_cursor_position` | `x y` |
| `list_windows` | one line per window: id, workspace, geometry, app_id, title |
| `list_monitors` | one line per monitor: name, geometry, workspace |

### Session

| Command | Effect |
| --- | --- |
| `reload` | Re-read `config.lua` |
| `restart` | Re-exec charaWC in place and load an updated binary |
| `lock` | Hide every window behind the built-in login prompt |
| `quit` | End the session |

---

## Login

charaWC can halt at a login prompt of its own, after the wallpaper is loaded
and before anything else exists. It is part of the compositor: no locker, no
greeter and no helper client is started.

```lua
login = {
    enabled = true,
    pam_service = "login",   -- a name in /etc/pam.d
    prompt = "Password",
}
```

| Setting | Meaning |
| --- | --- |
| `enabled` | Show the prompt before the session starts. Default `false`. |
| `pam_service` | The PAM service to authenticate against. Default `login`, which is `/etc/pam.d/login`. |
| `prompt` | Label above the password field. |

The prompt is drawn over the wallpaper charaWC has just committed, and takes
the keyboard through swc's input mode. Until PAM accepts the password, charaWC
starts nothing else: no `bar`, no `charanotif`, no `exec_once`/`exec` commands,
no restored clients, and no key bindings, since a binding could spawn an
application. A client that connects anyway has its windows held off screen and
shown after login. `charactl quit` still works, and switching VT still works.

The password is verified by PAM in a child process, so a slow NSS lookup does
not freeze the compositor; the prompt says `Authenticating...` meanwhile and
gives up after 20 seconds. `pam_authenticate` and `pam_acct_mgmt` are both
required to succeed. An empty password is not tried.

After a successful login charaWC sets `CHARAWC_AUTHENTICATED=1` in its own
environment. `charactl restart` inherits it, so re-execing after an update does
not ask for the password again. A new session, and a `charactl quit`, do.

The setting is read when a session starts, so `charactl reload` does not put a
prompt in front of an already running desktop; it takes effect the next time
the session is started.

The `lock` action (or `charactl lock`) puts the same prompt in front of a
running session without stopping anything: applications keep running, every
window is hidden, and they reappear where they were once the password is
accepted. It works whether or not `login.enabled` is set, so a key binding can
lock on demand even with the startup prompt disabled:

```lua
{ key = "mod+Escape", action = "lock" },
```

Building the prompt requires `libpam` (see [Dependencies](README.md#dependencies)). If
the prompt cannot be shown at all -- no monitor, no user name, or the keyboard
cannot be taken -- `charawc` exits rather than starting the session behind a
screen that cannot be passed.

## External lockers

charaWC also implements `ext-session-lock-v1`, so a separate locker such as
`swaylock`, `waylock` or `gtklock` can be used instead of the prompt above.
While one of those holds the session, windows are hidden, the wallpaper is
painted black, and key bindings do nothing. Switching virtual terminal
(`Ctrl+Alt+F2`) is the deliberate exception, and is the way out if a locker
crashes: a locker that dies does **not** unlock the session, which is the
point of locking it.

The built-in prompt (`charactl lock`, or the `lock` action) is the one that
matches the bar and its session menu; reach for an external locker only if you
want its look instead:

```lua
{ key = "mod+Escape", action = "lock" },
```

## Idling

`ext-idle-notify-v1` lets a program ask to be told when you have been away for
a while, which is what an idle daemon uses to lock or blank the screen:

```lua
exec_once = {
    { argv = { "swayidle", "-w",
               "timeout", "300", "charactl lock",
               "timeout", "600", "charactl quit" } },
},
```

`idle-inhibit-v1` is honoured, so a video player that asks to keep the session
awake will stop the timer from running.

## Selections, activation and input methods

Three protocols that mostly matter by being present:

`primary-selection-v1` is the second clipboard: text you highlight can be
pasted with the middle mouse button, without copying it first.

`xdg-activation-v1` lets one program hand focus to another. Clicking a link in
a chat window brings the browser forward instead of leaving it to blink in the
taskbar. A window raised this way goes through the same path as clicking it in
charabar's taskbar, so it is un-minimized and its workspace switched to if
needed.

`text-input-v3` and `input-method-v2` are the two halves of input method
support, for typing scripts a keyboard has no keys for. Start the input method
with the session, explicitly authorizing its foreground process. Replace the
program and option below with your input method's executable and foreground
option:

```lua
exec_once = {
    { argv = { "your-input-method", "foreground-option" },
      input_method = true, stop_on_exit = true },
},
```

Only the directly launched process may bind the input-method protocol; a
daemonized child is not authorized. While the focused application enables
text input, the input method can grab its keyboard for composing, so candidate
keys do not reach the application underneath. Locking suspends this forwarding.
Compositor key bindings still work.

## Screen sharing

charaWC implements `wlr-screencopy`, so screen sharing works through
`xdg-desktop-portal-wlr`. Despite the name it is a plain Wayland client and
does not require wlroots.

```lua
exec_once = {
    { argv = { "/usr/libexec/xdg-desktop-portal-wlr" }, stop_on_exit = true },
    { argv = { "/usr/libexec/xdg-desktop-portal", "-r" }, stop_on_exit = true },
}
```

`xdg-desktop-portal-gnome` cannot provide screen casting here: it drives
Mutter's private D-Bus interfaces rather than a Wayland protocol. Other
portal interfaces, such as the file chooser, can still be served by any
backend you prefer through `portals.conf`.

## Licensing

charaWC is built on neuswc and neuwld, forks of
[swc](https://github.com/michaelforney/swc) and wld by Michael Forney,
maintained in this tree. Their licences are in `src/neuswc` and `src/neuwld`.
