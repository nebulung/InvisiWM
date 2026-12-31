#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Pass or fail tests for the window manager itself.

Usage: test_wm.py BUILD_DIR [TEST...]     run these tests, or all of them
       test_wm.py --list

Each test starts its own VisiWM without a display (headless wlroots), opens
scripted clients, drives it with visiwm-ctl and checks "visiwm-ctl
windows". Every test also ends with a clean exit: status 0, no socket left
behind and nothing from a sanitizer in the log.
"""
import ctypes
import ctypes.util
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import urllib.parse
from collections import namedtuple

SOURCE = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# A small theme for the tests, which isn't installed.
SMOKE = SOURCE + "/tests/themes/smoke"

TIMEOUT = 10  # seconds; only a failing test ever waits this long
SCREEN = (1280, 720)  # what the headless backend creates
Window = namedtuple("Window", "id focused w h x y states app title")


class Failure(Exception):
    pass


def check(ok, message):
    if not ok:
        raise Failure(message)


def wait_for(what, ready):
    """Poll ready() until it returns something true, and return that."""
    end = time.monotonic() + TIMEOUT
    while True:
        value = ready()
        if value:
            return value
        if time.monotonic() > end:
            raise Failure("timed out waiting for " + what)
        time.sleep(0.02)


class Client:
    """One test_client. Its title and app id are its name."""

    def __init__(self, wm, name):
        self.name, self.wm = name, wm
        self.path = os.path.join(wm.dir, name + ".out")
        with open(self.path, "wb") as out:
            self.proc = subprocess.Popen([wm.build + "/test_client", name],
                stdin=subprocess.PIPE, stdout=out, stderr=out, env=wm.env)

    def lines(self):
        with open(self.path, errors="replace") as f:
            return f.read().split("\n")[:-1]

    def send(self, *commands):
        """Send commands and wait until VisiWM has handled them all."""
        before = self.lines().count("synced")
        text = "".join(c + "\n" for c in commands) + "sync\n"
        self.proc.stdin.write(text.encode())
        self.proc.stdin.flush()
        wait_for("%s to run %s" % (self.name, commands),
            lambda: self.lines().count("synced") > before)

    def quit(self):
        self.proc.stdin.write(b"quit\n")
        self.proc.stdin.flush()
        check(self.proc.wait(TIMEOUT) == 0, self.name + " failed to quit")


class WM:
    def __init__(self, build, config="", own_decode=False, outputs=1):
        self.build = build
        self.dir = tempfile.mkdtemp(prefix="visiwm-test.")
        self.config = os.path.join(self.dir, "test.conf")
        self.clients = []
        self.write_config(config)
        if 'Theme = "smoke"' in config:
            shutil.copytree(SMOKE, self.dir + "/config/visiwm/themes/smoke")
        # Nothing of the user's: no display, settings, themes or layout.
        env = {k: v for k, v in os.environ.items()
            if not k.startswith(("WLR_", "XKB_", "VISIWM_")) and
            k not in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET")}
        env.update(XDG_RUNTIME_DIR=self.dir, HOME=self.dir,
            XDG_CONFIG_HOME=self.dir + "/config",
            XDG_STATE_HOME=self.dir + "/state", WLR_BACKENDS="headless",
            WLR_HEADLESS_OUTPUTS=str(outputs),
            WLR_RENDERER="pixman", WLR_LIBINPUT_NO_DEVICES="1",
            XDG_DATA_HOME=self.dir + "/data",
            # GTK's settings in a file here, never the user's own.
            GSETTINGS_BACKEND="keyfile", ASAN_OPTIONS="detect_leaks=0")
        # A session bus of its own, for the systembar's tray, never the
        # user's: or none at all.
        self.bus = None
        env.pop("DBUS_SESSION_BUS_ADDRESS", None)
        # Long enough to be answered on a slow machine.
        env["VISIWM_TRIAL_SECONDS"] = "7"
        if shutil.which("dbus-daemon"):
            # No services started on demand: gvfs and the like stay out.
            address = "unix:path=%s/bus" % self.dir
            with open(self.dir + "/bus.conf", "w") as f:
                f.write('<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus'
                    ' Bus Configuration 1.0//EN" "http://www.freedesktop.org/'
                    'standards/dbus/1.0/busconfig.dtd"><busconfig>'
                    '<type>session</type><listen>%s</listen>'
                    '<auth>EXTERNAL</auth><policy context="default">'
                    '<allow send_destination="*" eavesdrop="true"/>'
                    '<allow eavesdrop="true"/><allow own="*"/></policy>'
                    '</busconfig>' % address)
            self.bus = subprocess.Popen(["dbus-daemon", "--config-file=" +
                self.dir + "/bus.conf", "--nofork", "--nopidfile"], env=env,
                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL)
            wait_for("the session bus", lambda: os.path.exists(self.dir + "/bus"))
            env["DBUS_SESSION_BUS_ADDRESS"] = address
        self.env = env
        # The picture helper, for tests that put another in its place.
        self.decode = os.path.join(self.dir, "decode")
        if own_decode:
            env["VISIWM_DECODE"] = self.decode
            self.set_decode('exec "$REAL" "$@"')
        self.log_path = os.path.join(self.dir, "log")
        with open(self.log_path, "wb") as log:
            self.proc = subprocess.Popen(
                [build + "/visiwm", "-c", self.config],
                stdin=subprocess.DEVNULL, stdout=log, stderr=log, env=env)
        sock = wait_for("VisiWM to start", self.find_socket)
        env["WAYLAND_DISPLAY"] = sock[len("visiwm."):-len(".sock")]
        # The socket's file is there just before it takes connections.
        wait_for("VisiWM to answer", lambda: subprocess.run(
            [build + "/visiwm-ctl", "help"], env=env, capture_output=True,
            timeout=TIMEOUT).returncode == 0)

    def find_socket(self):
        check(self.proc.poll() is None, "VisiWM exited while starting")
        for name in os.listdir(self.dir):
            if name.startswith("visiwm.") and name.endswith(".sock"):
                return name
        return None

    def set_decode(self, script):
        """Run this shell script as the picture helper from now on."""
        with open(self.decode + ".new", "w") as f:
            f.write("#!/bin/sh\nREAL='%s/visiwm-decode'\n%s\n" %
                (self.build, script))
        os.chmod(self.decode + ".new", 0o755)
        os.rename(self.decode + ".new", self.decode)

    def write_config(self, text):
        with open(self.config, "w") as f:
            f.write(text)

    def log(self):
        with open(self.log_path, errors="replace") as f:
            return f.read()

    def ctl(self, *request, fails=False):
        r = subprocess.run([self.build + "/visiwm-ctl", *request],
            env=self.env, capture_output=True, text=True, timeout=TIMEOUT)
        check(r.returncode == (1 if fails else 0), "ctl %s: status %d: %s" %
            (request, r.returncode, (r.stdout + r.stderr).strip()))
        return r.stdout

    def action(self, text):
        self.ctl("action", text)

    def windows(self):
        """The windows by app id."""
        found = {}
        for line in self.ctl("windows").splitlines()[1:]:
            wid, focused, box, states, app, title = line.split("\t")
            w, h, x, y = map(int, re.fullmatch(
                r"(-?\d+)x(-?\d+)\+(-?\d+)\+(-?\d+)", box).groups())
            check(app not in found, "two windows called " + app)
            found[app] = Window(wid, focused == "focused", w, h, x, y,
                set() if states == "-" else set(states.split(",")), app, title)
        return found

    def client(self, name):
        c = Client(self, name)
        self.clients.append(c)
        return c

    def open(self, name):
        c = self.client(name)
        c.send("map")
        wait_for(name + " to open", lambda: name in self.windows())
        return c

    def filled(self, name):
        """Wait until a maximized window has redrawn at its new size."""
        def ready():
            w = self.windows()[name]
            # The frame takes some of the screen, but never leaves a wide gap.
            return w if (w.x >= 0 and w.y >= 0 and
                SCREEN[0] - 60 < w.x + w.w <= SCREEN[0] and
                SCREEN[1] - 60 < w.y + w.h <= SCREEN[1]) else None
        return wait_for(name + " to fill the screen", ready)

    def restored(self, name, before):
        wait_for(name + " to go back to its old size and place",
            lambda: self.windows()[name] == before)

    def focused(self):
        return [w.app for w in self.windows().values() if w.focused]

    def expect_focus(self, name, when):
        check(self.focused() == [name], "%s: focus should be on %s, is on %s" %
            (when, name, self.focused()))

    def expect(self, name, states, when):
        got = self.windows()[name].states
        check(got == set(states.split()), "%s: %s should be [%s], is [%s]" %
            (when, name, states, " ".join(sorted(got))))

    def finish(self, stop=True):
        """Exit, and check that nothing went wrong on the way."""
        if stop:
            self.proc.send_signal(signal.SIGTERM)
        try:
            status = self.proc.wait(TIMEOUT)
        except subprocess.TimeoutExpired:
            raise Failure("VisiWM didn't exit")
        check(status == 0, "VisiWM exited with status %d" % status)
        check(not [n for n in os.listdir(self.dir) if n.endswith(".sock")],
            "the control socket was left behind")
        for c in self.clients:
            try:
                c.proc.wait(TIMEOUT)
            except subprocess.TimeoutExpired:
                raise Failure(c.name + " outlived VisiWM")

    def cleanup(self):
        for p in [self.proc] + [c.proc for c in self.clients] + (
                [self.bus] if self.bus else []):
            if p.poll() is None:
                p.kill()
            p.wait()
            if p.stdin:
                try:
                    p.stdin.close()
                except BrokenPipeError:
                    pass


TESTS = {}


def test(config="", own_decode=False, outputs=1):
    def add(run):
        TESTS[run.__name__] = (run, config, own_decode, outputs)
        return run
    return add


# ---- The basics -------------------------------------------------------------

@test()
def open_close(wm):
    one = wm.open("one")
    w = wm.windows()["one"]
    check((w.w, w.h) == (300, 200), "one is %dx%d, not 300x200" % (w.w, w.h))
    check(w.title == "one", "wrong title: " + w.title)
    wm.expect_focus("one", "one opened")
    two = wm.open("two")
    wm.expect_focus("two", "two opened")
    wm.action("Close")  # asks the app, which quits
    wait_for("two to close", lambda: "two" not in wm.windows())
    check(two.proc.wait(TIMEOUT) == 0, "two failed to quit")
    wm.expect_focus("one", "two closed")
    one.send("unmap")
    check(not wm.windows(), "a hidden window is still listed")
    one.send("map")
    wait_for("one to come back", lambda: "one" in wm.windows())
    one.quit()  # without being asked
    wait_for("one to go", lambda: not wm.windows())


@test()
def minimize_restore(wm):
    wm.open("one")
    two = wm.open("two")
    before = wm.windows()["two"]
    wm.action("Iconify")
    wm.expect("two", "iconified", "Iconify")
    wm.expect_focus("one", "two minimized")
    wm.action("ForEach iconified { Focus }")
    check(wm.windows()["two"] == before, "two came back different")
    two.send("min")  # the app's own button
    wm.expect("two", "iconified", "the app's request")


@test()
def maximize(wm):
    one = wm.open("one")
    before = wm.windows()["one"]
    wm.action("Maximize")
    wm.expect("one", "maximized", "Maximize")
    wm.filled("one")
    wm.action("Unmaximize")
    wm.restored("one", before)
    one.send("max")
    wm.expect("one", "maximized", "the app's request")


@test()
def fullscreen(wm):
    one = wm.open("one")
    before = wm.windows()["one"]
    one.send("full")
    wm.expect("one", "fullscreen", "the app's request")
    def covers():
        w = wm.windows()["one"]
        return (w.x, w.y, w.w, w.h) == (0, 0) + SCREEN
    wait_for("one to cover the screen", covers)
    wm.action("ToggleFullscreen")
    wm.restored("one", before)


@test()
def tabs(wm):
    wm.open("one")
    wm.open("two")
    wm.action("ForEach { ToggleMarked }")
    wm.expect("one", "marked", "ToggleMarked")
    wm.action("AttachMarked")
    wm.expect("two", "tabbed", "AttachMarked")
    wm.expect("one", "tabbed hiddentab", "AttachMarked")
    wm.action("ActivateClientRel 1")
    wm.expect("one", "tabbed", "the next tab")
    wm.expect("two", "tabbed hiddentab", "the next tab")
    wm.expect_focus("one", "the next tab")
    wm.action("Detach")
    wm.expect("one", "", "Detach")
    wm.expect("two", "", "Detach")


# ---- Menus ------------------------------------------------------------------

def menu_rows(wm):
    """The open menus' lines, as (level, kind, mark, text)."""
    rows = []
    for line in wm.ctl("popups").splitlines()[1:]:
        f = line.split("\t")
        if f[0] == "menu" and f[2] not in ("title", "box"):
            rows.append((int(f[1]), f[2], f[3], f[4]))
    return rows


def menu_titles(wm):
    return [l.split("\t")[3] for l in wm.ctl("popups").splitlines()[1:]
        if l.startswith("menu\t") and l.split("\t")[2] == "title"]


def write_menus(wm, text):
    os.makedirs(wm.dir + "/config/visiwm", exist_ok=True)
    with open(wm.dir + "/config/visiwm/menu.conf", "w") as f:
        f.write(text)


@test()
def menu_root(wm):
    wm.ctl("menukey", "Down", fails=True)  # no menu open
    wm.action("ShowMenu Root")
    check(menu_titles(wm) == ["VisiWM"], "the system Root menu's title")
    rows = menu_rows(wm)
    check(rows[0] == (1, "entry", "*", "Terminal"),
        "opened from a key: the first line picked, not %s" % (rows[0],))
    check((1, "separator", "-", "") in rows and
        rows[-1] == (1, "entry", "-", "Exit"), "Root's lines: %s" % rows)
    wm.ctl("menukey", "Down")
    check(menu_rows(wm)[1][:3] == (1, "submenu", "*"), "Down")
    wm.ctl("menukey", "Up")
    wm.ctl("menukey", "Up")  # wraps round, past the separator
    check(menu_rows(wm)[-1][2] == "*", "Up from the first line: the last")
    wm.ctl("menukey", "Escape")
    check(menu_rows(wm) == [], "Esc closes it")
    wm.ctl("action", "ShowMenu Nothing")
    check(menu_rows(wm) == [] and 'no menu called "Nothing"' in wm.log(),
        "an unknown menu")


@test()
def menu_power(wm):
    wm.action("SessionLogout")
    check(menu_titles(wm) == ["Power"], "the Power menu's title")
    rows = menu_rows(wm)
    check([r[3] for r in rows if r[1] == "entry"] ==
        ["Lock", "Log out", "Suspend", "Restart", "Shut down"],
        "Power's lines: %s" % rows)
    check(rows[0][2] == "*", "the harmless line is the one picked")
    keys(wm, "Escape")
    check(menu_rows(wm) == [], "Esc closes it")
    # Yours takes its place, and its lines run.
    write_menus(wm, 'Power { Entry = "L_og out" Actions = "Exit" }\n')
    wm.ctl("reload")
    wm.action("SessionLogout")
    check([r[3] for r in menu_rows(wm)] == ["Log out"], "your own Power")
    wm.ctl("menukey", "o")
    wm.finish(stop=False)


@test('Workspaces { Count = "3" PopupTime = "0" }')
def menu_numbers_ctrl(wm):
    """Digits pick the line they count to; Ctrl leaves the menu open."""
    write_menus(wm, """
Jump {
    Title = "Jump"
    Entry = "Two"    Actions = "GoToDesktop 2"
    Separator = ""
    Entry = "Three"  Actions = "GoToDesktop 3"
}
""")
    wm.ctl("reload")

    def shown():
        return [l.split("\t")[0] for l in
            wm.ctl("workspaces").splitlines()[1:] if "\tshown" in l]

    wm.action("ShowMenu Jump")
    wm.ctl("menukey", "C-1")
    wait_for("workspace 2", lambda: shown() == ["2"])
    check(menu_titles(wm) == ["Jump"], "Ctrl: still open: %s" %
        menu_titles(wm))
    wm.ctl("menukey", "2")   # the separator doesn't count
    wait_for("workspace 3", lambda: shown() == ["3"])
    check(menu_titles(wm) == [], "closed without Ctrl: %s" % menu_titles(wm))
    # On a submenu's line, a digit opens it.
    wm.action("ShowMenu Root")
    wm.ctl("menukey", "2")
    check(any(r[0] == 2 for r in menu_rows(wm)), "2 in Root opens Windows: "
        "%s" % menu_rows(wm))
    wm.ctl("menukey", "Escape")
    wm.ctl("menukey", "Escape")


@test()
def menu_user(wm):
    write_menus(wm, """
Root {
    Entry   = "_Big"    Actions = "ToggleMaximize"
    Submenu = "_More"   Menu = "More"
    Submenu = "_Window" Menu = "Window"
}
More {
    Title = "More"
    Entry = "Sh_ade"    Actions = "ToggleShade"
    Entry = "_Mine"     Actions = "Iconify"
    Entry = "_Moo"      Actions = "Iconify"
}
""")
    wm.ctl("reload")
    wm.open("one")
    wm.action("ShowMenu Root")
    check([r[3] for r in menu_rows(wm)] == ["Big", "More", "Window"],
        "the user's Root replaces the system one")
    wm.ctl("menukey", "b")
    check(menu_rows(wm) == [], "a key letter runs its line and closes")
    wm.expect("one", "maximized", "Big")
    wm.action("ShowMenu Root")
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Right")
    check(menu_titles(wm) == ["More"], "Right opens the submenu")
    check(menu_rows(wm)[3] == (2, "entry", "*", "Shade"),
        "the submenu's first line picked")
    wm.ctl("menukey", "m")
    check(menu_rows(wm)[4][2] == "*" and "one" in wm.windows() and
        wm.windows()["one"].states == {"maximized"},
        "two lines share M: it picks, it doesn't run")
    wm.ctl("menukey", "m")
    check(menu_rows(wm)[5][2] == "*", "M again: the next")
    wm.ctl("menukey", "Left")
    check(menu_titles(wm) == [] and len(menu_rows(wm)) == 3,
        "Left closes the submenu only")
    wm.ctl("menukey", "Right")
    wm.ctl("menukey", "A")
    wm.expect("one", "maximized shaded", "Shade, from the submenu")
    check(menu_rows(wm) == [], "every level closed")
    write_menus(wm, 'Root { Entry = "x" Actions = "Frobnicate" }')
    wm.ctl("reload", fails=True)
    wm.action("ShowMenu Root")
    check(menu_rows(wm)[0][3] == "Big", "a broken menu.conf changes nothing")
    wm.ctl("menukey", "Escape")


@test()
def menu_icons(wm):
    conf = wm.dir + "/config/visiwm"
    os.makedirs(conf + "/icons", exist_ok=True)
    shutil.copy(SMOKE + "/close-normal.png", conf + "/icons/x.png")
    os.mkfifo(conf + "/fifo.png")
    with open(conf + "/text.png", "w") as f:
        f.write("not a picture")
    write_menus(wm, """
Root {
    Entry   = "_Close"   Actions = "Close"   Icon = "icons/x.png"
    Entry   = "_Lost"    Actions = "Close"   Icon = "lost.png"
    Entry   = "_Pipe"    Actions = "Close"   Icon = "fifo.png"
    Entry   = "_Text"    Actions = "Close"   Icon = "text.png"
    Submenu = "_More"    Menu = "More"       Icon = "%s/icons/x.png"
    Entry   = "_Plain"   Actions = "Close"
}
More { Entry = "Back" Actions = "Close" Icon = "icons/x.png" }
""" % conf)
    wm.ctl("reload")
    wm.action("ShowMenu Root")
    rows = [l for l in wm.ctl("popups").splitlines()[1:]
        if "\tbox\t" not in l]
    marks = [l.split("\t")[5] if l.count("\t") > 4 else None for l in rows]
    check(marks == ["icon", "no icon", "no icon", "no icon", "icon", None],
        "which icons were drawn: %s" % marks)
    log = wm.log()
    check("lost.png\": file not found" in log and
        "fifo.png\": not a file" in log and
        "text.png\": not a PNG file" in log, "why the others weren't")
    wm.ctl("menukey", "Escape")
    wm.action("ShowMenu Root")
    check(wm.log().count("lost.png") == log.count("lost.png") + 1,
        "read again when the menu opens again, so a changed file shows")
    wm.ctl("menukey", "Escape")


# ---- Wallpaper --------------------------------------------------------------
def wallpaper_lines_now(wm):
    return wm.ctl("wallpapers").splitlines()[1:]


def wallpaper_lines(wm):
    """Once every picture has been decoded or found unreadable."""
    def ready():
        lines = wallpaper_lines_now(wm)
        return None if any("(loading)" in l for l in lines) else lines
    return wait_for("the wallpapers to load", ready)


# Smoke suggests no wallpaper; the default theme may.
@test('General { Theme = "smoke" }\n'
    'Workspaces { Count = "3" PopupTime = "0" }')
def wallpaper(wm):
    lines = wallpaper_lines(wm)
    check(len(lines) == 1 and lines[0].startswith("HEADLESS-1 ") and
        "image=none" in lines[0], "with nothing set: %s" % lines)
    pics = wm.dir + "/pics"
    os.makedirs(pics)
    shutil.copy(SMOKE + "/close-normal.png", pics + "/a.png")
    with open(pics + "/text.png", "w") as f:
        f.write("not a picture")
    base = 'Workspaces { Count = "3" PopupTime = "0" }\n'
    wm.write_config(base + """Wallpaper {
    Image = "pics/a.png"  Mode = "Tile"  Color = "#123456"
    2 { Image = "pics/lost.png" }
    HEADLESS-1 { 3 { Image = "pics/text.png" Mode = "Fit" } }
}""")
    wm.ctl("reload")
    want = "HEADLESS-1 mode=Tile color=#123456 image=%s/a.png" % pics
    check(wallpaper_lines(wm) == [want], "workspace 1: %s" % wallpaper_lines(wm))
    wm.action("GoToDesktop 2")
    got = wallpaper_lines(wm)
    check(got == ["HEADLESS-1 mode=Tile color=#123456 image=%s/lost.png "
        "(unreadable)" % pics], "workspace 2: %s" % got)
    wm.action("GoToDesktop 3")
    got = wallpaper_lines(wm)
    check(got == ["HEADLESS-1 mode=Fit color=#123456 image=%s/text.png "
        "(unreadable)" % pics], "workspace 3: %s" % got)
    log = wm.log()
    check("lost.png\": file not found; showing the color" in log and
        "text.png\": not a PNG or JPEG file" in log, "why they weren't shown")
    # Back and forth: a failure is logged once until the next reload.
    wm.action("GoToDesktop 2")
    wm.action("GoToDesktop 3")
    check(wm.log().count("lost.png") == 1, "logged again")
    # A fixed file shows after a reload.
    shutil.copy(pics + "/a.png", pics + "/text.png")
    wm.ctl("reload")
    check(wallpaper_lines(wm) == ["HEADLESS-1 mode=Fit color=#123456 "
        "image=%s/text.png" % pics], "after the fix: %s" % wallpaper_lines(wm))
    # A theme suggests; the user's setting wins.
    theme = wm.dir + "/config/visiwm/themes/walled"
    shutil.copytree(SMOKE, theme)
    shutil.copy(pics + "/a.png", theme + "/wall.png")
    with open(theme + "/theme.conf", "a") as f:
        f.write('Wallpaper { Image = "wall.png" Mode = "Center" '
            'Color = "#00ff00" }\n')
    wm.write_config(base + 'General { Theme = "walled" }')
    wm.ctl("reload")
    check(wallpaper_lines(wm) == ["HEADLESS-1 mode=Center color=#00ff00 "
        "image=%s/wall.png" % theme], "the theme's: %s" % wallpaper_lines(wm))
    wm.write_config(base + 'General { Theme = "walled" }\n'
        'Wallpaper { Image = "" }')
    wm.ctl("reload")
    check(wallpaper_lines(wm) == ["HEADLESS-1 mode=Center color=#00ff00 "
        "image=none"], "the user's none: %s" % wallpaper_lines(wm))
    # A mistake is a mistake like any other: nothing changes.
    wm.write_config(base + 'Wallpaper { Mode = "Zoom" }')
    wm.ctl("reload", fails=True)


@test('General { Theme = "smoke" }\nWorkspaces { Count = "2" PopupTime = "0" }',
    own_decode=True)
