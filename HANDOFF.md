# TrinityWM handoff

Updated 2026-12-25, as the project pauses. For someone, or a fresh Claude chat,
with no memory of the earlier work. Read this first, then `docs/fix-list.md`.
`TrinityWM.md` is the original brief. Where it and this file disagree, this
file is newer.

## Where things stand

- Milestone 1 is done. Milestones 2 to 5 are mostly built; `README.md` lists
  what works.
- Fix list: sections A (serious bugs), B (missing basics), C (window manager
  tests), D (splitting `src/trinitywm.c`) and E (docs) are done.
- TrinityWM has only run nested in a window. It has never been tried on a real
  terminal (TTY).
- This repo, github.com/nebulung/TrinityWM, is the source of truth. The laptop
  clone is `~/Projects/TrinityWM`, on Linux Mint 22.3 in an X11 Cinnamon
  session, with wlroots 0.17.1 from the distribution.

## What's next, in order

The fix list is finished: the TTY test passed on 2026-12-26.


1. **Milestone 6:** workspaces, multiple monitors, layer-shell and
   foreign-toplevel. Done so far: the workspace core (`src/workspace.c`:
   grid, names, go, send, take, last, sticky, rules, `trinitywm-ctl
   workspaces`), and the popups: one shared renderer in `src/popup.c`
   (title, rows, cell grid; theme sections Popup, Popup.Item,
   Popup.Selected, Popup.Cell, Popup.CurrentCell) used by the workspace
   popup and the Alt-Tab list (moved up from 7 by the user on 2026-12-26),
   seen through `trinitywm-ctl popups`. AddDesktop, RemoveDesktop and
   ToggleShowDesktop are in too, and layer-shell (`src/layer.c`: four
   layers, exclusive zones capped at half the monitor, the usable area in
   `output_usable()`, keyboard focus for exclusive and on-demand surfaces,
   popups, `trinitywm-ctl layers`), and foreign-toplevel (`src/foreign.c`:
   a handle per shown tab, synced on idle through `foreign_sync()`), the
   active-monitor rule (`active_output_box()`) and `General MonitorHook`,
   and theme step 5: `Shadow { Radius Colour Offset }` and `Title Shadow`
   (`src/frame.c`: eight cached pieces per look, stretched; no input).
   Shadows have not been looked at on a screen yet. M6 is otherwise done.
2. **Milestone S** (running as a login session), started 2026-12-27.
   Done: screencopy, export-dmabuf, data-control, gamma, output
   management and output power (`src/output.c`); session lock, idle
   notify and idle inhibit (`src/lock.c`, built to §19: fails closed,
   see its header comment); XWayland (`src/xwayland.c`, managed and
   override-redirect windows; shared map/unmap/destroy now in
   `windows.c`); the login entry, `start-trinitywm` and portals config
   (`session/`). `trinitywm-ctl session` shows lock, keyboard, idle
   and pointer state. Pointer-constraints and relative-pointer
   (`src/pointer.c`: live only while the window has the keyboard and the
   session is unlocked) are in, but untested on a screen: headless has no
   pointer. X11 window types match rules
   (`type=`), and dragging an X11 window's edges keeps to its resize steps
   and aspect ratio, as do maximise and rule Geometry (not fullscreen).
   Left in S: a full session on real hardware. First login worked on
   2026-12-27; there is no menu yet, as that is milestone 7.
3. **Milestone 7**, started 2026-12-27. Done: menus (`src/menu.c`,
   `src/menu_ui.c`; a Super tap opens the root menu, a second tap closes
   it; pipe menus run without waiting, killed with their process group
   after 5 s or 256 KiB), and the search and command dialogs
   (`src/dialog.c`, Mod+F and Mod+R; `Dialog` theme blocks; history in
   `$XDG_STATE_HOME/trinitywm/command-history`), and texture parts
   (`parts_texture` in `src/parts.c`: gradients, bevels and borders on
   every box, and `Frame`/`Titlebar` `Focused { … }` blocks in place of
   pictures), and menu icons (`Icon` in menu.conf, `Menu IconSize`;
   read with `png_load` in `src/png.c`). Milestone 7 is done. Then Stitch's
   own theme and systembar work. Theme loaders for other WMs were cut (2026-12-26):
   own format only, never re-propose them. Hardening rules are in
   `docs/feature-plan.md` §19; the rest of §19 waits: CI sanitizers and
   parser fuzzing after S and 7, the ctl socket audit once the command
   set stops growing, isolation alongside the systembar.

