# Window manager tests

## Pass or fail: `test_wm.py`

`meson test -C build` runs these with the rest; `meson test -C build --suite wm`
runs only these. They need no display: VisiWM runs headless, with its own
empty home directory, and none of your settings are read.

    python3 tests/wm/test_wm.py --list
    python3 tests/wm/test_wm.py build popup_edge

A test that fails prints the end of VisiWM's log and keeps its directory in
`/tmp`. To add one, write a function with `@test()` above it; Meson finds it by
itself. Wait for things with `wait_for()`, never a sleep. `Client.send()`
returns once VisiWM has handled the commands.

Headless wlroots has no pointer or keyboard, and its monitor can't change. Use
the scripts below for those.

## By eye: the nested scripts

These print what happened, with the wanted result beside it in some places.
**They don't pass or fail by themselves**, so `meson test` doesn't run them. The exceptions are `tabs-drag.sh`, `menu-pin.sh`, `calendar.sh`, `status.sh`, `shortcuts.sh`, `notify.sh` and `bar-panel.sh`, which
exit 1 if a check fails; they need a display, so `meson test` leaves them out too.

- `status.sh BUILD N [PART]`: the volume, network and battery panels and their
  menus, with a made-up `pactl` (`fake-pactl`), NetworkManager (`fake-nm.py`)
  and battery. Three nested sessions at once, on N to N+2; or one PART.
- `calendar.sh BUILD N`: the calendar, in the same way.
- `dropdown.sh BUILD N`: the drop-down terminal, with real keys and a pointer; it needs foot.
  Exits 1 if a check fails.
- `screenshot.sh BUILD N`: screenshots of an area or a window, with the pointer
  and the Print keys, and pasting one; exits 1 if a check fails.
- `shortcuts.sh BUILD N`: the apps pinned to the systembar, in the same way.
- `notify.sh BUILD N`: notifications, in the same way. `THEME=NAME` picks the
  theme and `SHOT=PREFIX` saves pictures. `notify.py` is the app that sends
  them, also for `test_wm.py`.
- `bar-panel.sh BUILD N`: the systembar's settings, in the same way.
- `menu-pin.sh BUILD N`: pinned menus, with a real pointer. It checks itself
  and exits 1 if something fails. `xpointer.py` moves the pointer and clicks,
  through the X server's own test extension.
- `host-keys.sh BUILD N`: a key let go while another X window has the keyboard,
  as in an Alt+Tab away from the nested window. Exits 1 if a check fails.
- `client.c`: a scripted Wayland client, built as `build/test_client`. It takes
  its title as an argument, reads commands on stdin and prints events. Commands:
  `map`, `draw`, `unmap`, `rewin HIDE`, `repop X Y`, `min`, `max`, `full`, `popup X Y`,
  `menu X Y` (a popup that grabs input), `unmenu` (close it), `sub X Y`,
  `repos X Y`, `geo X Y`, `inhibit` (ask for every shortcut), `drag` (with the
  button held), `baddrag` (with a wrong serial), `select` (own the
  primary selection), `badselect`, `activate TOKEN` (ask to be focused), `sync` (wait until VisiWM has
  handled everything so far), `quit`. A middle click pastes.
- `nest.sh`: starts Xephyr with VisiWM inside. The other scripts source it.
- `vt-shim.c`: preloaded by `vt.sh`. It gives VisiWM a stand-in session and
  logs the VT it asks for, so nothing is really switched.
- The other scripts: `bash tests/wm/cycle.sh BUILD_DIR N`, where N is a free X
  display number, such as 44. Give each a different N to run several at once.
  They send real keys and clicks, but only to their own Xephyr.

`cycle.sh`, `browser.sh`, `shortcuts.sh`, `notify.sh` and `bar-panel.sh` exit with 1 if a check fails.

They need Xephyr, xdotool (not `cycle.sh` or `browser.sh`) and python3-xlib; some also need ImageMagick, and
`pointer-foot.sh` needs foot. Logs and screenshots go to a new directory in
`/tmp`, printed at the end.

## With AddressSanitizer

    meson setup /tmp/visiwm-asan -Db_sanitize=address,undefined -Db_lundef=false
    ninja -C /tmp/visiwm-asan
    meson test -C /tmp/visiwm-asan
    bash tests/wm/cycle.sh /tmp/visiwm-asan 44
