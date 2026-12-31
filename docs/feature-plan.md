# VisiWM feature plan

Status: **approved 2026-12-25**, with the choices in
[feature-plan-decisions.md](feature-plan-decisions.md); where the two differ,
the decisions win. This is the plan as it was approved, so it doesn't track
what is built: see [README.md](../README.md) and [HANDOFF.md](../HANDOFF.md).

VisiWM takes the best idea from PekWM, Openbox and Emerald in every
area, and puts them in one skinnable Wayland window manager. It should also
load all three WMs' themes.

Sources: [openbox-behaviour.md](research/openbox-behaviour.md),
[pekwm-behaviour.md](research/pekwm-behaviour.md),
[emerald-themes.md](research/emerald-themes.md),
[pekwm-openbox-themes.md](research/pekwm-openbox-themes.md),
[theme-format-2-proposal.md](theme-format-2-proposal.md).

Licence rule:
- Openbox's core `openbox/*.c` files are GPL-2.0-or-later, so their code may
  be adapted, keeping notices and marking changes. Its `actions/*.c` files
  have no header, so we reimplement them from their behaviour.
- PekWM is GPL-2 only, so we take its ideas, never its code.
- Emerald's engine code is "or later". Its themer and headers are study only.

Each line below gives the pick, then where it comes from: **OB** for
Openbox, **PK** for PekWM, **EM** for Emerald, **new** for our own idea.

## 1. Config files

- Keep the format 1 block syntax, `Section { Key = "value" }`. It is
  already close to PekWM's. (PK)
- Use one parser for every file: settings, keys, mouse, menus, rules and
  theme. (PK)
- Add comments (`#`, `//`, `/* */`), `INCLUDE = "file"`, variables
  `$name` with `$_ENV` for the environment, and templates
  (`Define` / `@name`). Variables get a loop guard, which PekWM lacks. (PK)
- Layering: a system file holds the defaults, and the user file holds only
  their changes. Upgrades then never mean editing user files. (PK)
- Built-in fallback bindings, so a missing or broken config still lets you
  open a terminal and quit. (OB)
- A bad entry logs a warning, is skipped and never stops startup. The
  error is also shown on screen. (OB)
- Reload by action, by SIGHUP or by the CLI. Only changed files are
  re-read. If the new config is broken, the old one stays. (PK + OB)
- `COMMAND = "cmd"`, where a command's output becomes config, is allowed
  for menus only. It runs async, with a timeout. (PK, made safe)

## 2. Actions: one language for everything

- A binding, menu item, rule or CLI call holds a list of actions, run in
  order. (OB + PK)
- One action parser is shared by keys, mouse, menus, the command dialog
  and the CLI. (PK)
- Each action declares where it is legal (window, root, menu…), and the
  parser rejects misuse with a clear message. (PK)
- `If` / `ForEach` / `Stop`, with queries on state, app_id, title, desktop
  and monitor. This allows run-or-raise or "minimise all others" without a
  scripting language. (OB)
- Action set: Openbox's full list (survey §Actions) plus PekWM's extras:
  - FillEdge, MaxFill, GrowDirection
  - SetGeometry with %
  - tab actions
  - FindClient, ShowSearchDialog, ShowCmdDialog
  - SetOpacity
  - WmSet, for runtime overrides
  - Setenv
  - SendKey, through virtual keyboard

  Names use Openbox's spelling where both WMs have the action. (OB + PK)
- Execute passes the window's pid and id, plus an xdg-activation token so
  launched apps get focus correctly. (OB + PK, adapted)

## 3. Keyboard

- Syntax: Openbox's `W-S-a`. It is shorter than PekWM's
  `"Mod4 Shift a"`. Both are parsed, so PekWM key files can be imported.
  Keys are matched by keysym through xkbcommon, so layout changes just
  work. (OB, adapted)
- Key chains, nested without limit. (OB + PK)
- Additions:
  - a 3 s timeout and an abort key (OB)
  - a popup listing the keys typed so far, after 1 s (OB)
  - `chroot`, which stays inside a chain to give modal keymaps such as a
    resize mode (OB)