def wallpaper_helper(wm):
    """Pictures decoded in the background: a slow helper holds nothing up,
    and one that fails costs the picture alone."""
    pics = wm.dir + "/pics"
    os.makedirs(pics)
    for name in "abc":
        shutil.copy(SMOKE + "/close-normal.png",
            "%s/%s.png" % (pics, name))
    base = 'Workspaces { Count = "2" PopupTime = "0" }\n' \
        'General { Theme = "smoke" }\n'

    def use(name):
        wm.write_config(base + 'Wallpaper { Image = "pics/%s.png" }' % name)
        wm.ctl("reload")

    use("a")
    check(wallpaper_lines(wm)[0].endswith("a.png"), "a real one")
    # Never answers, for wallpapers only. VisiWM must go on as if nothing.
    pid = wm.dir + "/pid"
    hang = '[ "$1" = any ] && echo $$ >"%s" && exec sleep 100\n' \
        'exec "$REAL" "$@"' % pid
    wm.set_decode(hang)
    start = time.monotonic()
    use("b")
    check(wallpaper_lines_now(wm)[0].endswith("b.png (loading)"),
        "loading: %s" % wallpaper_lines_now(wm))
    wm.open("one")
    wm.action("Close")
    wait_for("one to close", lambda: not wm.windows())
    check(time.monotonic() - start < 5, "held up by the helper")

    def running():
        with open(pid) as f:
            try:
                os.kill(int(f.read()), 0)
                return True
            except ProcessLookupError:
                return False
    wait_for("the helper", lambda: os.path.exists(pid) and
        os.path.getsize(pid))
    check(running(), "still at it")
    # Not wanted any more: stopped, and the next one shows.
    wm.set_decode('exec "$REAL" "$@"')
    use("c")
    check(not running(), "a helper nobody waits for was left running")
    check(wallpaper_lines(wm)[0].endswith("c.png"), "c")
    # Crashes: that picture only, and VisiWM lives.
    wm.set_decode('[ "$1" = any ] && kill -SEGV $$\nexec "$REAL" "$@"')
    use("a")
    check(wallpaper_lines(wm)[0].endswith("a.png (unreadable)"), "crash")
    check("a.png\": it crashed visiwm-decode" in wm.log(), "logged")
    # No helper: a reload that needs one for the theme changes nothing.
    os.unlink(wm.decode)
    wm.ctl("reload", fails=True)
    check("can't run visiwm-decode: No such file" in wm.log(), "missing")
    # Exiting with one at work leaves nothing behind.
    os.unlink(pid)
    wm.set_decode(hang)
    use("b")
    wait_for("the helper", lambda: os.path.exists(pid) and
        os.path.getsize(pid))
    wm.finish()
    check(not running(), "a helper outlived VisiWM")


@test('General { Theme = "smoke" }', own_decode=True)
def menu_icons_helper(wm):
    """A helper that hangs keeps a menu for a second at most, all its icons
    together, and it opens without them."""
    conf = wm.dir + "/config/visiwm"
    os.makedirs(conf, exist_ok=True)
    lines = ""
    for i in range(10):
        shutil.copy(SMOKE + "/close-normal.png",
            "%s/%d.png" % (conf, i))
        lines += 'Entry = "E%d" Actions = "Close" Icon = "%d.png"\n' % (i, i)
    write_menus(wm, "Root {\n%s}\n" % lines)
    wm.ctl("reload")
    wm.set_decode("exec sleep 100")
    start = time.monotonic()
    wm.action("ShowMenu Root")
    took = time.monotonic() - start
    check(0.9 < took < 3, "opened after %.1f s" % took)
    rows = [l for l in wm.ctl("popups").splitlines()[1:]
        if "\tbox\t" not in l]
    check(len(rows) == 10 and all(r.endswith("\tno icon") for r in rows),
        "no icons: %s" % rows)
    check("took too long" in wm.log(), "logged")
    wm.ctl("menukey", "Escape")
    wm.set_decode('exec "$REAL" "$@"')
    wm.action("ShowMenu Root")
    rows = [l for l in wm.ctl("popups").splitlines()[1:]
        if "\tbox\t" not in l]
    check(all(r.endswith("\ticon") for r in rows), "back: %s" % rows)
    wm.ctl("menukey", "Escape")


@test('General { Theme = "imperial-amber" }', own_decode=True)
def theme_helper(wm):
    """A theme waits a few seconds for all its pictures, not for each."""
    wm.set_decode("exec sleep 100")
    start = time.monotonic()
    wm.ctl("reload", fails=True)
    took = time.monotonic() - start
    check(4 < took < 9, "gave up after %.1f s" % took)
    check("no time left to decode it" in wm.log(), "logged")
    wm.set_decode('exec "$REAL" "$@"')
    wm.ctl("reload")


def shown_image(wm):
    line = wallpaper_lines(wm)[0]
    return line.split(" image=")[1].split(" ")[0]


@test('Workspaces { Count = "2" PopupTime = "0" }')
def slideshow(wm):
    show = wm.dir + "/show"
    os.makedirs(show)
    for name in ("b.png", "c.png", "a.png"):
        shutil.copy(SMOKE + "/close-normal.png",
            show + "/" + name)
    with open(show + "/bad.png", "w") as f:   # sorts between a and b
        f.write("not a picture")
    with open(show + "/.hidden.png", "w") as f:
        f.write("left out")
    os.makedirs(show + "/sub")
    base = 'Workspaces { Count = "2" PopupTime = "0" }\n'
    wm.write_config(base + 'Wallpaper { Image = "show" Interval = "1h" }')
    wm.ctl("reload")
    line = wallpaper_lines(wm)[0]
    check(line.endswith(" image=%s/a.png slideshow=%s" % (show, show)),
        "first by name: %s" % line)
    # A reload starts it again, at a.png.
    wm.write_config(base + 'Wallpaper { Image = "show" Interval = "1" '
        'Fade = "0.3" }')
    wm.ctl("reload")
    # On by name, passing over the one that won't read.
    seen = ["a.png"]
    def moved():
        name = os.path.basename(shown_image(wm))
        return name if name != seen[-1] else None
    for want in ("b.png", "c.png", "a.png"):
        got = wait_for("the slideshow to move on", moved)
        check(got == want, "after %s: %s, wanted %s" % (seen[-1], got, want))
        seen.append(got)
    check("bad.png\": not a PNG or JPEG file" in wm.log(), "bad.png not logged")
    check(wm.log().count("bad.png") == 1, "bad.png logged again")
    # A picture added shows up; a workspace switch keeps the slideshow.
    shutil.copy(show + "/a.png", show + "/ab.png")
    got = wait_for("the new picture", lambda: os.path.basename(
        shown_image(wm)) == "ab.png")
    wm.action("GoToDesktop 2")
    wm.action("GoToDesktop 1")
    check(shown_image(wm).startswith(show + "/"), "after switching")
    # Random never shows the same twice in a row while there's a choice.
    wm.write_config(base + 'Wallpaper { Image = "show" Interval = "1" '
        'Order = "Random" Fade = "0" }')
    wm.ctl("reload")
    seen = [os.path.basename(shown_image(wm))]
    for _ in range(3):
        seen.append(wait_for("a random change", moved))
    check("bad.png" not in seen and ".hidden.png" not in seen,
        "random: %s" % seen)
    # A folder with nothing readable: the color.
    empty = wm.dir + "/empty"
    os.makedirs(empty)
    wm.write_config(base + 'Wallpaper { Image = "empty" }')
    wm.ctl("reload")
    check(wallpaper_lines(wm)[0].endswith(" image=none slideshow=%s" % empty),
        "empty: %s" % wallpaper_lines(wm))


@test()
def menu_themes(wm):
    theme = wm.dir + "/config/visiwm/themes/walled"
    shutil.copytree(SMOKE, theme)
    with open(theme + "/theme.conf") as f:
        text = f.read().replace('Name   = "Smoke"', 'Name   = "Walled"')
    with open(theme + "/theme.conf", "w") as f:
        f.write(text)
    os.makedirs(wm.dir + "/config/visiwm/themes/.hidden")
    os.makedirs(wm.dir + "/config/visiwm/themes/no-conf")

    def themes():
        wm.action("ShowMenu Root")
        rows = menu_rows(wm)
        check((1, "submenu", "-", "Themes") in rows, "Themes in Root")
        wm.ctl("menukey", "Escape")
        wm.action("ShowMenu Themes")
        lines = [l.split("\t") for l in wm.ctl("popups").splitlines()[1:]
            if l.startswith("menu\t1\tentry")]
        wm.ctl("menukey", "Escape")
        return ([l[4] for l in lines],
            [l[4] for l in lines if l[-1] == "current"])

    names, current = themes()
    # A name two themes share has each folder after it.
    check("Walled" in names and "Augment Bay" in names and
        any(n.startswith("Imperial Amber") for n in names),
        "every theme, by its name: %s" % names)
    check(not any("hidden" in n or "no-conf" in n for n in names),
        "only folders with a theme.conf: %s" % names)
    check(len(current) == 1 and current[0] in ("Gunmetal",
        "Gunmetal (gunmetal)"), "the current one marked: %s" % current)
    # Chosen from the menu: Enter on its line.
    wm.action("ShowMenu Themes")
    for _ in range(names.index("Walled")):  # the first is picked
        wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    wait_for("the theme to change", lambda: "Theme: Walled" in wm.log())
    choices = wm.dir + "/config/visiwm/choices.conf"
    with open(choices) as f:
        check('General { Theme = "walled" }' in f.read(), "kept")
    check(themes()[1] == ["Walled"], "now marked: %s" % (themes()[1],))
    # A reload keeps it, even with another theme in visiwm.conf.
    wm.write_config('General { Theme = "imperial-amber" }')
    wm.ctl("reload")
    check(themes()[1] == ["Walled"], "the menu's choice wins a reload")
    # One that doesn't load changes nothing, and isn't kept.
    wm.action("SetTheme nosuch")
    wait_for("the refusal", lambda: 'Theme "nosuch" not applied' in wm.log())
    with open(choices) as f:
        text = f.read()
    check('Theme = "walled"' in text and "nosuch" not in text,
        "the old choice kept: %s" % text)
    check(themes()[1] == ["Walled"], "still Walled")


@test('')
def menu_wallpapers(wm):
    pics = wm.dir + "/config/visiwm/wallpapers"
    os.makedirs(pics + "/sub")
    for name in ("b.png", "a.png", "sub/c.png", 'odd"name.png'):
        shutil.copy(SMOKE + "/close-normal.png",
            pics + "/" + name)
    with open(pics + "/notes.txt", "w") as f:
        f.write("not a picture")
    wm.write_config('Wallpaper { Image = "%s/b.png" }' % pics)
    wm.ctl("reload")
    monitor = wallpaper_lines(wm)[0].split(" ")[0]
    check(shown_image(wm) == pics + "/b.png", "from visiwm.conf")

    def current(level):
        return [l.split("\t")[4] for l in wm.ctl("popups").splitlines()
            if l.startswith("menu\t%d\t" % level) and l.endswith("\tcurrent")]

    def open_folder():
        wm.action("ShowMenu Wallpapers")
        rows = menu_rows(wm)
        check(menu_titles(wm) == ["Wallpaper: " + monitor],
            "one monitor: its menu at once: %s" % menu_titles(wm))
        check([r[3] for r in rows[:2]] == ["From the settings",
            "Color only"], "the first lines: %s" % rows)
        check(rows[3][1:] == ("submenu", "-",
            "~/config/visiwm/wallpapers"), "the user's folder: %s" % rows)
        wm.ctl("menukey", "Down")
        wm.ctl("menukey", "Down")
        wm.ctl("menukey", "Right")

    open_folder()
    check(current(1) == ["From the settings"], "nothing chosen yet")
    check([r[3] for r in menu_rows(wm) if r[0] == 2] ==
        ["Slideshow of this folder", "", "sub", "a.png", "b.png"],
        "folders, then pictures; odd names and other files left out: %s"
        % menu_rows(wm))
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    wait_for("the picture to change",
        lambda: shown_image(wm) == pics + "/a.png")
    choices = wm.dir + "/config/visiwm/choices.conf"
    with open(choices) as f:
        check('Wallpaper { %s { Image = "%s/a.png" } }' % (monitor, pics)
            in f.read(), "kept in choices.conf")
    open_folder()
    check(current(1) == ["~/config/visiwm/wallpapers"] and
        current(2) == ["a.png"], "the way to it marked: %s %s"
        % (current(1), current(2)))
    wm.ctl("menukey", "Escape")
    wm.ctl("menukey", "Escape")
    # A reload keeps it; a folder is a slideshow; "" is the color alone.
    wm.ctl("reload")
    check(shown_image(wm) == pics + "/a.png", "kept across a reload")
    wm.action('SetWallpaper %s "%s"' % (monitor, pics))
    wait_for("the slideshow", lambda: wallpaper_lines(wm)[0].endswith(
        " slideshow=" + pics))
    wm.action('SetWallpaper %s ""' % monitor)
    wait_for("the color alone", lambda: shown_image(wm) == "none")
    # Back to the settings: the choice goes, the rest of the file stays.
    wm.action("SetTheme imperial-amber")
    wait_for("the theme", lambda: "Theme: Imperial Amber" in wm.log())
    wm.action("SetWallpaper " + monitor)
    wait_for("visiwm.conf again",
        lambda: shown_image(wm) == pics + "/b.png")
    with open(choices) as f:
        text = f.read()
    check("Wallpaper" not in text and 'Theme = "imperial-amber"' in text,
        "only the wallpaper choice dropped: %s" % text)


# ---- Monitors ---------------------------------------------------------------
def monitors(wm):
    """Each monitor's place, resolution and scale, by name."""
    out = {}
    for line in wm.ctl("monitors").splitlines()[1:]:
        name, box, mode, scale = line.split(" ")
        out[name] = (box, mode[5:].split("@")[0], scale[6:])
    return out


def window_box(wm, name):
    """x, y, width, height."""
    w = wm.windows()[name]
    return w.x, w.y, w.w, w.h


def dialog_rows(wm):
    return [tuple(l.split("\t")[2:]) for l in wm.ctl("popups").splitlines()
        if l.startswith("dialog\trow\t")]


@test("Monitors { HEADLESS-1 { Mode = \"1600x900\" } "
    "HEADLESS-2 { Scale = \"2\" Position = \"LeftOf HEADLESS-1\" } }",
    outputs=2)
def monitor_settings(wm):
    check(monitors(wm) == {
        "HEADLESS-1": ("1600x900+640+0", "1600x900", "1"),
        "HEADLESS-2": ("640x360+0+0", "1280x720", "2")},
        "from visiwm.conf at startup: %s" % monitors(wm))
    wm.open("one")
    # Windows go along with their monitor.
    before = window_box(wm, "one")
    on_first = before[0] >= 640
    wm.write_config("Monitors { HEADLESS-1 { Mode = \"1600x900\" } "
        "HEADLESS-2 { Scale = \"2\" Position = \"Below HEADLESS-1\" } }")
    wm.ctl("reload")
    check(monitors(wm)["HEADLESS-1"][0] == "1600x900+0+0" and
        monitors(wm)["HEADLESS-2"][0] == "640x360+0+900",
        "one below the other: %s" % monitors(wm))
    after = window_box(wm, "one")
    want = (before[0] - 640, before[1]) if on_first else \
        (before[0], before[1] + 900)
    check(after[:2] == want, "the window went along: %s to %s"
        % (before, after))
    # Nothing said: as they came.
    wm.write_config("")
    wm.ctl("reload")
    check(monitors(wm) == {
        "HEADLESS-1": ("1280x720+1280+0", "1280x720", "1"),
        "HEADLESS-2": ("1280x720+0+0", "1280x720", "1")},
        "back to their own: %s" % monitors(wm))
    # A mistake changes nothing.
    wm.write_config('Monitors { HEADLESS-1 { Scale = "9" } }')
    wm.ctl("reload", fails=True)


def dropdown_conf(wm, more="", general=""):
    """A drop-down app called drop, run as VisiWM would run any other. What is
    written to its fifo are test_client's commands."""
    fifo = wm.dir + "/fifo"
    if not os.path.exists(fifo):
        os.mkfifo(fifo)
        wm.fifo = os.open(fifo, os.O_RDWR)
        os.write(wm.fifo, b"map\n")
    wm.write_config('General { %s }\nDropDowns { drop { Command = "'
        'exec %s/test_client drop <> %s >> %s/drop.out 2>&1" %s } }\n' % (general,
        wm.build, fifo, wm.dir, more))


def overview(wm):
    """What is open: {title: fields} of its windows, and its workspaces."""
    rows = [r.split("\t") for r in wm.ctl("popups").splitlines()
        if r.startswith("overview\t")]
    return ({r[7]: r for r in rows if r[1] == "window"},
        [r for r in rows if r[1] == "workspace"])


def picked(wm):
    return [t for t, r in overview(wm)[0].items() if r[2] == "*"]


@test()
def overview_keys(wm):
    for name in ("one", "two", "three"):
        wm.open(name)
    wm.action("SendToDesktop 2")
    wm.action("NextWindow")
    wm.action("Iconify")
    focused = [n for n, w in wm.windows().items() if w.focused]
    wm.action("ToggleOverview")
    windows, workspaces = overview(wm)
    check(set(windows) == {"one", "two", "three"}, "all: %s" % windows)
    check(windows["three"][3] == "2" and windows["one"][3] == "1",
        "by workspace: %s" % windows)
    check(all(r[6] == "live" for r in windows.values()),
        "hidden ones are drawn too: %s" % windows)
    check(len(workspaces) == 4, "every workspace: %s" % workspaces)
    check(picked(wm) == focused, "starts at the window with focus: %s, %s" %
        (picked(wm), focused))
    seen = set()
    for _ in range(3):
        wm.ctl("menukey", "Tab")
        seen.update(picked(wm))
    check(len(seen) == 3, "Tab goes round: %s" % seen)
    # Three is alone on the right.
    wm.ctl("menukey", "Right")
    wm.ctl("menukey", "Right")
    check(picked(wm) == ["three"], "Right: %s" % picked(wm))
    wm.ctl("menukey", "Return")
    wm.expect_focus("three", "picked, on another workspace")
    check(not overview(wm)[1], "closed by it")
    # It follows what happens while it is open.
    wm.action("ToggleOverview")
    wm.open("four")
    wait_for("the new window", lambda: "four" in overview(wm)[0])
    wm.action("GoToDesktop 1")
    wait_for("it to settle", lambda: len(overview(wm)[0]) == 4)
    while picked(wm) != ["four"]:
        wm.ctl("menukey", "Tab")
    wm.ctl("menukey", "Delete")
    wait_for("four to close", lambda: "four" not in wm.windows())
    wait_for("the rest", lambda: len(overview(wm)[0]) == 3)
    wm.ctl("menukey", "Escape")
    check(not overview(wm)[1], "Escape closes it")
    # Whatever else opens takes its place, and the other way round.
    wm.action("ToggleOverview")
    wm.action("ShowMenu Root")
    check(not overview(wm)[1] and menu_rows(wm), "a menu closes it")
    wm.action("ToggleOverview")
    check(overview(wm)[1] and not menu_rows(wm), "it closes a menu")
    wm.ctl("reload")
    check(not overview(wm)[1], "a reload closes it")
    wm.action("ToggleOverview")
    wm.action("ToggleOverview")
    check(not overview(wm)[1], "its action closes it")


@test('Rules { "app_id=one" { Geometry = "+200+150" } }')
def own_shadow(wm):
    """An app that draws a shadow around itself, outside its window: the
    window is where VisiWM says, and the shadow reaches out evenly."""
    c = wm.open("one")
    before = wm.windows()["one"]
    c.send("geo 20 30")
    wait_for("the smaller window", lambda: wm.windows()["one"].w ==
        before.w - 40)
    w = wm.windows()["one"]
    width, height, pixel = screenshot(wm)
    inside = bytes((0x33, 0x66, 0xaa))
    x, y = w.x + w.w // 2, w.y + w.h // 2
    across = [i for i in range(width) if pixel(i, y) == inside]
    down = [i for i in range(height) if pixel(x, i) == inside]
    check((across[0], across[-1] + 1) == (w.x - 20, w.x + w.w + 20) and
        (down[0], down[-1] + 1) == (w.y - 30, w.y + w.h + 30),
        "drawn over %d-%d, %d-%d; the window is %s" % (across[0],
        across[-1], down[0], down[-1], w))


@test()
def overview_empty(wm):
    wm.action("ToggleOverview")
    windows, workspaces = overview(wm)
    check(not windows and len(workspaces) == 4, "only workspaces")
    for key in ("Tab", "Left", "Down", "Delete"):
        wm.ctl("menukey", key)
    wm.ctl("menukey", "Return")
    check(not overview(wm)[1], "Return closes it")


@test()
def dropdown(wm):
    wm.open("one")
    dropdown_conf(wm, 'Width = "600" Height = "50%"', 'DropDownSlide = "no"')
    wm.ctl("reload")
    check("drop" not in wm.windows(), "nothing runs before its key is pressed")
    wm.action("ToggleDropDown drop")
    wait_for("the app", lambda: "drop" in wm.windows())
    w = wait_for("its size", lambda: (lambda w: w if w.w > 500 else None)(
        wm.windows()["drop"]))
    # Whatever the frame, it hangs from the top, in the middle.
    check(abs((w.x + w.w / 2) - 640) <= 30 and w.y < 60 and w.w <= 600 and
        280 < w.h <= 360, "hangs from the top: %s" % (w,))
    check(w.states == {"above", "omnipresent", "dropdown"},
        "its states: %s" % w.states)
    wm.expect_focus("drop", "shown")
    # Hidden by the same key; the window before has focus again.
    wm.action("ToggleDropDown drop")
    check("iconified" in wm.windows()["drop"].states, "hidden")
    wm.expect_focus("one", "hidden")
    # Not one of the windows.
    wm.action("NextWindow")
    wm.expect_focus("one", "after NextWindow")
    wm.action("ShowMenu Windows")
    check([r[3] for r in menu_rows(wm)] == ["one"],
        "the Windows menu: %s" % menu_rows(wm))
    wm.ctl("menukey", "Escape")
    # The same window comes back, on any workspace.
    wm.action("GoToDesktop 2")
    wm.action("ToggleDropDown drop")
    back = wm.windows()["drop"]
    check(back.id == w.id and back.focused and back[2:6] == w[2:6],
        "back: %s" % (back,))
    # Its place is the settings'.
    for action in ("ToggleMaximize", "ToggleShade", "SendToDesktop 3",
            "ToggleFullscreen", "ToggleOmnipresent", "Lower", "ToggleTagged",
            "SendToBottomLayer"):
        wm.action(action)
    os.write(wm.fifo, b"max\nfull\nmin\n")
    time.sleep(0.2)
    check(wm.windows()["drop"] == back, "unmoved: %s" % (wm.windows()["drop"],))
    # New settings move it at once: the bottom right, then each side.
    for edge, align, ok in (
            ("Bottom", "Right", lambda w: w.y + w.h > 660 and w.x + w.w > 1240),
            ("Left", "Top", lambda w: w.x < 40 and w.y < 60),
            ("Right", "Center", lambda w: w.x + w.w > 1240 and
                abs(w.y + w.h / 2 - 360) < 30),
            ("Bottom", "Centre", lambda w: w.y + w.h > 660 and
                abs(w.x + w.w / 2 - 640) < 30)):
        dropdown_conf(wm, 'Width = "300" Height = "300" Edge = "%s" '
            'Align = "%s"' % (edge, align), 'DropDownSlide = "no"')
        wm.ctl("reload")
        wait_for("it at the " + edge, lambda: ok(wm.windows()["drop"]) and
            wm.windows()["drop"].w <= 300)
    # Closed, the key starts it afresh.
    os.write(wm.fifo, b"quit\n")
    wait_for("it to close", lambda: "drop" not in wm.windows())
    os.write(wm.fifo, b"map\n")
    wm.action("ToggleDropDown drop")
    wait_for("it again", lambda: "drop" in wm.windows() and
        wm.windows()["drop"].focused)
    # Out of the settings, it is a window like the others.
    wm.write_config("")
    wm.ctl("reload")
    wm.expect("drop", "", "no longer a drop-down")
    wm.action("ShowMenu Windows")
    check("drop" in [r[3] for r in menu_rows(wm)], "listed again")
    wm.ctl("menukey", "Escape")
    os.write(wm.fifo, b"quit\n")
    wait_for("it to close", lambda: "drop" not in wm.windows())


@test(outputs=2)
def dropdown_slide(wm):
    # On HEADLESS-1, to the right of the other one.
    dropdown_conf(wm, 'Height = "300" Monitor = "HEADLESS-1" Gap = "10"')
    wm.ctl("reload")
    wm.action("ToggleDropDown drop")
    wait_for("the app", lambda: "drop" in wm.windows() and
        wm.windows()["drop"].h > 250)
    def rest():
        a = wm.windows()["drop"]
        time.sleep(0.25)
        return a if wm.windows()["drop"] == a else None
    there = wait_for("it to stop", rest)
    check(there.x > 1280 and 10 <= there.y < 60, "slid down: %s" % (there,))
    # Pressed quickly, it turns round on the way, and ends up shown.
    for _ in range(4):
        wm.action("ToggleDropDown drop")
    check(wait_for("it to stop", rest) == there, "back in its place")
    wm.action("ToggleDropDown drop")
    check("iconified" in wm.windows()["drop"].states, "hidden at once for apps")
    wait_for("it to go", lambda: wm.windows()["drop"].y < -200)
    # Closed while on its way.
    wm.action("ToggleDropDown drop")
    os.write(wm.fifo, b"quit\n")
    wait_for("it to close", lambda: "drop" not in wm.windows())
    # Another monitor on that side: no slide over it.
    os.write(wm.fifo, b"map\n")
    dropdown_conf(wm, 'Monitor = "HEADLESS-1" Edge = "Left"')
    wm.ctl("reload")
    wm.action("ToggleDropDown drop")
    wait_for("the app", lambda: "drop" in wm.windows())
    check(wm.windows()["drop"].x >= 1280, "never on the other monitor")


