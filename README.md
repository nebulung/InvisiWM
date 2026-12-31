# VisiWM

> **Early release (0.1.0).** VisiWM works nested in another desktop and in
> short real sessions, but isn't yet proven as a daily driver. Keep another
> desktop to log back into.

A Wayland stacking window manager / compositor in the spirit of PekWM,
with Emerald-style PNG window frames and Openbox's stacking wisdom.
PekWM's soul, Emerald's glass, Openbox's wisdom.

![Imperial Amber, with the start menu open](docs/screenshots/imperial-amber-start-menu.jpg)

Built on wlroots, GPL-2.0-or-later. See `VisiWM.md` (the brief) and
`HANDOFF.md` (current state). Full feature list: `docs/features.md`.

## Screenshots

Every look below is a theme that comes with VisiWM; the GTK apps and the
terminal follow it.

| | |
|---|---|
| ![Gunmetal](docs/screenshots/gunmetal-menu.jpg) Gunmetal, the default, with the root menu | ![Overview](docs/screenshots/overview.jpg) The overview: every window, live, by workspace (Invisigoth Noir) |
| ![Hull Plating](docs/screenshots/hull-plating-calendar.jpg) Hull Plating, with the calendar | ![Bulkhead](docs/screenshots/bulkhead.jpg) Bulkhead |

## Highlights

- **Frames are pictures.** PNG artwork with real transparency, cut
  nine-slice style so corners never stretch, focused/unfocused looks,
  buttons with hover/pressed/toggled states. Clicks follow the artwork:
  clear parts let clicks through.
- **Tabs**, as in PekWM: one frame holds several windows. Mark and
  attach, tag a frame to catch new windows, drag tabs between frames.
- **Everything skinnable** — menus, dialogs, popups, systembar, start
  menu, calendar. Blur behind the glass. Themes included, each with a
  matching GTK theme.
- **Systembar**: start menu with search and pins, workspaces, window
  buttons, tray (StatusNotifierItem watcher built in), network, volume,
  battery, notifications, clock with calendar.
- **Menus** drawn by the theme: root, window, window list, your own in
  `menu.conf`, pipe menus, pinned menus as in bbLean.
- **Keys**: Openbox or PekWM syntax, key chains and modes, mouse
  bindings by context and event, action lists with `If`/`ForEach`.
- **Rules** per app (app_id/title regex): size, place, layer, workspace,
  tab groups. Smart placement, snapping to edges and windows.
- **Workspaces** shared across monitors, in a named grid. Alt-Tab with
  icons across workspaces.
- **Overview** (Mod+Tab): every window as a live thumbnail; drag one to
  another workspace, or rest on a systembar button for a preview.
- **Drop-down apps**: a key slides a terminal, or any app, in from an edge
  of the screen.
- **Desktop essentials**: layer-shell panels, XWayland, screenshots and
  screen sharing (grim, xdg-desktop-portal-wlr), clipboard, night
  light, monitor setup/power, idle daemons, swaylock locking.
- **Hardening**: pictures decoded and pipe menus run in helper
  processes, so a bad file can't freeze the compositor.
- Config in `~/.config/visiwm/visiwm.conf`; reload live with
  `visiwm-ctl reload` — a file with a mistake changes nothing.

## Dependencies

Linux Mint 27 / Ubuntu 26.04, wlroots 0.19 from the distribution:

    sudo apt install meson ninja-build pkg-config libwlroots-0.19-dev \
        libwayland-dev wayland-protocols libxkbcommon-dev \
        libcairo2-dev libpango1.0-dev libdrm-dev libpixman-1-dev libxcb1-dev \
        libglib2.0-dev foot fonts-jetbrains-mono swaylock libnotify-bin

VisiWM needs wlroots 0.19 exactly (the API changes between releases).
Mint 22 / Ubuntu 24.04 have only 0.17; last commit that builds there is
`1aa0c74`.

`swaylock` draws the lock screen: without it Lock can't lock, and says so.

Optional: `librsvg2-dev` (SVG icons), `libjpeg-dev` (JPEG wallpapers),
`xwayland` (X11 apps), `pulseaudio-utils` (volume icon), `grim` (screen
tests), Pillow/NumPy (redrawing theme art).

## Build and run nested

    meson setup build
    ninja -C build
    meson test -C build
    ./build/visiwm -s ./build/visiwm-bar

Inside an X11 or Wayland session this opens in a window. Click into it
first; run it from its own terminal, not an editor's. Nested, Mod is
Ctrl+Alt:

| Keys | Does |
|---|---|
| Mod+Return | terminal |
| Mod+F / Mod+R | search / run a command |
| Mod+Q | close focused window |
| Mod+Shift+E | quit VisiWM |
| Mod+1–4, Mod+Left/Right | go to a workspace |
| Mod+Shift+1–4 | send window to a workspace |
| Alt+Tab / Mod+N | next window (Shift / Mod+P: previous) |
| Mod+left-drag / right-drag | move / resize |

Options: `-c FILE` another settings file, `-s COMMAND` run at startup.
`VISIWM_DEBUG=1` for wlroots' debug log. `build/visiwm-ctl help` lists
its commands.

## Run it as your desktop

    meson setup build --prefix=/usr --wipe
    ninja -C build && sudo ninja -C build install

Then pick VisiWM on the login screen, or run `start-visiwm` from a text
console. It sets the session variables, runs `~/.config/visiwm/start` if
executable (idle daemon and the like), then XDG autostart, and starts
the systembar (`Enabled = "no"` in `bar.conf` for another panel).

For screenshots/screen sharing install `xdg-desktop-portal-wlr`. A
typical `start`:

    #!/bin/sh
    swayidle -w timeout 300 'swaylock -f' \
        timeout 600 'wlopm --off *' resume 'wlopm --on *' \
        before-sleep 'swaylock -f' &

If the locker dies the session stays locked: switch console, log in,
run `WAYLAND_DISPLAY=wayland-1 swaylock` to unlock.

## Themes

The theme named in settings (`Theme = "..."`) is looked up in
`~/.config/visiwm/themes/<name>/`, then this tree's `themes/`, then the
installed themes. Copy a folder, rename it, change its pictures or
numbers, `visiwm-ctl reload` to see it. `docs/theme-guide.md` is the
guide; `docs/theme-reference.conf` explains every key.

Several are included, each with a matching GTK theme. GTK apps and new foot
terminals follow the theme (`GtkThemes` / `TerminalColors` turn that
off). Theme pictures are drawn by each folder's `make-art.py`.

## Credits

Started from tinywl (wlroots 0.17.1); its MIT notice is kept in
`src/visiwm.c` and files split from it. Protocol files in `protocols/`
come from wlroots 0.17.1 with their own notices. PekWM, Emerald and
Openbox source may be studied freely; code is adapted only from files
whose license allows "or later", keeping notices and marking changes.

Inspiration: PekWM, Emerald, Openbox.
