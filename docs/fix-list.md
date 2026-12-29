# Fix list: before milestone 6

Written 2026-12-26 from reading the code at 77185b3. **Nothing here has been
reproduced:** the review PC can't build TrinityWM. For each bug, reproduce it
first, then fix it. If one turns out not to be real, say so and strike it out.

One commit per item. Each must build, pass `meson test -C build` and run
nested. Functions are named rather than line numbers, as lines will move.
Check wlroots calls against the installed 0.17.1 headers.

## A. Bugs, in this order

**Done 2026-12-25.** All six were real, and each was reproduced before it was
fixed. `NextWindow` and `PreviousWindow` are on Alt+Tab and Alt+Shift+Tab, and
on Mod+N and Mod+P, which also work nested (the user's choice). Two bugs not
listed here were found and fixed on the way:

- A fullscreen window getting focus back crashed TrinityWM.
- After Detach or AttachClientInNextFrame, no window counted as focused.

### 1. Reload can use a freed theme
- **Where:** `reconfigure()` in `src/trinitywm.c`.
- **Cause:** it calls `frame_set_theme()` only for windows in
  `server->views`, which holds mapped windows, then destroys the old theme. A
  window that is still opening, or was unmapped, keeps `frame->base` and
  `frame->theme` pointing at freed memory, and uses them when it maps.
- **Reproduce:** build with `-Db_sanitize=address,undefined`. Use a client that
  unmaps its window and maps it again; reload in between.
- **Fix:** keep a list of every frame on the server and update them all before
  `theme_destroy(old)`.
- **Done when:** the steps above run clean under AddressSanitizer.

### 2. A minimised window can't be brought back
- **Where:** `xdg_toplevel_request_minimize()`, `view_iconify()`; `NextWindow`
  is still in the `planned` list in `src/action.c`.
- **Cause:** apps with their own minimise button can hide themselves, but no
  default key focuses a hidden window. Only a hand-written `ForEach` can.
- **Fix:** build simple `NextWindow` and `PreviousWindow` actions that include
  minimised windows, without the popup for now. Cycling must not reorder the
  focus list until the modifier is released, or it only swaps two windows.
- **Ask the user** which default keys to use. Nested, Cinnamon may take Alt+Tab.
- **Done when:** a window minimised from its own button comes back by keyboard.

### 3. Dragging out of a window loses the pointer
- **Where:** `process_cursor_motion()`.
- **Cause:** while a button is held in an app, motion still goes to whatever is
  under the pointer, and focus is cleared over a frame or the desktop. Text
  selection and scrollbars stop at the window's edge.
- **Fix:** while `press.active && !press.swallowed`, keep sending motion to the
  surface that got the press, in its own coordinates, until every button is
  up. Handle that surface being destroyed meanwhile. A drag and drop (B2) must
  be exempt, as it needs to enter other windows.
- **Done when:** a selection in `foot` keeps extending outside its window, and
  releasing out there ends it.

### 4. Maximised and fullscreen windows don't refit
- **Where:** `rescue_views()`, called from `layout_change()`.
- **Cause:** it skips maximised and fullscreen windows, and nothing else
  resizes them when a monitor changes size or goes away.
- **Fix:** call `apply_geometry()` for them, and bring their `restore` box back
  on screen too. Minimised windows are also skipped: fix them here or when
  they are shown again.
- **Done when:** resizing the nested window refits a maximised window.

### 5. App menus can open off the screen
- **Where:** the popup branch of `server_new_xdg_surface()`.
- **Cause:** popups are never constrained to the monitor.
- **Fix:** use `wlr_xdg_popup_unconstrain_from_box()` with the monitor's box in
  the parent window's coordinates. Do it again when the app repositions one.
- **Done when:** a menu opened near the right or bottom edge stays visible.

### 6. Smaller ones
- **Tab shown without focus:** a window that joins a `Group` with focus off
  still becomes the shown tab, as `frame_add_view()` always shows it. If that
  frame has focus, typing goes to a hidden tab.
- **Tagged frames skip the rules:** `xdg_toplevel_map()` returns before
  `update_shown_title()` and `rules_match()`, so Title, CfgDeny, Opacity and
  AllowedActions don't apply. A `Group` join also skips all but the title.

## B. Needed for real use

**Item 1 done 2026-12-25**, tested nested with a stand-in session
(`tests/wm/vt.sh`). Left for the TTY test in F:

- Ctrl+Alt+F-key really switches away, and switching back brings the picture,
  keyboard and mouse back.
- No key or modifier is stuck after coming back, in TrinityWM or in an app.
- It works during a drag, in a key chain and with a frozen app focused.

**Item 2 done 2026-12-25** (`tests/wm/drag.sh`). Mouse only: TrinityWM has no
touch input yet.

**Item 3 done 2026-12-25** (`tests/wm/primary.sh`). A press now runs its own
actions, such as Focus, before the app gets the click, so a middle click pastes
into a window that wasn't focused.

**Item 4 done 2026-12-25** (`tests/wm/keyboard.sh`). The user approved the
`Keyboard` section. Left for the TTY test, as nested the outer desktop decides
both: switching between two layouts with a `grp:` option, and Caps Lock and
Num Lock staying on over a reload that changes the layout.

Found on the way: after a click outside an open menu closed it, a second click
without moving the mouse didn't reach the window under it. **Fixed 2026-12-25**
(`tests/wm/menu-click.sh`): the pointer is brought up to date when a menu's
grab ends.

1. **Ctrl+Alt+F1 to F12, before the TTY test.** Handle
   `XKB_KEY_XF86Switch_VT_1` to `_12` with `wlr_session_change_vt()`.
   `wlr_backend_autocreate()` is passed NULL for the session now; keep it
   instead. Check these keys before grabs, chains and shortcut inhibitors, so
   nothing can block them.
2. **Drag and drop:** answer the seat's `request_start_drag` after checking its
   serial, and draw the drag icon.
3. **Middle-click paste:** the primary selection protocol.
4. **Keyboard layout:** `server_new_keyboard()` uses xkb defaults, so only the
   `XKB_DEFAULT_*` variables change it. **Ask the user** about new settings
   for layout, variant, options and repeat before adding them to the format.

## C. Tests for the window manager itself

**Done 2026-12-25.** `tests/wm/test_wm.py`, run by `meson test`. Each bug it
covers was checked to fail on the code from before its fix. Headless wlroots
has no pointer, no keyboard and a monitor that can't change, so these still
need the nested scripts in `tests/wm/`, read by eye: A3 (dragging out of a
window), A4 (monitor changes), holding Alt while cycling windows, focus after
Detach, and all of section B. One bug was found and fixed on the way: a reload
on a real terminal changed Mod from Super to Ctrl+Alt.

No test covered `src/trinitywm.c`. Add one that starts TrinityWM with
`WLR_BACKENDS=headless WLR_RENDERER=pixman`, opens test clients, drives it
with `trinitywm-ctl` and checks `trinitywm-ctl windows`.

- Start from `tests/wm/`: a scripted Wayland client and the scripts used to
  reproduce section A. They print results but don't pass or fail yet.
- Start with: open and close, minimise and restore, maximise, tabs and detach,
  reload with windows open, reload with a broken file, a clean exit.
- Add a regression test for each bug in A that can be reached this way.
- Run it with AddressSanitizer as well.

## D. Split `src/trinitywm.c` (about 4,800 lines)

**Done 2026-12-25**, in two commits that change no behaviour. First,
`view_impl` gained `is_dialog`, `get_parent` and `update_decoration`, so
nothing outside `src/xdg.c` reaches into `struct xdg_view`. Then the code
moved into `windows.c`, `run.c`, `keyboard.c`, `input.c`, `output.c` and
`xdg.c`, sharing `server.h`; startup stayed in `trinitywm.c`. Each split file
keeps tinywl's notice.

Do it after C, so the tests catch mistakes. Move code only, with no behaviour
changes in the same commit. Suggested files: input, windows and focus,
outputs, xdg-shell with decorations, and startup. `frame_set_dialog()`,
`view_parent()` and a few others reach past `struct view` into
`struct xdg_view`; put those behind `view_impl`, as XWayland will need it.

## E. Docs

**Done 2026-12-25:** `HANDOFF.md`, the header of `docs/feature-plan.md`, and the
comment in `xdg_toplevel_request_maximize()`.

## F. Then

1. The TTY smoke test. **Done 2026-12-26**: the user ran all three rounds of
   `docs/tty-test.md` (`tests/tty/run.sh`) at the laptop and every check
   passed: start and quit, switching to Cinnamon and back, no stuck keys,
   switching during a drag and with a frozen app, two layouts with Alt+Shift,
   Caps Lock kept over a reload, and the same look as nested. foot warns that
   TrinityWM lacks cursor-shape, text-input and fractional-scale; these are
   missing features, not bugs.
2. Milestone 6. Suggested, for the user to decide: move the Alt-Tab popup up
   from milestone 7.

The message to start the next chat with is at the end of `HANDOFF.md`.

## G. Review of 2026-12-28

Found by reading the code, first at 13c6dbd, then checked again at 4afcb7f.
**Nothing was built or run**, so the rules at the top apply: reproduce each
one first, and strike it out if it isn't real. Start with 2, which can keep
the user from typing their password.

### Fix first

#### 1. Closing an X11 window can free its scene tree twice
**Already fixed** in 5b171ac, by the `content_destroy` listener in
`src/xwayland.c`. Nothing to do.

#### 2. The lock screen can lose the keyboard
**Done.** Reproduced, both cases. `unfocus_all()`, `focus_fallback()` and
`layer_unfocus()` now leave the keyboard alone while locked; the
`session_lock_alone` test covers it.
- **Where:** `focus_fallback()` in `src/windows.c`, `layer_unfocus()` in
  `src/layer.c`; check `unfocus_all()` too.
- **Cause:** they clear the keyboard focus without asking `session_locked()`.
  It stays locked, but no key reaches the lock screen until it is clicked.
- **Reproduce:** as in the `session_lock` test, but with no other window open.
  Lock, then close the only window; `trinitywm-ctl session` should still say
  `keyboard lock`. Again with only an exclusive panel (`panel 0 1`), then
  `unpanel`. The test misses it because a window is always open.
- **Fix:** while locked, leave the keyboard alone.
- **Done when:** both cases are in `test_wm.py` and pass.

#### 3. X11 frames don't follow a resize
**Done.** Reproduced on maximise. `configure()` in `src/xwayland.c` now calls
`frame_update()` whenever the size it sends changes, which covers every path.
The `xwayland_frame` test measures the drawn frame from a `grim` screenshot,
on a flat wallpaper, after maximise, restore and an `xdotool` resize.
- **Where:** `xwl_set_size()` and `handle_request_configure()` in
  `src/xwayland.c`.
- **Cause:** nothing calls `frame_update()` after the size changes. Wayland
  windows get it on commit. The frame stays the old size until something else,
  such as a new title, redraws it.
- **Reproduce:** open `xlogo`, run `ToggleMaximize`, and take a screenshot with
  `grim`. `trinitywm-ctl windows` gives the window's size, not the frame's, so
  it looks right there.
- **Fix:** update the frame whenever the size changes.
- **Done when:** a test compares the drawn frame's size with the window's after
  maximise, restore and the app resizing itself.

#### 4. Dropping a dragged tab does nothing
**Done.** Reproduced. `end_grab()` now drops the tab itself, before it forgets
which one it was. `tests/wm/tabs-drag.sh` drags tabs onto a titlebar, into a
window, onto the desktop and along their own titlebar, and has apps quit during
a drag; it exits 1 if anything is wrong.
- **Where:** the `grab_button` branch of `server_cursor_button()` in
  `src/input.c`.
- **Cause:** `end_grab()` resets the cursor mode, so `end_press()` no longer
  sees `TINYWL_CURSOR_GROUP` and never calls `drop_tab()`.
- **Reproduce:** nested, drag a title with the middle button onto another
  window's frame. They should become tabs.
- **Fix:** drop the tab before ending the grab.
- **Done when:** a script in `tests/wm/` does this with `xdotool`. Headless has
  no pointer, which is how it got through.

### Fix next

#### 5. Sending mixed tabs to another workspace can crash
**Done.** Reproduced, though not as a crash: wlroots isn't built with
AddressSanitizer and the two structs line up, so the wrong call read junk and
the shown Wayland window was never told it lost focus. The `mixed_tabs` test
checks that it is, and sends each kind of window from behind the other.
- **Where:** `view_send_to_workspace()` in `src/workspace.c`.
- **Cause:** it calls `view->impl->set_activated(f->view, false)`: one tab's
  functions on another tab. It must be `f->view->impl`.
- **Reproduce:** two workspaces, under AddressSanitizer. Tab `xlogo` with a
  Wayland window, show the Wayland one, then run
  `ForEach app_id=XLogo { SendToDesktop 2 }`.
- **Done when:** that is a test and runs clean.

#### 6. Rules from one template merge
**Done.** Reproduced, and worse with `Rules { ... }` itself in a template pasted
outside any section: `rules_load()` then wrote before the start of its list, a
crash. Each section in a template now gets a new block number each time it is
pasted. That also makes a menu named twice in a template replace the first, as
it does when written out.
- **Where:** `use_template()` in `src/conf.c`, `rules_load()` in `src/rules.c`.
- **Cause:** pasted entries all get the block number of the place they are
  pasted, and `rules_load()` starts a rule only when that number changes.
- **Reproduce:** in `tests/test_rules.c`, a `Define` holding two rules, pasted
  into `Rules`. Expect two rules, not one with both sets of settings.
- **Fix:** give each block in a template its own new number when pasted.

#### 7. A file can hang TrinityWM or use up its memory
**Done.** What one file reads, stores and pastes is counted, and reading stops
at about 20,000 entries or 16 MB with a warning. That also covers `INCLUDE`s
that double, which this item missed. Only regular files of up to 1 MB are read;
`theme_load()` and `choices.c` no longer wait on a FIFO either. A long comment
was searched to its end again for each of its lines; that is fixed too. The
entry limit is that low because the theme, menu and rule loaders search every
entry for each entry: the slowest theme found takes about 1.3 seconds.
Breaks "no file may crash TrinityWM".
- **Where:** `use_template()` and `read_file()` in `src/conf.c`.
- **Cause:** (a) templates that paste templates double at each step, with no
  limit on entries. Pipe menu output can do this too: `untrusted` stops only
  `INCLUDE` and `$_` names. (b) `INCLUDE` reads anything, so `/dev/zero` never
  ends and a FIFO waits for ever. Settings and themes can do this.
- **Reproduce:** under `ulimit -v` and `timeout`: (a) 30 templates, each pasting
  the one before it twice; (b) `INCLUDE "/dev/zero"`, then a FIFO.
- **Fix:** cap the entries in a conf. In `read_file()`, open without blocking,
  accept only regular files, and cap the size.
- **Why fuzzing missed it:** (a) it needs a long chain of templates in the right
  order. Only one seed (`menu/template-top-level`) has a `Define`, and a longer
  chain reaches little new code, so nothing steers the fuzzer there in two
  minutes. (b) `fuzz_conf`, `fuzz_settings` and `fuzz_menu` set `untrusted`,
  which turns `INCLUDE` off. Only `fuzz_theme` allows it, no seed there uses
  it, and it would have to guess a path like `/dev/zero`.
- **Done when:** `tests/test_conf.c` covers all three, and `fuzz/corpus/` has
  seeds with nested templates (a new `conf` folder, also added to `ci.yml` and
  `meson.build`) and an `INCLUDE` for `fuzz_theme`.

#### 8. Theme borders have no upper limit
**Done.** Every theme size now has a limit, in one place (`get_ints()`), with a
warning: 256 for borders, padding and the like, 1000 for lengths, 200 for fonts,
which had the same problem. A maximised, tiled or placed window is asked for at
least 1x1, even if panels leave less room than its borders. The table is in the
theme guide.
- **Where:** `get_box()` and `parse_ints()` in `src/theme.c`, which allow 100000.
- **Cause:** windows can be given negative sizes, and frame pictures can need
  gigabytes. `fuzz_theme` loads themes but never draws them, so it can't see this.
- **Reproduce:** a theme with `Border = "100000 100000 100000 100000"`; open a
  window and maximise it.
- **Fix:** cap theme sizes with a warning, as `THEME_MAX_BEVEL` does, and never
  ask a window for a size below 1.

### Minor

#### 9. A panel's submenus can open off the screen
**Done.** Reproduced. They are now kept on the panel's monitor, as the panel's
own menus are. The `layer_submenu` test covers it.
- **Where:** `popup_unconstrain()` in `src/xdg.c` gives up when the top parent
  isn't a window.
- **Reproduce:** a panel menu with a submenu, near the right or bottom edge.

#### 10. An exclusive panel doesn't get the keyboard back
**Done.** Reproduced. `layer_unfocus()` now gives it to the exclusive panel in
the highest layer, the newest if there are several, before any window. The
`layer_keyboard_next` test covers it.
- **Where:** `layer_unfocus()` in `src/layer.c` never looks for another panel.
- **Reproduce:** two test clients each send `panel 0 1`; the one with the
  keyboard sends `unpanel`. `trinitywm-ctl layers` should show `keyboard` on the
  other.

#### 11. A theme with no frame picture loses its title colours
**Done.** Reproduced. They are now read after the frame. The built-in theme had
no colour at all for the title of a window that wants attention, so it couldn't
be seen; it now looks like a focused one's.
- **Where:** `use_builtin_frame()` in `src/theme.c` calls `set_builtin_layout()`,
  which overwrites the Title colours already read.
- **Reproduce:** in `tests/test_theme.c`, a theme with only
  `Title { Focused = "#ff0000" }`.

#### 12. `trinitywm-ctl help` leaves out `layers` and `session`
**Done.** The `ctl_help` test checks that every request is listed.
- **Where:** the `help` reply in `src/trinitywm.c`.

#### 13. A theme section pasted from a template is taken as missing
**Done.** Reproduced on a loaded theme: pasted `Menu`, `Dialog` and `Bar` blocks
lost their looks, and a pasted `Variant` was ignored. A template now keeps its
sections, empty ones too, and pasting adds them. That made it easier to reach a
hang that was already there: a 40 KB theme with thousands of blocks in a variant
took over a minute to load. It now takes well under a second.
Found while fixing 6. The parser half is reproduced; its effect on a drawn
theme isn't yet.
- **Where:** `use_template()` in `src/conf.c` adds a section's entries but not
  its name, so `conf_has_section()` says no. `src/theme.c` asks it about `Menu`,
  `Dialog`, `Bar` and others.
- **Reproduce:** in `tests/test_conf.c`,
  `Define T { Menu { Color = "#fff" } }`, then `@T`: the entry is there, but
  `conf_has_section("Menu")` is false.

#### 14. A panel's open menu can be moved off the screen
**Done.** Found while fixing 9, and reproduced. It is now fitted to the monitor
again each time the panel moves it. The `layer_menu_moved` test covers it.
- **Where:** `handle_new_popup()` in `src/layer.c` didn't listen for
  `reposition`, as `src/xdg.c` does for a window's menus and for submenus.
- **Reproduce:** test client: `panel 30 0`, `lpopup 10 10`, then `repos` to near
  the right edge. The menu goes past it.
