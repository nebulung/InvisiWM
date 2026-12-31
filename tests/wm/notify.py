#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""An app that sends notifications, for the tests. Each line on stdin is
"send TITLE [KEY=VALUE...]" (body, actions as k:Label,k:Label, urgency,
expire, replaces, entry, app, image) or "close ID" or "quit". Prints "id N",
and a line for each signal: "closed ID REASON", "action ID KEY",
"token ID TOKEN"."""
import shlex
import sys

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

NAME = "org.freedesktop.Notifications"
PATH = "/org/freedesktop/Notifications"
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
loop = GLib.MainLoop()


def say(*words):
    print(*words, flush=True)


def call(method, args, kind):
    return bus.call_sync(NAME, PATH, NAME, method, args,
        GLib.VariantType(kind) if kind else None, Gio.DBusCallFlags.NONE,
        5000, None)


def send(title, **o):
    hints = {"urgency": GLib.Variant("y", int(o.get("urgency", 1)))}
    if "entry" in o:
        hints["desktop-entry"] = GLib.Variant("s", o["entry"])
    if "transient" in o:
        hints["transient"] = GLib.Variant("b", True)
    if "image" in o:
        colour = bytes.fromhex(o["image"])
        hints["image-data"] = GLib.Variant("(iiibiiay)",
            (8, 8, 24, False, 8, 3, colour * 64))
    actions = [w for a in o.get("actions", "").split(",") if a
        for w in a.split(":")]
    say("id", call("Notify", GLib.Variant("(susssasa{sv}i)",
        (o.get("app", "Tester"), int(o.get("replaces", 0)), "", title,
        o.get("body", ""), actions, hints, int(o.get("expire", -1)))),
        "(u)").unpack()[0])


def signal(_bus, _sender, _path, _iface, name, params):
    v = params.unpack()
    if name == "ActivationToken":
        say("token", *v)
    else:
        say({"NotificationClosed": "closed"}.get(name, "action"), *v)


def line(source, _condition):
    text = source.readline()
    words = shlex.split(text)
    if not text or words[:1] == ["quit"]:
        loop.quit()
        return False
    if words[0] == "send":
        send(words[1], **dict(w.split("=", 1) for w in words[2:]))
    elif words[0] == "close":
        call("CloseNotification", GLib.Variant("(u)", (int(words[1]),)), None)
    return True


bus.signal_subscribe(NAME, NAME, None, PATH, None, Gio.DBusSignalFlags.NONE,
    signal)
GLib.io_add_watch(sys.stdin, GLib.IO_IN | GLib.IO_HUP, line)
loop.run()
