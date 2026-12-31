// SPDX-License-Identifier: GPL-2.0-or-later
/* What is playing, and pausing and skipping it: any player that speaks MPRIS
 * (org.mpris.MediaPlayer2) on the session bus, as browsers and most players
 * do. Only for the systembar's volume panel and menu, so it asks nothing
 * until they open. */
#ifndef VISIWM_MEDIA_H
#define VISIWM_MEDIA_H

#include <gio/gio.h>
#include <stdbool.h>

#define MEDIA_PLAYERS 12

enum media_button { MEDIA_PREVIOUS, MEDIA_PLAY, MEDIA_NEXT, MEDIA_BUTTONS };

struct media_player {
	char owner[64];          /* its unique name on the bus */
	char title[256], artist[128];
	bool playing, stopped;   /* neither: paused */
	bool can[MEDIA_BUTTONS];
	unsigned turn;           /* the last to start has the highest */
};

/* A player's properties, from GetAll's a{sv}. False if there is nothing in
 * it to show. owner and turn are left alone. */
bool media_parse(GVariant *properties, struct media_player *out);
/* The one to show of n: playing before paused, then the last to start; or
 * NULL. */
const struct media_player *media_pick(const struct media_player *p, int n);

/* Keep an eye on the players from now on, or stop. changed is called with
 * each change. */
void media_watch(bool on, void (*changed)(void));
/* What to show, or NULL. */
const struct media_player *media_now(void);
void media_press(const struct media_player *p, enum media_button button);

/* For a helper that prints a menu and ends; these wait. */
bool media_read_now(struct media_player *out);
bool media_press_now(enum media_button button);

#endif