@test('Keys { Mod+M = "Close" }')
def dropdown_menu(wm):
    choices = wm.dir + "/config/visiwm/choices.conf"
    def kept():
        return open(choices).read() if os.path.exists(choices) else ""
    wm.action("ShowMenu DropDowns")
    check([r[3] for r in menu_rows(wm)] == ["terminal", "", "Add an app...",
        "Slide in and out"], "the drop-down apps: %s" % menu_rows(wm))
    wm.ctl("menukey", "Right")
    rows = [r[3] for r in menu_rows(wm) if r[0] == 2]
    check("Runs: foot" in rows and "Key: Mod+grave" in rows and
        rows[-1] == "Back to the settings", "the terminal's: %s" % rows)
    wm.ctl("menukey", "Escape")
    # A size, an edge.
    wm.action('SetDropDown terminal Height "70%"; SetDropDown terminal Height')
    wm.action('SetDropDown terminal Edge "Bottom"')
    wait_for("the choice", lambda: "Bottom" in kept())
    wm.ctl("action", 'SetDropDown terminal Edge "Middle"', fails=True)
    wm.ctl("action", 'SetDropDown terminal Command "rm"', fails=True)
    # A new one: its command, then its key; one taken is asked about.
    wm.action("ShowDropDownDialog")
    wm.ctl("type", "xmusic --big")
    wm.ctl("menukey", "Return")
    check(dialog(wm)[0] == "Press the keys to use", "asks for a key: %s"
        % (dialog(wm),))
    wm.ctl("menukey", "m")
    check("Hold Super" in dialog_rows(wm)[0][1], "a plain key won't do: %s"
        % dialog_rows(wm))
    mod = re.search(r"Mod is (\w+)", wm.log()).group(1)
    held = {"Super": "W-", "Alt": "A-"}[mod]
    wm.ctl("menukey", held + "m")
    check("taken: Close" in dialog_rows(wm)[0][1], "taken: %s" % dialog_rows(wm))
    wm.ctl("menukey", held + "m")
    wait_for("the new one", lambda: "xmusic --big" in kept() and
        '%s+m' % mod in kept())
    wait_for("the dialog to go", lambda: not dialog_rows(wm))
    wm.action("ShowMenu DropDowns")
    check("xmusic" in [r[3] for r in menu_rows(wm)], "listed")
    wm.ctl("menukey", "Escape")
    # No key for it, then gone altogether.
    wm.action("ShowDropDownDialog xmusic Key")
    wm.ctl("menukey", "BackSpace")
    wait_for("no key", lambda: '%s+m' % mod not in kept())
    wm.action("SetDropDown xmusic Remove")
    wait_for("it to go", lambda: "xmusic" not in kept())
    check("Bottom" in kept(), "the terminal's choice stays")
    # An unknown one, and one that runs nothing, do no harm.
    wm.action("ToggleDropDown nothing")


@test(outputs=2)
def monitor_menu(wm):
    choices = wm.dir + "/config/visiwm/choices.conf"
    wm.action("ShowMenu Monitors")
    check([r[3] for r in menu_rows(wm)] == ["HEADLESS-2", "HEADLESS-1"],
        "a line for each, as connected: %s" % menu_rows(wm))
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Right")
    check([r[3] for r in menu_rows(wm) if r[0] == 2] ==
        ["Resolution", "Scale", "Position"], "its menu: %s" % menu_rows(wm))
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Right")
    check([r[3] for r in menu_rows(wm) if r[0] == 3] ==
        ["From the settings", "", "100%", "125%", "150%"],
        "the scales that leave room: %s" % menu_rows(wm))
    wm.ctl("menukey", "End")
    wm.ctl("menukey", "Return")
    # It asks, and Go back is what a blind Enter does.
    rows = wait_for("the question", lambda: dialog_rows(wm))
    check(monitors(wm)["HEADLESS-1"][2] == "1.5", "tried at once")
    check([r[0] for r in rows] == ["*", "-"] and "Go back" in rows[0][1] and
        rows[1][1] == "Keep this scale", "the question: %s" % rows)
    wm.ctl("menukey", "Return")
    wait_for("the old scale", lambda: monitors(wm)["HEADLESS-1"][2] == "1")
    check(not dialog_rows(wm), "the question went")
    with open(choices) as f:
        check("Scale" not in f.read(), "nothing kept")
    # Kept this time.
    wm.action('SetMonitor HEADLESS-1 Scale "1.25"')
    wait_for("the question", lambda: dialog_rows(wm))
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    wait_for("the answer", lambda: not dialog_rows(wm))
    check(monitors(wm)["HEADLESS-1"][2] == "1.25", "kept")
    with open(choices) as f:
        check('Monitors { HEADLESS-1 { Scale = "1.25" } }' in f.read(),
            "in choices.conf")
    # A position needs no question.
    wm.action('SetMonitor HEADLESS-1 Position "LeftOf HEADLESS-2"')
    wait_for("the new place", lambda:
        monitors(wm)["HEADLESS-1"][0] == "1024x576+0+0")
    check(not dialog_rows(wm), "no question")
    wm.action("SetMonitor HEADLESS-1 Position")
    wait_for("the old place", lambda:
        monitors(wm)["HEADLESS-1"][0] == "1024x576+1280+0")


@test()
def monitor_trial(wm):
    """Unanswered, a new resolution goes back by itself."""
    wm.action('SetMonitor HEADLESS-1 Mode "1024x768"')
    wait_for("the question", lambda: dialog_rows(wm))
    # A reload, and a second try, don't make the untried one stay.
    wm.ctl("reload")
    wm.action('SetMonitor HEADLESS-1 Mode "800x600"')
    wait_for("the second", lambda:
        monitors(wm)["HEADLESS-1"][1] == "800x600")
    wait_for("the question again", lambda: dialog_rows(wm))
    end = time.monotonic() + 15
    while monitors(wm)["HEADLESS-1"][1] != "1280x720":
        check(time.monotonic() < end, "it never went back")
        time.sleep(0.5)
    check(not dialog_rows(wm), "the question went")


# A new theme changes the desktop with it; a pick after that holds until the
# next one.
@test('General { Theme = "gunmetal" }')
def theme_wallpaper(wm):
    monitor = wallpaper_lines(wm)[0].split(" ")[0]
    own = lambda name: shown_image(wm).endswith(name + "/wallpaper.jpg")
    check(own("gunmetal"), "the theme's to start with")
    pic = SMOKE + "/close-normal.png"

    def pick():
        wm.action('SetWallpaper %s "%s"' % (monitor, pic))
        wait_for("the pick", lambda: shown_image(wm) == pic)
    pick()
    # The same theme again is no change.
    n = wm.log().count("Reconfigure")
    wm.action("SetTheme gunmetal")
    wait_for("the reload", lambda: wm.log().count("Reconfigure") > n)
    check(shown_image(wm) == pic, "the pick kept with the same theme")
    # Nor is one that doesn't load.
    n = wm.log().count("not applied")
    wm.action("SetTheme nosuch")
    wait_for("the refusal", lambda: wm.log().count("not applied") > n)
    check(shown_image(wm) == pic, "the pick kept when a theme fails")
    wm.action("SetTheme bayou")
    wait_for("the new theme's picture", lambda: own("bayou"))
    pick()
    wm.ctl("reload")
    check(shown_image(wm) == pic, "a later pick holds")
    # Diehard 4 has no picture: its color alone.
    wm.action("SetTheme diehard4")
    wait_for("the color alone", lambda: shown_image(wm) == "none")


@test()
def menu_systembar(wm):
    wm.action("ShowMenu Systembar")
    rows = menu_rows(wm)
    check([r[3] for r in rows if r[1] != "separator"] ==
        ["Configure...", "Settings"] and "Systembar" in menu_titles(wm),
        "the systembar's right-click menu: %s" % rows)
    wm.ctl("menukey", "Escape")


@test()
def menu_settings(wm):
    choices = wm.dir + "/config/visiwm/choices.conf"

    def current(level):
        return [l.split("\t")[4] for l in wm.ctl("popups").splitlines()
            if l.startswith("menu\t%d\t" % level) and l.endswith("\tcurrent")]

    def kept():
        try:
            with open(choices) as f:
                return f.read()
        except FileNotFoundError:
            return ""

    wm.action("ShowMenu Root")
    check((1, "submenu", "-", "Settings") in menu_rows(wm),
        "Settings in Root: %s" % menu_rows(wm))
    wm.ctl("menukey", "Escape")
    wm.action("ShowMenu Settings")
    rows = menu_rows(wm)
    check(rows[0][3] == "Focus" and len(rows) == 19 and rows[-3][3] == "Monitors" and
        rows[-2][3] == "Drop-down apps" and
        rows[-1][3] == "Systembar..." and not current(1),
        "every setting, none chosen: %s" % rows)
    # Click to focus, by keyboard: into Focus, past "From the settings".
    wm.ctl("menukey", "Right")
    check([r[3] for r in menu_rows(wm) if r[0] == 2 and
        r[1] != "separator"][:2] ==
        ["From the settings", "Click to focus"] and
        current(2) == ["From the settings"], "Focus's lines: %s" %
        menu_rows(wm))
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    wait_for("the choice to be kept", lambda: "None" in kept())
    check("Mouse" in kept() and "Any" in kept(), "where: %s" % kept())
    wait_for("the reload", lambda: "Menu choices from" in wm.log())
    wm.action("ShowMenu Settings")
    check(current(1) == ["Focus"], "Focus chosen: %s" % current(1))
    wm.ctl("menukey", "Right")
    check(current(2) == ["Click to focus"], "marked: %s" % current(2))
    wm.ctl("menukey", "Escape")
    wm.ctl("menukey", "Escape")
    # The semicolon in a value survives the trip through choices.conf.
    wm.action('SetOption Focus "Focus; Raise"')
    wait_for("raise too", lambda: "Focus; Raise" in kept())
    # A setting that shows at once: the number of workspaces.
    wm.action('SetOption Workspaces "2"')
    wait_for("two workspaces",
        lambda: len(wm.ctl("workspaces").splitlines()) == 3)
    wm.action("SetOption Workspaces")
    wait_for("back to the settings' four",
        lambda: len(wm.ctl("workspaces").splitlines()) == 5)
    check("Focus; Raise" in kept() and "Count" not in kept(),
        "only that choice dropped: %s" % kept())
    check("skipped" not in wm.log() and "unknown" not in wm.log(),
        "no warnings: %s" % wm.log()[-600:])
    # A name or value not in the list is refused.
    wm.ctl("action", 'SetOption MonitorHook "touch /tmp/x"',
        fails=True)


@test()
def centered(wm):
    def off_center(name, bar):
        """How far its middle is from that of the room beside the bar. The
        titlebar puts the window itself a little low."""
        w = wm.windows()[name]
        return (abs(w.x + w.w / 2 - SCREEN[0] / 2),
            w.y + w.h / 2 - (SCREEN[1] - bar) / 2)

    def check_centered(name, bar):
        dx, dy = off_center(name, bar)
        check(dx <= 8 and 0 <= dy <= 30, "%s in the middle: off by %s, %s" %
            (name, dx, dy))

    wm.open("one")
    check(off_center("one", 0)[0] > 30, "one in a corner to begin with")
    wm.action('SetOption Placement "CenteredOnParent Centered"')
    wait_for("the reload", lambda: "Menu choices from" in wm.log())
    wm.open("two")
    check_centered("two", 0)
    start_bar(wm)
    h = wait_for("the bar to map", lambda: bar_layer(wm))[1]
    wm.open("three")
    check_centered("three", h)


REMEMBER_RULES = """General { RememberWindows = "yes" }
Rules {
  "app_id=ruled" { Geometry = "320x220+40+50" }
  "app_id=sized" { Geometry = "320x220" }
  "app_id=moved" { Monitor = "HEADLESS-1" }
}"""


@test(REMEMBER_RULES, outputs=2)
def remember(wm):
    """RememberWindows, with a second monitor to come back to."""
    path = wm.dir + "/state/visiwm/windows"

    def keep(*lines):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write("".join("\t".join(map(str, l)) + "\n" for l in lines))

    def kept(name):
        try:
            with open(path) as f:
                lines = [l.rstrip("\n").split("\t") for l in f]
        except FileNotFoundError:
            return None
        return ([tuple(map(int, l[:4])) + (l[4],) for l in lines
            if l[5] == name] or [None])[0]

    def opened(name, w, h, what):
        """Open it, and wait for it to draw at that size."""
        c = wm.open(name)
        wait_for("%s: %s to be %dx%d" % (what, name, w, h),
            lambda: (wm.windows()[name].w, wm.windows()[name].h) == (w, h))
        return c, wm.windows()[name]

    def close(c):
        c.quit()
        wait_for(c.name + " to close", lambda: c.name not in wm.windows())

    keep((400, 260, 200, 150, "HEADLESS-1", "a"),
        (400, 260, 200, 150, "HEADLESS-2", "b"),
        (400, 260, 9000, -900, "DP-9", "gone"),
        (30000, 30000, 0, 0, "HEADLESS-1", "big"),
        (400, 260, 200, 150, "HEADLESS-1", "ruled"),
        (400, 260, 200, 150, "HEADLESS-1", "sized"),
        (400, 260, 200, 150, "HEADLESS-2", "moved"))
    a, wa = opened("a", 400, 260, "remembered")
    b, wb = opened("b", 400, 260, "on the other monitor")
    places = {(w.x, w.y) for w in (wa, wb)}
    check(len(places) == 2 and (200, 150) in places and
        abs(wa.x - wb.x) == SCREEN[0] and wa.y == wb.y,
        "a and b on their own monitors: %s, %s" % (wa, wb))
    first = wa.x - 200  # where HEADLESS-1 starts
    # A rule's Geometry wins, each half by itself.
    _, w = opened("ruled", 320, 220, "the rule's size")
    check((w.x - first, w.y) != (200, 150) and 40 <= w.x % SCREEN[0] < 70 and
        50 <= w.y < 100, "the rule's place: %s" % (w,))
    _, w = opened("sized", 320, 220, "the rule's size")
    check((w.x - first, w.y) == (200, 150), "its own place: %s" % (w,))
    # A rule's Monitor too, with the size still remembered.
    _, w = opened("moved", 400, 260, "on the rule's monitor")
    check(first <= w.x < first + SCREEN[0], "the rule's monitor: %s" % (w,))
    # Its monitor is gone: all on screen.
    _, w = opened("gone", 400, 260, "its monitor gone")
    x = w.x % SCREEN[0]
    check(0 <= x <= SCREEN[0] - w.w and 0 <= w.y <= SCREEN[1] - w.h,
        "on screen: %s" % (w,))
    big = wm.open("big")
    close(big)
    check(kept("big")[0] <= SCREEN[0] and kept("big")[1] <= SCREEN[1],
        "kept at the size it had: %s" % (kept("big"),))
    # Closed maximized: the size and place from before are kept.
    wm.ctl("action", "ForEach app_id=a { Maximize }")
    wait_for("a to be maximized", lambda: wm.windows()["a"].w > 400)
    close(a)
    check(kept("a") == (400, 260, 200, 150, "HEADLESS-1"),
        "a's own size kept: %s" % (kept("a"),))
    # Hidden and shown again by its app, minimized between.
    b.send("unmap")
    wait_for("b to hide", lambda: "b" not in wm.windows())
    check(kept("b") == (400, 260, 200, 150, "HEADLESS-2"),
        "b kept when hidden: %s" % (kept("b"),))
    b.send("map")
    wait_for("b to be back", lambda: "b" in wm.windows() and
        wm.windows()["b"][2:6] == wb[2:6])
    # What is open when VisiWM exits is kept too.
    os.unlink(path)
    wm.finish()
    check(kept("b") == (400, 260, 200, 150, "HEADLESS-2") and
        kept("sized") == (320, 220, 200, 150, "HEADLESS-1"),
        "kept at the exit: %s, %s" % (kept("b"), kept("sized")))


@test()
def remember_off(wm):
    """Off, nothing is written; on from the menu, the next close is. A
    second window doesn't cover the first."""
    path = wm.dir + "/state/visiwm/windows"
    one = wm.open("one")
    one.quit()
    wait_for("one to close", lambda: "one" not in wm.windows())
    check(not os.path.exists(path), "nothing kept while off")
    wm.action('SetOption RememberWindows "yes"')
    wait_for("the reload", lambda: "Menu choices from" in wm.log())
    one = wm.open("one")
    one.quit()
    wait_for("one to close", lambda: "one" not in wm.windows())
    check(os.path.exists(path), "kept once on")

    def boxes():
        return [l.split("\t")[2] for l in
            wm.ctl("windows").splitlines()[1:]]
    for n in (1, 2):
        wm.client("one").send("map")
        wait_for("window %d" % n, lambda: len(boxes()) == n)
    check(len(set(boxes())) == 2, "beside each other: %s" % boxes())


@test('Workspaces { Count = "2" PopupTime = "0" }')
def menu_window(wm):
    one = wm.open("one")
    wm.open("two")
    wm.action("Iconify")
    wm.action("ShowMenu Windows")
    check([r[3] for r in menu_rows(wm)] == ["one", "[two]"],
        "Windows: each window, iconified in brackets")
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    wm.expect_focus("two", "chosen from Windows")
    wm.expect("two", "", "it came back")
    wm.action("ShowMenu Iconified")
    check(menu_rows(wm) == [(1, "separator", "-", "No iconified windows")],
        "Iconified, with none")
    wm.ctl("menukey", "Escape")
    wm.action("ShowMenu Window")
    check(menu_titles(wm) == ["two"], "the window menu's title")
    wm.ctl("menukey", "w")
    check([r for r in menu_rows(wm) if r[0] == 2] ==
        [(2, "entry", "*", "1  Workspace 1"),
        (2, "entry", "-", "2  Workspace 2")],
        "Send to workspace: %s" % menu_rows(wm))
    wm.ctl("menukey", "2")
    wm.expect("two", "workspace=2", "sent to workspace 2")
    wm.action("ShowMenu Window")
    wm.ctl("menukey", "i")
    wm.expect("one", "iconified", "Iconify, from the window menu")
    wm.action("ForEach iconified { Focus }")
    wm.action("ShowMenu Window")
    check(menu_titles(wm) == ["one"], "for one")
    one.quit()
    wait_for("its menu to close with it", lambda: menu_rows(wm) == [])


PIPE_SCRIPTS = {
    # Slow, so the menu must open without VisiWM waiting for it.
    "slow": """sleep 0.5
echo 'Title = "Places"'
echo 'Entry = "_Home" Actions = "ToggleMaximize"'
echo 'Entry = "x" Actions = "Frobnicate"'
echo 'Pipe = "_Deeper" Command = "true"'
""",
    "flood": """while :; do echo 'Entry = "y" Actions = "Raise"'; done
""",
    "hang": """sh "$0-child" &
while :; do sleep 0.1; done
""",
    "hang-child": """while :; do sleep 0.1; done
""",
    "nul": """printf 'Entry = "a"\\0 Actions = "Raise"\\n'
""",
}


def pipe_running(wm, name):
    """Whether any process of the pipe script name is still running."""
    path = os.path.join(wm.dir, "pipe-" + name)
    return subprocess.run(["pgrep", "-f", path],
        stdout=subprocess.DEVNULL).returncode == 0


@test()
def menu_pipe(wm):
    entries = []
    for name, text in PIPE_SCRIPTS.items():
        with open(os.path.join(wm.dir, "pipe-" + name), "w") as f:
            f.write(text)
        if not name.endswith("-child"):
            entries.append('    Pipe = "_%s" Command = "sh %s"' %
                (name, os.path.join(wm.dir, "pipe-" + name)))
    write_menus(wm, "Root {\n%s\n}\n" % "\n".join(entries))
    wm.ctl("reload")
    wm.open("one")

    def sub():
        return [r[1:] for r in menu_rows(wm) if r[0] == 2]

    wm.action("ShowMenu Root")
    wm.ctl("menukey", "Right")  # slow
    check(sub() == [], "VisiWM went on while the command ran")
    wait_for("the pipe menu to open", sub)
    check(menu_titles(wm) == ["Places"] and
        sub() == [("entry", "*", "Home"), ("pipe", "-", "Deeper")],
        "the pipe menu's lines, less the broken one: %s" % sub())
    check("Frobnicate" in wm.log(), "the broken line warned about")
    wm.ctl("menukey", "h")
    wm.expect("one", "maximized", "a line from a pipe menu runs")
    check(menu_rows(wm) == [], "and closes the menu")

    for name, failure in [("flood", "It printed too much"),
            ("nul", "Its output was refused")]:
        wm.action("ShowMenu Root")
        wm.ctl("menukey", name[0])
        wait_for(name + "'s menu", sub)
        check(sub() == [("separator", "-", failure)], "%s: %s" % (name, sub()))
        wm.ctl("menukey", "Escape")
        wm.ctl("menukey", "Escape")
        wait_for(name + " to be killed", lambda: not pipe_running(wm, name))

    wm.action("ShowMenu Root")
    wm.ctl("menukey", "Right")  # slow, then Esc before it is done
    wm.ctl("menukey", "Escape")
    time.sleep(0.8)
    check(menu_rows(wm) == [], "a menu closed before its pipe was done "
        "stays closed")

    wm.action("ShowMenu Root")
    wm.ctl("menukey", "h")  # hang, and a child it started
    wait_for("hang to start", lambda: pipe_running(wm, "hang-child"))
    deadline = time.monotonic() + 7
    while not sub() and time.monotonic() < deadline:
        time.sleep(0.1)
    check(sub() == [("separator", "-", "It took too long")],
        "a command that never ends: %s" % sub())
    wait_for("hang and its child to be killed",
        lambda: not pipe_running(wm, "hang"))
    wm.ctl("menukey", "Escape")
    wm.ctl("menukey", "Escape")


@test()
def menu_pipe_crash(wm):
    """Pipe commands that crash, or print all they may, leave VisiWM well."""
    def run(command):
        """What the menu of a pipe line with this command shows."""
        path = os.path.join(wm.dir, "pipe-crash")
        with open(path, "w") as f:
            f.write(command)
        wm.action("ShowMenu Root")
        wm.ctl("menukey", "p")
        rows = wait_for("the menu of " + command,
            lambda: [r[1:] for r in menu_rows(wm) if r[0] == 2])
        wm.ctl("menukey", "Escape")
        wm.ctl("menukey", "Escape")
        check(menu_rows(wm) == [], "Escape closes the menu")
        return rows

    write_menus(wm, 'Root {\n    Pipe = "_P" Command = "sh %s"\n}\n' %
        os.path.join(wm.dir, "pipe-crash"))
    wm.ctl("reload")
    empty = [("separator", "-", "Empty")]
    entry = """'Entry = "y" Actions = "Raise"'"""
    for what, command, want in [
            ("a crash before any output", "kill -SEGV $$", empty),
            ("a crash in the middle of a line", "echo %s\n"
                "printf 'Entry = \"Ha'\nkill -SEGV $$" % entry,
                [("entry", "*", "y")]),
            ("a command that is not there", "exec /nonexistent", empty),
            ("nothing but open braces",
                "head -c 262000 /dev/zero | tr '\\0' '{'", empty)]:
        rows = run(command)
        check(rows == want, "%s: %s" % (what, rows))
    rows = run("yes %s | head -c 262000" % entry)
    check(len(rows) == 500, "lines past the most are left out: %d" % len(rows))

    before = wm.log().count("\n")
    rows = run("yes x | head -c 262000")
    check(rows == empty, "nothing but mistakes: %s" % rows)
    logged = wm.log().count("\n") - before
    check(0 < logged < 50, "mistakes flood the log: %d lines" % logged)


@test()
def menu_pipe_hang_exit(wm):
    """While a pipe command hangs VisiWM goes on, and takes it along when it
    exits."""
    path = os.path.join(wm.dir, "pipe-hang")
    with open(path, "w") as f:
        f.write(PIPE_SCRIPTS["hang-child"])
    write_menus(wm, 'Root {\n    Entry = "_One" Actions = "Raise"\n'
        '    Pipe = "_P" Command = "sh %s"\n}\n' % path)
    wm.ctl("reload")
    wm.action("ShowMenu Root")
    wm.ctl("menukey", "p")
    wait_for("hang to start", lambda: pipe_running(wm, "hang"))
    wm.ctl("menukey", "Up")
    check([r for r in menu_rows(wm) if r[2] == "*"] ==
        [(1, "entry", "*", "One")], "the menu still takes keys")
    wm.open("one")  # a new window is still mapped and listed
    wm.action("ShowMenu Root")
    wm.ctl("menukey", "p")
    wait_for("hang to start again", lambda: pipe_running(wm, "hang"))
    wm.finish()
    wait_for("hang to be killed", lambda: not pipe_running(wm, "hang"))


# ---- Dialogs ----------------------------------------------------------------

def dialog(wm):
    """The open dialog as (title, input, cursor, rows), rows as (mark,
    text); None if none is open."""
    title, text, cursor, rows = None, None, None, []
    for line in wm.ctl("popups").splitlines()[1:]:
        f = line.split("\t")
        if f[0] != "dialog":
            continue
        if f[1] == "title":
            title = f[2]
        elif f[1] == "input":
            text, cursor = f[2], int(f[3])
        elif f[1] == "row":
            rows.append((f[2], f[3]))
    return None if title is None else (title, text, cursor, rows)


