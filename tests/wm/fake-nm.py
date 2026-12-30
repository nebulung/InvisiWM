#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NetworkManager with a cable, a Wi-Fi card and three networks, on the bus
$DBUS_SYSTEM_BUS_ADDRESS, for the tests: Home is saved and joined, Cafe is
open, and Locked takes the password "rightpass". Prints "ready", then a line
for each thing asked of it."""
import sys
import warnings

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio, GLib

warnings.simplefilter("ignore", DeprecationWarning)
N = "org.freedesktop.NetworkManager"
P = "/org/freedesktop/NetworkManager"
V = GLib.Variant

XML = """<node><interface name="org.freedesktop.DBus.ObjectManager">
<method name="GetManagedObjects"><arg type="a{oa{sa{sv}}}" direction="out"/>
</method></interface>
<interface name="%(n)s">
<method name="ActivateConnection"><arg type="o" direction="in"/>
<arg type="o" direction="in"/><arg type="o" direction="in"/>
<arg type="o" direction="out"/></method>
<method name="AddAndActivateConnection"><arg type="a{sa{sv}}" direction="in"/>
<arg type="o" direction="in"/><arg type="o" direction="in"/>
<arg type="o" direction="out"/><arg type="o" direction="out"/></method>
<method name="DeactivateConnection"><arg type="o" direction="in"/></method>
<signal name="StateChanged"><arg type="u"/></signal>
<property name="WirelessEnabled" type="b" access="readwrite"/>
<property name="State" type="u" access="read"/>
<property name="PrimaryConnectionType" type="s" access="read"/>
<property name="PrimaryConnection" type="o" access="read"/>
</interface>
<interface name="%(n)s.Settings.Connection">
<method name="GetSettings"><arg type="a{sa{sv}}" direction="out"/></method>
<method name="Delete"/></interface>
<interface name="%(n)s.Device.Wireless">
<method name="RequestScan"><arg type="a{sv}" direction="in"/></method>
</interface></node>""" % {"n": N}

aps = {1: ("Home", 80, 0x100), 2: ("Cafe", 60, 0), 3: ("Locked", 40, 0x100)}
saved = {1: "Home"}
live = {}          # number: [access point, saved, state]
wifi = True
count = 1
registered = set()


def say(text):
    print(text, flush=True)


def objects():
    out = {P: {N: {"WirelessEnabled": V("b", wifi)}},
        P + "/Devices/1": {N + ".Device": {"State": V("u", 30)},
            N + ".Device.Wired": {}}}
    active = [a[0] for a in live.values()]
    out[P + "/Devices/2"] = {N + ".Device": {"State": V("u", 100)},
        N + ".Device.Wireless": {
            "ActiveAccessPoint": V("o", "%s/AccessPoint/%d" % (P, active[0])
                if active else "/"),
            "AccessPoints": V("ao", ["%s/AccessPoint/%d" % (P, i)
                for i in aps] if wifi else [])}}
    for i, (name, strength, keys) in aps.items():
        out["%s/AccessPoint/%d" % (P, i)] = {N + ".AccessPoint": {
            "Ssid": V("ay", name.encode()), "Strength": V("y", strength),
            "Flags": V("u", 1 if keys else 0), "RsnFlags": V("u", keys),
            "WpaFlags": V("u", 0)}}
    for i in saved:
        out["%s/Settings/%d" % (P, i)] = {N + ".Settings.Connection": {}}
    for i, (ap, connection, state) in live.items():
        out["%s/ActiveConnection/%d" % (P, i)] = {N + ".Connection.Active": {
            "Id": V("s", aps[ap][0]), "State": V("u", state),
            "Vpn": V("b", False),
            "Connection": V("o", "%s/Settings/%d" % (P, connection)),
            "Devices": V("ao", [P + "/Devices/2"])}}
    return out


def tell():
    bus.emit_signal(None, P, N, "StateChanged", V("(u)", (70,)))


def join(ap, connection, good):
    global count
    count += 1
    n = count
    live.clear()
    live[n] = [ap, connection, 1]
    tell()

    def end():
        if n in live and good:
            live[n][2] = 2
        else:
            live.pop(n, None)
        tell()
    GLib.timeout_add(500, end)
    return "%s/ActiveConnection/%d" % (P, n)


def number(path):
    return int(path.rsplit("/", 1)[1])


def register(path, name):
    if (path, name) not in registered:
        registered.add((path, name))
        bus.register_object(path, info.lookup_interface(name), called, get, put)


def called(c, sender, path, iface, method, args, call):
    a = args.unpack()
    out = None
    if method == "GetManagedObjects":
        out = V("(a{oa{sa{sv}}})", (objects(),))
    elif method == "GetSettings":
        out = V("(a{sa{sv}})", ({"connection": {
            "id": V("s", saved[number(path)]),
            "type": V("s", "802-11-wireless")}, "802-11-wireless": {
            "ssid": V("ay", saved[number(path)].encode())}},))
    elif method == "Delete":
        say("delete " + saved.pop(number(path)))
        tell()
    elif method == "RequestScan":
        say("scan")
    elif method == "ActivateConnection":
        say("activate %s" % aps[number(a[2])][0])
        out = V("(o)", (join(number(a[2]), number(a[0]), True),))
    elif method == "AddAndActivateConnection":
        ap = number(a[2])
        security = a[0].get("802-11-wireless-security", {})
        say("add %s %s %s" % (aps[ap][0], security.get("key-mgmt", "-"),
            security.get("psk", "-")))
        new = max(list(saved) + [1]) + 1
        saved[new] = aps[ap][0]
        register("%s/Settings/%d" % (P, new), N + ".Settings.Connection")
        out = V("(oo)", ("%s/Settings/%d" % (P, new), join(ap, new,
            not aps[ap][2] or security.get("psk") == "rightpass")))
    elif method == "DeactivateConnection":
        say("deactivate %s" % aps[live[number(a[0])][0]][0])
        live.pop(number(a[0]))
        tell()
    call.return_value(out)


def get(c, sender, path, iface, name):
    up = any(a[2] == 2 for a in live.values())
    return {"WirelessEnabled": V("b", wifi), "State": V("u", 70 if up else 20),
        "PrimaryConnectionType": V("s", "802-3-ethernet" if up else ""),
        "PrimaryConnection": V("o", "/")}[name]


def put(c, sender, path, iface, name, value):
    global wifi
    wifi = value.unpack()
    say("wifi %s" % ("on" if wifi else "off"))
    live.clear()
    tell()
    return True


info = Gio.DBusNodeInfo.new_for_xml(XML)
bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
live[1] = [1, 1, 2]
register("/org/freedesktop", "org.freedesktop.DBus.ObjectManager")
register(P, N)
register(P + "/Settings/1", N + ".Settings.Connection")
register(P + "/Devices/2", N + ".Device.Wireless")
loop = GLib.MainLoop()
Gio.bus_own_name_on_connection(bus, N, Gio.BusNameOwnerFlags.NONE,
    lambda *a: say("ready"), lambda *a: sys.exit("no name"))
loop.run()