- Context keymaps (MoveResize, Menu, Dialog) fall back to Global. PekWM's
  bug that stops chains in those contexts is not copied. (PK)
- Per-binding `repeat`. `grab=no` passes the key through to the app. (OB)
- A key that is both a binding and a chain prefix is rejected at load
  time. (OB)
- Honour keyboard-shortcuts-inhibit, so VMs and remote desktops can take
  all keys. (new)

## 4. Mouse

- Bindings are context × button × event → action list. (OB + PK)
- Contexts are Openbox's set (Titlebar, each edge and corner, each button,
  Client, Frame, Root…) plus PekWM's screen-edge zones (EdgeSize).
  (OB + PK)
- Events:
  - Press, Release, Click, DoubleClick and Drag (with a threshold) (OB)
  - Enter, Leave and EnterMoving, where a dragged window hits a screen
    edge (PK)
- Context fallback: an unbound corner falls back to its edge, and an
  unbound button falls back to the Titlebar. Fewer lines to write. (OB)
- Maximised windows: titlebar corners act as the nearby buttons (Fitts's
  law), and there are no resize zones. (OB)
- Focus model is plain mouse config. Sloppy focus = `Enter = Focus`.
  Shipped as two example files. (PK)
- Scroll arrives as axis events, mapped to Up/Down buttons. (adapted)

## 5. Per-app rules (autoproperties)

- Match on app_id and title. Role, instance and type are used only for
  XWayland. (adapted)
- Regexes, with `/re/i` and `/re/!` for case-insensitive and inverted
  matches. (PK)
- Every matching rule applies in file order. A later rule overrides only
  the values it sets, and `default` means leave alone. This lets you layer
  general rules, then specific ones. Openbox's bug where a later rule wipes
  an earlier size is not copied. (OB, with PekWM's survey agreeing merge
  is friendlier)
- When rules apply: New, Transient, Workspace and Reload. (PK)
- A rule can be limited to some workspaces. (PK)
- Properties: Openbox's set plus PekWM's: (OB + PK)
  - geometry in % (frame or client size)
  - per-app placement list
  - opacity
  - Skip (snap, menus, focus cycling, taskbar)
  - Allowed/DisallowedActions
  - CfgDeny, to ignore an app's maximize, fullscreen or activation
    requests
  - Group
- TitleRules: a regex rewrites the shown title. (PK)
- DecorRules: pick a theme variant per app. (PK) This ties into theme
  step 4.
- A system quirks file loads after the user's file. (PK)
- A CLI command lists open windows with their app_id and title, so writing
  rules is easy. (OB obxprop idea)

## 6. Frames and tabs

- Build the frame/client split now: every window sits in a frame that can
  hold several clients as tabs. PekWM warns that adding it later is
  expensive. (PK)
- A new window joins: a tagged frame → a rule's group → a new frame. (PK)
- Tagging (one frame swallows new windows), marking + AttachMarked,
  dragging a tab onto another frame, and detach or detach-and-split. (PK)
- The frame owns geometry and state. Inactive tabs resize lazily. (PK)
- Default: autogrouping off. One window, one frame, as now.

## 7. Focus

- MRU focus list. A new window goes second when it doesn't take focus.
  (OB)
- Options:
  - FocusNew, FocusNewChild (OB + PK)
  - follow-mouse with a delay and raise-on-focus (OB)
  - focus is never moved by the scene changing under the pointer, only by
    real motion (OB)
- Focus-stealing prevention: Openbox's policy (relatives, other desktop,
  user active within 1 s) and PekWM's ms setting. On Wayland the input is
  xdg-activation tokens. A refused activation turns into urgency.
  (OB + PK, adapted)
- Fallback after close: window under the pointer (sloppy) → MRU on this
  desktop. Raise after close: Always/Never/IfCovered. (OB + PK)
- Each workspace remembers its last focused window. (PK)
- Modal dialogs take focus from their parent. (OB)
- Directional focus uses Openbox's scoring. (OB, GPL2+ code)

## 8. Stacking and layers

- Layers: desktop < below < normal < above < fullscreen. Each is a
  wlr_scene tree, interleaved with layer-shell. (OB + PK)