def keys(wm, *names):
    for name in names:
        wm.ctl("menukey", name)


def browser(wm):
    """The wallpaper browser's lines by kind, each split at the tabs; once
    it has read what it shows."""
    def ready():
        lines = [l.split("\t")[1:] for l in wm.ctl("popups").splitlines()[1:]
            if l.startswith("dialog\t")]
        if any(f[-1] == "reading" or f[4:5] in (["reading"], ["waiting"])
                for f in lines):
            return None
        found = {}
        for f in lines:
            found.setdefault(f[0], []).append(f[1:])
        return [found]
    return wait_for("the browser to read", ready)[0]


@test(outputs=2)
def wallpaper_browser(wm):
    pics = wm.dir + "/pics"
    os.makedirs(pics + "/sub")
    odd = "it's $HOME \"odd\"; {x} \\.png"
    for name in ("b.png", "a.png", ".hidden.png", "sub/" + odd):
        shutil.copy(SMOKE + "/close-normal.png",
            pics + "/" + name)
    with open(pics + "/bad.png", "w") as f:
        f.write("not a picture")

    def tiles():
        return [(t[0], t[2]) for t in browser(wm).get("tile", [])]

    monitors = [l.split(" ")[0] for l in wallpaper_lines(wm)]
    second = monitors[1]
    wm.write_config('Wallpaper { Image = "%s/b.png" }' % pics)
    wm.ctl("reload")
    # From the menu, for the monitor whose menu it is.
    wm.action("ShowMenu Wallpapers")
    names = [r[3] for r in menu_rows(wm)]
    for _ in range(names.index(second)):
        wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Right")
    wm.ctl("menukey", "b")
    check(not menu_rows(wm), "Browse... closes the menu")
    b = browser(wm)
    check(b["title"] == [["Wallpaper for %s: ~/pics" % second]] or
        b["title"][0][0].endswith("/pics"), "the title: %s" % b["title"])
    check(second in b["title"][0][0], "its monitor: %s" % b["title"])
    check(tiles() == [("-", ""), ("-", "sub"), ("-", "a.png"),
        ("*", "b.png"), ("-", "bad.png")],
        "the picture's folder, with it picked: %s" % tiles())
    check([t[3] for t in b["tile"]] == ["-", "-", "ready", "ready",
        "failed"], "each is read: %s" % b["tile"])
    # One that can't be read isn't taken.
    wm.ctl("menukey", "End")
    wm.ctl("menukey", "Return")
    check("not a PNG" in browser(wm)["note"][0][0], "why: %s" %
        browser(wm)["note"])
    # Typing finds; hidden ones only by their dot.
    wm.ctl("type", "HID")
    check(tiles() == [], "hidden: %s" % tiles())
    for _ in "HID":
        wm.ctl("menukey", "BackSpace")
    wm.ctl("type", ".h")
    check(tiles() == [("*", ".hidden.png")], "by its dot: %s" % tiles())
    wm.ctl("menukey", "C-u")
    # A path, then a name no action could carry.
    wm.ctl("type", pics + "/su")
    check(tiles() == [("*", "sub")], "a path: %s" % tiles())
    wm.ctl("menukey", "Return")
    check(browser(wm)["input"][0][0] == "" and tiles() == [("-", ""),
        ("-", odd)], "opened: %s" % tiles())
    wm.ctl("menukey", "End")
    wm.ctl("menukey", "Return")
    check(dialog(wm) is None, "taken")
    def images():
        return [l.split("image=")[1] for l in wallpaper_lines(wm)]
    wait_for("the odd one, on that monitor only", lambda: images() ==
        [pics + "/b.png", pics + "/sub/" + odd])
    wm.ctl("reload")
    check(images()[1].endswith(odd), "kept: %s" % images())
    # Ctrl+Return: the folder, as a slideshow.
    wm.action("ShowWallpaperBrowser " + monitors[0])
    browser(wm)
    wm.ctl("menukey", "C-Return")
    wait_for("the slideshow", lambda: wallpaper_lines(wm)[0].endswith(
        "slideshow=" + pics))
    # A folder that isn't there, and one gone since: the nearest above.
    wm.action("ShowWallpaperBrowser")
    wm.ctl("type", "/no/such/")
    check(browser(wm)["note"] == [["There is no such folder"]], "says so")
    wm.ctl("menukey", "Escape")
    shutil.rmtree(pics)
    wm.action("ShowWallpaperBrowser")
    check(browser(wm)["folder"][0][0] == wm.dir, "the nearest: %s" %
        browser(wm)["folder"])
    wm.ctl("reload")
    check(dialog(wm) is None, "a reload closes it")
    wm.action("ShowWallpaperBrowser NONE-1")
    check(dialog(wm) is None and 'no monitor called "NONE-1"' in wm.log(),
        "an unknown monitor")


@test()
def search_dialog(wm):
    for name in ("alpha", "beta", "gamma"):
        wm.open(name)
    wm.action("ShowSearchDialog")
    title, text, cursor, rows = dialog(wm)
    check(title == "Find a window" and text == "" and
        sorted(r[1] for r in rows) == ["alpha", "beta", "gamma"] and
        rows[0][0] == "*", "every window listed: %s" % (rows,))
    wm.ctl("type", "BET")
    check(dialog(wm)[3] == [("*", "beta")], "capitals ignored: %s" %
        (dialog(wm)[3],))
    wm.ctl("type", "zz")
    check(dialog(wm)[3] == [("!", "No window matches")], "no match")
    keys(wm, "BackSpace", "BackSpace", "Return")
    check(dialog(wm) is None, "Enter closes it")
    wm.expect_focus("beta", "Enter on a window")

    wm.action("ForEach app_id=alpha { Iconify }")
    wm.action("ShowSearchDialog")
    wm.ctl("type", "alp")
    check(dialog(wm)[3] == [("*", "[alpha]")], "iconified in brackets")
    keys(wm, "Return")
    wm.expect_focus("alpha", "an iconified window found")
    wm.expect("alpha", "", "and shown again")

    wm.action("ShowSearchDialog")
    keys(wm, "Escape")
    check(dialog(wm) is None, "Esc closes it")
    wm.action("ShowSearchDialog")
    wm.action("ShowMenu Root")
    check(dialog(wm) is None and menu_rows(wm), "a menu replaces it")
    keys(wm, "Escape")
    wm.action("ShowCmdDialog")
    wm.action("ShowSearchDialog")
    check(dialog(wm)[0] == "Find a window", "one dialog at a time")
    keys(wm, "Escape")


@test()
def command_dialog(wm):
    wm.open("one")
    history = os.path.join(wm.dir, "state", "visiwm", "command-history")
    wm.action("ShowCmdDialog")
    check(dialog(wm)[:3] == ("Run an action or a command", "", 0),
        "it opens empty: %s" % (dialog(wm),))
    wm.ctl("type", "ToggleMaximize")
    keys(wm, "Return")
    check(dialog(wm) is None, "Enter closes it")
    wm.expect("one", "maximized", "an action runs on the focused window")

    wm.action("ShowCmdDialog")
    wm.ctl("type", "Maximize sideways")
    keys(wm, "Return")
    _, text, _, rows = dialog(wm)
    check(text == "Maximize sideways" and len(rows) == 1 and
        rows[0][0] == "!", "a mistake keeps it open and says why: %s" %
        (rows,))
    keys(wm, "Escape")

    ran = os.path.join(wm.dir, "ran")
    wm.action("ShowCmdDialog")
    wm.ctl("type", "touch %s.1; touch %s.2" % (ran, ran))
    keys(wm, "Return")
    wait_for("the command to run", lambda: os.path.exists(ran + ".2"))
    check(os.path.exists(ran + ".1"), "the whole line, ; and all, runs")
    with open(history) as f:
        check(f.read().splitlines() == ["ToggleMaximize",
            "touch %s.1; touch %s.2" % (ran, ran)],
            "the history file: what ran, oldest first, less mistakes")
    check(os.stat(history).st_mode & 0o777 == 0o600, "only yours to read")

    wm.action("ShowCmdDialog")
    wm.ctl("type", "draft")
    keys(wm, "Up")
    check(dialog(wm)[1].startswith("touch "), "Up: the last one")
    keys(wm, "Up", "Up")
    check(dialog(wm)[1] == "ToggleMaximize", "Up again: older; no further")
    keys(wm, "Down", "Down")
    check(dialog(wm)[1:3] == ("draft", 5), "Down: back to what was typed")
    keys(wm, "Left", "Left", "BackSpace")
    check(dialog(wm)[1:3] == ("drft", 2), "editing in the middle")
    keys(wm, "Escape")

    wm.action("ShowCmdDialog")
    wm.ctl("type", "togglemax")
    keys(wm, "Tab")
    check(dialog(wm)[1:] == ("ToggleMaximize ", 15, []),
        "one match: completed: %s" % (dialog(wm),))
    keys(wm, "Escape")
    wm.action("ShowCmdDialog")
    wm.ctl("type", "ToggleS")
    keys(wm, "Tab")
    _, text, _, rows = dialog(wm)
    check(text == "ToggleSh", "as far as the matches agree: %s" % text)
    check([r[1] for r in rows] == ["ToggleShade", "ToggleShowDesktop"] and
        all(r[0] == "-" for r in rows), "the matches listed: %s" % (rows,))
    keys(wm, "Tab")
    check(dialog(wm)[1] == rows[0][1] and dialog(wm)[3][0][0] == "*",
        "Tab again: the first match")
    keys(wm, "Escape")

    os.makedirs(os.path.join(wm.dir, "box", "apricot"))
    open(os.path.join(wm.dir, "box", "apple.txt"), "w").close()
    wm.action("ShowCmdDialog")
    wm.ctl("type", "ls ~/box/ap")
    keys(wm, "Tab")
    check(sorted(r[1] for r in dialog(wm)[3]) ==
        ["~/box/apple.txt", "~/box/apricot/"], "files and folders: %s" %
        (dialog(wm)[3],))
    wm.ctl("type", "r")
    keys(wm, "Tab")
    check(dialog(wm)[1] == "ls ~/box/apricot/", "a folder ends in /: %s" %
        dialog(wm)[1])
    keys(wm, "Escape")


# ---- Reload and exit --------------------------------------------------------

@test()
def reload(wm):
    wm.open("one")
    wm.open("two")
    wm.action("Maximize")
    wm.filled("two")
    before = wm.windows()
    wm.ctl("reload")
    check(wm.windows() == before, "a reload with no changes moved something")
    wm.write_config('Rules { "app_id=one" { ApplyOn = "Reload" '
        'Layer = "Above" } }')
    wm.ctl("reload")
    wm.expect("one", "above", "a reload with a new rule")


@test()
def reload_modifier(wm):
    """A reload took VisiWM's own WAYLAND_DISPLAY to mean it was nested."""
    wm.ctl("reload")
    mods = re.findall(r"Mod is (.*)", wm.log())
    check(mods == ["Super (Modifier)"] * 2, "Mod was %s" % mods)


GOOD = 'Rules { "app_id=two" { Layer = "Above" } }'


def reload_rejected(wm):
    before = wm.windows()
    out = wm.ctl("reload", fails=True)
    check("nothing changed" in out, "unexpected reply: " + out)
    check(wm.windows() == before, "the failed reload changed a window")
    wm.open("two")
    wm.expect("two", "above", "opened with the old settings")
    wm.write_config("")
    wm.ctl("reload")


@test(GOOD)
def reload_broken_settings(wm):
    wm.open("one")
    # One mistake throws out the whole file, its good parts too.
    wm.write_config('Rules { "app_id=two" { Layer = "Below" } }\n'
        'General { NoSuchKey = "1" }\nKeys {')
    reload_rejected(wm)


@test(GOOD)
def reload_broken_theme(wm):
    wm.open("one")
    theme = wm.dir + "/config/visiwm/themes/broken"
    os.makedirs(theme)
    with open(theme + "/theme.conf", "w") as f:
        f.write('Titlebar { Height = "tall"\n')
    wm.write_config('General { Theme = "broken" }\n'
        'Rules { "app_id=two" { Layer = "Below" } }')
    reload_rejected(wm)


@test()
def exit_action(wm):
    one = wm.open("one")
    wm.open("two").send("popup 100 100")
    wm.open("three").send("min")
    one.send("unmap")
    wm.action("Exit")
    wm.finish(stop=False)


# ---- Bugs from section A of docs/fix-list.md --------------------------------

@test()
def reload_hidden(wm):
    """A1: a reload while a window is hidden freed the theme it still used."""
    one = wm.open("one")
    one.send("unmap")
    wm.ctl("reload")
    one.send("map")
    wait_for("one to come back", lambda: "one" in wm.windows())


@test()
def reload_opening(wm):
    """A1: the same, for a window that hasn't opened yet."""
    one = wm.client("one")
    one.send("unmap")  # the first commit, with nothing drawn
    wm.ctl("reload")
    one.send("draw")
    wait_for("one to open", lambda: "one" in wm.windows())


@test()
def next_window(wm):
    """A2: nothing brought back a window minimized from its own button."""
    wm.open("one")
    two = wm.open("two")
    two.send("min")
    wm.expect_focus("one", "two minimized")
    wm.action("NextWindow")
    wm.expect("two", "", "NextWindow")
    wm.expect_focus("two", "NextWindow")
    two.send("min")
    wm.action("PreviousWindow")
    wm.expect("two", "", "PreviousWindow")
    wm.expect_focus("two", "PreviousWindow")


def last_popup(wm, client, before):
    """Wait for a new popup position, and return its box on the screen."""
    def places():
        return [l for l in client.lines() if l.startswith("popup at")]
    wait_for("the popup", lambda: len(places()) > before)
    x, y, w, h = map(int, re.findall(r"-?\d+", places()[-1]))
    parent = wm.windows()[client.name]
    return parent.x + x, parent.y + y, w, h


def expect_on_screen(box, when):
    x, y, w, h = box
    check(x >= 0 and y >= 0 and x + w <= SCREEN[0] and y + h <= SCREEN[1],
        "%s: the menu is off the screen: %s" % (when, box))


@test()
def popup_edge(wm):
    """A5: menus near the right or bottom edge opened off the screen."""
    one = wm.open("one")
    one.send("max")
    w = wm.filled("one")
    one.send("popup %d %d" % (w.w - 40, w.h - 40))
    expect_on_screen(last_popup(wm, one, 0), "in the corner")


@test()
def popup_moved(wm):
    """A5: the same, when the app moves a menu that is already open."""
    one = wm.open("one")
    one.send("max")
    w = wm.filled("one")
    one.send("popup 100 100")
    box = last_popup(wm, one, 0)
    check(box == (w.x + 101, w.y + 101, 200, 150),
        "a menu with room to spare was moved: %s" % (box,))
    one.send("repos %d %d" % (w.w - 40, w.h - 40))
    expect_on_screen(last_popup(wm, one, 1), "moved to the corner")


@test()
def surface_reused(wm):
    """An app may destroy its window, or its popup, and make another on the
    same surface. wlroots 0.19 aborts on a listener left on the old one, and
    on a configure sent before the first commit."""
    one = wm.open("one")
    wm.open("two")
    old = wm.windows()["one"].id
    for hide_first in 1, 0, 1, 0:
        one.send("rewin %d" % hide_first)
        wait_for("the new window", lambda: "one" in wm.windows() and
            wm.windows()["one"].id != old)
        old = wm.windows()["one"].id
        wm.expect_focus("one", "it opened again")
    one.send("popup 100 100")
    last_popup(wm, one, 0)
    n = 1
    for _ in range(3):
        one.send("repop 50 50")
        last_popup(wm, one, n)
        n = len([l for l in one.lines() if l.startswith("popup at")])
    wm.action("Maximize")
    wm.filled("one")


@test()
def unmapped_window(wm):
    """Nothing may be sent to a window that is hidden by its app: wlroots
    0.19 aborts on it."""
    one = wm.open("one")
    two = wm.open("two")
    two.send("unmap")
    wait_for("two to hide", lambda: "two" not in wm.windows())
    for what in "max", "full", "min":
        two.send(what)
    wm.action("Reconfigure")
    one.send("max")
    wm.filled("one")
    two.send("map")
    wait_for("two to come back", lambda: "two" in wm.windows())


@test()
def failed_start(wm):
    """With no place for its socket VisiWM gives up cleanly. wlroots 0.19
    aborts if a listener is left when the backend goes."""
    env = dict(wm.env, XDG_RUNTIME_DIR=wm.dir + "/nowhere")
    r = subprocess.run([wm.build + "/visiwm", "-c", wm.config], env=env,
        stdin=subprocess.DEVNULL, capture_output=True, text=True,
        timeout=TIMEOUT)
    check(r.returncode == 1, "status %d: %s" % (r.returncode,
        r.stderr[-800:]))
    check("failed to create a Wayland socket" in r.stderr, r.stderr[-800:])


# "quiet" joins without focus; "other" is meant to join a tagged frame.
RULES = '''Rules {
  "app_id=host"  { Group = "g" }
  "app_id=quiet" { Group = "g" Focus = "no"
                   CfgDeny = "Maximize" DisallowedActions = "Close" }
  "app_id=loud"  { Group = "g" }
  "app_id=other" { CfgDeny = "Maximize" DisallowedActions = "Close" }
}'''


def expect_own_rules(wm, client):
    client.send("max")
    check("maximized" not in wm.windows()[client.name].states,
        client.name + " maximized itself, against CfgDeny")
    wm.action("ForEach title=%s { Close }" % client.name)
    client.send()
    check(client.name in wm.windows(),
        client.name + " was closed, against DisallowedActions")


@test(RULES)
def tab_without_focus(wm):
    """A6: a tab that joined without focus was still the one shown."""
    wm.open("host")
    wm.open("quiet")
    wm.expect("host", "tabbed", "quiet joined")
    wm.expect("quiet", "tabbed hiddentab", "quiet joined")
    wm.expect_focus("host", "quiet joined")
    wm.open("loud")
    wm.expect("loud", "tabbed", "loud joined")
    wm.expect_focus("loud", "loud joined")


@test(RULES)
def tab_rules(wm):
    """A6: a window that joined a Group skipped most of its own rules."""
    wm.open("host")
    expect_own_rules(wm, wm.open("quiet"))


@test(RULES)
def tagged_rules(wm):
    """A6: a window that joined a tagged frame skipped all of its rules."""
    wm.open("host")
    wm.action("ToggleTagged")
    other = wm.open("other")
    wm.expect("other", "tabbed tagged", "other opened")
    expect_own_rules(wm, other)


@test()
def fullscreen_focus(wm):
    """Focusing a fullscreen window under another one crashed."""
    wm.open("game").send("full")
    wm.open("other")
    wm.action("ForEach title=game { Focus; Raise }")
    wm.expect_focus("game", "focusing it")
    wm.expect("game", "fullscreen", "focusing it")


@test(RULES)
def detach_focus(wm):
    """A tab keeps focus as it moves. The bug this once had needs a keyboard,
    so only tabs-detach.sh reproduces it."""
    wm.open("host")
    wm.open("loud")
    wm.open("third")
    wm.action("ForEach title=loud { Focus; Raise }")
    wm.action("Detach")
    wm.expect("loud", "", "Detach")
    wm.expect_focus("loud", "Detach")
    wm.action("AttachClientInNextFrame")
    wm.expect("loud", "tabbed", "AttachClientInNextFrame")
    wm.expect_focus("loud", "AttachClientInNextFrame")


# ---- Workspaces -------------------------------------------------------------

@test('Workspaces { Count = "4" Rows = "2" Names = "Web" }\n'
    'Rules { "app_id=late" { Workspace = "4" } }')
def workspaces(wm):
    check(wm.ctl("workspaces").splitlines()[1:3] ==
        ["1\tshown\tWeb", "2\t-\tWorkspace 2"], "the workspace list")
    wm.open("one")
    wm.open("two")
    wm.action("SendToDesktop 2")
    wm.expect("two", "workspace=2", "SendToDesktop 2")
    wm.expect_focus("one", "SendToDesktop 2")
    wm.action("ToggleOmnipresent")
    wm.action("GoToDesktop right")
    wm.expect("one", "omnipresent", "GoToDesktop right")
    wm.expect("two", "", "GoToDesktop right")
    wm.expect_focus("one", "GoToDesktop right: sticky keeps focus")
    wm.action("ForEach title=two { Focus }")
    wm.expect_focus("two", "focusing two")
    wm.action("GoToDesktop down")  # the grid: 1 2 / 3 4
    wm.expect("two", "workspace=2", "GoToDesktop down")
    wm.expect_focus("one", "GoToDesktop down")
    wm.open("late")
    wm.expect("late", "", "a rule's Workspace 4")
    wm.expect_focus("late", "a rule's Workspace 4")
    wm.action("TakeToDesktop 1")
    wm.expect("late", "", "TakeToDesktop 1")
    wm.expect_focus("late", "TakeToDesktop 1")
    wm.action("ForEach title=two { Focus }")
    wm.expect("late", "workspace=1", "focusing a window elsewhere")
    wm.expect_focus("two", "focusing a window elsewhere")
    wm.write_config('Workspaces { Count = "1" }')
    wm.ctl("reload")
    wm.expect("late", "", "a reload with one workspace")
    wm.expect("two", "", "a reload with one workspace")


@test('Workspaces { Count = "3" Names = "Web" PopupTime = "2000" }')
def workspace_popup(wm):
    check(wm.ctl("popups") == "ok\n", "no popup at the start")
    wm.action("GoToDesktop 2")
    check(wm.ctl("popups").splitlines()[1:] ==
        ["workspace\ttitle\tWorkspace 2", "workspace\tcells\t3\t2"],
        "the popup after GoToDesktop 2")
    wm.action("GoToDesktop 1")
    check("workspace\ttitle\tWeb" in wm.ctl("popups"), "the popup follows")
    wait_for("the workspace popup to go",
        lambda: wm.ctl("popups") == "ok\n")
    # From visiwm-ctl no modifier is held, so the cycle ends at once
    # and its list never shows.
    wm.open("one")
    wm.open("two")
    wm.action("NextWindow")
    wm.expect_focus("one", "NextWindow")
    check("cycle" not in wm.ctl("popups"), "no list without a modifier")
    wm.write_config('Workspaces { PopupTime = "0" }')
    wm.ctl("reload")
    wm.action("GoToDesktop 2")
    check(wm.ctl("popups") == "ok\n", "PopupTime 0: no popup")


@test('Workspaces { Count = "2" PopupTime = "0" }')
def add_remove_desktop(wm):
    def names():
        return [l.split("\t")[1] for l in
            wm.ctl("workspaces").splitlines()[1:]]
    wm.open("one")
    wm.action("AddDesktop")
    check(names() == ["shown", "-", "-"], "AddDesktop: a third, at the end")
    wm.action("AddDesktop current")
    check(names() == ["shown", "-", "-", "-"], "AddDesktop current")
    wm.expect("one", "workspace=2", "AddDesktop current moves it along")
    check(wm.focused() == [], "AddDesktop current: nothing here to focus")
    wm.action("RemoveDesktop current")
    wm.expect("one", "", "RemoveDesktop current")
    wm.expect_focus("one", "RemoveDesktop current")
    wm.action("SendToDesktop 3")
    wm.action("RemoveDesktop")
    wm.expect("one", "workspace=2", "RemoveDesktop: its windows go back one")
    for _ in range(3):
        wm.action("RemoveDesktop")
    check(names() == ["shown"], "never fewer than one")
    wm.expect("one", "", "on the last one left")
    wm.ctl("action", "AddDesktop middle", fails=True)


@test()
def show_desktop(wm):
    wm.open("one")
    wm.open("two")
    wm.action("ToggleShowDesktop")
    check(wm.focused() == [], "ToggleShowDesktop hides and unfocuses")
    wm.action("ToggleShowDesktop")
    wm.expect_focus("two", "ToggleShowDesktop again")
    wm.action("ToggleShowDesktop")
    wm.open("three")
    wm.expect_focus("three", "a new window ends it")
    wm.action("ForEach title=one { Focus }")
    wm.expect_focus("one", "and the others are back")


# ---- Layer-shell ------------------------------------------------------------

def layers(wm):
    return [l.split("\t") for l in wm.ctl("layers").splitlines()[1:]]


@test()
def layer_panel(wm):
    bar = wm.client("bar")
    bar.send("panel 30 0")
    wait_for("the panel to map", lambda: layers(wm) ==
        [["panel", "top", "%dx30+0+0" % SCREEN[0], "mapped", "-"]])
    one = wm.open("one")
    check(wm.windows()["one"].y >= 30, "a new window opens below the panel")
    wm.action("Maximize")
    wait_for("one to fill the space under the panel", lambda:
        wm.windows()["one"].y >= 30 and
        wm.windows()["one"].y + wm.windows()["one"].h > SCREEN[1] - 60)
    wm.action("ToggleFullscreen")
    wait_for("fullscreen to cover the panel", lambda:
        wm.windows()["one"].y == 0 and wm.windows()["one"].h == SCREEN[1])
    wm.action("ToggleFullscreen")
    wait_for("one to go back under the panel", lambda:
        wm.windows()["one"].y >= 30 and wm.windows()["one"].h < SCREEN[1])
    under = wm.windows()["one"].y
    bar.send("lpopup 10 10")
    wait_for("the panel's popup", lambda: any(l.startswith("popup at")
        for l in bar.lines()))
    bar.send("unmenu", "unpanel")
    wait_for("the panel to go", lambda: layers(wm) == [])
    wait_for("one to take the space back", lambda:
        wm.windows()["one"].y == under - 30)
    wm.expect_focus("one", "after the panel")


