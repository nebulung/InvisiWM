# VisiWM

> **Warning: unfinished.** VisiWM is under active development and is not
> ready for daily use. Expect missing features, rough edges and breaking
> changes. Don't rely on it as your only window manager yet.

A Wayland stacking window manager / compositor in the spirit of PekWM,
with Emerald-style PNG window frames and Openbox's stacking wisdom.
PekWM's soul, Emerald's glass, Openbox's wisdom.

Built on wlroots, GPL-2.0-or-later. PekWM, Emerald and Openbox source may
be studied freely. Code is adapted only from files whose licence header
allows "or later", keeping their notices and marking changes. See
`VisiWM.md` (the brief) and `HANDOFF.md` (current state).

## What works (milestone one)

- Runs nested in a window inside an X11 or Wayland desktop.
- Open, move, resize, focus, raise and close windows. Apps' size limits are
  respected.
- Server-side frames through xdg-decoration and KDE's older
  server-decoration protocol. An app that draws its own titlebar gets no
  frame from VisiWM, so it never has two.
- Frames are PNG pictures with real transparency, cut nine-slice style so
  corners never stretch, with separate focused and unfocused looks.
- Title text in the theme's font, shortened with "..." and updated live.
- Clicks follow the artwork: faint or clear parts of a frame let clicks
  through to the window below. The titlebar, the buttons and the
  resize zones always catch them.
- Close, Maximize, Minimize, Shade, Menu, Sticky and Above buttons, each
  with hover, pressed, unfocused and toggled pictures, or one strip.
  Releasing outside a button cancels.
- Tabs, as in PekWM: a frame holds several windows, which share its place
  and state. Mark and attach, tag a frame to catch new windows, drag tabs
  between frames with the middle button, detach or split.
- Per-app rules matched on app_id and title, with regexes: size and place,
  maximise, shade, iconify, layer, decorations, focus, and groups that
  open as tabs. Every matching rule applies, later ones on top.
- New windows open where a placement list says, such as
  "CenteredOnParent Smart": Smart finds the spot that covers the least.
- Moved and resized windows snap to screen edges and to each other, with
  separate attract and resist distances.
- Move and Resize also work from the keyboard, with the arrow keys. During
  any move or resize, Esc puts the window back and Enter keeps it.
- Drag and drop between apps, with the app's drag icon, and middle-click
  paste of selected text.
- Keyboard layout, variant, options and repeat, in the `Keyboard` section.
  A layout key left out uses its `XKB_DEFAULT_*` variable.
- Shortcuts, Mod+drag, the terminal and the theme are set in
  `~/.config/visiwm/visiwm.conf` (see `config/visiwm.conf`).
- Themes are folders with a `theme.conf` and PNGs. A missing or broken
  file logs a warning and falls back; it never crashes VisiWM.

Milestone two:
- Config files gain `//` and `/* */` comments, `$variables`, `INCLUDE`,
  and `Define`/`@name` templates. The system `visiwm.conf` is read
  first, so your own file holds only your changes.
- Bindings run action lists, such as `"Raise; Execute foot"`.
- Reload with the Reconfigure action, `kill -HUP`, or
  `visiwm-ctl reload`. A file with a mistake changes nothing.
- `visiwm-ctl` runs actions, lists windows and reloads:
  `visiwm-ctl action "Close"`, `visiwm-ctl windows`,
  `visiwm-ctl popups`.

Milestone three:
- Keys written the Openbox way (`W-S-a`), as `Mod+Shift+A`, or PekWM's
  `"Mod4 Shift a"`.
- Key chains such as `C-x` then `b`, nested without limit. A chroot chain
  is a mode that stays until you leave it. After a second, a themeable
  popup shows the keys typed so far.
- Mouse bindings by context (Titlebar, Client, Frame, Root, each edge,
  corner and button) and event (Press, Release, Click, DoubleClick, Drag,
  Enter, Leave). Unbound corners fall back to edges, buttons to the
  titlebar. Focus follows the mouse with `Frame { Enter { Any = "Focus" } }`.
- `If` and `ForEach` in action lists, for run-or-raise and the like.
- Maximise (both ways or one), iconify, shade, fullscreen, and layers
  for always on top or below. Double-click a titlebar to maximise.

Milestone six:
- Workspaces shared by every monitor, in a grid, with names. Go to one by
  number, next or previous, by direction in the grid, or back to the last.
  Send a window to one, or take it along. Sticky windows show on all of
  them. Rules can open a window on a workspace, or sticky.
- A popup with the workspace's name and grid on each switch, and a list of
  the windows, with icons, while Alt-Tab is held. Both are drawn by the theme.
  Alt-Tab outlines the window picked and focuses it when Alt is let go; Esc
  goes back. It can go through every workspace.
