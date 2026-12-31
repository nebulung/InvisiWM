// SPDX-License-Identifier: GPL-2.0-or-later
/* Notifications: the bar is the desktop's notification service
 * (org.freedesktop.Notifications on the session bus), so no other program is
 * needed. This keeps what apps sent; notify_view.h draws it. No Wayland here.
 *
 * One that is shown pops up for a while (live), then stays in the history
 * until it is dismissed, its app takes it back, or NOTIFY_MAX newer ones
 * push it out. Only then is the app told it is closed, so its buttons work in
 * the history too. The history is kept in memory only.
 *
 * If another service already has the name, ours waits for it to go. */
#ifndef VISIWM_NOTIFY_H
#define VISIWM_NOTIFY_H

#include <cairo.h>
#include <gio/gio.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define NOTIFY_MAX 50        /* kept */
#define NOTIFY_ACTIONS 4     /* buttons on one */
#define NOTIFY_MAX_IMAGE 1024  /* pixels across, sent by an app */

enum notify_urgency { NOTIFY_LOW, NOTIFY_NORMAL, NOTIFY_CRITICAL };

struct notify_action {
	char *key, *label;
};

struct notice {
	uint32_t id;
	char *sender;            /* its unique name on the bus */
	guint sender_watch;
	bool sender_gone;        /* nobody to tell of a click */
	char *app, *title;       /* plain text */
	char *body;              /* Pango markup, known to be good; or "" */
	char *icon;              /* a name or a full path; or NULL */
	char *app_id;            /* its .desktop file's name, or NULL */
	cairo_surface_t *image;  /* sent along, or NULL */
	enum notify_urgency urgency;
	bool can_open;           /* has an action for a click on itself */
	struct notify_action actions[NOTIFY_ACTIONS];
	int nactions;
	bool resident;           /* stays when one of its buttons is used */
	bool transient;          /* not for the history */
	time_t when;
	bool live;               /* popped up now */
	bool seen;
	int left;                /* milliseconds more to be live; -1: until
	                          * dismissed */
};

struct notify_settings {
	int seconds;             /* a normal one is live; 0: until dismissed */
	int most;                /* live at once */
	bool quiet;              /* do not disturb: only critical ones pop up */
};

/* Be the service. changed: something to show is different. False if there is
 * no session bus. */
bool notify_start(const struct notify_settings *settings,
	void (*changed)(void));
void notify_stop(void);
void notify_set(const struct notify_settings *settings);
bool notify_present(void);   /* whether we are the one apps talk to */
bool notify_quiet(void);

/* The newest first. A pointer is good until the next changed. */
int notify_count(void);
const struct notice *notify_at(int i);
const struct notice *notify_find(uint32_t id);
int notify_unseen(void);
void notify_all_seen(void);

/* Whether the pointer is on one: the time of those live stands still. */
void notify_hold(bool held);

void notify_dismiss(uint32_t id);
void notify_dismiss_all(void);
/* Use one of its actions: key is an action's, or "default" for a click on the
 * notification. token lets the app bring its window to the front, or NULL. */
void notify_act(uint32_t id, const char *key, const char *token);

/* For tests, and what notify_start is built of. */

/* text, which may have some HTML in it, as Pango markup that is sure to
 * parse: <b>, <i> and <u> kept, links underlined, all else dropped. At most
 * about max bytes of text. Free it with g_free. */
char *notify_markup(const char *text, size_t max);
/* text as one plain line of at most max bytes, cut between characters. */
char *notify_plain(const char *text, size_t max);
/* An image-data hint, (iiibiiay): NULL if it is not what it says. */
cairo_surface_t *notify_image(GVariant *data);
/* What Notify was called with, (susssasa{sv}i). Returns the id. */
uint32_t notify_add(const char *sender, GVariant *params);
/* That many milliseconds went by. */
void notify_pass(int ms);
/* All forgotten, nobody told. */
void notify_forget(void);

#endif
