# SPDX-License-Identifier: GPL-2.0-or-later
"""The mouse of the X server on $DISPLAY, for the nested scripts.

Usage: xpointer.py COMMAND...   to X,Y   down N   up N   click N   key NAME
"""
import sys
import time
from Xlib import X, XK, display
from Xlib.ext import xtest

d = display.Display()
args = sys.argv[1:]
while args:
    what, arg = args.pop(0), args.pop(0)
    if what == "to":
        x, y = map(int, arg.split(","))
        old = d.screen().root.query_pointer()
        for i in range(1, 9):  # a few steps, as a hand would
            xtest.fake_input(d, X.MotionNotify, x=old.root_x +
                (x - old.root_x) * i // 8, y=old.root_y +
                (y - old.root_y) * i // 8)
            d.sync()
            time.sleep(0.01)
    elif what == "key":
        code = d.keysym_to_keycode(XK.string_to_keysym(arg))
        xtest.fake_input(d, X.KeyPress, code)
        xtest.fake_input(d, X.KeyRelease, code)
    else:
        if what in ("down", "click"):
            xtest.fake_input(d, X.ButtonPress, int(arg))
        if what in ("up", "click"):
            xtest.fake_input(d, X.ButtonRelease, int(arg))
    d.sync()
    time.sleep(0.15)