- Add or remove a workspace while running, and show the desktop.
- Layer-shell, for panels, docks, wallpapers, notifications and lock
  screens. A panel's exclusive zone is kept free: maximised and new
  windows stay out of it, and moved windows snap to it first, then to the
  screen's edge. A focused fullscreen window covers the panels.
- Taskbars and docks see every window (wlr-foreign-toplevel), and can
  focus, iconify, maximise, make fullscreen or close one.
- Popups and new panels go on the active monitor: the one with the window
  being moved, else the focused window's, else the pointer's.
- `MonitorHook` runs a command when monitors come, go or change.
- Themes can add a soft shadow around the frame, and under the title.

Milestone S (running as your desktop):
- Screenshots and screen sharing (grim, xdg-desktop-portal-wlr), clipboard
  managers, night light (gamma), monitor set-up (wlr-randr, kanshi) and
  monitor power (wlopm).
- Locking (swaylock): everything is hidden and nothing but the lock
  screen gets input until it unlocks. If the locker dies, the session
  stays locked; start a new one from another terminal with this session's
  `WAYLAND_DISPLAY`. The cover's colour is themeable (`Lock`).
- X11 apps through XWayland, started when the first one connects: frames,
  rules (app_id is the X11 class), focus, maximise, fullscreen and size
  limits. X11 menus and tooltips show where they ask. `General XWayland =
  "no"` turns it off.
- Idle daemons (swayidle) see activity. Idle inhibitors (video players)
  count only while their window is shown, and never under the lock.
  `visiwm-ctl session` shows the lock and inhibit state.
- While locked, `visiwm-ctl` refuses `action`, `type` and `menukey`.

Milestone seven:
- Menus drawn by the theme: the root menu (right-click the desktop, or tap
  Super), the window menu, the window list, and your own menus in
  `menu.conf`, including pipe menus that run a command for their lines.
  Menu lines can carry icons; number keys pick a line.
- Search and command dialogs (Mod+F and Mod+R), drawn by the theme.
- Texture parts: gradients, bevels and borders where a theme has no
  picture, so a theme can be all numbers if it wants.
- Wallpaper drawn by VisiWM itself, per monitor and per workspace,
  with a slideshow and crossfade. A theme may suggest one; your own
  setting wins. The Wallpapers and Themes menus pick from the desktop, and
  Browse... finds a picture anywhere on the disk, with thumbnails.
- Blur behind the glass: what shows through a frame, menu, popup, the
  systembar or its start menu is a
  blurred copy of what is really behind it, degrading to frost where a
  live blur can't run.
- A Settings menu: focus, placement, snapping and more, set from the
  menu and kept in `choices.conf`. The menu is the settings app.
- Pinned menus, as in bbLean: drag a menu by its title, or press Insert, and
  it stays on the desktop, up to date, until you click its × or right-click
  its title. Dragging a submenu tears it off. Pins end with the session.
- Everything VisiWM draws is skinnable, menus, dialogs, popups and bar
  included. Menus have the same drop shadow as windows.

Milestone Y (the systembar):
- `visiwm-bar`, a separate program, runs along each monitor with a start
  button, the workspaces, a button for each window, the tray, the network,
  volume and battery icons, the notifications' bell and a clock. The login session starts it. Click a window's button to focus it,
  again to iconify it; middle-click closes it. Scroll over the workspaces to
  switch.
- Its settings are `config/bar.conf` (copy the lines you change to
  `~/.config/visiwm/bar.conf`); its look is the theme's `Bar` blocks.
  `visiwm-ctl reload` reloads both.
- The tray needs no other program: the bar is the StatusNotifierItem
  watcher itself (or shows another one's icons, and takes over when it
  goes). Click an app's icon for what the app does; right-click it for its
  menu, drawn as a VisiWM menu, so the theme, keys and pinning all work.
- Network (NetworkManager, else `/sys`), volume (`pactl`, for PulseAudio or
  PipeWire) and battery are the bar's own icons, from the icon theme or the
  theme's own, the battery with its percent beside it. The wheel over the
  volume changes it; a middle click mutes.
- A click on one of them opens its panel (`ShowVolume`, `ShowNetwork` and
  `ShowBattery` on a key do too): a volume slider with mute and the outputs to
  choose from; the Wi-Fi networks, cable and VPNs to join or leave, with a
  password asked for where one is needed; the charge and the time left. A right
  click opens a menu with the same at hand. The look is the theme's
  `StatusPanel` and `Menu` blocks.
- Apps' notifications pop up in a corner, in the theme's look (its
  `Notification` blocks), with no other program such as mako. Click one to open
  it, right-click to dismiss it; they wait while the pointer is on them. Those
  that go by themselves are kept in the bell's list (a click on the bell, or
  `ShowNotifications`) until cleared or you log out. The Do not disturb switch
  there lets only critical ones pop up. `Notifications` in `bar.conf` sets the
  corner, how long and how many.