@test()
def layer_keyboard(wm):
    wm.open("one")
    bar = wm.client("bar")
    bar.send("panel 0 1")
    wait_for("an exclusive panel to take the keyboard", lambda:
        layers(wm) and layers(wm)[0][4] == "keyboard")
    wm.action("ForEach title=one { Focus }")
    check(layers(wm)[0][4] == "keyboard", "a window can't take it back")
    bar.send("unpanel")
    wait_for("the panel to go", lambda: layers(wm) == [])
    wm.expect_focus("one", "the keyboard goes back")
    bar.send("panel 30 2")
    wait_for("an on-demand panel", lambda: len(layers(wm)) == 1)
    check(layers(wm)[0][4] == "-", "on demand: no keyboard until clicked")


@test()
def layer_submenu(wm):
    """G9: a panel's submenu opened off the screen."""
    bar = wm.client("bar")
    bar.send("panel 30 0")
    wait_for("the panel to map", lambda: layers(wm) and
        layers(wm)[0][3] == "mapped")
    def place(n):
        """The nth popup's box, relative to what it opened from."""
        def places():
            return [l for l in bar.lines() if l.startswith("popup at")]
        wait_for("popup %d" % n, lambda: len(places()) >= n)
        return list(map(int, re.findall(r"-?\d+", places()[n - 1])))
    # The panel is at 0,0, so a menu's place on it is its place on screen.
    bar.send("lpopup %d 10" % (SCREEN[0] - 300))
    menu = place(1)
    check(menu[0] == SCREEN[0] - 299, "the menu was moved: %s" % menu)
    bar.send("sub 190 %d" % (SCREEN[1] - 60))
    sub = place(2)
    expect_on_screen((menu[0] + sub[0], menu[1] + sub[1], sub[2], sub[3]),
        "a submenu in the corner")


@test()
def layer_menu_moved(wm):
    """G14: a panel could move its open menu off the screen."""
    bar = wm.client("bar")
    bar.send("panel 30 0")
    wait_for("the panel to map", lambda: layers(wm) and
        layers(wm)[0][3] == "mapped")
    def places():
        """Each place the menu was given. The panel is at 0,0, so it is
        also the menu's place on screen."""
        return [list(map(int, re.findall(r"-?\d+", l)))
            for l in bar.lines() if l.startswith("popup at")]
    bar.send("lpopup 10 10")
    wait_for("the menu", lambda: places())
    first = places()[-1]
    # More than once: the first move must not be the last one kept.
    for x, y in ((SCREEN[0] - 20, 10), (10, SCREEN[1] - 20)):
        count = len(places())
        bar.send("repos %d %d" % (x, y))
        wait_for("the menu to move", lambda: len(places()) > count)
        check(places()[-1] != first, "moved: %s" % places()[-1])
        expect_on_screen(places()[-1], "moved to %d,%d" % (x, y))
    # The panel goes with its menu still open.
    bar.send("unpanel")
    wait_for("the panel to go", lambda: layers(wm) == [])
    wm.ctl("layers")


@test()
def layer_keyboard_next(wm):
    """G10: an exclusive panel gets the keyboard back when another closes."""
    def keyboard():
        return [l[0] for l in layers(wm) if l[4] == "keyboard"], \
            len(layers(wm))
    wm.open("one")
    first = wm.client("first")
    first.send("panel 0 1")
    wait_for("the first panel", lambda: keyboard() == (["panel"], 1))
    second = wm.client("second")
    second.send("panel 0 1")
    wait_for("the second panel", lambda: len(layers(wm)) == 2 and
        layers(wm)[1][4] == "keyboard")
    second.send("unpanel")
    wait_for("the second panel to go", lambda: len(layers(wm)) == 1)
    check(keyboard() == (["panel"], 1), "the first panel didn't get it back")
    check(session_state(wm)["keyboard"] == "panel", "ctl session disagrees")
    # The same when the other one's program ends, and from the lower panel.
    third = wm.client("third")
    third.send("panel 0 1")
    wait_for("the third panel", lambda: len(layers(wm)) == 2 and
        layers(wm)[1][4] == "keyboard")
    third.quit()
    wait_for("the third panel to go", lambda: len(layers(wm)) == 1)
    check(keyboard() == (["panel"], 1), "nor after the other quit")
    first.send("unpanel")
    wait_for("the last panel to go", lambda: layers(wm) == [])
    check(session_state(wm)["keyboard"] != "panel", "a panel still has it")
    wm.expect_focus("one", "after the last panel")


@test()
def ctl_help(wm):
    """G12: help names every request."""
    lines = wm.ctl("help").splitlines()[1:]
    names = [l.split()[0] for l in lines]
    for name in ("action", "windows", "workspaces", "session", "layers",
            "popups", "menukey", "type", "monitors", "wallpapers", "glass", "watch",
            "theme", "reload", "help"):
        check(name in names, "help leaves out " + name)
    for name in names:
        if name not in ("action", "menukey", "type", "watch", "reload"):
            wm.ctl(name)  # fails if it is unknown


def ctl_connect(wm):
    sock = socket.socket(socket.AF_UNIX)
    sock.settimeout(TIMEOUT)
    path = os.path.join(wm.dir, wm.find_socket())
    deadline = time.monotonic() + TIMEOUT
    while True:
        try:
            sock.connect(path)
            break
        except BlockingIOError:  # its queue is full for now
            check(time.monotonic() < deadline, "the socket's queue stays full")
            time.sleep(0.01)
    return sock


def ctl_rest(sock):
    """All that comes until the connection closes."""
    got = b""
    try:
        while True:
            data = sock.recv(65536)
            if not data:
                break
            got += data
    except ConnectionResetError:
        pass  # closed with some of what we sent unread
    sock.close()
    return got


@test('Workspaces { Count = "2" }')
def ctl_hostile_requests(wm):
    """A request runs only if it arrives whole: one that is too long, cut
    off or holds a NUL is refused, not run up to there."""
    def send(data, end=False):
        sock = ctl_connect(wm)
        try:
            sock.sendall(data)
            if end:
                sock.shutdown(socket.SHUT_WR)
        except (BrokenPipeError, ConnectionResetError):
            pass  # refused before it was all sent
        return ctl_rest(sock)
    def shown():
        return [l.split("\t")[0] for l in
            wm.ctl("workspaces").splitlines()[1:] if "\tshown" in l]
    goto = b"action GoToDesktop 2"
    check(b"too long" in send(goto + b" " * 5000 + b"\n"), "too long")
    check(b"too long" in send(b"x" * 200000), "far too long")
    check(b"no newline" in send(goto, end=True), "cut off")
    check(b"NUL" in send(goto + b"\0\n"), "with a NUL")
    check(send(b"", end=True) == b"", "nothing at all")
    check(send(b"\n").startswith(b"error: "), "an empty line")
    check(shown() == ["1"], "a refused request ran")
    # In pieces, or as long as may be, it is as good as any.
    sock = ctl_connect(wm)
    for c in goto + b"\n":
        sock.sendall(bytes([c]))
    check(ctl_rest(sock) == b"ok\n", "sent a byte at a time")
    check(shown() == ["2"], "the whole request didn't run")
    check(send(b"help" + b" " * 4091 + b"\n").startswith(b"ok\n"),
        "the longest request")
    # Gone without waiting for the answer.
    for _ in range(50):
        sock = ctl_connect(wm)
        sock.sendall(b"windows\n")
        sock.close()
    wm.ctl("help")


@test()
def ctl_too_many(wm):
    """Silent connections are limited in number, and closed after a while;
    one that watches stays."""
    watcher = ctl_connect(wm)
    watcher.sendall(b"watch\n")
    check(watcher.recv(64) == b"ok\n", "watch")
    silent = []
    refused = b""
    while not refused and len(silent) < 100:
        sock = ctl_connect(wm)
        sock.settimeout(0.05)
        try:
            refused = sock.recv(256)
            sock.close()
        except socket.timeout:
            sock.sendall(b"hel")  # never the rest
            silent.append(sock)
    check(refused == b"error: too many connections\n",
        "%d silent connections, then %r" % (len(silent), refused))
    for sock in silent:
        sock.settimeout(TIMEOUT)
        check(ctl_rest(sock) == b"", "a silent connection got an answer")
    wm.ctl("reload")
    got = b""
    while b"reload\n" not in got:
        data = watcher.recv(256)
        check(data, "the watcher was dropped")
        got += data
    watcher.close()


@test()
def ctl_finds_socket(wm):
    """With nothing to say which one, visiwm-ctl finds the only VisiWM."""
    env = {k: v for k, v in wm.env.items()
        if k not in ("WAYLAND_DISPLAY", "VISIWM_SOCK")}
    env["XDG_RUNTIME_DIR"] = wm.dir

    def ask():
        return subprocess.run([wm.build + "/visiwm-ctl", "help"], env=env,
            capture_output=True, text=True, timeout=TIMEOUT)
    r = ask()
    check(r.returncode == 0 and "reload" in r.stdout, "%r" % (r,))
    other = os.path.join(wm.dir, "visiwm.other.sock")
    open(other, "w").close()
    r = ask()
    os.unlink(other)
    check(r.returncode == 2 and "several" in r.stderr, "%r" % (r,))


@test('Workspaces { Count = "2" }')
def watch(wm):
    sock = socket.socket(socket.AF_UNIX)
    sock.connect(os.path.join(wm.dir, "visiwm.%s.sock" %
        wm.env["WAYLAND_DISPLAY"]))
    sock.settimeout(TIMEOUT)
    sock.sendall(b"watch\n")
    check(sock.recv(64) == b"ok\n", "watch answers ok and stays open")
    wm.action("GoToDesktop 2")
    check(sock.recv(64).startswith(b"changed\n"), "a switch says changed")
    wm.ctl("reload")
    got = b""
    while b"reload\n" not in got:
        got += sock.recv(64)
    sock.close()
    wm.ctl("help")  # still answers after the watcher has gone


class Program:
    """Something run alongside VisiWM that must exit with it."""
    def __init__(self, wm, name, args, stdin=subprocess.DEVNULL):
        self.name = name
        self.log = open(os.path.join(wm.dir, name + ".log"), "wb")
        self.proc = subprocess.Popen(args, env=wm.env,
            stdin=stdin, stdout=self.log, stderr=self.log)

    def lines(self):
        with open(self.log.name, errors="replace") as f:
            return f.read().splitlines()


def start_bar(wm):
    bar = Program(wm, "bar", [wm.build + "/visiwm-bar"])
    wm.clients.append(bar)
    return bar


def bar_layer(wm):
    found = [l for l in layers(wm) if l[0] == "visiwm-bar"]
    if not found or found[0][3] != "mapped":
        return None
    w, h, x, y = map(int, re.fullmatch(r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)",
        found[0][2]).groups())
    return (w, h, x, y)


def write_bar_conf(wm, text):
    os.makedirs(wm.dir + "/config/visiwm", exist_ok=True)
    with open(wm.dir + "/config/visiwm/bar.conf", "w") as f:
        f.write(text)


@test()
def systembar(wm):
    check(wm.ctl("theme").startswith("ok\n"), "theme answers")
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    check(w == SCREEN[0] and 16 <= h <= 80 and y == SCREEN[1] - h,
        "the bar runs along the bottom: %dx%d+%d+%d" % (w, h, x, y))
    wm.open("one")
    wm.action("Maximize")
    wait_for("one to stop at the bar", lambda:
        wm.windows()["one"].y + wm.windows()["one"].h <= SCREEN[1] - h and
        wm.windows()["one"].y + wm.windows()["one"].h > SCREEN[1] - h - 60)
    # A reload reads bar.conf again.
    write_bar_conf(wm, 'Bar { Position = "Top"  Reserve = "no" }\n')
    wm.ctl("reload")
    wait_for("the bar to move to the top", lambda:
        (bar_layer(wm) or (0, 0, 0, -1))[3] == 0)
    wait_for("one to take the space back", lambda:
        wm.windows()["one"].y + wm.windows()["one"].h > SCREEN[1] - 30)
    wm.action("AddDesktop")
    wm.action("GoToDesktop 2")
    wm.open("two")
    check(bar_layer(wm) is not None, "the bar lives through it all")
    write_bar_conf(wm, 'Bar { Enabled = "no" }\n')
    wm.ctl("reload")
    bar = wm.clients[0]
    check(bar.proc.wait(TIMEOUT) == 0, "turned off, the bar exits")
    wait_for("the bar to go", lambda: bar_layer(wm) is None)
    with open(os.path.join(wm.dir, "bar.log"), errors="replace") as f:
        log = f.read()
    check(log == "", "the bar had nothing to complain of: " + log)
    write_bar_conf(wm, "")
    start_bar(wm)
    wait_for("the bar to map again", lambda: bar_layer(wm))
    # finish() checks that it exits with VisiWM.


def start_menu_layers(wm):
    """The start menu's own panel, and the see-through one under it."""
    found = {l[0]: l for l in layers(wm) if l[3] == "mapped"}
    return (found.get("visiwm-start-menu"),
        found.get("visiwm-start-shield"))


