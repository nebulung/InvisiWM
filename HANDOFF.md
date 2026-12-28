# TrinityWM handoff

Updated 2026-12-28. Read this first; it is for a fresh Claude chat, or anyone,
with no memory of the earlier work. `TrinityWM.md` is the original brief;
`docs/feature-plan.md` and `docs/feature-plan-decisions.md` are the approved
plan and the user's decisions. Where they disagree with this file, this file
is newer.

## Where things stand

Stitch runs TrinityWM on the Mint laptop. The wallpaper, the menu and the
systembar all work there, and so do `grim` screenshots. Next is section G of
`docs/fix-list.md`: bugs found by a code review on 2026-12-28, none of them
reproduced yet. Start with G2, the lock screen losing the keyboard.

Done and green in CI on `46431b2`:

- **Milestones 1 to 6**, and sections A to F of `docs/fix-list.md`.
- **Milestone S** (login session): screencopy, export-dmabuf, data-control,
  gamma, output management and power, session lock, idle notify and inhibit
  (`src/lock.c`, fails closed), XWayland, pointer constraints and relative
  pointer (`src/pointer.c`), X11 window types in rules, X11 size steps and
  aspect ratio, the login entry and `start-trinitywm` (`session/`).
- **Milestone 7**: menus (a Super tap opens the root menu, a second closes
  it), pipe menus, search and command dialogs, texture parts, menu icons.
- **Wallpaper**: per monitor and workspace, slideshow with crossfade, the
  Wallpapers and Themes menus. Nostromo is the default theme.
- **Blur, both steps** (`src/blur.c`): step 1 blurs the wallpaper behind
  glass and frosts over windows; step 2 is a live GLES2 blur of whatever is
  behind.
- **Settings menu**: focus, placement, snapping and more, set from the menu.
  The menu is the settings app.
- **§19 CI and fuzzing** (`.github/workflows/ci.yml`): every push runs the
  tests under ASan and UBSan, and about 120 s of libFuzzer on each parser
  (`fuzz/`: action, conf, image, menu, settings, theme; corpora in
  `fuzz/corpus/`). A crash uploads its input as the `fuzz-crashes` artifact.
  Fuzzing found and fixed nine parser bugs, each with a regression test.

## Untested on real hardware

- Pointer constraints and relative pointer (headless has no pointer).
- Focus-follows-mouse with a real pointer.
- Blur: so far seen only nested in Xephyr.
- Shadows.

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
- **Systembar, basic (Y), done Dec 28:** `bar/trinitywm-bar.c`, a
  layer-shell client. Windows come from foreign-toplevel; workspaces, the
  theme name and actions come from the ctl socket, whose `watch` request
  pushes `changed` and `reload` lines. The theme's `Bar` blocks are parsed
  by theme.c (`load_bar`), with fallbacks to Popup and Menu.
- **Still ahead:** the bar's own advanced start menu
  (`docs/feature-plan.md`, around line 300); the rest of §19 (ctl socket
  audit once the command set stops growing).
- **Bar problems seen on the laptop:** the Menu button is clipped (padding),
  the workspace buttons stretch over half the bar, and the task button shows
  "foot".

## Theme direction

Stitch makes the art by hand. Claude does the engine and the metrics only.

- The current bevel and gradient art is going away. The target is flat,
  weathered hull metal and green plexiglass.
- Glass has a border of its own colour, but brighter, and brightest on the
  side the light comes from (right). No metal frame or inner bevel on glass.
- The menu's spine: narrower than the mockup, no rivets, and no logos or
  lettering for now.
- Fonts, proposed but not confirmed by Stitch: Inter for menu and bar items,
  letter-spaced small caps for titles. Mono leaves the menus.

## Build, test and run nested

    meson setup build
    ninja -C build
    meson test -C build
    ./build/trinitywm -s foot

`build-asan` is the sanitizer build (debug, `werror=false`). `README.md` has
the packages to install. Run nested from its own terminal, not VS Code's;
nested, Mod is Ctrl+Alt, and Mod+Shift+E quits. `tests/wm/README.md` explains
the window manager scripts. Nested runs use the real `~/.config`: don't pick
SetTheme, SetWallpaper or SetOption there unless you mean to change it.

## Code map

| File | What it holds |
|---|---|
| `src/server.h` | The server's state, and the functions the files share |
| `src/trinitywm.c` | Startup, loading and reloading files |
| `src/ctl.c` | The `trinitywm-ctl` control socket |
| `src/windows.c` | Focus, stacking, window states, tabs, rules, placement |
| `src/run.c`, `src/action.c` | Action lists: parsing and running |
| `src/keyboard.c`, `src/input.c`, `src/pointer.c` | Keys, pointer and seat, pointer constraints |
| `src/workspace.c`, `src/output.c`, `src/layer.c`, `src/foreign.c` | Workspaces, monitors, layer-shell, foreign-toplevel |
| `src/xdg.c`, `src/xwayland.c`, `src/view.h` | The two window kinds and their shared interface |
| `src/frame.c`, `src/parts.c`, `src/draw.c` | Frames and drawing theme parts |
| `src/theme.c`, `src/conf.c`, `src/settings.c` | Theme loader, shared parser, settings |
| `src/menu.c`, `src/menu_ui.c`, `src/dialog.c`, `src/popup.c` | Menus, dialogs, popups |
| `src/choices.c` | Picks made from the menus, kept in `choices.conf` |
| `src/wallpaper.c`, `src/wallpaper_conf.c`, `src/blur.c` | Wallpaper and blur |
| `src/png.c`, `src/image.c` | Image loading |
| `src/lock.c` | Session lock, idle notify, idle inhibit |
| `src/rules.c`, `src/place.c`, `src/snap.c` | Rules, placement, snapping |
| `session/` | Login entry, `start-trinitywm`, portals config |
| `fuzz/` | Fuzz targets, the plain driver, corpora |

## Decided

- **Name:** always "TrinityWM", never "Trinity".
- **Formats:** settings and themes use `Section { Key = "value" }`, one parser.
  Theme format 2 is approved; key names are Claude's to choose.
- **Errors:** a bad file logs a warning and falls back; on reload it changes
  nothing. No file, and no malicious theme, may crash or own the session.
- **Everything TrinityWM draws must be skinnable.**
- **No theme loaders for other WMs.** Don't re-propose them; if a feature
  seems to need one, flag it to Stitch instead.
- **Security (§19):** no setuid or root, ever. Lock and idle are
  security-sensitive. Report what the sanitizers find before fixing anything
  non-trivial.
- **Licence:** GPL-2.0-or-later. PekWM: ideas only, never code. Keep tinywl's
  MIT notice in `src/trinitywm.c` and files split from it. Emerald theme art
  has no licence: never commit it. Never commit
  `themes/trinitywm-nostromo-theme/` or `tests/wm/__pycache__/`; stage named
  files only.
- **wlroots:** 0.17 exactly. Check calls against the installed headers.
- **Working:** small commits that each build and pass tests; push finished,
  tested work.

## Message to start the next chat with

> Run git pull. Read HANDOFF.md and section G of docs/fix-list.md. Reproduce
> the next unfinished item, starting with G2, then fix it, test it, mark it
> done in the fix list, and stop.