- Right-click the bar and pick Configure..., or pick Systembar... in the
  Settings menu, to add, remove and arrange what is on it, and to show the
  windows' buttons as text, icons or both, and pick where notifications pop up. That is kept in
  `~/.config/visiwm/bar-choices.conf`; Reset goes back to `bar.conf`.
- The start menu's Power button (or `SessionLogout` on a key) opens a menu to
  lock, log out, suspend, restart or shut down. It is the `Power` menu of
  `menu.conf`. Locking needs `swaylock`.
- Screenshots, with no other program: Print takes the monitor, Alt+Print the
  window, and Shift+Print lets you drag over an area or click a window (Esc
  cancels). They are in the root menu too. Each is saved in the Screenshots
  folder of your Pictures and copied, ready to paste; the Settings menu can
  make it only one of these, and `ScreenshotFolder` changes the folder.
- Everything on the bar and in the start menu has a hover look: the theme's,
  or a light tint where it has none.
- The start button, or the `ShowStartMenu` action on a key, opens the start
  menu: the installed apps by category. Type to search them; arrows, Tab,
  Enter and Esc work, and a click outside closes it. Right-click an app (or
  press the Menu key) to open it or pin it, to the start menu or the
  systembar; the start menu's pins are kept in
  `~/.config/visiwm/pinned-apps`. The buttons along its bottom are set in
  `bar.conf`; its look is the theme's `StartMenu` blocks.
- Apps pinned to the systembar start with a click on their icon. Right-click
  one to move it, unpin it or see its name. They are the `Shortcuts` item, and
  are kept in `~/.config/visiwm/bar-shortcuts`, an app's `.desktop` file name
  on each line.
- A click on the clock, or the `ShowCalendar` action, opens a calendar. The
  arrows, the wheel, or Page Up and Page Down turn the months; a click on the
  month's name shows the year, and another twelve years. Home, or a click on
  the date, comes back to today. The first weekday follows the locale;
  `Calendar` in `bar.conf` sets that, week numbers and the time's format. Its
  look is the theme's `Calendar` blocks.

Milestone H (hardening):
- Pictures are read in a separate helper program, and pipe menus' commands
  run apart from VisiWM, so a bad file or a stuck script can't freeze it.

## Dependencies

Linux Mint 27 / Ubuntu 26.04, with wlroots 0.19 from the distribution:

    sudo apt install meson ninja-build pkg-config libwlroots-0.19-dev \
        libwayland-dev wayland-protocols libxkbcommon-dev \
        libcairo2-dev libpango1.0-dev libdrm-dev libpixman-1-dev libxcb1-dev \
        libglib2.0-dev

Tested with wlroots 0.19.2, Cairo 1.18.4, Pango 1.57.0 and Meson 1.10.1.
VisiWM needs wlroots 0.19 exactly: the wlroots API changes between
releases. Linux Mint 22 and Ubuntu 24.04 have only wlroots 0.17; the last
commit that builds with it is `1aa0c74`.