- Fullscreen stays on top only while it or its dialog is focused, so
  Alt-Tab over a game works. (OB)
- Raise keeps modals and transients above their parent. Lower pushes the
  family down together. (OB)
- A new unfocused window goes just under the focused one. (OB)
- The RaiseLower action. (OB)

## 9. Placement

- An ordered fallback list of methods, with a per-app override, e.g.
  `"CenteredOnParent Smart UnderMouse"`. (PK)
- "Smart" = Openbox's least-overlap search, adapted from its code. It
  beats PekWM's first empty spot. (OB, GPL2+ code)
- Other methods: Centered, CenteredOnParent, UnderMouse, MouseNotUnder.
  (PK + OB)
- Monitor choice: rule > parent > configured (mouse/active/primary). (OB)
- Keep at least 10% on screen, never push a titlebar above the top edge,
  shrink oversized windows to fit. (OB)

## 10. Move, resize, snap

- Snapping has separate Attract and Resist distances for windows and for
  edges, with two-tier edges (usable area, then the physical edge).
  (PK + OB)
- Dragging a maximised edge away unmaximises that axis, and dragging back
  remaximises it. (OB)
- Esc cancels a move or resize to the original geometry, and Enter
  commits. (OB)
- Keyboard move/resize mode: arrows, Ctrl for 1 px, Shift to jump to the
  next edge. (OB)
- Mod+drag resize picks the corner from the pointer's quadrant. (Already
  done.)
- Status popup with the size or position, in cells for terminals. (OB + PK)
- Edge warp: hold a dragged window at the screen edge to switch desktop.
  (OB + PK)
- Maximise horizontally or vertically. Also:
  - MaxFill (grow to the neighbouring windows) (PK)
  - FillEdge (N% of an edge, a light form of tiling) (PK)
  - MoveToEdge, GrowToEdge, MoveResizeTo with % (OB)
- Shade (roll up to the titlebar). (OB + PK)

## 11. Workspaces and monitors

- A workspace grid (rows × cols), names, wrap rules,
  back-and-forth. (PK + OB)
- "Last workspace" is recorded only after 750 ms there. (OB)
- A popup with the name and a mini grid on each switch. (OB + PK)
- Sticky (omnipresent) windows. Show-desktop with two modes. (OB)
- Add or remove workspaces at runtime. (OB)
- Usable area = output − layer-shell exclusive zones − per-output margins.
  Zones are capped at half the screen. (OB, adapted)
- The active monitor is the one with the moving window, else the focused
  window, else the pointer. (OB)
- Hooks run a script on monitor changes, async. (PK)
- Taskbars and pagers via wlr-foreign-toplevel. Workspaces are exported
  once wlroots has ext-workspace. (adapted)

## 12. Menus

- One menu file model: root menu, window menu, named menus, separators
  with labels, icons. (OB + PK)
- Dynamic menus: a command's output is a menu, rebuilt each time it opens.
  It runs **async** with a timeout. Both originals freeze the WM.
  (OB + PK, fixed)
- Built-in menus:
  - window menu (OB)
  - window list: per desktop or combined (OB)
  - iconified list (PK)
  - attach-to-frame lists (PK)
  - theme picker (PK)
- Keyboard: `_X` mnemonics, arrows, number keys. Ctrl+select keeps the menu
  open. Press-drag-release. Submenus flip at the screen edge. (OB + PK)
  All done by Dec 27; number keys and Ctrl last (a digit that is a
  line's own key letter keeps to it; choices that reload, such as
  Settings, still close the menu, as every reload does).
- Menus are drawn by the compositor and skinned by the theme. (new)
- Own menu format only: no Openbox `menu.xml` or PekWM `menu` import (cut
  2026-12-27). Pipe menus cover menus built by scripts.

## 13. Window cycling and dialogs

- Alt-Tab with:
  - a list or icon popup and a temporary raise (OB)
  - release to commit, Esc to cancel (OB)
  - live updates (OB)
  - optional all desktops (OB)
  - a target outline (OB)
- Search dialog: type to filter window titles, Enter jumps to the window.
  Cheap and very useful. (PK)
- Command dialog: input runs as an action, or else as a command. It has
  history and Tab completion. (PK)
