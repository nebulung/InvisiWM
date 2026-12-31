# VisiWM handoff

Updated 2026-12-31. Read this first; it is for a fresh Claude chat, or anyone,
with no memory of the earlier work. `VisiWM.md` is the original brief;
`docs/feature-plan.md` and `docs/feature-plan-decisions.md` are the approved
plan and the user's decisions. Where they disagree with this file, this file
is newer.

## Where things stand

Stitch runs VisiWM on the Mint laptop. The wallpaper, the menu and the
systembar all work there, and so do `grim` screenshots. Section G of
`docs/fix-list.md`, bugs found by a code review on 2026-12-28, is done, and so
is milestone Y, the systembar's start menu, milestone P, the port to
wlroots 0.19, and milestone H, the rest of §19.

Done and green in CI on `46431b2`:

- **Milestones 1 to 6**, and sections A to F of `docs/fix-list.md`.
- **Milestone S** (login session): screencopy, export-dmabuf, data-control,
  gamma, output management and power, session lock, idle notify and inhibit
  (`src/lock.c`, fails closed), XWayland, pointer constraints and relative
  pointer (`src/pointer.c`), X11 window types in rules, X11 size steps and
  aspect ratio, the login entry and `start-visiwm` (`session/`).
- **Milestone 7**: menus (a Super tap opens the root menu, a second closes
  it), pipe menus, search and command dialogs, texture parts, menu icons.
- **Wallpaper**: per monitor and workspace, slideshow with crossfade, the
  Wallpapers and Themes menus, and a browser with thumbnails
  (`ShowWallpaperBrowser`). Gunmetal is the default theme.
- **Blur, both steps** (`src/blur.c`): step 1 blurs the wallpaper behind
  glass and frosts over windows; step 2 is a live GLES2 blur of whatever is
  behind.
- **Settings menu**: focus, placement, snapping and more, set from the menu.
  The menu is the settings app.
- **§19 CI and fuzzing** (`.github/workflows/ci.yml`): every push runs the
  tests under ASan and UBSan, and about 120 s of libFuzzer on each parser
  (`fuzz/`: action, ctl, conf, image, menu, settings, theme; corpora in
  `fuzz/corpus/`). A crash uploads its input as the `fuzz-crashes` artifact.
  Fuzzing found and fixed nine parser bugs, each with a regression test.

## Untested on real hardware

- Monitor settings: only headless, whose monitors take any size. The list of
  resolutions, and a monitor that refuses one, need a real one.
- Pointer constraints and relative pointer (headless has no pointer).
- Focus-follows-mouse with a real pointer.
- Blur: so far seen only nested in Xephyr.
- Shadows.
- Anything since the port to wlroots 0.19: the DRM session, the lock screen
  and blur first. The laptop has an older wlroots, so it can't run the current
  build as it is (Stitch, 2026-12-29).
- The start menu: driven with a real pointer and keys in a nested X server
  only.

## Open items

- **Virtual-pointer protocol: deliberately omitted**, not missing (Stitch,
  2026-12-27). Nothing he runs needs a program to move his pointer, and §19
  keeps the boundary tight until there is a reason. Adding it later is easy;
  removing it once something depends on it is not.
- **Local fuzzing is weaker than CI's.** clang isn't installed on the laptop
  (it needs sudo), so `build-asan/fuzz_*` are plain drivers without coverage:
  run one on a file, or `-mutate SECONDS DIR`. CI finds bugs these miss. To
  reproduce a CI crash: `gh run download <id> -n fuzz-crashes -D dir`, then
  run the driver on the file.
- **Systembar, basic (Y), done Dec 28:** `bar/visiwm-bar.c`, a
  layer-shell client. Windows come from foreign-toplevel; workspaces, the
  theme name and actions come from the ctl socket, whose `watch` request
  pushes `changed` and `reload` lines. The theme's `Bar` blocks are parsed
  by theme.c (`load_bar`), with fallbacks to Popup and Menu.
- **Start menu (Y), done Dec 29:** a second panel of `visiwm-bar`.
  `bar/start_menu.c` is the model, layout, drawing and keys, with no Wayland
  in it; `src/apps.c` reads `.desktop` files and starts apps without a shell;
  `bar/icons.c` finds icons in icon themes (SVG only with librsvg). The
  `ShowStartMenu` action reaches the bar as a `start MONITOR` line on its
  `watch` connection; a `menu` line closes it. Theme keys: `StartMenu` in
  `docs/theme-guide.md`. The bar tells the compositor where its glass and
  the start menu's is through `protocols/visiwm-glass-v1.xml`, private to
  them, and `src/blur.c` blurs behind it as for a menu (`wm bar_blur`).
  A bar shows blur only where its picture lets something through.
