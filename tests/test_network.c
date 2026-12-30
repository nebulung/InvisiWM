// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <string.h>
#include "../bar/network.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

#define N "org.freedesktop.NetworkManager"
#define P "/org/freedesktop/NetworkManager"
#define AP(n, name, strength, flags, rsn) \
	"objectpath '" P "/AccessPoint/" n "': {'" N ".AccessPoint': {" \
	"'Ssid': <b'" name "'>, 'Strength': <byte " strength ">, " \
	"'Flags': <uint32 " flags ">, 'WpaFlags': <uint32 0>, " \
	"'RsnFlags': <uint32 " rsn ">}}, "

static const char objects[] = "@a{oa{sa{sv}}} {"
	"objectpath '" P "': {'" N "': {'WirelessEnabled': <true>}}, "
	"objectpath '" P "/Devices/1': {'" N ".Device': {'State': <uint32 100>}, "
	"'" N ".Device.Wired': @a{sv} {}}, "
	"objectpath '" P "/Devices/3': {'" N ".Device': {'State': <uint32 20>}, "
	"'" N ".Device.Wired': @a{sv} {}}, "   /* no cable */
	"objectpath '" P "/Devices/2': {'" N ".Device': {'State': <uint32 100>}, "
	"'" N ".Device.Wireless': {'ActiveAccessPoint': <objectpath '" P
	"/AccessPoint/2'>, 'AccessPoints': <["
	"objectpath '" P "/AccessPoint/1', '" P "/AccessPoint/2', '" P
	"/AccessPoint/3', '" P "/AccessPoint/4', '" P "/AccessPoint/5', '" P
	"/AccessPoint/6', '" P "/AccessPoint/7', '" P "/AccessPoint/9']>}}, "
	AP("1", "Home", "90", "1", "0x100")   /* stronger, but not the one used */
	AP("2", "Home", "50", "1", "0x100")
	AP("3", "Cafe", "95", "0", "0")
	AP("4", "New", "30", "1", "0x400")
	AP("5", "Work", "99", "1", "0x200")
	AP("6", "Old", "20", "1", "0x500")
	AP("7", "", "80", "0", "0")          /* hides its name */
	"objectpath '" P "/ActiveConnection/1': {'" N ".Connection.Active': {"
	"'Id': <'Desk'>, 'State': <uint32 2>, 'Connection': <objectpath '" P
	"/Settings/1'>, 'Devices': <[objectpath '" P "/Devices/1']>, "
	"'Vpn': <false>}}, "
	"objectpath '" P "/ActiveConnection/2': {'" N ".Connection.Active': {"
	"'Id': <'Home'>, 'State': <uint32 1>, 'Connection': <objectpath '" P
	"/Settings/2'>, 'Devices': <[objectpath '" P "/Devices/2']>, "
	"'Vpn': <false>}}}";

static const struct network *find(const struct network_list *l,
		const char *name) {
	for (int i = 0; i < l->count; i++) {
		if (strcmp(l->n[i].name, name) == 0) {
			return &l->n[i];
		}
	}
	static const struct network none;
	return &none;
}

int main(void) {
	GError *error = NULL;
	GVariant *v = g_variant_parse(NULL, objects, NULL, NULL, &error);
	if (!v) {
		printf("%s\n", error->message);
		return 1;
	}
	const struct network_saved saved[] = {
		{P "/Settings/3", "My old one", "802-11-wireless", "Old"},
		{P "/Settings/4", "Office", "vpn", ""},
	};
	struct network_list l;
	network_parse(v, saved, 2, &l);
	CHECK(l.there && l.wifi && l.wifi_on && l.count == 7);
	/* The cable, the VPN, then Wi-Fi: in use, saved, the strongest. */
	const char *const want[] = {"Desk", "Office", "Home", "Old", "Cafe",
		"Work", "New"};
	for (int i = 0; i < 7 && i < l.count; i++) {
		CHECK(strcmp(l.n[i].name, want[i]) == 0 || (printf("%d: %s\n", i,
			l.n[i].name), false));
	}
	const struct network *n = find(&l, "Desk");
	CHECK(n->kind == NETWORK_WIRED && n->active && !n->busy &&
		strcmp(n->live, P "/ActiveConnection/1") == 0);
	n = find(&l, "Home");
	CHECK(!n->active && n->busy && n->saved && n->strength == 50 &&
		strcmp(n->ap, P "/AccessPoint/2") == 0 &&
		strcmp(n->connection, P "/Settings/2") == 0);
	n = find(&l, "Old");
	CHECK(n->saved && n->secure && !n->sae &&
		strcmp(n->connection, P "/Settings/3") == 0);
	n = find(&l, "New");
	CHECK(n->secure && n->sae && !n->saved);
	n = find(&l, "Cafe");
	CHECK(!n->secure && !n->other && !n->saved);
	n = find(&l, "Work");
	CHECK(!n->secure && n->other);
	n = find(&l, "Office");
	CHECK(n->kind == NETWORK_VPN && !n->active && n->saved);
	g_variant_unref(v);

	network_parse(NULL, NULL, 0, &l);
	CHECK(!l.there && l.count == 0);
	v = g_variant_ref_sink(g_variant_new_string("nonsense"));
	network_parse(v, NULL, 0, &l);
	CHECK(!l.there);
	g_variant_unref(v);

	/* More than there is room for: the weak ones go, what is in use stays. */
	GString *s = g_string_new("@a{oa{sa{sv}}} {objectpath '" P "': {'" N
		"': {'WirelessEnabled': <true>}}, ");
	GString *paths = g_string_new("");
	for (int i = 10; i < 70; i++) {
		g_string_append_printf(s, "objectpath '" P "/AccessPoint/%d': {'" N
			".AccessPoint': {'Ssid': <b'n%d'>, 'Strength': <byte %d>}}, ", i, i,
			i);
		g_string_append_printf(paths, "%s'" P "/AccessPoint/%d'",
			i > 10 ? ", " : "objectpath ", i);
	}
	g_string_append_printf(s, "objectpath '" P "/Devices/2': {'" N
		".Device': @a{sv} {}, '" N ".Device.Wireless': {'AccessPoints': <[%s]>,"
		" 'ActiveAccessPoint': <objectpath '" P "/AccessPoint/10'>}}, "
		"objectpath '" P "/ActiveConnection/2': {'" N ".Connection.Active': {"
		"'State': <uint32 2>, 'Devices': <[objectpath '" P "/Devices/2']>}}}",
		paths->str);
	v = g_variant_parse(NULL, s->str, NULL, NULL, &error);
	if (!v) {
		printf("%s\n", error->message);
		return 1;
	}
	network_parse(v, NULL, 0, &l);
	CHECK(l.count == NETWORKS && find(&l, "n10")->active &&
		find(&l, "n69")->strength == 69 && !find(&l, "n11")->name[0]);
	g_variant_unref(v);
	g_string_free(s, true);
	g_string_free(paths, true);
	return failures ? 1 : 0;
}