- Not responding: ping after a close request, show "[Not Responding]",
  offer End Process. (OB, adapted)
- Urgency: the frame switches to the theme's Attention look until it is
  focused. (PK + OB)

## 14. Control, session, startup

- `visiwm-ctl` over a Unix socket, using the same action parser. It can
  run actions, list windows and reload. Build it early, since it helps
  testing. (PK + OB)
- Autostart: a `start` script, then XDG autostart. (PK + OB)
- Flags: `-c`, `-s` (done), plus `--debug`. (OB)
- Remember window geometry per app_id, optional. (OB idea, portable part)
- A UI scale factor for the WM's own UI, on top of per-output scale. (PK)
- Running as a login session (milestone S):
  - `visiwm.desktop` in `wayland-sessions` and a `start-visiwm`
    script that sets the environment and imports it into systemd/dbus.
  - XWayland, with the X11 window types and size hints mapped to rules.
  - ext-session-lock (swaylock), idle-notify and idle-inhibit.
  - screencopy and export-dmabuf, so xdg-desktop-portal-wlr can do
    screenshots and screen sharing; data-control for clipboard managers.
  - output-management (wlr-randr, kanshi) and gamma control.
  - pointer-constraints and relative-pointer for games.
  - Tested on a TTY on real hardware, not only nested.

## 15. Themes

- Format 2 build order stays as approved, steps 1–5 (step 1 done).
- A "texture" part type: solid colour, gradient (horizontal, vertical,
  diagonal, pipe…), bevel and border, so our own themes can avoid PNGs.
- **Own format only** (Stitch, 2026-12-26). No PekWM, Openbox or Emerald
  theme loaders, parsers or compatibility shims. The lineage lives in the
  design: Emerald's transparency with blur, pixmap parts and buttons as
  artwork. If a feature ever seems to need a loader, ask Stitch first.
- Direction Stitch is exploring (context, not a build order): split-material
  frames, menu and systembar: gunmetal textured hull paneling plus smoked
  green plexiglass, a pinstripe along the seam, LED-gradient glass borders
  (brightest at the light source), optional blur behind glass. Flat
  futuristic geometry, minimal bar. Palettes: amber/gold, Nostromo green.
- Systembar: its own advanced start menu, pixmap-skinnable, separate from
  the root menu. Pixmap support throughout the bar. Done Dec 29.
- No day/night theme variants (Stitch, 2026-12-29).
- Theme-set wallpaper, optional. (PK)
- We never bundle third-party themes or unlicensed theme artwork.

## 16. Not carried over

These don't fit Wayland, or have a better Wayland replacement:
- Openbox's dock and PekWM's harbour (dockapps). Layer-shell panels
  replace them.
- In-place restart that keeps windows. A Wayland compositor can't restart
  without closing every app, so reload must cover everything.
- XSMP sessions.
- X property tricks (`$@ATOM`, Xresources).
- Passive grabs and client restack requests.
- Size increments and aspect ratios. These are XWayland only. Kept when
  dragging, maximising and by a rule's Geometry (Dec 27); not fullscreen.

## 17. Proposed milestones

Each milestone is a set of small commits that build and run nested.