@test()
def start_menu(wm):
    # Without a systembar the action opens the root menu instead.
    wm.action("ShowStartMenu")
    keys(wm, "Escape")
    wm.open("one")
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    wm.action("ShowStartMenu")
    menu, shield = wait_for("the start menu", lambda:
        all(start_menu_layers(wm)) and start_menu_layers(wm))
    mw, mh, mx, my = map(int, re.fullmatch(
        r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)", menu[2]).groups())
    check(my + mh == y, "it stands on the bar: %s, bar at %d" % (menu[2], y))
    check(shield[2] == "%dx%d+0+0" % SCREEN, "the shield covers the monitor, "
        "the bar too: " + shield[2])
    check(menu[4] == "keyboard", "it has the keyboard")
    wm.action("ShowStartMenu")
    wait_for("it to close", lambda: start_menu_layers(wm) == (None, None))
    wm.expect_focus("one", "the keyboard back at the window")
    # A reload closes it, and it opens at the bar's new edge.
    wm.action("ShowStartMenu")
    wait_for("it again", lambda: start_menu_layers(wm)[0])
    write_bar_conf(wm, 'Bar { Position = "Top" }\n')
    wm.ctl("reload")
    wait_for("the reload to close it", lambda:
        start_menu_layers(wm) == (None, None) and
        (bar_layer(wm) or (0, 0, 0, -1))[3] == 0)
    wm.action("ShowStartMenu")
    menu = wait_for("it at the top", lambda: start_menu_layers(wm)[0])
    check(menu[2].endswith("+%d" % h), "it hangs from the bar: " + menu[2])
    # Another menu takes its place.
    wm.action("ShowMenu Root")
    wait_for("the root menu to close it", lambda:
        start_menu_layers(wm) == (None, None))
    keys(wm, "Escape")
    wm.action("ShowStartMenu")
    wait_for("it once more", lambda: start_menu_layers(wm)[0])
    # finish() checks that the bar exits with VisiWM, menu open.


@test()
def bar_panel(wm):
    """The systembar's settings open, close, and win over bar.conf."""
    def shown(name):
        return [l for l in layers(wm) if l[0] == name and l[3] == "mapped"]
    start_bar(wm)
    wait_for("the bar to map", lambda: bar_layer(wm))
    wm.action("ShowBarPanel")
    panel = wait_for("the panel", lambda: shown("visiwm-bar-panel"))[0]
    check(panel[4] == "keyboard", "it has the keyboard")
    wm.action("ShowStartMenu")
    wait_for("the start menu in its place", lambda: shown("visiwm-start-menu")
        and not shown("visiwm-bar-panel"))
    wm.action("ShowBarPanel")
    wait_for("the panel again", lambda: shown("visiwm-bar-panel") and
        not shown("visiwm-start-menu"))
    wm.action("ShowBarPanel")
    wait_for("it to close", lambda: not shown("visiwm-bar-panel"))
    # Nothing on the bar, or nonsense, still leaves a bar.
    folder = os.path.join(wm.dir, "config", "visiwm")
    os.makedirs(folder, exist_ok=True)
    for items in ("", "Spacer Spacer Clock Spacer", "Nonsense " * 40):
        with open(folder + "/bar-choices.conf", "w") as f:
            f.write('Bar { Items = "%s" }\n' % items)
        wm.ctl("reload")
        wm.action("ShowBarPanel")
        wait_for("the panel with \"%s\"" % items[:20], lambda:
            shown("visiwm-bar-panel") and bar_layer(wm))
        wm.action("ShowBarPanel")
        wait_for("it to close", lambda: not shown("visiwm-bar-panel"))


@test()
def bar_window_buttons(wm):
    """Icons on the window buttons, for apps known and unknown."""
    start_bar(wm)
    before = wait_for("the bar to map", lambda: bar_layer(wm))
    wm.open("one")
    for look in ("Icons", "Both", "Text"):
        write_bar_conf(wm, 'Bar { WindowButtons = "%s" }\n' % look)
        wm.ctl("reload")
        wm.open("with " + look)
        wait_for("the bar with " + look, lambda: bar_layer(wm) == before)
    write_bar_conf(wm, 'Bar { WindowButtons = "Nonsense" }\n')
    wm.ctl("reload")
    def log():
        with open(os.path.join(wm.dir, "bar.log"), errors="replace") as f:
            return f.read()
    wait_for("a word about the nonsense", lambda: "Nonsense" in log())
    check(len(log().splitlines()) == 1, "and about nothing else: " + log())
    check(wm.clients[0].proc.poll() is None, "the bar lives through it all")


@test()
def bar_shortcuts(wm):
    """Apps on the bar: their menu, and what it does. shortcuts.sh does the
    rest, with a pointer."""
    folder = wm.dir + "/data/applications"
    os.makedirs(folder)
    ids = ["one.desktop", "gone.desktop", "o'dd $(x) _;.desktop"]
    for id in ids[::2]:
        with open(os.path.join(folder, id), "w") as f:
            f.write("[Desktop Entry]\nType=Application\nName=App %s\n"
                "Exec=touch %s/ran\n" % (id[:3], wm.dir))
    wm.env.update(XDG_DATA_HOME=wm.dir + "/data",
        XDG_DATA_DIRS=wm.dir + "/none")
    kept = wm.dir + "/config/visiwm/bar-shortcuts"
    write_bar_conf(wm, "")
    with open(kept, "w") as f:
        f.write("\n".join(ids) + "\n")
    start_bar(wm)
    before = wait_for("the bar to map", lambda: bar_layer(wm))
    bar = wm.build + "/visiwm-bar"
    odd = urllib.parse.quote(ids[2], safe="")

    env = dict(wm.env)
    out = subprocess.run([bar, "--shortcut-menu", odd], env=env,
        capture_output=True, text=True).stdout
    check("App o'd" in out and "Move _left" in out and
        "Move _right" not in out, "the menu of the last: " + out)
    check("$(x)" not in out, "its id is never as it is in a command: " + out)
    out = subprocess.run([bar, "--shortcut-menu", "one.desktop"], env=env,
        capture_output=True, text=True).stdout
    check("Move _left" not in out and "Move _right" in out,
        "the menu of the first: " + out)
    for bad in ("none.desktop", "%", "%00"):
        done = subprocess.run([bar, "--shortcut-do", "remove", bad], env=env)
        check(done.returncode == 1, "no such shortcut: " + bad)

    def lines():
        with open(kept) as f:
            return f.read().splitlines()

    def do(what):
        subprocess.run([bar, "--shortcut-do", what, odd], env=env, check=True)
    do("open")
    wait_for("it to run", lambda: os.path.exists(wm.dir + "/ran"))
    do("left")
    check(lines() == [ids[2], ids[0], ids[1]],
        "moved past the one that isn't installed: %s" % lines())
    do("remove")
    check(lines() == ids[:2], "taken off, the others kept: %s" % lines())
    time.sleep(0.3)
    check(bar_layer(wm) == before, "the bar lives through it all")
    with open(os.path.join(wm.dir, "bar.log"), errors="replace") as f:
        check(f.read() == "", "with nothing to say")


@test()
def calendar(wm):
    """The calendar opens over the clock, and makes way for the others."""
    def shown(name):
        return [l for l in layers(wm) if l[0] == name and l[3] == "mapped"]
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    wm.action("ShowCalendar")
    box = wait_for("the calendar", lambda: shown("visiwm-calendar"))[0]
    check(box[4] == "keyboard", "it has the keyboard")
    cw, ch, cx, cy = map(int, re.fullmatch(
        r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)", box[2]).groups())
    check(cy + ch == y and SCREEN[0] - 40 < cx + cw <= SCREEN[0],
        "it stands on the bar, at the clock's end: " + box[2])
    wm.action("ShowStartMenu")
    wait_for("the start menu in its place", lambda:
        shown("visiwm-start-menu") and not shown("visiwm-calendar"))
    wm.action("ShowCalendar")
    wait_for("the calendar again", lambda: shown("visiwm-calendar") and
        not shown("visiwm-start-menu"))
    wm.action("ShowCalendar")
    wait_for("it to close", lambda: not shown("visiwm-calendar"))
    # With no clock on the bar it still opens, in the middle.
    write_bar_conf(wm, 'Bar { Items = "Tasks" }\n'
        'Calendar { Time = ""  Date = ""  FirstDay = "Monday"\n'
        '    WeekNumbers = "yes" }\n')
    wm.ctl("reload")
    wm.action("ShowCalendar")
    box = wait_for("it with no clock", lambda: shown("visiwm-calendar"))[0]
    check(int(box[2].split("+")[1]) < cx, "in the middle: " + box[2])


@test()
def status_panels(wm):
    """The volume, network and battery panels open, one at a time, and their
    menus say what there is. status.sh does the rest, with a pointer."""
    here = os.path.dirname(os.path.abspath(__file__))
    power = os.path.join(wm.dir, "power", "BAT0")
    for folder in (power, wm.dir + "/sound", wm.dir + "/bin"):
        os.makedirs(folder)
    for name, value in (("type", "Battery"), ("capacity", "80"),
            ("status", "Charging"), ("energy_full", "50000000"),
            ("power_now", "10000000")):
        with open(os.path.join(power, name), "w") as f:
            f.write(value + "\n")
    os.symlink(here + "/fake-pactl", wm.dir + "/bin/pactl")
    wm.env.update(FAKE_PACTL=wm.dir + "/sound",
        PATH=wm.dir + "/bin:" + wm.env.get("PATH", "/usr/bin:/bin"),
        VISIWM_POWER_SUPPLY=os.path.dirname(power),
        # No NetworkManager: never the computer's own.
        DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + wm.dir + "/no-such-bus")

    def shown(name):
        return [l for l in layers(wm) if l[0] == name and l[3] == "mapped"]

    def menu(kind):
        return subprocess.run([wm.build + "/visiwm-bar", "--status-menu",
            kind], env=wm.env, capture_output=True, text=True,
            timeout=TIMEOUT).stdout
    write_bar_conf(wm, 'Bar { BatterySettings = "Execute true" }\n')
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    for action in ("ShowVolume", "ShowNetwork", "ShowBattery"):
        wm.action(action)
        box = wait_for(action, lambda: shown("visiwm-status"))[0]
        check(box[4] == "keyboard", "it has the keyboard")

        def on_bar():
            bw, bh, bx, by = map(int, re.fullmatch(
                r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)",
                shown("visiwm-status")[0][2]).groups())
            return by + bh == y and bx + bw <= SCREEN[0]
        # It grows when the news comes, and is moved a moment before that.
        wait_for("it to stand on the bar", on_bar)
        wm.action(action)
        wait_for("it to close", lambda: not shown("visiwm-status"))
    wm.action("ShowVolume")
    wait_for("the volume", lambda: shown("visiwm-status"))
    wm.action("ShowCalendar")
    wait_for("the calendar in its place", lambda: shown("visiwm-calendar")
        and not shown("visiwm-status"))
    wm.action("ShowCalendar")
    text = menu("volume")
    check('Entry = "Fake Speakers" Actions = "Execute pactl set-default-sink '
        'speakers" Mark = "yes"' in text and "pavucontrol" in text and
        "Fake Headphones" in text, "the volume's menu: " + text)
    text = menu("battery")
    check("1 h 0 min until full" in text and "Execute true" in text,
        "the battery's: " + text)
    text = menu("network")
    check("ShowNetwork" in text and "Wi-Fi" not in text,
        "the network's, with no NetworkManager: " + text)


@test()
def media(wm):
    """The song playing, in the volume panel and its menu, and the menu's
    lines. status.sh presses the panel's buttons."""
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        import gi  # noqa: F401
    except ImportError:
        gi = None
    if not wm.bus or not gi:
        print("      media skipped: needs dbus-daemon and python3-gi")
        return
    os.makedirs(wm.dir + "/sound")
    os.makedirs(wm.dir + "/bin")
    os.symlink(here + "/fake-pactl", wm.dir + "/bin/pactl")
    wm.env.update(FAKE_PACTL=wm.dir + "/sound",
        PATH=wm.dir + "/bin:" + wm.env.get("PATH", "/usr/bin:/bin"),
        DBUS_SYSTEM_BUS_ADDRESS="unix:path=" + wm.dir + "/no-such-bus")

    def bar(*args):
        return subprocess.run([wm.build + "/visiwm-bar", *args], env=wm.env,
            capture_output=True, text=True, timeout=TIMEOUT)

    def menu():
        return bar("--status-menu", "volume").stdout

    def player(name, *more):
        p = Program(wm, name, [sys.executable, "-u",
            here + "/mpris-player.py", name, *more], subprocess.PIPE)
        wm.clients.append(p)
        wait_for(name, lambda: "ready" in p.lines())
        return p

    def height():
        for l in layers(wm):
            if l[0] == "visiwm-status" and l[3] == "mapped":
                return int(re.match(r"\d+x(\d+)", l[2]).group(1))
        return 0
    check("--status-do media" not in menu(), "nothing plays: " + menu())
    start_bar(wm)
    wait_for("the bar to map", lambda: bar_layer(wm))
    wm.action("ShowVolume")
    # Both outputs listed: as tall as it gets with nothing playing.
    last = []

    def settled():
        last.append(height())
        time.sleep(0.2)
        return len(last) > 5 and last[-1] and len(set(last[-5:])) == 1
    wait_for("the volume panel", settled)
    plain = last[-1]
    radio = player("radio", "paused")
    wait_for("a line more, for the player", lambda: height() > plain)
    text = menu()
    check('"First _Song"' in text and "_Play" in text and "_Next" in text and
        "P_revious" not in text, "the menu, paused: " + text)
    check(bar("--status-do", "media", "next").returncode == 0, "next")
    wait_for("the player to be told", lambda: "Next" in radio.lines())
    check("Second Song" in menu() and "P_revious" in menu(),
        "the next song: " + menu())
    # One that plays comes before one that is paused.
    disc = player("disc")
    text = menu()
    check("First _Song" in text and "_Pause" in text, "playing: " + text)
    check(bar("--status-do", "media", "play").returncode == 0, "pause")
    wait_for("the right one to be told", lambda: "PlayPause" in disc.lines())
    check("PlayPause" not in radio.lines(), "and not the other")
    check(bar("--status-do", "media", "stop").returncode == 2, "no such thing")
    for p in (radio, disc):
        p.proc.stdin.close()
    wait_for("the line to go", lambda: height() == plain)


@test()
def notifications(wm):
    """The bar is the notification service: they pop up in their corner, clear
    of the bar, are kept across a reload, and are left to another program that
    has the name. notify.sh does the rest, with a pointer."""
    here = os.path.dirname(os.path.abspath(__file__))
    try:
        import gi  # noqa: F401
    except ImportError:
        gi = None
    if not wm.bus or not gi:
        print("      notifications skipped: needs dbus-daemon and python3-gi")
        return
    app = Program(wm, "app", [sys.executable, "-u", here + "/notify.py"],
        subprocess.PIPE)
    wm.clients.append(app)

    def tell(text):
        app.proc.stdin.write((text + "\n").encode())
        app.proc.stdin.flush()

    def shown(name="visiwm-notification"):
        return [(l[1], list(map(int, re.fullmatch(
            r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)", l[2]).groups())))
            for l in layers(wm) if l[0] == name and l[3] == "mapped"]
    settings = 'Notifications { Seconds = "0"  Position = "BottomLeft" %s }\n'
    write_bar_conf(wm, settings % "")
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    wait_for("the bar to be the service", lambda: "VisiWM" in (session_call(wm,
        "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications.GetServerInformation") or ""))
    tell("send One 'body=<b>bold' actions=a:Do")
    layer, (nw, nh, nx, ny) = wait_for("it to pop up", shown)[0]
    check(layer == "top" and 0 < nx < 100 and y - 100 < ny + nh < y,
        "at the bottom left, clear of the bar: %dx%d+%d+%d" % (nw, nh, nx, ny))
    tell("send Two urgency=2")
    both = wait_for("two of them", lambda: len(shown()) == 2 and shown())
    top = [s for l, s in both if l == "overlay"]
    check(len(top) == 1 and top[0][3] + top[0][1] < ny,
        "the critical one over all, above the first: %s" % both)
    wm.ctl("reload")
    wait_for("both after a reload", lambda: len(shown()) == 2)
    tell("send Uno replaces=1 body=Longer")
    wait_for("the same number", lambda: app.lines().count("id 1") == 2)
    wait_for("it to take the first one's place", lambda: len(shown()) == 2)
    tell("close 2")
    wait_for("the app to be told", lambda: "closed 2 3" in app.lines())
    wait_for("one to be left", lambda: len(shown()) == 1)
    wm.action("ShowNotifications")
    wait_for("the list, and none popped up", lambda:
        shown("visiwm-notifications") and not shown())
    wm.action("ShowCalendar")
    wait_for("the calendar in its place", lambda: shown("visiwm-calendar")
        and not shown("visiwm-notifications"))
    wm.action("ShowCalendar")
    wm.action("ClearNotifications")
    wait_for("it to be dismissed", lambda: "closed 1 2" in app.lines())
    wm.action("ToggleDoNotDisturb")
    choices = wm.dir + "/config/visiwm/bar-choices.conf"
    wait_for("do not disturb to be kept", lambda: os.path.exists(choices) and
        'DoNotDisturb = "yes"' in open(choices).read())
    tell("send Quiet")
    wait_for("it to be taken", lambda: "id 3" in app.lines())
    check(not shown(), "and not popped up")
    wm.action("ToggleDoNotDisturb")
    write_bar_conf(wm, settings % 'Enabled = "no"')
    wm.ctl("reload")
    wait_for("it to stop", lambda: "closed 3 1" in app.lines())
    check(session_call(wm, "org.freedesktop.Notifications",
        "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications.GetServerInformation") is None,
        "the name is free for another")
    tell("quit")
    app.proc.wait(timeout=TIMEOUT)
    wm.clients.remove(app)


@test('Workspaces { Count = "2" }')
def taskbar(wm):
    bar = wm.client("bar")
    bar.send("taskbar")
    wm.open("one")
    wm.open("two")
    wait_for("the taskbar to see two focused", lambda:
        bar.lines()[-1:] and "toplevel two [activated]" in bar.lines())
    bar.send("tlact one")
    wm.expect_focus("one", "a taskbar's activate")
    bar.send("tlmin one")
    wm.expect("one", "iconified", "a taskbar's minimize")
    wait_for("the taskbar to see it", lambda:
        "toplevel one [minimized]" in bar.lines())
    bar.send("tlact one")
    wm.expect("one", "", "activate brings it back")
    bar.send("tlmax one")
    wm.filled("one")
    wm.action("SendToDesktop 2")
    bar.send("tlact one")
    wm.expect_focus("one", "activate on another workspace goes there")
    check(wm.ctl("workspaces").splitlines()[2].split("\t")[1] == "shown",
        "on workspace 2")
    bar.send("tlclose two")
    wait_for("two to close", lambda: "two" not in wm.windows())
    wait_for("the taskbar to see it go", lambda:
        "toplevel two closed" in bar.lines())


@test('General { MonitorHook = '
    '"echo \\"\\$VISIWM_MONITORS\\" > \\$HOME/hook.out" }')
def monitor_hook(wm):
    path = os.path.join(wm.dir, "hook.out")
    wait_for("MonitorHook to run at the start", lambda:
        os.path.exists(path) and open(path).read() == "HEADLESS-1 %dx%d+0+0\n"
        % SCREEN)


SESSION_GLOBALS = ("zwlr_screencopy_manager_v1", "zwlr_export_dmabuf_manager_v1",
    "zwlr_data_control_manager_v1", "zwlr_gamma_control_manager_v1",
    "zwlr_output_manager_v1", "zwlr_output_power_manager_v1",
    "zxdg_output_manager_v1")


@test('General { MonitorHook = '
    '"echo \\"\\$VISIWM_MONITORS\\" > \\$HOME/hook.out" }')
def output_management(wm):
    """A wlr-randr-style client moves the monitor, switches it off and
    back on; windows still draw after."""
    path = os.path.join(wm.dir, "hook.out")
    def hook(text):
        return os.path.exists(path) and open(path).read() == text
    wait_for("MonitorHook at the start", lambda:
        hook("HEADLESS-1 %dx%d+0+0\n" % SCREEN))
    tool = wm.client("randr")
    wait_for("the session globals", lambda: all(
        "global " + g in tool.lines() for g in SESSION_GLOBALS))
    tool.send("outputs")
    wait_for("the monitor list", lambda: "outputs done" in tool.lines())
    tool.send("outon 100 50")
    wait_for("the move to apply", lambda: "outputs applied" in tool.lines())
    wait_for("MonitorHook to see it", lambda:
        hook("HEADLESS-1 %dx%d+100+50\n" % SCREEN))
    tool.send("outoff")
    wait_for("switching off to apply", lambda:
        tool.lines().count("outputs applied") == 2)
    wait_for("MonitorHook to see no monitor", lambda: hook("\n"))
    tool.send("outon 0 0")
    wait_for("switching on to apply", lambda:
        tool.lines().count("outputs applied") == 3)
    wait_for("MonitorHook to see it back", lambda:
        hook("HEADLESS-1 %dx%d+0+0\n" % SCREEN))
    wm.open("one")
    wm.expect_focus("one", "after the monitor came back")


def session_state(wm):
    return dict(l.split("\t") for l in wm.ctl("session").splitlines()[1:])


@test()
def session_lock(wm):
    """While locked nothing but the lock screen gets the keyboard, a second
    locker is refused, and a locker that dies leaves the session locked.
    Headless there is no keyboard, so windows never get it; panels and lock
    screens do."""
    def keyboard():
        return session_state(wm)["keyboard"]
    wm.open("one")
    panel = wm.client("panel")
    panel.send("panel 0 1")  # wants the keyboard, exclusively
    wait_for("the panel to take the keyboard", lambda: keyboard() == "panel")
    locker = wm.client("locker")
    locker.send("lock")
    wait_for("the lock", lambda: "lock locked" in locker.lines())
    check(session_state(wm)["lock"] == "locked", "ctl session: not locked")
    wait_for("the lock screen to get the keyboard", lambda:
        keyboard() == "lock")
    # Nothing can take it while locked.
    for request in (("action", "ForEach title=one { Focus }"),
            ("type", "x"), ("menukey", "Down")):
        check("session is locked" in wm.ctl(*request, fails=True),
            "ctl %s ran while locked" % request[0])
    wm.open("two")
    panel.send("unpanel")
    panel.send("panel 0 1")
    wait_for("the new panel to be configured", lambda:
        len([l for l in panel.lines() if l.startswith("panel configure")]) >= 2)
    check(keyboard() == "lock", "something took the keyboard while locked")
    menu = wm.open("menuapp")
    menu.send("menu 10 10")  # a grabbing menu from a hidden window
    wait_for("its grab to be ended", lambda: "popup done" in menu.lines())
    check(keyboard() == "lock", "a menu's grab took the keyboard")
    other = wm.client("other")
    other.send("lock")
    wait_for("a second locker to be refused", lambda:
        "lock finished" in other.lines())
    other.quit()
    check(keyboard() == "lock", "the refused locker moved the keyboard")
    # The locker dies: still locked, and a new one can unlock.
    locker.quit()
    wait_for("the lock to be abandoned", lambda:
        session_state(wm)["lock"] == "abandoned")
    check(keyboard() == "none", "the keyboard went somewhere when abandoned")
    wm.ctl("action", "ForEach title=one { Focus }", fails=True)
    check(keyboard() == "none", "Focus gave the keyboard away when abandoned")
    second = wm.client("second")
    second.send("lock")
    wait_for("a new locker to take over", lambda:
        "lock locked" in second.lines())
    wait_for("it to get the keyboard", lambda: keyboard() == "lock")
    second.send("unlock")
    wait_for("the unlock", lambda: session_state(wm)["lock"] == "unlocked")
    wait_for("the panel to get the keyboard back", lambda:
        keyboard() == "panel")
    check(layers(wm)[0][4] == "keyboard", "ctl layers disagrees")
    wm.action("ForEach title=one { Focus }")  # allowed again


@test()
def session_lock_alone(wm):
    """The lock screen keeps the keyboard when the only window closes, and
    when the only panel lets go of it."""
    def keyboard():
        return session_state(wm)["keyboard"]
    one = wm.open("one")
    locker = wm.client("locker")
    locker.send("lock")
    wait_for("the lock", lambda: "lock locked" in locker.lines())
    wait_for("the lock screen to get the keyboard", lambda:
        keyboard() == "lock")
    one.quit()
    wait_for("one to close", lambda: "one" not in wm.windows())
    check(keyboard() == "lock", "closing the only window took the keyboard")
    locker.send("unlock")
    wait_for("the unlock", lambda: session_state(wm)["lock"] == "unlocked")
    panel = wm.client("panel")
    panel.send("panel 0 1")
    wait_for("the panel to take the keyboard", lambda: keyboard() == "panel")
    locker.send("lock")
    wait_for("the second lock", lambda: session_state(wm)["lock"] == "locked")
    wait_for("the lock screen to get the keyboard again", lambda:
        keyboard() == "lock")
    panel.send("unpanel")
    check(keyboard() == "lock", "unpanel took the keyboard from the lock")


@test()
def idle_inhibit(wm):
    """An idle inhibitor counts only while its window is shown and the
    session is unlocked."""
    one = wm.open("one")
    check(session_state(wm)["idle-inhibit"] == "no", "inhibited at the start")
    one.send("idleinhibit")
    wait_for("the inhibitor", lambda:
        session_state(wm)["idle-inhibit"] == "yes")
    wm.action("Iconify")
    wait_for("an iconified window not to inhibit", lambda:
        session_state(wm)["idle-inhibit"] == "no")
    wm.action("ForEach title=one { Focus }")
    wait_for("it to count again", lambda:
        session_state(wm)["idle-inhibit"] == "yes")
    locker = wm.client("locker")
    locker.send("lock")
    wait_for("the lock", lambda: "lock locked" in locker.lines())
    check(session_state(wm)["idle-inhibit"] == "no", "inhibited under the lock")
    locker.send("unlock")
    wait_for("it to count after the unlock", lambda:
        session_state(wm)["idle-inhibit"] == "yes")
    one.send("idleuninhibit")
    wait_for("the inhibitor to go", lambda:
        session_state(wm)["idle-inhibit"] == "no")


@test()
def pointer_constraints(wm):
    """A window may ask to lock or confine the pointer, but it only takes
    hold while that window has the keyboard. Headless no window gets the
    keyboard, so the pointer must stay free; the client may drop its
    request, and a lock in between changes nothing."""
    one = wm.open("one")
    check(session_state(wm)["pointer"] == "free", "not free at the start")
    one.send("plock")
    one.send("sync")
    wait_for("the request", lambda: "synced" in one.lines())
    if "no pointer" in one.lines():
        print("      pointer_constraints skipped: no pointer here; try a game")
        return
    check(session_state(wm)["pointer"] == "free",
        "a window without the keyboard locked the pointer")
    check("pointer locked" not in one.lines(), "told it was locked")
    one.send("punlock")
    one.send("pconfine")
    locker = wm.client("locker")
    locker.send("lock")
    wait_for("the lock", lambda: "lock locked" in locker.lines())
    check(session_state(wm)["pointer"] == "free", "constrained under the lock")
    locker.send("unlock")
    wait_for("the unlock", lambda: session_state(wm)["lock"] == "unlocked")
    one.send("punlock")
    one.send("sync")
    wait_for("the drop", lambda: one.lines().count("synced") >= 2)
    check(session_state(wm)["pointer"] == "free", "not free at the end")
    check("pointer confined" not in one.lines(), "told it was confined")


def x_box(env, name):
    """Where an X11 window thinks it is: x, y, width, height."""
    r = subprocess.run(["xwininfo", "-name", name], env=env,
        capture_output=True, text=True, timeout=TIMEOUT)
    if r.returncode != 0:
        return None
    v = dict(re.findall(r"^\s*(Absolute upper-left [XY]|Width|Height):\s*(-?\d+)",
        r.stdout, re.M))
    return tuple(int(v[k]) for k in ("Absolute upper-left X",
        "Absolute upper-left Y", "Width", "Height")) if len(v) == 4 else None


@test()
def xwayland(wm):
    """An X11 app gets a frame and focus, knows where it is as it moves,
    maximizes, and closes when asked."""
    if not all(shutil.which(p) for p in ("Xwayland", "xlogo", "xwininfo")):
        print("      xwayland skipped: needs Xwayland, xlogo and xwininfo")
        return
    m = re.search(r"XWayland on DISPLAY=(:\d+)", wm.log())
    check(m, "XWayland did not start")
    env = dict(wm.env, DISPLAY=m.group(1))
    x = subprocess.Popen(["xlogo", "-geometry", "200x150"], env=env,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_for("xlogo to open", lambda: "XLogo" in wm.windows())
        wm.expect_focus("XLogo", "opened")
        def agrees():
            w = wm.windows()["XLogo"]
            return x_box(env, "xlogo") == (w.x, w.y, w.w, w.h)
        wait_for("X to know where it opened", agrees)
        check(wm.windows()["XLogo"].w == 200, "not the size it asked for")
        wm.action("ToggleMaximize")
        wm.filled("XLogo")
        wait_for("X to know it is maximized", agrees)
        wm.action("ToggleMaximize")
        wait_for("X to know it is back", lambda: agrees() and
            wm.windows()["XLogo"].w == 200)
        wm.open("one")
        wm.action("ForEach app_id=XLogo { Focus; Raise }")
        wm.expect_focus("XLogo", "focused by an action")
        wm.action("Close")
        check(x.wait(TIMEOUT) == 0, "xlogo did not quit when closed")
        wait_for("it to go", lambda: "XLogo" not in wm.windows())
    finally:
        if x.poll() is None:
            x.kill()
            x.wait()
    # A window that manages itself, like an X11 menu: no frame, no entry
    # in the window list, and it comes and goes cleanly.
    xc = subprocess.Popen([wm.build + "/test_xclient"], env=env,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        check(xc.stdout.readline() == "mapped\n", "test_xclient failed")
        wait_for("it to be shown", lambda: x_box(env, "xclient") ==
            (50, 60, 100, 80))
        check("XClient" not in wm.windows(), "an override-redirect window "
            "was managed")
        for cmd in ("unmap", "map", "unmap"):
            xc.stdin.write(cmd + "\n")
            xc.stdin.flush()
            check(xc.stdout.readline() == "did %s\n" % cmd, cmd + " failed")
        xc.stdin.close()
        check(xc.wait(TIMEOUT) == 0, "test_xclient failed")
    finally:
        if xc.poll() is None:
            xc.kill()
            xc.wait()
    # Resize steps, as a terminal's: maximized, it keeps to whole cells,
    # the spare room split between the sides.
    stepped = subprocess.Popen([wm.build + "/test_xclient", "steps"],
        env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        wait_for("a stepped X window", lambda: "XClient" in wm.windows())
        wm.action("ForEach app_id=XClient { Focus; Maximize }")

        def cells():
            w = wm.windows()["XClient"]
            return w if "maximized" in w.states and w.w > 200 else None
        w = wait_for("it to be maximized", cells)
        check((w.w - 4) % 7 == 0 and (w.h - 2) % 13 == 0,
            "whole cells: %dx%d" % (w.w, w.h))
        check(w.x + w.w <= SCREEN[0] and w.y + w.h <= SCREEN[1] and
            w.x + w.w > SCREEN[0] - 40, "still fills it: %s" % (w,))
        stepped.stdin.close()
        check(stepped.wait(TIMEOUT) == 0, "test_xclient failed")
        wait_for("it to go", lambda: "XClient" not in wm.windows())
    finally:
        if stepped.poll() is None:
            stepped.kill()
            stepped.wait()
    managed = subprocess.Popen([wm.build + "/test_xclient", "managed"],
        env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        wait_for("an ordinary X window to be managed", lambda:
            "XClient" in wm.windows())
        managed.stdin.close()  # it quits without being asked
        check(managed.wait(TIMEOUT) == 0, "test_xclient failed")
        wait_for("it to go", lambda: "XClient" not in wm.windows())
    finally:
        if managed.poll() is None:
            managed.kill()
            managed.wait()


@test('General { RememberWindows = "yes" }')
def remember_x11(wm):
    """RememberWindows for an X11 app's window."""
    if not shutil.which("Xwayland"):
        print("      remember_x11 skipped: needs Xwayland")
        return
    m = re.search(r"XWayland on DISPLAY=(:\d+)", wm.log())
    check(m, "XWayland did not start")
    path = wm.dir + "/state/visiwm/windows"
    os.makedirs(os.path.dirname(path), exist_ok=True)
    line = "420\t310\t210\t160\tHEADLESS-1\tXClient\n"
    with open(path, "w") as f:
        f.write(line)
    x = subprocess.Popen([wm.build + "/test_xclient", "managed"],
        env=dict(wm.env, DISPLAY=m.group(1)), stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, text=True)
    try:
        wait_for("it to open as remembered", lambda: "XClient" in
            wm.windows() and wm.windows()["XClient"][2:6] ==
            (420, 310, 210, 160))
        os.unlink(path)
        x.stdin.close()
        check(x.wait(TIMEOUT) == 0, "test_xclient failed")
        wait_for("it to go", lambda: "XClient" not in wm.windows())
        with open(path) as f:
            got = f.read()
        check(got == line, "kept when it closed: %r" % got)
    finally:
        if x.poll() is None:
            x.kill()
            x.wait()


def shots(wm):
    """The screenshots saved, oldest first."""
    folder = wm.dir + "/Pictures/Screenshots"
    names = os.listdir(folder) if os.path.isdir(folder) else []
    return sorted((folder + "/" + n for n in names),
        key=lambda p: os.stat(p).st_mtime_ns)


def read_png(path):
    """An opaque picture's width, height and rows of RGB. Cairo reads it, as
    VisiWM needs that anyway; in Python alone it takes seconds."""
    with open(path, "rb") as f:
        check(f.read(26)[24:] == b"\x08\x02", "8-bit RGB: " + path)
    lib = ctypes.CDLL(ctypes.util.find_library("cairo") or "libcairo.so.2")
    for name in ("create_from_png", "get_data"):
        getattr(lib, "cairo_image_surface_" + name).restype = ctypes.c_void_p
    surface = ctypes.c_void_p(
        lib.cairo_image_surface_create_from_png(os.fsencode(path)))
    try:
        status = lib.cairo_surface_status(surface)
        check(status == 0, "%s: cairo status %d" % (path, status))
        w, h, stride = [getattr(lib, "cairo_image_surface_get_" + what)(surface)
            for what in ("width", "height", "stride")]
        data = ctypes.string_at(
            lib.cairo_image_surface_get_data(surface), stride * h)
    finally:
        lib.cairo_surface_destroy(surface)
    rows = []
    for y in range(h):
        # Blue, green, red and one more, as little-endian machines have it.
        line = data[y * stride:y * stride + w * 4]
        row = bytearray(w * 3)
        row[0::3], row[1::3], row[2::3] = line[2::4], line[1::4], line[0::4]
        rows.append(bytes(row))
    return w, h, rows


@test('General { Screenshots = "Save" }', outputs=2)
def screenshot_kinds(wm):
    """A window, a monitor and all of them, against what grim sees."""
    c = wm.open("one")

    def take(what, *grim, tries=5):
        before = shots(wm)
        wm.action("Screenshot " + what)
        new = wait_for("a screenshot of " + what, lambda:
            wm.log().count("Screenshot saved") > len(before) and
            [s for s in shots(wm) if s not in before])
        w, h, rows = read_png(new[0])
        if grim and shutil.which("grim"):
            r = subprocess.run(["grim", "-t", "ppm", *grim, "-"], env=wm.env,
                capture_output=True, timeout=TIMEOUT)
            check(r.returncode == 0, "grim failed: %s" % r.stderr)
            head = b"P6\n%d %d\n255\n" % (w, h)
            check(r.stdout.startswith(head), "%s: %dx%d, grim's is %r" %
                (what, w, h, r.stdout[:16]))
            if r.stdout[len(head):] != b"".join(rows):
                # Something was still being drawn between the two?
                check(tries > 1, "%s isn't what grim sees" % what)
                return take(what, *grim, tries=tries - 1)
        return w, h

    win = wm.windows()["one"]
    w, h = take("window")
    check(w >= win.w and h > win.h, "the window with its frame: %dx%d" %
        (w, h))
    check(take("screen") == SCREEN, "one monitor")
    check(take("all", "-s", "1") == (SCREEN[0] * 2, SCREEN[1]), "both")
    # Turned, and flipped, and at twice the scale.
    c.send("outputs")
    for turn, scale in ((1, 1), (3, 1), (5, 1), (0, 2)):
        done = c.lines().count("outputs applied")
        c.send("outturn %d %d" % (turn, scale))
        wait_for("the monitor to turn", lambda:
            c.lines().count("outputs applied") > done)
        take("all", "-s", str(scale))
    # The clipboard alone; no window; and a folder that can't be made.
    n = len(shots(wm))
    wm.action("Screenshot screen copy")
    wait_for("it to be copied", lambda: "Screenshot copied" in wm.log())
    check(len(shots(wm)) == n, "and not saved")
    c.quit()
    wait_for("one to go", lambda: not wm.windows())
    wm.action("Screenshot window")
    check("no window to take" in wm.log(), "no window")
    open(wm.dir + "/file", "w").close()
    wm.write_config('General { ScreenshotFolder = "%s/file/in" }' % wm.dir)
    wm.ctl("reload")
    wm.action("Screenshot screen")
    wait_for("it to say why", lambda: "can't make" in wm.log())
    check(wm.log().count("Screenshot copied") == 2, "but still copied")


@test()
def screenshot_area(wm):
    """The picker's popup, what ends it, and never while locked."""
    c = wm.open("one")
    said = lambda: "screenshot\ttitle\tDrag over" in wm.ctl("popups")
    wm.action("Screenshot")
    check(said(), "it says what to do")
    wm.action("Screenshot area copy")
    check(said(), "started again")
    wm.ctl("reload")
    check(not said(), "a reload ends it")
    wm.action("Screenshot area")
    c.send("lock")
    wait_for("the lock", lambda: "lock locked" in c.lines())
    check(not said(), "so does the lock")
    wm.ctl("action", "Screenshot screen", fails=True)
    check(not shots(wm), "nothing taken while locked")
    c.send("unlock")
    wm.action("Screenshot area")
    check(said(), "and again, left open at the exit")



def screenshot(wm):
    """The screen as (width, height, pixel(x, y) -> (r, g, b))."""
    r = subprocess.run(["grim", "-t", "ppm", "-"], env=wm.env,
        capture_output=True, timeout=TIMEOUT)
    check(r.returncode == 0, "grim failed")
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", r.stdout)
    width, height = int(m.group(1)), int(m.group(2))
    data = r.stdout[m.end():]
    return width, height, lambda x, y: data[3 * (y * width + x):
        3 * (y * width + x) + 3]


def frame_margins(wm, name, back):
    """How far the drawn frame reaches past the window: left, right, the top
    over the left and right of the window, and bottom. It ends at the first
    pixel of the background, or at the edge of the screen."""
    w = wm.windows()[name]
    width, height, pixel = screenshot(wm)
    def reach(x, y, dx, dy):
        n = 0
        while 0 <= x < width and 0 <= y < height and pixel(x, y) != back:
            x, y, n = x + dx, y + dy, n + 1
        return n
    my = w.y + w.h // 2
    return (reach(w.x - 1, my, -1, 0), reach(w.x + w.w, my, 1, 0),
        reach(w.x + w.w // 8, w.y - 1, 0, -1),
        reach(w.x + w.w * 7 // 8, w.y - 1, 0, -1),
        reach(w.x + w.w // 2, w.y + w.h, 0, 1))


@test('''Wallpaper { Image = "nothing-here.png" Color = "#ff00ff" }''')
def xwayland_frame(wm):
    """An X11 window's frame is redrawn to its new size when it maximizes,
    is restored, and resizes itself."""
    if not all(shutil.which(p) for p in ("Xwayland", "xlogo", "grim",
            "xdotool")):
        print("      xwayland_frame skipped: needs Xwayland, xlogo, grim and "
            "xdotool")
        return
    m = re.search(r"XWayland on DISPLAY=(:\d+)", wm.log())
    check(m, "XWayland did not start")
    env = dict(wm.env, DISPLAY=m.group(1))
    back = b"\xff\x00\xff"
    x = subprocess.Popen(["xlogo", "-geometry", "200x150+300+200"], env=env,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        wait_for("xlogo to open", lambda: "XLogo" in wm.windows())
        def margins():
            return frame_margins(wm, "XLogo", back)
        first = wait_for("its frame", lambda: margins()[2] and margins())
        check(first[2] == first[3] and all(first), "a frame all round: %s" %
            (first,))
        def fits(what, want):
            try:
                wait_for("the frame to fit", lambda: want(margins()))
            except Failure:
                raise Failure("the frame doesn't fit when %s: %s, was %s, "
                    "around %s" % (what, margins(), first,
                    wm.windows()["XLogo"]))
        wm.action("ForEach app_id=XLogo { ToggleMaximize }")
        wm.filled("XLogo")
        # Maximized, only the titlebar is left, the whole width.
        fits("maximized", lambda m: m[2:4] == first[2:4])
        wm.action("ForEach app_id=XLogo { ToggleMaximize }")
        wait_for("it to be restored", lambda: wm.windows()["XLogo"].w == 200)
        fits("restored", lambda m: m == first)
        subprocess.run(["xdotool", "search", "--name", "xlogo",
            "windowsize", "%@", "320", "240"], env=env, check=True,
            capture_output=True, timeout=TIMEOUT)
        wait_for("it to resize itself", lambda:
            wm.windows()["XLogo"].w == 320)
        # The last row of the shadow is so faint that it can round to nothing
        # at one size and not at another.
        fits("it resized itself", lambda m: m[:4] == first[:4] and
            abs(m[4] - first[4]) <= 1)
    finally:
        x.kill()
        x.wait()


@test('''Rules {
  "type=splash"  { Geometry = "300x200+10+20" }
  "type=utility" { Geometry = "500x400+0+0" }
}''')
def x11_window_type(wm):
    """Rules match an X11 window by its type: the first it lists that
    VisiWM knows."""
    if not shutil.which("Xwayland"):
        print("      x11_window_type skipped: needs Xwayland")
        return
    m = re.search(r"XWayland on DISPLAY=(:\d+)", wm.log())
    check(m, "XWayland did not start")
    env = dict(wm.env, DISPLAY=m.group(1))
    x = subprocess.Popen([wm.build + "/test_xclient", "splash"], env=env,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        wait_for("it to be managed", lambda: "XClient" in wm.windows())
        w = wm.windows()["XClient"]
        check((w.w, w.h) == (300, 200),
            "the splash rule did not apply: %dx%d" % (w.w, w.h))
        x.stdin.close()
        check(x.wait(TIMEOUT) == 0, "test_xclient failed")
    finally:
        if x.poll() is None:
            x.kill()
            x.wait()


@test('Workspaces { Count = "3" PopupTime = "0" }')
def mixed_tabs(wm):
    """G5: sending a hidden tab's window to another workspace called its own
    functions on the shown tab, which may be of the other kind."""
    if not shutil.which("Xwayland"):
        print("      mixed_tabs skipped: needs Xwayland")
        return
    m = re.search(r"XWayland on DISPLAY=(:\d+)", wm.log())
    check(m, "XWayland did not start")
    one = wm.open("one")

    def activated():
        """Whether VisiWM last told the Wayland window it is active."""
        one.send()
        return "4" in [l for l in one.lines()
            if l.startswith("top states")][-1].split()

    x = subprocess.Popen([wm.build + "/test_xclient", "managed"],
        env=dict(wm.env, DISPLAY=m.group(1)), stdin=subprocess.PIPE,
        stdout=subprocess.PIPE, text=True)
    try:
        wait_for("an X window", lambda: "XClient" in wm.windows())
        wm.action("ForEach { ToggleMarked }")
        wm.action("AttachMarked")
        for desk, shown, hidden in (2, "one", "XClient"), \
                (3, "XClient", "one"):
            wm.action("ForEach app_id=%s { Focus }" % shown)
            wm.expect_focus(shown, "showing its tab")
            wm.expect(hidden, "tabbed hiddentab", "the other tab")
            wait_for("one to hear of the focus",
                lambda: activated() == (shown == "one"))
            wm.action("ForEach app_id=%s { SendToDesktop %d }" %
                (hidden, desk))
            wm.expect(shown, "tabbed workspace=%d" % desk, "SendToDesktop")
            check(wm.focused() == [], "a window sent away kept the focus")
            wait_for("one to hear it is not active", lambda: not activated())
            wm.action("GoToDesktop %d" % desk)
        x.stdin.close()
        check(x.wait(TIMEOUT) == 0, "test_xclient failed")
    finally:
        if x.poll() is None:
            x.kill()
            x.wait()


@test()
def session_script(wm):
    """start-visiwm sets the session's environment, starts VisiWM,
    and runs ~/.config/visiwm/start inside it. Handing the environment
    to systemd and D-Bus is off, so the test never touches yours."""
    home = os.path.join(wm.dir, "session")
    conf = os.path.join(home, "config", "visiwm")
    os.makedirs(conf, mode=0o700)
    out = os.path.join(home, "start.env")
    start = os.path.join(conf, "start")
    with open(start, "w") as f:
        f.write('#!/bin/sh\nenv > "%s.part" && mv "%s.part" "%s"\n'
            '"%s/visiwm-ctl" action Exit\n' % (out, out, out, wm.build))
    os.chmod(start, 0o700)
    env = {k: v for k, v in wm.env.items() if not k.startswith("DBUS_") and
        k not in ("WAYLAND_DISPLAY", "DISPLAY", "VISIWM_SOCK")}
    env.update(HOME=home, XDG_RUNTIME_DIR=home,
        XDG_CONFIG_HOME=os.path.join(home, "config"),
        XDG_STATE_HOME=os.path.join(home, "state"),
        VISIWM_BIN=wm.build + "/visiwm", VISIWM_SESSION_IMPORT="0")
    p = subprocess.Popen(["sh", wm.build + "/start-visiwm", "-c",
        wm.config], env=env, stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL)
    try:
        check(p.wait(TIMEOUT * 3) == 0, "the session did not end cleanly")
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
    check(os.path.exists(out), "~/.config/visiwm/start did not run")
    seen = dict(l.split("=", 1) for l in open(out).read().splitlines()
        if "=" in l)
    check(seen.get("XDG_CURRENT_DESKTOP") == "VisiWM:wlroots",
        "XDG_CURRENT_DESKTOP: %r" % seen.get("XDG_CURRENT_DESKTOP"))
    check(seen.get("XDG_SESSION_TYPE") == "wayland", "XDG_SESSION_TYPE")
    check(seen.get("WAYLAND_DISPLAY", "").startswith("wayland-"),
        "no WAYLAND_DISPLAY")
    check(seen.get("DISPLAY", "").startswith(":"), "no DISPLAY")
    check(seen.get("VISIWM_SOCK"), "no VISIWM_SOCK")


@test()
def lock_script(wm):
    """visiwm-lock starts swaylock, or says why it can't. Stand-ins on a
    PATH of their own, so the real ones never run."""
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)),
        "..", "..", "session", "visiwm-lock")
    bin_dir = os.path.join(wm.dir, "lock-bin")
    out = os.path.join(wm.dir, "lock.out")
    os.makedirs(bin_dir)

    def stand_in(name, then=""):
        path = os.path.join(bin_dir, name)
        with open(path, "w") as f:
            f.write('#!/bin/sh\necho %s "$@" >> "%s"\n%s' % (name, out, then))
        os.chmod(path, 0o700)

    def run(**env):
        if os.path.exists(out):
            os.unlink(out)
        p = subprocess.run(["/bin/sh", script], env=dict(env, PATH=bin_dir),
            stderr=subprocess.PIPE, text=True, timeout=TIMEOUT)
        said = open(out).read() if os.path.exists(out) else ""
        return p.returncode, said, p.stderr

    code, said, err = run()
    check(code == 1 and "swaylock is not installed" in err,
        "with neither: %s %r" % (code, err))
    stand_in("notify-send")
    code, said, err = run()
    check(code == 1 and "swaylock is not installed" in said,
        "no notification: %s %r" % (code, said))
    stand_in("swaylock")
    code, said, err = run()
    check(code == 0 and said == "swaylock -f\n",
        "no VisiWM to ask for the look: %s %r" % (code, said))
    # In the theme's look, which swaylock reads from its standard input.
    stand_in("visiwm-ctl", 'printf "ok\\nring-color=112233ff\\n"\n')
    stand_in("swaylock", 'while read -r l; do echo "$l" >> "%s"; done\n' % out)
    code, said, err = run()
    check(code == 0 and said.split("\n") == ["visiwm-ctl lockscreen",
        "swaylock -f -C /dev/stdin", "", "ring-color=112233ff", ""],
        "the theme's look: %s %r" % (code, said))
    # A swaylock that won't have those settings still locks.
    stand_in("swaylock", '[ $# = 1 ]\n')
    code, said, err = run()
    check(code == 0 and said.endswith("swaylock -f\n") and not err,
        "settings refused: %s %r %r" % (code, said, err))
    stand_in("swaylock", 'exit 2\n')
    code, said, err = run()
    check(code == 1 and "swaylock failed" in err and "notify-send" in said,
        "it failed: %s %r %r" % (code, said, err))
    # The user's own settings are left to swaylock.
    stand_in("swaylock")
    own = os.path.join(wm.dir, "home", ".swaylock")
    os.makedirs(own)
    open(own + "/config", "w").close()
    code, said, err = run(HOME=os.path.dirname(own))
    check(code == 0 and said == "swaylock -f\n",
        "the user's own look: %s %r" % (code, said))


@test('General { Theme = "locky" }\nWallpaper { Color = "#c86432" }\n')
def lock_look(wm):
    """Under a see-through lock screen is the wallpaper, shaded, and never a
    window. Once the locker is dead it is the Abandoned color."""
    themes = os.path.join(wm.dir, "config", "visiwm", "themes", "locky")
    shutil.copytree(SMOKE, themes)
    path = os.path.join(themes, "theme.conf")
    base = open(path).read()

    def theme(text):
        with open(path, "w") as f:
            f.write(base + text)
        check(wm.ctl("reload").startswith("ok"), "reload")

    def middle():
        w, h, pixel = screenshot(wm)
        return pixel(w // 2, h // 2)

    def near(want):
        return lambda: all(abs(a - b) <= 2 for a, b in zip(middle(), want))

    theme('Lock { Color = "#0a141e" Shade = "#00000080" Abandoned = "#400020"'
        ' Ring = "#11223344" Radius = "70" Font = "Sans 12" }\n')
    look = wm.ctl("lockscreen").split("\n")
    for line in ("color=00000000", "ring-color=11223344",
            "indicator-radius=70", "indicator-thickness=8"):
        check(line in look, "no %s in %s" % (line, look))
    check(any(re.fullmatch("font=[^,]+", l) for l in look), "one font")
    c = wm.open("one")
    wm.action("Maximize")
    locker = wm.client("locker")
    locker.send("seelock")
    wait_for("the lock", lambda: "lock locked" in locker.lines())
    if not shutil.which("grim"):
        return
    wait_for("the wallpaper, shaded by half", near((100, 50, 25)))
    theme('Lock { Color = "#0a141e" Wallpaper = "no" }\n')
    wait_for("the plain cover", near((10, 20, 30)))
    theme('Lock { Blur = "0" Shade = "#00000000" Abandoned = "#400020" }\n')
    wait_for("the wallpaper as it is", near((200, 100, 50)))
    locker.quit()
    wait_for("the cover of a dead locker", near((64, 0, 32)))


# ---- Theme ------------------------------------------------------------------

SHADOW_THEME = ('Shadow { Radius = "12" Color = "#000000a0" Offset = "2 4" }\n'
    'Title { Shadow = "#000000 1 1" }\n'
    'Variant Maximized { Shadow { Radius = "30" } }\n')


@test('General { Theme = "shadowy" }')
def shadows(wm):
    """The frame drawn in code, with a shadow: every state it draws in."""
    themes = os.path.join(wm.dir, "config", "visiwm", "themes", "shadowy")
    shutil.copytree(SMOKE, themes)
    with open(os.path.join(themes, "theme.conf"), "a") as f:
        f.write(SHADOW_THEME)
    wm.ctl("reload")
    wm.open("one")
    wm.open("two")
    wm.action("ToggleMaximize vertical")
    wm.action("ToggleShade")
    wm.action("ToggleShade")
    wm.action("ToggleMaximize")
    wm.filled("two")
    wm.action("ToggleFullscreen")
    wm.action("ToggleFullscreen")
    wm.action("Iconify")
    wm.expect_focus("one", "after Iconify")
    with open(os.path.join(themes, "theme.conf"), "a") as f:
        f.write('Shadow { Radius = "0" }\n')
    wm.ctl("reload")
    wm.action("ForEach title=two { Focus }")
    wm.expect("two", "maximized", "after the reload")


def parse_box(text):
    """WxH+X+Y as (x, y, w, h)."""
    w, h, x, y = map(int, re.fullmatch(
        r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)", text).groups())
    return x, y, w, h


def menu_boxes(wm):
    """The open menus' boxes, the first one's first."""
    return [parse_box(l.split("\t")[3]) for l in
        wm.ctl("popups").splitlines() if re.match("menu\t\\d+\tbox\t", l)]


@test('''General { Theme = "shadowy" }
Wallpaper { Image = "nothing-here.png" Color = "#ff00ff" }''')
def menu_shadow(wm):
    """Menus, submenus and the start menu have the windows' shadow."""
    if not shutil.which("grim"):
        print("      menu_shadow skipped: needs grim")
        return
    themes = os.path.join(wm.dir, "config", "visiwm", "themes", "shadowy")
    os.makedirs(themes)
    def theme(radius):
        with open(os.path.join(themes, "theme.conf"), "w") as f:
            f.write('''Frame { Focused { Background = "#334455" } }
Popup { Background = "#ffffff" }
Shadow { Radius = "%d" Color = "#000000" Offset = "0 0" }''' % radius)
        wm.ctl("reload")
    back = b"\xff\x00\xff"
    def dark(box, sides="left bottom"):
        """Whether it is darker just outside the box, and not far from it."""
        x, y, w, h = box
        _, _, pixel = screenshot(wm)
        near = {"left": (x - 3, y + h // 2), "right": (x + w + 2, y + h // 2),
            "bottom": (x + w // 2, y + h + 2), "top": (x + w // 2, y - 3)}
        far = pixel(x + w // 2, y - 40 if "top" in sides else y + h + 40)
        return far == back and all(pixel(*near[s])[0] < 0xc0
            for s in sides.split())
    theme(16)
    wm.action("ShowMenu Root")
    wait_for("the menu's shadow", lambda: dark(menu_boxes(wm)[0]))
    keys(wm, "s", "Escape", "Down")  # Settings
    keys(wm, "s")
    boxes = wait_for("the submenu", lambda: len(menu_boxes(wm)) == 2 and
        menu_boxes(wm))
    wait_for("the submenu's shadow", lambda: dark(boxes[1], "right top"))
    keys(wm, "Escape", "Escape")
    wait_for("the shadows to go with their menus", lambda:
        screenshot(wm)[2](boxes[1][0] + 5, boxes[1][1] + 5) == back)
    start_bar(wm)
    wait_for("the bar to map", lambda: bar_layer(wm))
    wm.action("ShowStartMenu")
    menu = wait_for("the start menu", lambda: start_menu_layers(wm)[0])
    wait_for("the start menu's shadow", lambda:
        dark(parse_box(menu[2]), "right top"))
    wm.action("ShowStartMenu")
    wait_for("it to close", lambda: start_menu_layers(wm) == (None, None))
    theme(0)
    wm.action("ShowMenu Root")
    x, y, w, h = menu_boxes(wm)[0]
    wait_for("the menu without a shadow", lambda:
        screenshot(wm)[2](x + 9, y + 1) != back)
    check(screenshot(wm)[2](x - 2, y + h // 2) == back,
        "no shadow where the theme has none")
    keys(wm, "Escape")


def pinned_menus(wm):
    """The pinned menus' lines by name."""
    menus, name = {}, None
    for line in wm.ctl("popups").splitlines():
        f = line.split("\t")
        if f[0] == "pinned" and f[2] == "menu":
            name = f[3]
            menus[name] = []
        elif f[0] == "pinned":
            menus[name].append(f[3])
    return menus


@test()
def menu_pin(wm):
    """Insert pins a menu, which stays, up to date, and lets go of the
    keyboard; Insert in the same menu again closes it."""
    write_menus(wm, """Mine { Title = "Mine"  Entry = "One" Actions = "Lower"
    Submenu = "Sub" Menu = "Sub"
    Pipe = "Piped" Command = "echo 'Entry = \\"P\\" Actions = \\"Lower\\"'" }
Sub { Entry = "Two" Actions = "Lower" }""")
    wm.ctl("reload")
    wm.action("ShowMenu Windows")
    keys(wm, "Insert")
    check(not menu_rows(wm), "no menu is left open")
    check(pinned_menus(wm) == {"Windows": ["No windows"]}, "it is pinned: %s" %
        pinned_menus(wm))
    one = wm.open("one")
    wm.expect_focus("one", "a menu pinned")
    wait_for("its line for one", lambda:
        pinned_menus(wm) == {"Windows": ["one"]})
    # Submenus, a pipe menu's too, and more than one.
    wm.action("ShowMenu Mine")
    keys(wm, "Down", "Right", "Insert")
    check(not menu_rows(wm), "the menu it was torn off is closed")
    wm.action("ShowMenu Mine")
    keys(wm, "End", "Right")
    wait_for("the pipe menu", lambda: any(r[0] == 2 for r in menu_rows(wm)))
    keys(wm, "Insert")
    want = {"Windows": ["one"], "Sub": ["Two"], "": ["P"]}
    check(pinned_menus(wm) == want, "three pinned: %s" % pinned_menus(wm))
    wm.ctl("reload")
    check(pinned_menus(wm) == want, "after a reload: %s" % pinned_menus(wm))
    # A window's own menu goes with it.
    wm.action("ShowMenu Window")
    keys(wm, "Insert")
    check("Window" in pinned_menus(wm), "the window's menu")
    one.quit()
    wait_for("one's menu to go", lambda: "Window" not in pinned_menus(wm))
    wait_for("its line to go", lambda:
        pinned_menus(wm)["Windows"] == ["No windows"])
    # The same menu again, and Insert: closed. And one no longer in menu.conf.
    wm.action("ShowMenu Windows")
    keys(wm, "Insert")
    write_menus(wm, 'Mine { Entry = "One" Actions = "Lower" }')
    wm.ctl("reload")
    check(pinned_menus(wm) == {"": ["P"]}, "only the pipe menu is left: %s" %
        pinned_menus(wm))
    # finish() checks that it exits with one still pinned.


THICK_THEME = """Frame {
    Border = "256 256 256 256"
    Focused { Background = "#334455" }
}
Popup { Padding = "256 256 256 256" Font = "Sans 200"
        Cell { Size = "256 256" Gap = "256" } }
"""


@test('General { Theme = "thick" }\nWorkspaces { Count = "64" Rows = "1" }')
def thick_theme(wm):
    """The thickest theme allowed: no window is asked for a size below 1,
    even where the borders alone fill the screen."""
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "thick")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write(THICK_THEME)
    wm.ctl("reload")
    wm.open("one")
    before = wm.windows()["one"]
    wm.action("Maximize")
    def size(w, h):
        wait_for("one to be %dx%d" % (w, h), lambda:
            (wm.windows()["one"].w, wm.windows()["one"].h) == (w, h))
    size(SCREEN[0] - 512, SCREEN[1] - 512)
    wm.client("bar").send("panel 360 0")  # less room than the borders take
    size(SCREEN[0] - 512, 1)
    wm.open("two")  # placed, and shrunk to fit
    wm.action("Close")
    wait_for("two to close", lambda: "two" not in wm.windows())
    wm.action("Unmaximize")
    wait_for("one to go back to its size", lambda:
        (wm.windows()["one"].w, wm.windows()["one"].h) ==
        (before.w, before.h))
    wm.action("ShowMenu Root")
    wm.ctl("menukey", "Escape")
    wm.action("GoToDesktop 2")  # with its popup, 64 cells wide
    check("one" in wm.windows(), "one is gone")


GLASS_THEME = """Theme { Name = "Glassy" }
Frame {
    Border = "4 24 4 4"
    Focused { Background = "#33445580" }
    Unfocused { Background = "#33445580" }
}
Menu { Background = "#203040c0" }
Blur { Radius = "8" Frost = "#ffffff30" }
"""


@test('General { Theme = "glassy" LiveBlur = "no" }')
def blur(wm):
    """Step 1: glass over the desktop shows the wallpaper blurred; over a
    window, the frost, never the wallpaper."""
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "glassy")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write(GLASS_THEME)
    wm.ctl("reload")

    state, _ = glass(wm)
    check(state == "blur on radius=8 live=off", "on: %s" % state)
    wm.open("one")
    _, found = glass(wm)
    check(len(found) == 1 and found[0][1] > 0 and found[0][2] == 0,
        "alone on the desktop, the wallpaper: %s" % found)
    wm.action("Maximize")
    wm.filled("one")
    wm.open("two")
    _, found = glass(wm)
    big = "%dx%d" % SCREEN
    over = [f for f in found if f[0] != big]
    check(len(found) == 2 and len(over) == 1 and over[0][1] == 0 and
        over[0][2] > 0, "over a window, frost only: %s" % found)
    wm.action("ShowMenu Root")
    _, found = glass(wm)
    check(len(found) == 3 and found[2][1] == 0 and found[2][2] > 0,
        "the menu, over the windows: %s" % found)
    wm.ctl("menukey", "Escape")
    _, found = glass(wm)
    check(len(found) == 2, "the menu's glass gone with it: %s" % found)
    # Turned off by the user: plain glass, no pieces at all.
    wm.write_config('General { Theme = "glassy" Blur = "no" }')
    wm.ctl("reload")
    state, found = glass(wm)
    check(state == "blur off radius=8 live=off" and
        all(f[1] == 0 and f[2] == 0 and f[3] == 0 for f in found),
        "off: %s %s" % (state, found))
    # And back on, live this time, with no redraw needed: every piece
    # shows the live blur, over the desktop and over windows alike.
    wm.write_config('General { Theme = "glassy" }')
    wm.ctl("reload")
    state, found = glass(wm)
    check(state == "blur on radius=8 live=yes" and len(found) == 2 and
        all(f[3] > 0 and f[1] == 0 and f[2] == 0 for f in found),
        "live: %s %s" % (state, found))


def glass(wm):
    """visiwm-ctl glass: the state line, and each glass picture's size
    and its pieces showing the wallpaper, the frost and live blur."""
    lines = wm.ctl("glass").splitlines()[1:]
    found = []
    for l in lines[1:]:
        at, size, *pieces = l.split(" ")
        found.append((size,) + tuple(int(p.split("=")[1]) for p in pieces))
    return lines[0].rsplit(" captures=", 1)[0], found


def captures(wm):
    return int(wm.ctl("glass").splitlines()[1].rsplit("=", 1)[1])


def settled_captures(wm):
    """captures(), once it has stayed the same for a while: the frame that
    draws the last change may still be to come."""
    last, since = captures(wm), time.monotonic()

    def still():
        nonlocal last, since
        now = captures(wm)
        if now != last:
            last, since = now, time.monotonic()
        return time.monotonic() - since > 0.3
    wait_for("the blur to stop being drawn again", still)
    return last


@test('General { Theme = "glassy" }')
def live_blur(wm):
    """Step 2: what is behind the glass, windows too, blurred live; drawn
    again only when something behind it changes."""
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "glassy")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write(GLASS_THEME)
    wm.ctl("reload")
    wm.open("one")
    wm.open("two")
    wm.action("ShowMenu Root")
    state, found = glass(wm)
    check(state == "blur on radius=8 live=yes", "live: %s" % state)
    check(len(found) == 3 and all(f[3] > 0 for f in found),
        "frames and menu live: %s" % found)
    # Nothing changing: nothing drawn again, so an idle desktop is idle.
    before = settled_captures(wm)
    time.sleep(0.5)
    after = captures(wm)
    check(after == before, "idle, yet drawn again: %d then %d" %
        (before, after))
    # Something changing behind the menu: drawn again.
    wm.clients[0].send("draw")
    wait_for("the change behind the glass to be blurred again",
        lambda: captures(wm) > before)
    wm.ctl("menukey", "Escape")
    # Moved and resized: drawn again at the new size, no leftovers.
    wm.action("Maximize")
    wm.filled("two")
    _, found = glass(wm)
    check(len(found) == 2 and all(f[3] > 0 for f in found),
        "after a maximize: %s" % found)
    wm.action("Iconify")
    _, found = glass(wm)
    check(len(found) == 1, "an iconified window's glass is gone: %s" % found)


@test('General { Theme = "amber" }')
def gtk_theme(wm):
    """GTK apps get the theme's GTK theme, and the user's own back with a
    theme that has none, with GtkThemes off and when VisiWM exits."""
    def gset(*args):
        return subprocess.run(["gsettings", *args[:1],
            "org.gnome.desktop.interface", *args[1:]], env=wm.env,
            capture_output=True, text=True, timeout=TIMEOUT)
    if not shutil.which("gsettings") or gset("get", "gtk-theme").returncode:
        print("      gtk_theme skipped: needs gsettings and GNOME's settings")
        return

    def has(theme, scheme):
        wait_for("GTK theme %s, %s" % (theme, scheme), lambda:
            (gset("get", "gtk-theme").stdout.strip(),
            gset("get", "color-scheme").stdout.strip()) ==
            ("'%s'" % theme, "'%s'" % scheme))

    def use(name, more=""):
        wm.write_config('General { Theme = "%s" %s }' % (name, more))
        wm.ctl("reload")
    themes = os.path.join(wm.dir, "config", "visiwm", "themes")
    frame = 'Frame { Border = "2 20 2 2" Focused { Background = "#405060" } }'
    for name, gtk in (("amber", 'Gtk { Theme = "Amber GTK" Colors = "Dark" }'),
            ("day", 'Gtk { Theme = "Day" Colors = "Light" }'), ("bare", "")):
        os.makedirs(os.path.join(themes, name))
        with open(os.path.join(themes, name, "theme.conf"), "w") as f:
            f.write(frame + "\n" + gtk + "\n")
    ours = os.path.join(themes, "amber", "gtk", "Amber GTK")
    os.makedirs(ours)
    gset("set", "gtk-theme", "Mine")
    gset("set", "color-scheme", "default")
    use("amber")
    has("Amber GTK", "prefer-dark")
    link = os.path.join(wm.dir, "data", "themes", "Amber GTK")
    check(os.path.realpath(link) == os.path.realpath(ours), "linked")
    use("day")
    has("Day", "prefer-light")
    use("bare")
    has("Mine", "default")
    use("amber")
    has("Amber GTK", "prefer-dark")
    use("amber", 'GtkThemes = "no"')
    has("Mine", "default")
    use("amber")
    has("Amber GTK", "prefer-dark")
    # What the user chooses meanwhile is theirs, and stays.
    gset("set", "gtk-theme", "Newer")
    wm.action("Exit")
    wm.proc.wait(TIMEOUT)
    has("Newer", "default")
    left = os.listdir(os.path.join(wm.dir, "state", "visiwm"))
    check("gtk-theme" not in left and "color-scheme" not in left,
        "nothing left to give back: %s" % left)


@test('General { Theme = "amber" }')
def terminal_colors(wm):
    """New foot windows get the theme's padding and its colors, or its GTK
    theme's; foot's own come back with TerminalColors off and when VisiWM exits."""
    if not shutil.which("foot"):
        print("      terminal_colors skipped: needs foot")
        return
    themes = os.path.join(wm.dir, "config", "visiwm", "themes")
    frame = 'Frame { Border = "2 20 2 2" Focused { Background = "#405060" } }'
    for name, more in (
            ("amber", 'Gtk { Theme = "A" } Terminal { Red = "#c01020" '
                'Cursor = "#e8a13a" Selection = "#112233" }'),
            ("glass", 'Terminal { Background = "#01020380" Text = "#a0b0c0" }'),
            ("roomy", 'Terminal { Padding = "40 30" }'),
            ("bare", "")):
        os.makedirs(os.path.join(themes, name))
        with open(os.path.join(themes, name, "theme.conf"), "w") as f:
            f.write(frame + "\n" + more + "\n")
    css = os.path.join(themes, "amber", "gtk", "A", "gtk-3.0")
    os.makedirs(css)
    with open(os.path.join(css, "gtk.css"), "w") as f:
        f.write("@define-color view #0e1318;\n"
            "@define-color theme_base_color @view;\n"
            "@define-color theme_text_color #e0e5ea;\n")
    # Asks the terminal it runs in for its background, text and red, and for
    # the size of its text area and of its window: twice the padding apart.
    ask = os.path.join(wm.dir, "ask.py")
    with open(ask, "w") as f:
        f.write("""import os, re, sys, termios, tty
tty.setraw(0, termios.TCSANOW)
os.write(1, b"\\x1b]11;?\\x1b\\\\\\x1b]10;?\\x1b\\\\\\x1b]4;1;?\\x1b\\\\\\x1b[14t\\x1b[14;2t\\x1b[c")
got = b""
while not re.search(rb"\\x1b\\[\\?[0-9;]*c", got):
    got += os.read(0, 1000)
found = re.findall(rb"rgba?:([0-9a-f/]+)", got)
found = [b"".join(p[:2] for p in f.split(b"/")[-3:]) for f in found]
(h, w), (H, W) = [map(int, s) for s in re.findall(rb"\\x1b\\[4;(\\d+);(\\d+)t", got)]
with open(sys.argv[1] + ".pad", "w") as f:
    f.write("%d %d" % (W - w, H - h))
with open(sys.argv[1] + ".new", "wb") as f:
    f.write(b" ".join(found))
os.rename(sys.argv[1] + ".new", sys.argv[1])
""")
    count = [0]

    def colors():
        """As a program started by VisiWM, so with its environment."""
        count[0] += 1
        out = os.path.join(wm.dir, "colors%d" % count[0])
        wm.action("Exec foot -W 60x15 %s %s %s 2>>%s/foot.log" %
            (sys.executable, ask, out, wm.dir))
        wait_for("foot's colors", lambda: os.path.exists(out))
        with open(out) as f:
            return f.read()

    def padding():
        """Both sides' together, of the window colors() opened last."""
        with open(os.path.join(wm.dir, "colors%d.pad" % count[0])) as f:
            return f.read()

    def use(name, more=""):
        wm.write_config('General { Theme = "%s" %s }' % (name, more))
        wm.ctl("reload")
    own = colors()
    check(padding() == "0 0", "foot's own padding: %s" % padding())
    check(len(own.split()) == 3, "foot answers: %s" % own)
    use("amber")
    check(colors() == "0e1318 e0e5ea c01020", "the theme's")
    use("glass")
    now = colors().split()
    check(now[1:] == ["a0b0c0", own.split()[2]], "only what is set: %s" % now)
    state = os.path.join(wm.dir, "state", "visiwm", "foot-colors.ini")
    old_state = os.path.join(wm.dir, "state", "visiwm", "foot-colours.ini")
    with open(state) as f:
        text = f.read()
    check("background=010203\nalpha=0.502\n" in text, text)
    check("font=JetBrains Mono:family=monospace:size=11\n" in text, text)
    use("roomy", 'TerminalFont = "No Such, Font:size=20, serif"')
    colors()
    with open(state) as f:
        text = f.read()
    check("font=No Such:family=monospace, Font:size=20, serif\n" in text, text)
    use("roomy", 'TerminalFont = ""')
    colors()
    with open(state) as f:
        text = f.read()
    check("font=" not in text, text)
    use("roomy")
    check(colors() == own, "only padding")
    check(padding() == "80 60", "the theme's padding: %s" % padding())
    use("roomy", 'TerminalColors = "no"')
    check(colors() == own and padding() == "0 0", "no padding either")
    use("bare")
    check(colors() == own, "a theme without any")
    check(padding() == "0 0", "nor padding: %s" % padding())
    use("amber")
    check(colors() == "0e1318 e0e5ea c01020", "back again")
    use("amber", 'TerminalColors = "no"')
    check(colors() == own, "turned off")
    version = re.search(r"version: (\d+)\.(\d+)", subprocess.run(["foot",
        "--version"], capture_output=True, text=True).stdout)
    section = ("colors" if tuple(map(int, version.groups())) < (1, 26)
        else "colors-dark")
    # With a foot.ini of the user's, only its include line brings them.
    mine = os.path.join(wm.dir, "config", "foot")
    os.makedirs(mine)
    use("amber")
    with open(os.path.join(mine, "foot.ini"), "w") as f:
        f.write("[%s]\nbackground=334455\n" % section)
    check(colors() == "334455 " + own.split(" ", 1)[1], "the user's file")
    with open(os.path.join(mine, "foot.ini"), "w") as f:
        f.write("include=%s\n[%s]\nbackground=334455\n" % (state, section))
    check(colors() == "334455 e0e5ea c01020", "the user's, with the line")
    with open(os.path.join(mine, "foot.ini"), "w") as f:
        f.write("include=%s\n[%s]\nbackground=334455\n" %
            (old_state, section))
    check(colors() == "334455 e0e5ea c01020", "with the file's old name")
    with open(os.path.join(wm.dir, "foot.log")) as f:
        log = f.read()
    # Only VisiWM's own file: the system's can be for another version.
    errors = [line for line in log.splitlines() if "/visiwm/foot-colo" in line
        and (" err:" in line or "deprecated" in line)]
    check(not errors, "foot takes the file whole: %s" % errors)
    wm.action("Exit")
    wm.proc.wait(TIMEOUT)
    with open(state) as f:
        text = f.read()
    check("[colors" not in text and "font=" not in text,
        "given back on exit")
    with open(old_state) as f:
        check(f.read() == text, "and under the old name")


BAR_GLASS_THEME = GLASS_THEME + """
Bar { Background = "#203040c0" Height = "30" }
StartMenu { Background = "#203040c0" Width = "300" Height = "200" }
"""


@test('General { Theme = "plain" }')
def bar_workspaces(wm):
    """A workspace's button says its name, or only its number if it has none:
    four times "Workspace N" would fill half the bar."""
    if not shutil.which("grim"):
        print("      bar_workspaces skipped: needs grim")
        return
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "plain")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write('''Theme { Name = "Plain" Format = "2" }
Frame { Border = "2 20 2 2" Focused { Background = "#405060" } }
Bar { Background = "#0000ff" Height = "30" Padding = "0 0 0 0"
    Spacing = "0" Font = "Sans 12px"
    Workspace { Background = "#ff0000" Padding = "10 0 10 0"
        Current { Background = "#00ff00" } } }
''')
    write_bar_conf(wm, 'Bar { Items = "Workspaces" }\n')
    wm.ctl("reload")
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))

    def buttons():
        """How far the four buttons reach, along their top row of pixels."""
        width, _, pixel = screenshot(wm)
        row = [pixel(i, y + 1) for i in range(width)]
        if row[0] != b"\x00\xff\x00" or row[-1] != b"\x00\x00\xff":
            return 0  # not drawn yet
        return row.index(b"\x00\x00\xff")
    wide = wait_for("the buttons", buttons)
    check(wide <= 4 * 40, "four numbers take %d px" % wide)
    wm.write_config('General { Theme = "plain" }\n'
        'Workspaces { Names = "A name of its own" }')
    wm.ctl("reload")
    wait_for("the first one's name in full", lambda: buttons() > wide + 50)


def session_call(wm, dest, path, method, *args):
    r = subprocess.run(["gdbus", "call", "--session", "--dest", dest,
        "--object-path", path, "--method", method] + list(args), env=wm.env,
        capture_output=True, text=True, timeout=TIMEOUT)
    return r.stdout.strip() if r.returncode == 0 else None


def tray_ready(wm, name):
    """Whether this test can run: a bus, gdbus, grim and python3-gi."""
    if not (wm.bus and shutil.which("grim") and shutil.which("gdbus")):
        print("      %s skipped: needs dbus-daemon, gdbus and grim" % name)
        return False
    try:
        import gi  # noqa: F401
    except ImportError:
        print("      %s skipped: needs python3-gi" % name)
        return False
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "plain")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write('Theme { Name = "Plain" Format = "2" }\n'
            'Frame { Border = "2 20 2 2" Focused { Background = "#405060" } }\n'
            'Bar { Background = "#0000ff" Height = "30" }\n')
    write_bar_conf(wm, 'Bar { Items = "Spacer Tray" }\n')
    wm.ctl("reload")
    return True


def tray_program(wm, name, script):
    """A Python program of tests/wm, talked to on stdin and stdout."""
    p = Program.__new__(Program)
    p.name = name
    p.log = open(os.path.join(wm.dir, name + ".log"), "wb")
    p.proc = subprocess.Popen([sys.executable, os.path.join(
        os.path.dirname(os.path.abspath(__file__)), script)],
        env=wm.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=p.log, text=True)
    wm.clients.append(p)
    return p


def red_on_bar(wm):
    """How many of the bar's middle row of pixels are the test icon's red."""
    w, h, x, y = bar_layer(wm)
    width, _, pixel = screenshot(wm)
    return sum(pixel(i, y + h // 2) == b"\xff\x00\x00" for i in range(width))


@test('General { Theme = "plain" }')
def tray_takeover(wm):
    """Another tray program holds the watcher's name: the bar shows its
    icons, and takes the name when it goes, the apps coming along."""
    if not tray_ready(wm, "tray_takeover"):
        return
    other = tray_program(wm, "watcher", "sni-watcher.py")
    check(other.proc.stdout.readline().strip() == "watching",
        "the other watcher has the name")
    item = tray_program(wm, "item", "sni-item.py")
    check(item.proc.stdout.readline().strip() == "registered",
        "the app registered with it")
    start_bar(wm)
    wait_for("the bar to map", lambda: bar_layer(wm))
    wait_for("the other watcher's icon on the bar", lambda:
        red_on_bar(wm) >= 8)
    other.proc.stdin.close()
    check(other.proc.wait(TIMEOUT) == 0, "the other watcher quit")
    check(item.proc.stdout.readline().strip() == "registered",
        "the app registered again, with the bar")
    wait_for("the icon still there", lambda: red_on_bar(wm) >= 8)
    owner = session_call(wm, "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus.GetNameOwner", "org.kde.StatusNotifierWatcher")
    check(owner is not None, "someone is the watcher")
    item.proc.stdin.close()
    check(item.proc.wait(TIMEOUT) == 0, "the app quit")
    wait_for("its icon to go", lambda: red_on_bar(wm) == 0)


@test('General { Theme = "plain" }')
def tray(wm):
    """An app's tray icon, with no other tray program: the bar is the
    watcher, shows the icon, and opens its menu as a VisiWM menu."""
    if not tray_ready(wm, "tray"):
        return
    start_bar(wm)
    w, h, x, y = wait_for("the bar to map", lambda: bar_layer(wm))
    wait_for("the bar to be the watcher", lambda: session_call(wm,
        "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus.NameHasOwner", "org.kde.StatusNotifierWatcher")
        == "(true,)")

    def red():
        return red_on_bar(wm)
    check(red() == 0, "no icon before there is an app")
    item = tray_program(wm, "item", "sni-item.py")
    check(item.proc.stdout.readline().strip() == "registered",
        "the app registered its icon")
    wait_for("its red icon on the bar", lambda: red() >= 8)
    items = session_call(wm, "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher", "org.freedesktop.DBus.Properties.Get",
        "org.kde.StatusNotifierWatcher", "RegisteredStatusNotifierItems")
    name = "org.kde.StatusNotifierItem-%d-1" % item.proc.pid
    check(items and name + "/StatusNotifierItem" in items,
        "the watcher lists it: %s" % items)
    # Its menu, as the bar opens it on a right click.
    wm.action("ShowPipeMenu %s/visiwm-bar --tray-menu %s /Menu 0" %
        (wm.build, name))
    rows = wait_for("its menu", lambda: menu_rows(wm))
    check([(r[1], r[3]) for r in rows] == [
        ("entry", 'Open "it" $HOME'), ("separator", ""), ("entry", "Check"),
        ("separator", "Disabled"), ("pipe", "Sub")],
        "the app's lines: %s" % rows)
    marked = [l.split("\t")[4] for l in wm.ctl("popups").splitlines()
        if l.startswith("menu\t") and l.endswith("\tcurrent")]
    check(marked == ["Check"], "Check marked: %s" % marked)
    wm.ctl("menukey", "Down")
    wm.ctl("menukey", "Return")
    check(item.proc.stdout.readline().strip() == "event 3 clicked",
        "Check, chosen, is told to the app")
    # Passive icons are left out; the app going takes its icon.
    item.proc.stdin.write("status Passive\n")
    item.proc.stdin.flush()
    wait_for("the passive icon to go", lambda: red() == 0)
    item.proc.stdin.write("status Active\n")
    item.proc.stdin.flush()
    wait_for("it back", lambda: red() >= 8)
    item.proc.stdin.write("quit\n")
    item.proc.stdin.flush()
    check(item.proc.wait(TIMEOUT) == 0, "the app quit")
    wait_for("its icon to go with it", lambda: red() == 0)


@test('General { Theme = "glassy" LiveBlur = "no" }')
def bar_blur(wm):
    """The systembar and its start menu are another program's pictures, but
    blur behind their glass like the rest."""
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "glassy")
    os.makedirs(theme)

    def use(text):
        with open(os.path.join(theme, "theme.conf"), "w") as f:
            f.write(text)
        wm.ctl("reload")
    use(BAR_GLASS_THEME)
    bar_size, menu_size = "%dx30" % SCREEN[0], "300x200"

    def pieces(size):
        """(wallpaper, frost, live) of the glass that size, if there."""
        return next((f[1:] for f in glass(wm)[1] if f[0] == size), None)
    start_bar(wm)
    wait_for("the bar's glass, over the wallpaper", lambda:
        (pieces(bar_size) or (0, 1, 1))[1:] == (0, 0) and
        pieces(bar_size)[0] > 0)
    wm.action("ShowStartMenu")
    # The see-through shield under it doesn't count as something behind.
    wait_for("the start menu's, over the wallpaper", lambda:
        (pieces(menu_size) or (0, 1, 1))[1:] == (0, 0) and
        pieces(menu_size)[0] > 0)
    wm.action("ShowStartMenu")
    wait_for("its glass to go with it", lambda: pieces(menu_size) is None)
    wm.open("one")
    wm.action("Maximize")
    wm.filled("one")
    wm.action("ShowStartMenu")
    wait_for("frost over a window", lambda:
        (pieces(menu_size) or (0, 0, 0))[1] > 0)
    # Live: what is really behind them, and drawn again when it changes.
    wm.write_config('General { Theme = "glassy" }')
    wm.ctl("reload")
    live = lambda size: (lambda p: p and p[2] > 0 and p[:2] == (0, 0))(
        pieces(size))
    wait_for("the bar live", lambda: live(bar_size))
    wait_for("the reload to close the start menu", lambda:
        start_menu_layers(wm) == (None, None))
    wm.action("ShowStartMenu")
    wait_for("the start menu live", lambda: live(menu_size))
    before = settled_captures(wm)
    wm.clients[1].send("draw")
    wait_for("the change behind to be blurred again",
        lambda: captures(wm) > before)
    # Opaque art has nothing to blur behind.
    use(BAR_GLASS_THEME.replace("#203040c0", "#203040"))
    wait_for("an opaque bar to have no glass", lambda:
        bar_layer(wm) and pieces(bar_size) is None)


TEXTURE_THEME = """Theme { Name = "Textured" }
Frame {
    Border = "4 24 4 4"
    Focused { Background = "#334455" BackgroundTo = "#112233"
              Gradient = "Vertical" Bevel = "Raised" BorderWidth = "1" }
    Unfocused { Background = "#333333" Gradient = "Rectangle" }
}
Titlebar { Top = "2" Height = "20"
           Focused { Background = "#ffffff20" BackgroundTo = "#ffffff00"
                     Gradient = "MirrorVertical" Bevel = "Sunken" } }
Popup { Background = "#202020" BackgroundTo = "#101010" Gradient = "Radial"
        Bevel = "Raised" BevelWidth = "2" }
Menu { Gradient = "Diagonal" Background = "#203040" }
Dialog { Gradient = "CrossDiagonal" Background = "#402030" }
Variant Maximized { Frame { Focused { Gradient = "MirrorHorizontal" } } }
"""


@test('General { Theme = "textured" }')
def textured_frames(wm):
    """Frames, tabs, menus and dialogs drawn in code, with no picture."""
    theme = os.path.join(wm.dir, "config", "visiwm", "themes", "textured")
    os.makedirs(theme)
    with open(os.path.join(theme, "theme.conf"), "w") as f:
        f.write(TEXTURE_THEME)
    out = wm.ctl("reload")
    if "theme.conf" in out + wm.log():
        raise Failure("the theme warned:\n" + out + wm.log())
    wm.open("one")
    wm.open("two")
    wm.action("ToggleMaximize")
    wm.action("ToggleMaximize")
    wm.action("ForEach { ToggleMarked }")
    wm.action("AttachMarked")
    wm.expect("two", "tabbed", "AttachMarked")
    wm.action("ActivateClientRel 1")
    wm.action("ShowMenu Root")
    wm.action("ShowSearchDialog")
    if dialog(wm) is None:
        raise Failure("no dialog over the textured theme")
    keys(wm, "Escape")


# ---- Running them -----------------------------------------------------------

BAD_LOG = re.compile(r".*(AddressSanitizer|runtime error:|Assertion ).*")


def remove_dir(path):
    """Remove a test's folder. A program VisiWM started may still be writing
    there as it exits, so try again for a while."""
    end = time.monotonic() + TIMEOUT
    while True:
        try:
            shutil.rmtree(path)
            return
        except FileNotFoundError:
            if not os.path.exists(path):
                return
        except OSError:
            if time.monotonic() > end:
                raise
        time.sleep(0.05)


def run_test(build, name):
    run, config, own_decode, outputs = TESTS[name]
    wm = None
    error = None
    try:
        wm = WM(build, config, own_decode, outputs)
        run(wm)
        if wm.proc.returncode is None:
            wm.finish()
    except (Failure, subprocess.TimeoutExpired, BrokenPipeError) as e:
        error = str(e)
    finally:
        if wm:
            wm.cleanup()
    if wm:
        bad = BAD_LOG.search(wm.log())
        if bad:
            error = "%s\n  %s" % (error or "VisiWM's log:", bad.group(0))
    if not error:
        print("ok    " + name)
        remove_dir(wm.dir)
        return True
    print("FAIL  %s: %s" % (name, error))
    if wm:
        print("  the end of the log, all of it in %s:" % wm.dir)
        for line in wm.log().splitlines()[-15:]:
            print("    " + line)
    return False


def main(args):
    if args == ["--list"]:
        print("\n".join(TESTS))
        return 0
    if not args or args[0].startswith("-") or \
            any(name not in TESTS for name in args[1:]):
        print(__doc__, file=sys.stderr)
        return 2
    results = [run_test(os.path.abspath(args[0]), name)
        for name in args[1:] or TESTS]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