- **Systembar settings, done Dec 29** (Stitch asked for them): Configure... in the
  bar's right-click menu (the built-in `Systembar` menu, which a menu.conf
  menu of that name replaces), `ShowBarPanel` or Settings in the menu opens
  a panel to add, remove and arrange what is on it. `bar/bar_panel.c` is the model and drawing; it
  shares the start menu's window code (`app.start`, `panel` set). It writes
  `bar-choices.conf`, read after `bar.conf`. New item: `Spacer`.
  Its Position line moves the bar to the top or bottom at once (Dec 31). Only
  what was changed there is written, so the rest still follows `bar.conf`.
  Its Window buttons line gives them app icons, with or without the title
  (Dec 31). `app_of_window` in `src/apps.c` finds a window's app by its
  app_id; an app_id is never used as a path.
- **Shortcuts on the systembar, done Dec 31** (milestone D item 4): the
  `Shortcuts` item, on the bar by default and empty until an app is pinned.
  A right click on an app in the start menu asks (`start_menu_ask`, drawn
  inside the start menu with the theme's `Menu` blocks) to open it or pin it.
  `bar-shortcuts` holds the ids (`bar/app_ids.c`, shared with the start menu's
  pins). A shortcut's own menu is a pipe menu, `--shortcut-menu ID`, whose
  lines run `--shortcut-do WHAT ID`, with the id URI-escaped as it goes in a
  shell command; the bar sees the file change through inotify.
- **Tray and status icons, done Dec 30** (Stitch asked for a tray that needs
  no other tray program, plus the status icons). `bar/tray.c`: the bar owns
  `org.kde.StatusNotifierWatcher` (queued if another has it: it then hosts
  that one's icons, and takes the name when it goes) and hosts the icons. All
  D-Bus is async in GLib's default context, polled in the bar's own loop
  (`glib_prepare`/`glib_done`). Apps' dbusmenu menus open through the new
  `ShowPipeMenu CMD` action: the bar runs itself as `--tray-menu BUS PATH ID`
  (prints a pipe menu; submenus are Pipes again) and lines run `--tray-event`.
  Bus names and paths are checked before they go in a shell command. New
  menu.conf key `Mark`. `bar/status.c`: Network (NetworkManager on the system
  bus, else /sys), Volume (`pactl subscribe` and friends: no libpulse here),
  Battery (/sys). Theme: `Bar.Tray`, `Bar.Status` (+ `Icons` folder), Hovers.
  Tests: `tray`, `tray_takeover` (Python fakes in tests/wm), `test_tray.c`;
  the wm tests now run their own session bus with no activation. Not done:
  tooltips (the bar has none yet), XEmbed icons, menu icons in tray menus.
  Stitch then wanted it as one item: Items' `Tray` ("System Tray" in the
  panel) holds the apps' icons and the three status icons; the old names
  Network/Volume/Battery and `SystemTray` read as Tray.
- **Status panels, done Dec 30** (Stitch asked for a volume slider, a network
  list, the battery's percent and right-click menus). `bar/status_panel.c`:
  rows, layout, drawing, no Wayland and no idea what they mean.
  `bar/status_view.c`: which rows, what a choice does, and the menus
  (`--status-menu KIND` prints a pipe menu, `--status-do` runs a line).
  `bar/network.c`: NetworkManager's `GetManagedObjects`, only while the panel
  is open. A network joined with a password that fails is deleted again, else
  NetworkManager would keep the wrong one. 802.1X and WEP go to the settings
  program. Theme: `StatusPanel`. Tests: `status_panel`, `network`,
  `wm status_panels`, `tests/wm/status.sh` (fakes for all three). Not tried on
  real Wi-Fi or a real battery: the VM has neither. Not done: per-app volume,
  the microphone, hidden networks.
- **Notifications, done Dec 31** (milestone E item 1). `bar/notify.c` owns
  `org.freedesktop.Notifications` (queued if another has it) and keeps up to
  50, in memory only; `bar/notify_view.c` draws a card and the list, with no
  Wayland in it. Each pop-up is a layer surface of its own
  (`visiwm-notification`), under a focused fullscreen window unless critical.
  An app is told a notification is closed only when it leaves the list, so its
  buttons work from there. A click gives the app an activation token:
  `server_new_activation_token` marks those made by a real click on a panel,
  and `activation_allowed` takes them. Actions reach the bar as
  `notifications MONITOR`, `quiet` and `clear` on its `watch` connection.
  Tests: `notify`, `wm notifications`, `tests/wm/notify.sh`. Not done: sounds,
  progress bars, keeping them across a restart of the bar.
- **Power menu, done Dec 31** (milestone E item 3). `SessionLogout` shows the
  `Power` menu of `config/menu.conf`; the start menu's Power button runs it. A
  menu with no room below the pointer now opens above it, not under it, so a
  double click can't choose a line. Tests: `wm menu_power`,
  `tests/wm/power.sh`, which uses a harmless `Power` of its own: never click
  through the real one in a nested run. Item 2 (volume pop-ups) moved to later.
- **Overview, done Dec 31** (milestone E item 5, the last). Thumbnails are
  drawn from the windows' own buffers through render passes, about 30 times a
  second at most and only when a window changed. Windows not on screen get
  their frame callbacks from `overview.c` while shown, so they stay live. A
  renderer that can't draw into a buffer shows the app's icon instead. The
  systembar only says which button the pointer is on; the compositor waits
  300 ms and draws. Tests: `wm overview_keys`, `tests/wm/overview.sh`.
- **Screenshots, done Dec 31** (milestone E item 4). `src/screenshot.c` draws
  the scene into a buffer of its own at once, without the pointer, and turns
  and joins the monitors; the picker uses the theme's `Outline` and `Popup`.
  `tools/visiwm-shot.c` writes the PNG, sends the notification, and serves each
  paste, so the compositor never waits on a disk or an app. The clipboard's PNG
  is VisiWM's own, and lasts until something else is copied. A window is taken
  as seen, with whatever covers it. Tests: `wm screenshot_kinds` (against
  `grim`), `wm screenshot_area`, `tests/wm/screenshot.sh`.
- **Calendar and a prettier start menu, done Dec 30** (Stitch asked).
  `bar/calendar.c` is the calendar's model, layout and drawing, with no
  Wayland in it; it shares the start menu's window code (`app.start.popup`).
  `ShowCalendar` reaches the bar as `calendar MONITOR`. Start menu: icons for
  search, categories and buttons, a tint for hover, no cut last row. Every
  code-drawn look with a `Picture` key takes `Radius`; tints over nothing are
  rounded (`draw_item`). A menu's labeled separator is `Menu.Heading`, and
  "No iconified windows" and the like `Menu.Note`. Separators are
  empty gaps, no line and no groove, 4 px in all: Stitch's rule (Dec 30). A theme with no
  `StartMenu` gets a roomy, round one (`widen_box`, `rounded`). Tests: `calendar`,
  `wm calendar`, `tests/wm/calendar.sh`. Not done: events in the calendar.
- **Pinned menus, done Dec 29**, as in bbLean: drag a menu by its title, or
  Insert. `src/menu_ui.c`; a pinned menu is `server->menu` only while it is in
  use, else it is in `server->pinned_menus`. They don't survive a
  restart, on purpose (Stitch, Dec 29).
- **Shadows and hover, done Dec 29:** menus, the start menu and the bar's panel
  have the windows' shadow (`src/shadow.c`). A `Hover` block a theme leaves out
  is the look it stands for, tinted (`draw_item` in `src/draw.c`).
- **Icon theme:** the start menu uses the one GTK's `settings.ini` names.
  Cinnamon keeps its choice elsewhere (gsettings), so on Mint set
  `StartMenu { IconTheme = "Mint-Y-Sand" }` in `bar.conf`.
- **wlroots 0.19 (P), done Dec 29.** What changed under us, for the next
  port or a puzzling bug:
  - A scene node lets go of its buffer once the GPU has a copy, and
    `node->buffer` is then NULL. Show our own buffers with
    `node_show_buffer` (`src/cairo_buffer.c`), never with
    `wlr_scene_buffer_set_buffer`. The tests use pixman, which hides it.
  - Windows and popups get their first configure from us, and one sent before
    the first commit, or while unmapped, aborts the compositor.
  - A listener left on anything that is destroyed aborts too:
    `stop_listening` in `src/visiwm.c`.
  - wlroots before 0.19.3 corrupts memory with its shared-memory buffers and
    the pixman renderer (no GPU). `src/shm_allocator.c` replaces them.
  - Not ours, and not fixed as of 0.20.2: an app that repositions a popup
    before its first commit aborts the compositor, inside wlroots.
- **Tests on a GPU:** change `WLR_RENDERER` in `tests/wm/test_wm.py` to
  `gles2`; all pass on a VMware virtual GPU with `XWAYLAND_NO_GLAMOR=1`,
  which that GPU's driver needs.
- **Control socket (H, step 1), done Dec 29:** `src/ctl_request.c` decides
  when a request is whole; `src/ctl.c` limits clients (32, 5 s each), refuses
  other users, and sends long replies as the client reads them. While locked,
  `action`, `type` and `menukey` are refused (Stitch, Dec 29).
- **Pipe menus (H, step 2), done Dec 29:** tests cover commands that hang,
  print without end, print junk or crash, and exiting while one runs
  (`menu_pipe*` in `tests/wm/test_wm.py`). At most 20 mistakes are logged each
  time a command runs.
- **Picture helper (H, step 3), done Dec 29:** `tools/visiwm-decode.c`, run
  once per picture by `src/decode.c`. The file comes in already open, the
  pixels go back in sealed shared memory. Wallpapers load in the background
  (30 s at most; `visiwm-ctl wallpapers` says `(loading)`); theme pictures
  share 5 s (10 s at the start), an open menu's icons 1 s. No helper, no
  pictures: nothing falls back to decoding in the compositor. The bar decodes
  its own, as before. Those deadlines are what stop a busy helper: Linux does
  not reliably act on its CPU limit (seen on 7.0 in a VM). `VISIWM_DECODE`
  puts another program in its place, for tests. A Nostromo reload takes about 0.2 s, up from 0.04 s; scaling an 8K
  wallpaper to the monitor is still done in the compositor, about 0.1 s.
- **X11 windows that never showed, fixed Dec 29** (`c0ceb42`): wlroots doesn't
  map a window whose picture came before it was paired; `handle_associate` in
  `src/xwayland.c` does. The `xwayland` test failed now and then for it.
- **The Mint VM freezes** for 4 to 5 s now and then (seen Dec 29, VirtualBox).
  A test there that counts wall time can fail for that alone; `ctl` and
  `decode` do (Dec 31: up to 19 s, seen by a second clock too).
- **Bar problems seen on the laptop** (clipped Menu button, wide workspace
  buttons, task button showing "foot"): fixed, Stitch says (2026-12-29).

## Theme direction

Stitch makes the art by hand. Claude does the engine and the metrics only.

- The current bevel and gradient art is going away. The target is flat,
  weathered hull metal and green plexiglass.
- Glass has a border of its own color, but brighter, and brightest on the
  side the light comes from (right). No metal frame or inner bevel on glass.
- The menu's spine: narrower than the mockup, no rivets, and no logos or
  lettering for now.
- Fonts (Stitch agreed, 2026-12-29): Inter for menu and bar items,
  letter-spaced small caps for titles. Mono leaves the menus.

## Build, test and run nested

    meson setup build
    ninja -C build
    meson test -C build
    ./build/visiwm -s ./build/visiwm-bar

`build-asan` is the sanitizer build (debug, `werror=false`). `README.md` has
the packages to install. Run nested from its own terminal, not VS Code's;
nested, Mod is Ctrl+Alt, and Mod+Shift+E quits. `tests/wm/README.md` explains
the window manager scripts. Nested runs use the real `~/.config`: don't pick
SetTheme, SetWallpaper or SetOption there unless you mean to change it.

## Code map

| File | What it holds |
|---|---|
| `src/server.h` | The server's state, and the functions the files share |
| `src/visiwm.c` | Startup, loading and reloading files |
| `src/ctl.c`, `src/ctl_request.c` | The `visiwm-ctl` control socket, and reading its requests |
| `src/cycle.c`, `src/outline.c`, `src/app_icons.c` | Alt-Tab: picking, the list and outline, its icons |
| `src/windows.c` | Focus, stacking, window states, tabs, rules, placement |
| `src/run.c`, `src/action.c` | Action lists: parsing and running |
| `src/keyboard.c`, `src/input.c`, `src/pointer.c` | Keys, pointer and seat, pointer constraints |
| `src/workspace.c`, `src/output.c`, `src/layer.c`, `src/foreign.c` | Workspaces, monitors, layer-shell, foreign-toplevel |
| `src/xdg.c`, `src/xwayland.c`, `src/view.h` | The two window kinds and their shared interface |
| `src/frame.c`, `src/shadow.c`, `src/parts.c`, `src/draw.c` | Frames, shadows and drawing theme parts |
| `src/theme.c`, `src/conf.c`, `src/settings.c` | Theme loader, shared parser, settings |
| `src/menu.c`, `src/menu_ui.c`, `src/dialog.c`, `src/popup.c` | Menus, dialogs, popups |
| `src/choices.c` | Picks made from the menus, kept in `choices.conf` |
| `src/monitor_conf.c` | The `Monitors` section, and where each monitor goes; applied, and tried for 15 s, in `src/output.c` |
| `src/dropdown_conf.c`, `src/dropdown.c` | Drop-down apps: the `DropDowns` section and where the window goes; starting, finding, sliding and hiding it. The frame is turned to its edge in `src/frame.c` (`turn`) |
| `src/remember.c` | Where each app's window was when it closed (`RememberWindows`) |
| `src/gtk_theme.c`, `src/terminal.c` | The theme's GTK theme, and its colors and padding for foot |
| `src/wallpaper.c`, `src/wallpaper_conf.c`, `src/blur.c` | Wallpaper and blur |
| `src/overview.c`, `src/overview_layout.c`, `src/thumb.c` | The overview (`ToggleOverview`) and the preview over a systembar button (asked for through `visiwm_preview_manager_v1` in `protocols/visiwm-glass-v1.xml`); where everything goes; a window drawn small from its own buffers, on screen or not. Pointer test: `tests/wm/overview.sh` |
| `src/browser.c`, `src/listing.c` | The wallpaper browser, in a dialog of `src/dialog.c`; folders read in a thread |
| `src/decode.c`, `tools/visiwm-decode.c`, `tools/visiwm-icon.c` | Pictures decoded, and apps' icons found, in helper programs |
| `src/screenshot.c`, `tools/visiwm-shot.c` | Screenshots: taken and picked; written, copied and pasted |
| `src/png.c`, `src/image.c` | Image loading, for the helper and the bar |
| `src/cairo_buffer.c`, `src/shm_allocator.c` | Buffers: showing Cairo pictures, and shared memory for pixman |
| `src/lock.c` | Session lock, idle notify, idle inhibit |
| `src/rules.c`, `src/place.c`, `src/snap.c` | Rules, placement, snapping |
| `bar/visiwm-bar.c`, `bar/start_menu.c`, `bar/bar_panel.c`, `bar/app_ids.c`, `bar/icons.c`, `src/apps.c` | The systembar, its start menu and settings, icons, and the installed apps |
| `bar/tray.c`, `bar/status.c`, `bar/status_panel.c`, `bar/status_view.c`, `bar/network.c`, `bar/calendar.c` | The tray, the status icons and their panels, the calendar |
| `bar/media.c` | What is playing, over MPRIS, for the volume panel and its menu |
| `bar/notify.c`, `bar/notify_view.c` | Notifications: the service, and how they are drawn |
| `session/` | Login entry, `start-visiwm`, portals config |
| `fuzz/` | Fuzz targets, the plain driver, corpora |

## Decided

- **Name:** VisiWM since 2026-12-31. It was InvisiWM and LuxaWM for a day each,
  and TrinityWM until 2026-12-29, which was too close to the Trinity Desktop
  Environment. The GitHub repo is `nebulung/VisiWM` since the same day; the
  checkout folder is still `TrinityWM`.
- **Formats:** settings and themes use `Section { Key = "value" }`, one parser.
  Theme format 2 is approved; key names are Claude's to choose.
- **Errors:** a bad file logs a warning and falls back; on reload it changes
  nothing. No file, and no malicious theme, may crash or own the session.
- **Everything VisiWM draws must be skinnable.**
- **No theme loaders for other WMs.** Don't re-propose them; if a feature
  seems to need one, flag it to Stitch instead.
- **Security (§19):** no setuid or root, ever. Lock and idle are
  security-sensitive. Report what the sanitizers find before fixing anything
  non-trivial.
- **License:** GPL-2.0-or-later. PekWM: ideas only, never code. Keep tinywl's
  MIT notice in `src/visiwm.c` and files split from it. Emerald theme art
  has no license: never commit it. Never commit
  `themes/trinitywm-nostromo-theme/` or `tests/wm/__pycache__/`; stage named
  files only.
- **wlroots:** 0.19 exactly (Stitch, 2026-12-29). Check calls against the installed headers.
- **Spelling:** American, everywhere (2026-12-31). The British keys people may
  have in their files (`Colour`, `BorderColour`, `Colours`, `TerminalColours`,
  `Centre`) still load; keep them, and their tests. `foot-colours.ini` and the
  `colour=` that `visiwm-ctl` prints keep their names: users' files and scripts
  have them.
- **Working:** small commits that each build and pass tests; push finished,
  tested work.

## Message to start the next chat with

> Run git pull and read HANDOFF.md. Milestones D and E are done. Next is
> "Later ideas" in docs/feature-plan.md: ask which to place first.