| # | Milestone | Theme steps alongside |
|---|---|---|
| 2 | Config parser upgrade (comments, INCLUDE, variables, templates, layering); action lists + one parser; reload; `visiwm-ctl` | Step 2: Fill, Attention key |
| 3 | Keys (chains, chroot, popup); mouse contexts × events; context fallback; If/ForEach | — |
| 4 | Frame/client split, tabs, grouping; shade, maximise, iconify, sticky, above | Step 3: buttons and states |
| 5 | Per-app rules; placement list + Smart; snapping; keyboard move/resize; layers; focus policy; urgency | Step 4: variants |
| 6 | Workspaces, multi-monitor, layer-shell, foreign-toplevel, Alt-Tab popup | Step 5: shadows |
| S | Session: login entry, XWayland, lock, idle, screencopy and portals, clipboard, output management (§14). After this it can replace the desktop. | — |
| 7 | Menus (incl. dynamic), search and command dialogs; a Super tap opens the root menu | Texture parts; theme keys for menus and dialogs |
| W | Wallpaper, native and per monitor (Stitch, Dec 27). Before B: blur is only as good as what's behind the glass. | Theme `Wallpaper` suggestion and fallback colour |
| B | Blur behind glass, our own pass on stock wlroots (Stitch, Dec 27). | Theme blur keys |
| Y | Systembar with its own advanced start menu, separate from the root menu; pixmap-skinnable throughout (§15). | Theme keys for the bar and start menu |
| P | Port from wlroots 0.17 to 0.19 (Stitch, Dec 29), one version only. | — |
| H | Rest of §19: control socket audit (once Y settles the command set); image decoding and pipe-menu scripts isolated so a hang or crash can't wedge the compositor. | — |
| V | More Nostromo finish (§15); the theme was removed Dec 31. Day/night variants were cut (Stitch, Dec 29). | — |
| D | Daily use: window positions, icon-only window buttons, pinned shortcuts, a fuller Alt-Tab, a wallpaper browser (Stitch, Dec 30). Details below. | Theme keys for each new part |
| E | Desktop essentials, after D: notifications, volume and brightness pop-ups, power menu, screenshots, overview, drop-down apps, monitor settings, media controls (Stitch, Dec 30). Details below. | Theme keys for each new part |

Milestones 2–B are done (Dec 27), and Y and P (Dec 29). Y, H and V were added Dec 27 in that order
(Stitch). The letters are just labels.

### Milestone D: daily use (Stitch, Dec 30)

Asked for by Stitch; all done Dec 31. Each option goes in the menus as well as
the settings files, and everything drawn is skinnable, hover included.

1. New windows start centred, as an option. Done Dec 31: Settings > New
   windows open > In the centre (`Placement = "CenteredOnParent Centered"`).
2. Windows remember their size and position, as an option (§14). Kept per
   app, across restarts. A rule's Geometry wins over what's remembered, and
   a window never opens off screen when a monitor is gone.
   Done Dec 31: Settings > Remember size and place (`RememberWindows`, off
   by default). A rule's Placement or Monitor wins too. The places are in
   `~/.local/state/visiwm/windows`.
3. Window buttons on the systembar as icons only, without text labels, as an
   option in the systembar's settings. The buttons show only text today, so
   they need app icons first. Done Dec 31: Configure... > Window buttons:
   Text, Icons, or Icons and text (`WindowButtons` in `bar.conf`; Text by
   default). Themes size the icon with `Bar.Task`'s `IconSize`.
4. Pinned shortcuts on the systembar: apps that start with a click.
   Done Dec 31: right-click an app in the start menu > Pin to systembar;
   right-click it on the bar to move or unpin it. They are the `Shortcuts`
   item, on the bar by default; themes draw them with `Bar.Shortcut`.
5. A robust Alt-Tab. There now: a list of titles in the order last used,
   iconified windows included, on the current workspace. From §13: icons,
   Esc to cancel, live updates, optionally all workspaces, an outline of the
   window picked. Done Dec 31: a window is only shown and outlined while Alt
   is held, and focused when it is let go (`src/cycle.c`). Settings > Alt-Tab
   list, Alt-Tab outline (`CycleOutline`) and Alt-Tab goes through
   (`CycleWorkspaces`). Themes: `Popup.Item`'s `IconSize`, and `Outline`.
   Icons are found by `visiwm-icon`, a helper program like `visiwm-decode`.
6. Browse for a wallpaper anywhere on the disk. There now: the Wallpapers
   menu, which starts only from a few set folders and lists file names.
   Done Dec 31: Wallpapers > Browse... (`ShowWallpaperBrowser`): places,
   thumbnails, and a line to type a name or a path in (`src/browser.c`).
   Themes draw it with the `Browser` blocks.
7. Systembar placement, as an option in the systembar's settings: top or
   bottom. Done Dec 31: Configure... > Position.

### Milestone E: desktop essentials (Stitch, Dec 30) — done Dec 31

Asked for by Stitch; started Dec 31, after D. Everything drawn is
skinnable, hover included. Items 1 to 3 are the suggested start.

