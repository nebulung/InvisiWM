// SPDX-License-Identifier: GPL-2.0-or-later
/* The networks there are, and joining and leaving them, by NetworkManager
 * on the system bus. Only for the systembar's network panel and menu, so it
 * asks nothing until they open: the icon on the bar is status.c's. */
#ifndef INVISIWM_NETWORK_H
#define INVISIWM_NETWORK_H

#include <gio/gio.h>
#include <stdbool.h>

#define NETWORKS 24
#define NETWORK_PATH 160

enum network_kind { NETWORK_WIRED, NETWORK_VPN, NETWORK_WIFI };

struct network {
	enum network_kind kind;
	char name[128];
	int strength;            /* Wi-Fi's, 0..100 */
	bool secure;             /* it takes a password */
	bool sae;                /* WPA3's kind only */
	bool other;              /* it takes more than that: 802.1X, or WEP */
	bool saved;              /* NetworkManager knows how to join it */
	bool active, busy;       /* joined; or on the way to be */
	/* D-Bus paths; "" for none. live: the active connection. */
	char device[NETWORK_PATH], ap[NETWORK_PATH], connection[NETWORK_PATH];
	char live[NETWORK_PATH];
};

struct network_list {
	bool there;              /* NetworkManager answered */
	bool wifi, wifi_on;      /* there is a Wi-Fi card; it is switched on */
	struct network n[NETWORKS];
	int count;               /* those in use first, then the ones saved */
};

/* A connection NetworkManager has saved. */
struct network_saved {
	char path[NETWORK_PATH], name[128], type[48], ssid[128];
};

/* The list, from GetManagedObjects' a{oa{sa{sv}}}. */
void network_parse(GVariant *objects, const struct network_saved *saved,
	int nsaved, struct network_list *out);

/* Keep the list fresh from now on, looking for Wi-Fi networks; or stop.
 * changed is called with each change. */
void network_watch(bool on, void (*changed)(void));
const struct network_list *network_now(void);
/* What went wrong last, for people, or "". */
const char *network_error(void);

/* Join it. password: for one that is secure and not saved, else NULL. */
void network_join(const struct network *n, const char *password);
void network_leave(const struct network *n);
void network_wifi(bool on);

/* For a helper that prints a menu and ends; these wait. */
void network_read_now(struct network_list *out);
bool network_leave_now(const char *live);
bool network_wifi_now(bool on);

#endif
