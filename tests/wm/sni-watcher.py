#!/usr/bin/env python3
"""Another program's tray watcher, for the tests: it holds
org.kde.StatusNotifierWatcher, keeps what registers with it, prints
"watching" once it has the name, and quits on "quit" on stdin."""
import sys
import warnings

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

warnings.simplefilter("ignore", DeprecationWarning)

XML = """<node><interface name="org.kde.StatusNotifierWatcher">
<method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
<method name="RegisterStatusNotifierHost"><arg type="s" direction="in"/></method>
<property name="RegisteredStatusNotifierItems" type="as" access="read"/>
<property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
<property name="ProtocolVersion" type="i" access="read"/>
<signal name="StatusNotifierItemRegistered"><arg type="s"/></signal>
<signal name="StatusNotifierItemUnregistered"><arg type="s"/></signal>
</interface></node>"""

items = []
bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)


def call(conn, sender, path, iface, method, params, invocation):
    if method == "RegisterStatusNotifierItem":
        service = params.unpack()[0]
        if not service.startswith("/"):
            service += "/StatusNotifierItem"
        items.append(service)
        conn.emit_signal(None, path, iface, "StatusNotifierItemRegistered",
            GLib.Variant("(s)", (service,)))
    invocation.return_value(None)


def get(conn, sender, path, iface, prop):
    return {"RegisteredStatusNotifierItems": GLib.Variant("as", items),
        "IsStatusNotifierHostRegistered": GLib.Variant("b", True),
        "ProtocolVersion": GLib.Variant("i", 0)}[prop]


bus.register_object("/StatusNotifierWatcher",
    Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call, get, None)
Gio.bus_own_name_on_connection(bus, "org.kde.StatusNotifierWatcher",
    Gio.BusNameOwnerFlags.DO_NOT_QUEUE,
    lambda c, n: print("watching", flush=True), None)
loop = GLib.MainLoop()
GLib.io_add_watch(sys.stdin.fileno(), GLib.IO_IN | GLib.IO_HUP,
    lambda ch, cond: loop.quit())
loop.run()
