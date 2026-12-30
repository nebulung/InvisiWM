#!/usr/bin/env python3
"""A tray icon, as an app's would be, for the tests: a StatusNotifierItem
with a red 16x16 pixmap and a dbusmenu menu. It registers with the watcher
once there is one, prints "registered", then a line for each call it gets
("activate", "event 3", ...), and quits on "quit" on stdin, or when stdin
closes."""
import os
import sys
import warnings

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

warnings.simplefilter("ignore", DeprecationWarning)

ITEM = """<node><interface name="org.kde.StatusNotifierItem">
<property name="Category" type="s" access="read"/>
<property name="Id" type="s" access="read"/>
<property name="Title" type="s" access="read"/>
<property name="Status" type="s" access="read"/>
<property name="IconName" type="s" access="read"/>
<property name="IconPixmap" type="a(iiay)" access="read"/>
<property name="Menu" type="o" access="read"/>
<property name="ItemIsMenu" type="b" access="read"/>
<method name="Activate"><arg type="i"/><arg type="i"/></method>
<method name="SecondaryActivate"><arg type="i"/><arg type="i"/></method>
<method name="ContextMenu"><arg type="i"/><arg type="i"/></method>
<method name="Scroll"><arg type="i"/><arg type="s"/></method>
<signal name="NewStatus"><arg type="s"/></signal>
<signal name="NewIcon"/>
</interface></node>"""

MENU = """<node><interface name="com.canonical.dbusmenu">
<method name="GetLayout"><arg type="i" direction="in"/>
<arg type="i" direction="in"/><arg type="as" direction="in"/>
<arg type="u" direction="out"/><arg type="(ia{sv}av)" direction="out"/>
</method>
<method name="Event"><arg type="i" direction="in"/>
<arg type="s" direction="in"/><arg type="v" direction="in"/>
<arg type="u" direction="in"/></method>
<method name="AboutToShow"><arg type="i" direction="in"/>
<arg type="b" direction="out"/></method>
</interface></node>"""

name = "org.kde.StatusNotifierItem-%d-1" % os.getpid()
status = sys.argv[1] if len(sys.argv) > 1 else "Active"
red = bytes([255, 255, 0, 0]) * 16 * 16  # ARGB, network order


def say(text):
    print(text, flush=True)


def node(id, props, children=()):
    return GLib.Variant("(ia{sv}av)", (id, props,
        [GLib.Variant("(ia{sv}av)", c) for c in children]))


def entry(id, label, **more):
    props = {"label": GLib.Variant("s", label)}
    for k, v in more.items():
        props[k.replace("_", "-")] = v
    return (id, props, [])


def layout(parent):
    if parent == 5:
        return node(5, {}, [entry(6, "Inner")])
    return node(0, {"children-display": GLib.Variant("s", "submenu")}, [
        entry(1, "_Open \"it\" $HOME"),
        (2, {"type": GLib.Variant("s", "separator")}, []),
        entry(3, "Check", toggle_type=GLib.Variant("s", "checkmark"),
            toggle_state=GLib.Variant("i", 1)),
        entry(4, "Disabled", enabled=GLib.Variant("b", False)),
        entry(7, "Hidden", visible=GLib.Variant("b", False)),
        (5, {"label": GLib.Variant("s", "Sub"),
            "children-display": GLib.Variant("s", "submenu")},
            [GLib.Variant("(ia{sv}av)", entry(6, "Inner"))]),
    ])


def item_get(conn, sender, path, iface, prop):
    return {
        "Category": GLib.Variant("s", "ApplicationStatus"),
        "Id": GLib.Variant("s", "fake"),
        "Title": GLib.Variant("s", "Fake"),
        "Status": GLib.Variant("s", status),
        "IconName": GLib.Variant("s", ""),
        "IconPixmap": GLib.Variant("a(iiay)", [(16, 16, red)]),
        "Menu": GLib.Variant("o", "/Menu"),
        "ItemIsMenu": GLib.Variant("b", False),
    }[prop]


def item_call(conn, sender, path, iface, method, params, call):
    say(method.lower() + " " + " ".join(str(p) for p in params.unpack()))
    call.return_value(None)


def menu_call(conn, sender, path, iface, method, params, call):
    if method == "GetLayout":
        call.return_value(GLib.Variant.new_tuple(GLib.Variant("u", 1),
            layout(params.unpack()[0])))
    elif method == "AboutToShow":
        call.return_value(GLib.Variant("(b)", (False,)))
    else:
        say("event %d %s" % params.unpack()[:2])
        call.return_value(None)


bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
bus.register_object("/StatusNotifierItem",
    Gio.DBusNodeInfo.new_for_xml(ITEM).interfaces[0], item_call, item_get,
    None)
bus.register_object("/Menu", Gio.DBusNodeInfo.new_for_xml(MENU).interfaces[0],
    menu_call, None, None)


def register(conn, watcher, owner):
    conn.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem",
        GLib.Variant("(s)", (name,)), None, Gio.DBusCallFlags.NONE, 5000,
        None)
    say("registered")


def owned(conn, n):
    Gio.bus_watch_name_on_connection(bus, "org.kde.StatusNotifierWatcher",
        Gio.BusNameWatcherFlags.NONE, register, None)


Gio.bus_own_name_on_connection(bus, name, Gio.BusNameOwnerFlags.NONE, owned,
    None)
loop = GLib.MainLoop()


def stdin(channel, condition):
    line = sys.stdin.readline()
    if not line or line.strip() == "quit":
        loop.quit()
        return False
    words = line.split()
    if words[0] == "status":
        global status
        status = words[1]
        bus.emit_signal(None, "/StatusNotifierItem",
            "org.kde.StatusNotifierItem", "NewStatus",
            GLib.Variant("(s)", (status,)))
    return True


GLib.io_add_watch(sys.stdin.fileno(), GLib.IO_IN | GLib.IO_HUP, stdin)
loop.run()