1. Notifications of our own, in the theme's style, with a history opened
   from the tray and a do-not-disturb switch. Done Dec 31: `visiwm-bar` is
   the notification service (`bar/notify.c`). The bell in the tray opens the
   list; Configure... picks the corner. Actions `ShowNotifications`,
   `ToggleDoNotDisturb`, `ClearNotifications`; themes: `Notification` and
   `NotificationPanel`.
2. Volume and brightness pop-ups: moved to "Later ideas" below (Stitch,
   Dec 31).
3. A power menu in the start menu: lock, log out, suspend, restart, shut
   down. Done Dec 31: the start menu's Power button, or the `SessionLogout`
   action, opens the `Power` menu of `menu.conf`. It takes two clicks, so a
   stray one can't restart the computer. Themes draw it as any menu.
4. A screenshot tool: an area, a window or the whole screen, saved or
   copied. Done Dec 31: the `Screenshot` action, on Print (the monitor),
   Shift+Print (drag an area, or click a window) and Alt+Print (the window),
   and in the root menu. Saved and copied both, unless the Settings menu says
   otherwise. Themes: `Outline` and `Popup`. No outside program.
5. An overview: one key shows every window as a live thumbnail, across
   workspaces, to click or drag. The same thumbnails when hovering over a
   systembar window button. Done Dec 31 (`src/overview.c`): `ToggleOverview`,
   on Mod+Tab. Themes: `Overview` and `Preview`.
6. Drop-down apps: one key slides an app down from the top of the screen and
   hides it again. Works for any app, each with its own key, size and
   position; a terminal (foot by default) is the ready-made one. No terminal
   of our own. Nothing starts until its key is first pressed. Built without
   the slide first; the slide is then an option that can be switched off.
   Looks decide whether this succeeds (Stitch, Dec 30):
   - It follows the theme closely, with its own skinnable frame: border,
     rounded corners, shadow, blur and opacity, plus the theme's terminal
     colours and padding. Unset keys fall back to the theme's window look.
   - Settings, in the menus as well as the file: key, app, width, height,
     screen edge, alignment along it (left, centre, right), gap from the
     edge, and which monitor. It keeps clear of the systembar and is left
     out of its window buttons and Alt-Tab.
   - The key binding and window rule tried on Dec 30 worked for show, hide
     and following workspaces. It has a frame without a titlebar, flush with
     the top (`Variant Borderless`); Stitch calls it a good start that needs
     beautifying. No slide yet.
   - It shares the theme's pixmap borders (Stitch, Dec 30): the sides, bottom
     and corners come from the same frame images as the windows, without the
     titlebar part. Code-drawn borders only where a theme has no images.
   - It matches the theme's GTK theme, as in Imperial Amber: a GTK app loads
     it, and a terminal, which can't, takes colours that match it.

   Done Dec 31 (`src/dropdown.c`): Settings > Drop-down apps, the `DropDowns`
   section, `ToggleDropDown`; the terminal is on Mod+grave. The frame is the
   theme's `Borderless` one, turned to the edge, or its own `Variant DropDown`.
   `DropDownSlide = "no"` switches the slide off.
7. Monitor settings in the menu: resolution, scale and arrangement. Done
   Dec 31: Settings > Monitors, the `SetMonitor` action and the `Monitors`
   section of visiwm.conf (`src/monitor_conf.c`). A new resolution or scale
   goes back after 15 seconds unless kept. Windows go along when their
   monitor moves.
8. Media controls in the tray: song title, play/pause and skip, beside the
   volume slider. Done Dec 31: under the slider in the volume panel, and in
   its right-click menu, for any player that speaks MPRIS (`bar/media.c`).
9. Changing the theme changes the desktop with it: the theme's wallpaper, or
   its colour if it has no picture. Today a wallpaper picked by the user
   wins over every theme. Instead, a pick made after the change holds until
   the next theme change.
   Done Dec 31. An `Image` written in visiwm.conf still wins; picking the
   theme already in use keeps the pick.

### Later ideas (Stitch, Dec 31)

Not in a milestone yet; to be placed after E. Both are optional and set by
the theme, with an off switch in the menus as well as the settings file.