## Build, test and run nested

    meson setup build
    ninja -C build
    meson test -C build
    ./build/trinitywm -s foot

`README.md` has the packages to install. Run it from its own terminal, not VS
Code's, and click into the window first. Nested, Mod is Ctrl+Alt. Mod+Shift+E
quits, and so does closing the window. `tests/wm/README.md` explains the window
manager scripts and AddressSanitizer.

## Code map

| File | What it holds |
|---|---|
| `src/server.h` | The server's state, and the functions the files below share |
| `src/trinitywm.c` | Startup, loading and reloading files, `trinitywm-ctl` requests |
| `src/windows.c` | Focus, stacking, window states, tabs, rules, placement |
| `src/run.c` | Running action lists |
| `src/keyboard.c` | Keyboards, key bindings and chains, switching terminals |
| `src/input.c` | Pointer and seat: move, resize, frame buttons, mouse bindings, drag and drop |
| `src/workspace.c` | Workspaces and sticky windows |
| `src/output.c` | Monitors |
| `src/xdg.c` | xdg-shell windows, decorations, popups, xdg-activation |
| `src/view.h` | The window interface; XWayland would be a second implementation |
| `src/frame.c`, `src/parts.c` | The frame object and drawing its pictures |
| `src/theme.c` | Theme loader, and the plain built-in fallback theme |
| `src/conf.c`, `src/settings.c` | The shared parser, and the settings |
| `src/action.c` | Action lists for keys, mouse, rules and `trinitywm-ctl` |
| `src/rules.c` | Per-app rules |
| `src/place.c`, `src/snap.c` | Placing new windows, and snapping |
| `src/popup.c` | Themed popups: key chain, workspace, Alt-Tab list |
| `src/lock.c` | Session lock, idle notify and idle inhibit |
| `src/xwayland.c` | X11 windows: the second view implementation |
| `session/` | Login entry, `start-trinitywm`, portals config |
| `src/ctl.c` | The `trinitywm-ctl` control socket |

## Other files

| File | What it is |
|---|---|
| `TrinityWM.md` | The brief. The user's own: don't change it unasked |
| `CLAUDE.md` | Working rules: keep chats short |
| `docs/feature-plan.md`, `docs/feature-plan-decisions.md` | The full plan, approved, and the user's decisions |
| `config/trinitywm.conf` | The settings format, with the defaults |
| `config/quirks.conf` | Rules for apps that misbehave, read after the user's own |
| `docs/theme-reference.conf` | The theme format, explained key by key |
| `themes/smoke/` | The default and only theme, with its `make-art.py` |
| `docs/research/` | Notes on how PekWM, Openbox and Emerald behave |
| `Emerald Theme/` | Inspiration, on the Windows computer only. Never commit or bundle: no licence found |

## Decided

- **Name:** always "TrinityWM", never shortened to "Trinity".
- **Formats:** settings and themes both use `Section { Key = "value" }`, read by
  one parser. The comments in the files are the specification. Ask the user
  before changing either format.
- **Errors:** a mistake in a file logs a warning and falls back. On reload, a
  file with a mistake changes nothing. No file may crash TrinityWM.
- **Everything TrinityWM draws must be skinnable.**
- **Workspaces** are shared across all monitors.
- **Bar:** a separate layer-shell program, not part of the window manager.
- **Licence:** GPL-2.0-or-later. Adapt code only from files whose own header
  allows "or later", keep their notices and mark changes. PekWM is GPL-2.0
  only: take ideas from it, never code. Our files carry
  `SPDX-License-Identifier: GPL-2.0-or-later`. Keep tinywl's MIT notice at the
  top of `src/trinitywm.c`, and of each file split from it.
- **wlroots:** 0.17 exactly. Check calls against the installed headers.
- **Working:** small commits that each build and run. Commit or push only when
  the user asks.

## Message to start the next chat with

> Run git pull. Read HANDOFF.md and docs/fix-list.md, then do the next
> unfinished item. Test it, commit it, mark it done in the fix list, and stop.