Two more are optional: `librsvg2-dev` for SVG icons in the start menu, and
`libjpeg-dev` for JPEG wallpapers. X11 apps need `xwayland`. The tests that
look at the screen need `grim`, and are skipped without it; the tray's
and notifications' need `dbus-daemon` and `python3-gi` too. The volume icon needs `pactl`
(`pulseaudio-utils`, which PipeWire's `pipewire-pulse` works with).

To run it you also want a Wayland terminal. `foot` is the default:

    sudo apt install foot fonts-jetbrains-mono

JetBrains Mono is the terminal's font. Without it, or with another
`TerminalFont` in `visiwm.conf`, foot uses the system's monospace font or yours.

Redrawing the themes' pictures needs Pillow (`python3-pil`), and Nostromo's
NumPy (`python3-numpy`) too.

## Build and run nested

    meson setup build
    ninja -C build
    meson test -C build
    ./build/visiwm -s ./build/visiwm-bar

Inside an X11 or Wayland session this opens in a window. Click into it
first. Run it from its own terminal rather than an editor's.

Nested, Mod is Ctrl+Alt, because Cinnamon takes Alt+drag and Super:

| Keys | Does |
|---|---|
| Mod+Return | open a terminal |
| Mod+F | search |
| Mod+R | run a command |
| Mod+Q | close the focused window |
| Mod+Shift+E | quit VisiWM |
| Mod+1 to Mod+4, Mod+Left/Right | go to a workspace |
| Mod+Shift+1 to Mod+Shift+4 | send the window to a workspace |
| Alt+Tab or Mod+N | next window, minimised ones included; add Shift to Alt+Tab, or use Mod+P, to go back. While it is held, the arrow keys move too, Return takes the window and Esc cancels |
| Mod+left-drag | move a window |
| Mod+right-drag | resize a window from the nearest corner |

On a real terminal (not nested), Ctrl+Alt+F1 to F12 switch to that virtual
terminal, whatever has the keyboard.

Or drag a window by its titlebar, resize it from its edges, and close it
with its Close button. Closing the nested window also quits.

Options: `-c FILE` reads another settings file, `-s COMMAND` runs a
command at startup. Set `VISIWM_DEBUG=1` for wlroots' debug log.

`build/visiwm-ctl help` lists what it can do. From outside the nested
window it finds VisiWM by itself when only one is running.

`ninja -C build install` installs VisiWM, the systembar, `visiwm-ctl`,
`visiwm-decode` (which reads pictures for VisiWM, and must be there for it to
show any), `visiwm-icon` (which finds the icons Alt-Tab shows), `visiwm-shot` (which
writes screenshots), the system settings files, the themes and the session files below,
under the Meson prefix (`/usr/local` by default).

## Run it as your desktop

Short runs on a real terminal worked in December 2026, but that was before the
move to wlroots 0.19. The full session is not yet tried on real hardware since:
keep another desktop to log back into.

    meson setup build --prefix=/usr --wipe
    ninja -C build && sudo ninja -C build install

Then pick VisiWM on the login screen. Display managers look for
sessions in `/usr/share/wayland-sessions`, which is why the prefix is
`/usr`; with `/usr/local`, copy `visiwm.desktop` there yourself. From a
text console, run `start-visiwm`.

`start-visiwm` sets `XDG_CURRENT_DESKTOP=VisiWM:wlroots` and the
other session variables, hands `WAYLAND_DISPLAY` and `DISPLAY` to systemd
and D-Bus so portals find the session, runs `~/.config/visiwm/start` if
it is executable (put your idle daemon and the like there), then the XDG
autostart entries. It starts the systembar too; to use another panel, set
`Enabled = "no"` in `bar.conf`.

For apps that take screenshots or share the screen install `xdg-desktop-portal-wlr`;
`visiwm-portals.conf` routes them to it and everything else to the GTK
portal. A typical `start`:

    #!/bin/sh
    swayidle -w timeout 300 'swaylock -f' \
        timeout 600 'wlopm --off \*' resume 'wlopm --on \*' \
        before-sleep 'swaylock -f' &

If the lock screen ever dies, the session stays locked. Switch to another
console, log in, and run `WAYLAND_DISPLAY=wayland-1 swaylock` (the number
is in `/run/user/$UID`) to unlock it.

## Themes

VisiWM looks for the theme named in the settings (`Theme = "..."`) in
`~/.config/visiwm/themes/<name>/`, then in this source tree's `themes/`
folder, then in the installed themes. `docs/theme-reference.conf`
explains every key. Copy that folder, rename it, change its pictures or
numbers, and run `visiwm-ctl reload` to see the change. `docs/theme-guide.md`
is the guide to making one. The Themes menu switches between them.

Twelve themes are included, each with a matching GTK theme:
- Gunmetal, the default: smooth blue-grey panels with hatched edges and a blue
  accent.
- Nostromo, gunmetal and green glass.
- Imperial Amber, slate blue and amber.
- DieHard4, dark navy with a burnt orange stripe down each window's left edge.
- Hull Plating, worn grey steel with rivets, vents and dark inset panels.
- Invisigoth, brushed silver titlebars over smoked black glass, with an ice-blue
  light.
- Augment Bay, a stepped steel rim round dark woven panels, with a cyan accent.
- Hi-Fi, the front of an old amplifier: brushed gunmetal and aluminium, with a
  dial scale and a lamp that lights in the focused window.
- Orbital, smooth blue-grey slate with a thin light rim, a bright notch in the
  top edge and an emerald accent.
- Bulkhead, dark riveted steel plates with rubbed edges, and a flat red tab
  behind the focused window's title.
- Bayou, dark olive plates with braced corners, and a lime tab behind the
  focused window's title.
- Invisigoth Noir, near-black panels with hairline edges, a blank strip down
  each window's left side and a violet line under the focused title.

VisiWM switches GTK apps to a theme's own GTK theme along with it;
`GtkThemes = "no"` in `visiwm.conf` turns that off. New foot terminals take
the colours and padding of the themes that set them (`TerminalColours = "no"`
turns that off), and their font from `TerminalFont`.

Their pictures are drawn by the `make-art.py` in each folder.

## Credits

The compositor started from tinywl (wlroots 0.17.1), whose MIT notice is
kept at the top of `src/visiwm.c` and of the files split from it.
The protocol files in `protocols/` come from wlroots 0.17.1 and keep
their own notices.

Credits and inspiration: PekWM, Emerald, and Openbox. VisiWM was
called InvisiWM, LuxaWM and, first, TrinityWM until December 2026; it was
never affiliated with the Trinity Desktop Environment.