1. Animations: short fades or slides when windows open, close or minimize,
   with the style and speed set by the theme.
2. Theme sounds: for opening, closing and minimizing windows.
3. Maybe: volume and brightness pop-ups, a themed bar shown briefly when
   those keys are pressed (was milestone E item 2; moved Dec 31). The
   systembar's volume icon already follows the keys, so this is only for the
   exact level at a glance, or when the bar is covered.

### Milestones W and B (Stitch, Dec 27)

Requirements for both:
- Distro-agnostic: builds and runs anywhere wlroots 0.19 does. No fork, no
  vendored or unpackaged dependency. Optional libraries are detected at
  build time and left out cleanly.
- Blur is an enhancement. Where it can't run (no GLES2, a build without
  it, a setting off) the glass is drawn plain, never a failure.
- The scene code under screencopy and the lock screen is not replaced or
  patched. Blur adds nodes of our own; wlroots still renders the frame.
- Blur touches only surfaces VisiWM draws, the systembar and its start
  menu included (required by Stitch, Dec 29; done). Glass where text is read
  stays near-opaque or frosted.

W, wallpaper (whole list approved; all done Dec 27):
1. Loader and one wallpaper: PNG, and JPEG through libjpeg when present.
   Size checked in the header before decoding, hostile headers refused
   (§19, as for theme pixmaps). Drawn in a tree under layer-shell's
   background layer, so swaybg and the like still cover it.
2. Fill modes Fill (crop, with a focal point), Fit, Stretch, Tile, Center.
3. Per monitor and per workspace, most specific section wins.
4. Fallback: a missing or broken image gives a solid colour, the user's,
   else the theme's; never black, never a crash. A theme may suggest a
   wallpaper; the user's setting wins. Live through `visiwm-ctl reload`.
5. Optional slideshow: a folder on a timer, with a crossfade.

B, blur:
1. Wallpaper blur: each glass part gets a backdrop node beneath it showing
   a blurred copy of VisiWM's own wallpaper, computed once per image on
   the CPU. Works with every renderer. Done Dec 27 (src/blur.c): the
   picture is shrunk and box-blurred three times each way, kept with the
   drawn wallpaper; each glass picture's glass (pixels Glass% opaque or
   more, not fully opaque, the window's own area left out) is cut into at
   most 96 rectangles, each a scene buffer of ours that takes no input.
   Before each output draws, one walk of the scene in drawing order tells,
   per rectangle, desktop (blurred wallpaper) from anything else (theme
   Frost). Unchanged scenes cause no damage. `visiwm-ctl glass` shows
   it; `General { Blur = "no" }` turns it off.
2. Live blur: on the GLES2 renderer, what lies under the glass (windows
   included) is rendered off screen and blurred with our own shader.
   Elsewhere step 1 stays. Done Dec 27, without a shader of our own: for
   each glass picture, everything drawn before it (the walk's list, its
   own backdrop left out) is drawn again at half size into buffers from
   VisiWM's allocator through wlroots' public render passes, then
   halved and doubled with bilinear draws (about log2 of the radius
   times), which blurs. So it runs on any renderer that can read back
   what it draws, pixman (the tests) and GLES2 checked, likely Vulkan.
   Drawn again only when the output's damage since its last frame reaches
   the glass; our own redraw goes out with that frame, so an idle desktop
   stays idle (tested). Not while locked. Any failure logs once and falls
   back to step 1 for the session. `General { LiveBlur = "no" }` keeps
   step 1.

Stitch, Dec 27: until step 2 runs, glass over a window is plain frosted,
never blurred wallpaper ("x-ray" glass reads as a bug: it shows what isn't
behind it). Blurred wallpaper only where the desktop is what's behind.

### The menu is the settings app (Stitch, Dec 27)

"It'll need a theme selector in the menu. bbLean had great configuration
options in its menus."

