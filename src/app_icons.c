// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "app_icons.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "decode.h"
#include "server.h"

#define MAX_KEPT 128
#define MAX_APP_ID 255        /* longer is no app's */
#define FIND_CPU_SECONDS 5
#define FIND_TIMEOUT 10000    /* ms */

struct app_icon {
	char *app_id;
	int px;
	bool done;
	cairo_surface_t *surface;  /* NULL: not found, or not yet */
};

/* One is looked for at a time, the oldest first. */
struct app_icons {
	struct app_icon kept[MAX_KEPT];
	size_t len;
	struct decode_job *job;    /* for the first not done; NULL: none */
	struct wl_event_source *readable, *timer;
};

static void find_next(struct visiwm_server *server);

static struct app_icon *first_waiting(struct app_icons *icons) {
	for (size_t i = 0; i < icons->len; i++) {
		if (!icons->kept[i].done) {
			return &icons->kept[i];
		}
	}
	return NULL;
}

/* End the job. The icon, if it was ready. */
static cairo_surface_t *end_job(struct app_icons *icons, char *err,
		size_t err_len) {
	wl_event_source_remove(icons->readable);
	wl_event_source_remove(icons->timer);
	cairo_surface_t *s = decode_finish(icons->job, err, err_len);
	icons->job = NULL;
	return s;
}

static int job_done(void *data) {
	struct visiwm_server *server = data;
	struct app_icon *icon = first_waiting(server->app_icons);
	char err[256] = "";
	icon->surface = end_job(server->app_icons, err, sizeof(err));
	icon->done = true;
	if (!icon->surface) {
		wlr_log(WLR_DEBUG, "No icon for \"%s\": %s", icon->app_id, err);
	}
	find_next(server);
	cycle_update(server);
	return 0;
}

static int job_readable(int fd, uint32_t mask, void *data) {
	struct visiwm_server *server = data;
	if (decode_read(server->app_icons->job)) {
		job_done(server);
	}
	return 0;
}

static void find_next(struct visiwm_server *server) {
	struct app_icons *icons = server->app_icons;
	struct app_icon *icon;
	while (!icons->job && (icon = first_waiting(icons))) {
		char err[256];
		icons->job = decode_start_icon(icon->app_id, icon->px,
			FIND_CPU_SECONDS, err, sizeof(err));
		if (!icons->job) {
			wlr_log(WLR_ERROR, "No icon for \"%s\": %s", icon->app_id, err);
			icon->done = true;
			continue;
		}
		struct wl_event_loop *loop =
			wl_display_get_event_loop(server->wl_display);
		icons->readable = wl_event_loop_add_fd(loop, decode_fd(icons->job),
			WL_EVENT_READABLE, job_readable, server);
		icons->timer = wl_event_loop_add_timer(loop, job_done, server);
		wl_event_source_timer_update(icons->timer, FIND_TIMEOUT);
	}
}

static void drop(struct app_icon *icon) {
	free(icon->app_id);
	if (icon->surface) {
		cairo_surface_destroy(icon->surface);
	}
}

/* Room for one more: the oldest found goes. */
static bool make_room(struct app_icons *icons) {
	if (icons->len < MAX_KEPT) {
		return true;
	}
	for (size_t i = 0; i < icons->len; i++) {
		if (icons->kept[i].done) {
			drop(&icons->kept[i]);
			memmove(&icons->kept[i], &icons->kept[i + 1],
				(--icons->len - i) * sizeof(icons->kept[0]));
			return true;
		}
	}
	return false; /* a window that keeps changing its name */
}

cairo_surface_t *app_icon(struct visiwm_server *server, const char *app_id,
		int size, double scale) {
	int px = (int)ceil(size * scale);
	app_id = app_id && strlen(app_id) <= MAX_APP_ID ? app_id : "";
	if (px < 1 || px > DECODE_MAX_ICON) {
		return NULL;
	}
	if (!server->app_icons) {
		server->app_icons = calloc(1, sizeof(*server->app_icons));
	}
	struct app_icons *icons = server->app_icons;
	for (size_t i = 0; i < icons->len; i++) {
		if (icons->kept[i].px == px &&
				strcmp(icons->kept[i].app_id, app_id) == 0) {
			return icons->kept[i].surface;
		}
	}
	if (make_room(icons)) {
		icons->kept[icons->len++] =
			(struct app_icon){ .app_id = strdup(app_id), .px = px };
		find_next(server);
	}
	return NULL;
}

void app_icons_clear(struct visiwm_server *server) {
	struct app_icons *icons = server->app_icons;
	if (!icons) {
		return;
	}
	if (icons->job) {
		char err[256];
		cairo_surface_t *s = end_job(icons, err, sizeof(err));
		if (s) {
			cairo_surface_destroy(s);
		}
	}
	for (size_t i = 0; i < icons->len; i++) {
		drop(&icons->kept[i]);
	}
	free(icons);
	server->app_icons = NULL;
}
