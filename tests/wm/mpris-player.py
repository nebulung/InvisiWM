#!/usr/bin/env python3
"""A music player, as one would be on the session bus, for the tests: MPRIS
with three songs. Prints "ready", then each call it gets, and quits when stdin
closes. Arguments: its name; "paused" to start so."""
import sys
import warnings

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

warnings.simplefilter("ignore", DeprecationWarning)

XML = """<node><interface name="org.mpris.MediaPlayer2.Player">
<method name="PlayPause"/><method name="Next"/><method name="Previous"/>
<property name="PlaybackStatus" type="s" access="read"/>
<property name="Metadata" type="a{sv}" access="read"/>
<property name="CanControl" type="b" access="read"/>
<property name="CanPlay" type="b" access="read"/>
<property name="CanPause" type="b" access="read"/>
<property name="CanGoNext" type="b" access="read"/>
<property name="CanGoPrevious" type="b" access="read"/>
</interface></node>"""
IFACE = "org.mpris.MediaPlayer2.Player"
SONGS = ["First _Song", "Second Song", "Last Song"]

name = sys.argv[1]
playing = "paused" not in sys.argv[2:]
song = 0
loop = GLib.MainLoop()


def get(conn, sender, path, iface, prop):
    return {
        "PlaybackStatus": GLib.Variant("s", "Playing" if playing else
            "Paused"),
        "Metadata": GLib.Variant("a{sv}", {
            "xesam:title": GLib.Variant("s", SONGS[song]),
            "xesam:artist": GLib.Variant("as", [name.title(), "Others"])}),
        "CanGoNext": GLib.Variant("b", song < len(SONGS) - 1),
        "CanGoPrevious": GLib.Variant("b", song > 0),
    }.get(prop, GLib.Variant("b", True))


def call(conn, sender, path, iface, method, args, inv):
    global playing, song
    print(method, flush=True)
    if method == "PlayPause":
        playing = not playing
    else:
        song += 1 if method == "Next" else -1
    inv.return_value(None)
    conn.emit_signal(None, path, "org.freedesktop.DBus.Properties",
        "PropertiesChanged", GLib.Variant("(sa{sv}as)", (IFACE, {},
        ["PlaybackStatus", "Metadata"])))


bus = Gio.bus_get_sync(Gio.BusType.SESSION)
bus.register_object("/org/mpris/MediaPlayer2",
    Gio.DBusNodeInfo.new_for_xml(XML).interfaces[0], call, get, None)
Gio.bus_own_name_on_connection(bus, "org.mpris.MediaPlayer2." + name,
    Gio.BusNameOwnerFlags.NONE, lambda *a: print("ready", flush=True),
    lambda *a: loop.quit())
GLib.io_add_watch(GLib.IOChannel.unix_new(0), GLib.PRIORITY_DEFAULT,
    GLib.IOCondition.HUP | GLib.IOCondition.IN, lambda *a: loop.quit())
loop.run()