1. A Themes submenu: every theme in ~/.config/visiwm/themes/ and the
   installed themes folder, the current one marked. A click applies it
   live, no restart and no config editing; the choice is kept. Done Dec
   27: the SetTheme action writes choices.conf, which VisiWM reads after
   visiwm.conf (never editing the user's file), and puts it back if the
   theme doesn't load. Later choices go in the same file.
2. The same pattern for wallpaper, per monitor. Done Dec 27: a Wallpapers
   menu per monitor (a line per monitor when there are several) with
   "From the settings", "Colour only" and the picture folders
   (~/.config/visiwm/wallpapers, the shown picture's folder,
   /usr/share/backgrounds), browsable, each with "Slideshow of this
   folder". SetWallpaper writes `Wallpaper.<monitor> Image` to choices.conf;
   the way to the choice is marked. Thumbnails as icons are later work.
3. Later: bbLean-style configuration in the menu generally (focus model,
   placement and so on). Done Dec 27: a built-in Settings menu (in Root)
   with focus model (click, follows the mouse, follows and raises), new
   windows take focus, placement, monitor to open on, edge and window
   snapping, workspace count and wrap, Alt-Tab list, blur and live blur.
   Each offers "From the settings" and its values, the chosen one
   marked; SetOption NAME "VALUE" writes choices.conf as the Themes menu
   does. Only names and values in src/options.h are accepted, so a menu
   (or a program piping one) can't write anything else, such as
   MonitorHook. Adding a setting is one line there.

## 18. Decisions needed from you

1. Is the whole plan approved, or do you want changes per area?
2. Keep the format 1 block syntax for every config file (recommended), or
   use something else?
3. Key syntax: Openbox `W-S-a` (recommended, with PekWM files importable)
   or PekWM's `"Mod4 Shift a"`?
4. Per-app rules: merge in order (recommended) or first match wins
   (PekWM)?
5. Workspaces: one set shared by all monitors (both WMs) or one set per
   monitor (the usual Wayland way)?
6. Dialogs and menus drawn by VisiWM (themeable, recommended), or as
   separate layer-shell apps?
7. XWayland: which milestone? It makes X11 apps, window types and size
   hints work. Recommended: after milestone 5.
8. Add the texture part type and the three theme loaders to the theme
   build order as listed in §15? (Loaders later cut, 2026-12-26: see §15.)

## 19. Hardening

Stitch, 2026-12-27: the WM must be hardened against memory-safety bugs
such as buffer overflows. A malicious theme or config must not own the
session.

- Build flags always on: `-Wall -Wextra -Werror`,
  `-fstack-protector-strong`, `-D_FORTIFY_SOURCE=3`, full RELRO, PIE,
  `-fcf-protection` where supported.
- Parsers (config, theme, menu) are the attack surface: bounds-checked, no
  unbounded string functions, oversized input rejected early.
- Control socket: same user only, tight permissions, every command
  validated as hostile. Audited Dec 29: whole requests only, limits on
  clients and time, SO_PEERCRED, and no actions while locked.
- Pixmap decoding: a maintained decoder, capped dimensions, header fields
  never trusted.
- ASan + UBSan builds in CI, with the test suite run under them. Done
  Dec 27: .github/workflows/ci.yml, now Ubuntu 26.04 (wlroots 0.19, as
  Mint 27), UBSan errors fatal.
- Fuzz the config and theme parsers (libFuzzer or AFL++, through Meson).
  Done Dec 27: fuzz/ has targets for the config parser, action lists
  (with a print-and-parse-again check), settings, menus and pipe menus,
  themes and pictures. CI fuzzes each for two minutes with libFuzzer
  (clang, -Dfuzz=libfuzzer); without clang, fuzz/driver.c runs the seeds
  as tests and has a crude mutator (-mutate SECONDS). First finds, all
  fixed: names with spaces printed without quotes; SetTheme took a path
  where only a folder's name belongs; and "If;" (or "ForEach;") parsed
  as an action with no lists, which crashed VisiWM when run.
- Risky work (image decode, pipe-menu scripts) isolated where practical; a
  hanging or spewing script must not wedge the compositor. Done Dec 29:
  pictures are decoded by visiwm-decode, one run each, with limits on
  memory, CPU time and time in all; its answer is checked as hostile, and
  the compositor never decodes one itself (src/decode.h).
- No setuid or root, ever. Lock and idle (milestone S) are treated as
  security-sensitive, not just features.
