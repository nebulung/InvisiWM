// SPDX-License-Identifier: GPL-2.0-or-later
/* Drop-down apps: a key starts the app, then hides and shows its window at
 * an edge of the screen. Nothing runs until the key is first pressed.
 *
 * A window belongs to a drop-down if its process carries the mark put in
 * the environment when the app was started; an app that hands its window to
 * a process already running is known by its app id instead. The window is on
 * every workspace, above the others, and in no list of windows: only its
 * key, or closing it, does anything to it. */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "server.h"
#include "frame.h"

#define MARK "VISIWM_DROPDOWN"
#define START_TIME 15000 /* ms an app has to show its window */
#define SLIDE_TIME 160   /* ms from the edge to its place */
#define SLIDE_STEP 8

struct dropdown {
	struct wl_list link;       /* server->dropdowns */
	struct visiwm_server *server;
	char *name;
	struct view *view;         /* its window, or NULL */
	bool starting;             /* its window hasn't come yet */
	int64_t started;           /* ms */
	unsigned mark;             /* tells one start from another */
	char output[64];           /* the monitor it is on */

	/* How far out past the edge it is, 0 to 1, and the slide from
	 * slide_from that began at slide_start, if one is on. */
	double out, slide_from;
	bool sliding, leaving;
	int64_t slide_start;
	struct wl_event_source *timer;
};

static int64_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static const struct dropdown_spec *spec_of(const struct dropdown *dd) {
	return dropdown_find(&dd->server->settings.dropdowns, dd->name);
}

/* ---- Its place -------------------------------------------------------- */

static struct wlr_output *output_named(struct visiwm_server *server,
		const char *name) {
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		if (strcmp(o->wlr_output->name, name) == 0 &&
				wlr_output_layout_get(server->output_layout,
					o->wlr_output)) {
			return o->wlr_output;
		}
	}
	return NULL;
}

/* Settle which monitor it comes up on. */
static void pick_output(struct dropdown *dd) {
	struct visiwm_server *server = dd->server;
	const struct dropdown_spec *s = spec_of(dd);
	const char *want = s && s->monitor ? s->monitor : "Mouse";
	struct wlr_output *o = NULL;
	if (strcasecmp(want, "Active") == 0) {
		o = output_named(server, active_output_name(server));
	} else if (strcasecmp(want, "Mouse") != 0) {
		o = find_monitor(server, want);
	}
	if (!o) {
		o = wlr_output_layout_output_at(server->output_layout,
			server->cursor->x, server->cursor->y);
	}
	if (!o) {
		o = output_named(server, active_output_name(server));
	}
	snprintf(dd->output, sizeof(dd->output), "%s", o ? o->name : "");
}

static struct dropdown_box room(struct dropdown *dd) {
	struct wlr_output *o = output_named(dd->server, dd->output);
	if (!o) {
		pick_output(dd);
		o = output_named(dd->server, dd->output);
	}
	struct wlr_box b = o ? output_usable(dd->server, o) : (struct wlr_box){0};
	return (struct dropdown_box){b.x, b.y, b.width, b.height};
}

static enum frame_attach attach_for(const struct dropdown_spec *s) {
	static const enum frame_attach edges[] = {
		[DROPDOWN_TOP] = FRAME_ATTACH_TOP,
		[DROPDOWN_BOTTOM] = FRAME_ATTACH_BOTTOM,
		[DROPDOWN_LEFT] = FRAME_ATTACH_LEFT,
		[DROPDOWN_RIGHT] = FRAME_ATTACH_RIGHT,
	};
	return s->gap > 0 ? FRAME_ATTACH_FLOAT : edges[s->edge];
}

/* Its outer size, as drawn now: an app may not take the size it is given,
 * and then stays at its edge all the same. */
static struct wlr_box outer_now(struct view *view) {
	struct wlr_box g;
	view->impl->get_geometry(view, &g);
	struct theme_box b = frame_border(view->frame);
	return (struct wlr_box){0, 0, g.width + b.left + b.right,
		g.height + b.top + b.bottom};
}

static void place(struct dropdown *dd) {
	const struct dropdown_spec *s = spec_of(dd);
	struct dropdown_box area = room(dd);
	if (!dd->view || !dd->view->mapped || !s || area.width <= 0) {
		return;
	}
	struct wlr_box size = outer_now(dd->view);
	int x, y, fx, fy;
	dropdown_place(s, area, size.width, size.height, dd->out, &x, &y);
	frame_get_position(dd->view->frame, &fx, &fy);
	if (x != fx || y != fy) {
		frame_set_position(dd->view->frame, x, y);
	}
}

/* Ask the app for the size the settings say. */
static void resize(struct dropdown *dd) {
	const struct dropdown_spec *s = spec_of(dd);
	struct dropdown_box area = room(dd);
	if (!dd->view || !s || area.width <= 0) {
		return;
	}
	frame_set_attach(dd->view->frame, attach_for(s));
	struct theme_box b = frame_border(dd->view->frame);
	int w, h;
	dropdown_size(s, area, &w, &h);
	w -= b.left + b.right;
	h -= b.top + b.bottom;
	dd->view->impl->set_size(dd->view, w < 1 ? 1 : w, h < 1 ? 1 : h);
}

/* ---- Sliding ---------------------------------------------------------- */

/* Whether sliding out would cross another monitor: then it just appears. */
static bool has_neighbour(struct dropdown *dd) {
	const struct dropdown_spec *s = spec_of(dd);
	struct wlr_output *own = output_named(dd->server, dd->output);
	if (!s || !own) {
		return true;
	}
	struct dropdown_box area = room(dd);
	struct wlr_box size = outer_now(dd->view), hit;
	dropdown_place(s, area, size.width, size.height, 1, &size.x, &size.y);
	struct visiwm_output *o;
	wl_list_for_each(o, &dd->server->outputs, link) {
		struct wlr_box box = output_box(dd->server, o->wlr_output);
		if (o->wlr_output != own && wlr_output_layout_get(
				dd->server->output_layout, o->wlr_output) &&
				wlr_box_intersection(&hit, &box, &size)) {
			return true;
		}
	}
	return false;
}

static void slide_end(struct dropdown *dd) {
	dd->sliding = false;
	dd->out = dd->leaving ? 1 : 0;
	if (dd->timer) {
		wl_event_source_timer_update(dd->timer, 0);
	}
	if (dd->view && dd->leaving && dd->view->frame->iconified) {
		wlr_scene_node_set_enabled(&dd->view->frame->tree->node, false);
	}
	place(dd);
	pointer_refresh_later(dd->server);
}

static int slide_step(void *data) {
	struct dropdown *dd = data;
	double p = (double)(now_ms() - dd->slide_start) / SLIDE_TIME;
	if (!dd->sliding || p >= 1 || !dd->view) {
		slide_end(dd);
		return 0;
	}
	double to = dd->leaving ? 1 : 0, left = 1 - p;
	dd->out = to + (dd->slide_from - to) * left * left * left;
	place(dd);
	wl_event_source_timer_update(dd->timer, SLIDE_STEP);
	return 0;
}

static void slide(struct dropdown *dd, bool leaving) {
	dd->leaving = leaving;
	if (!dd->server->settings.dropdown_slide || has_neighbour(dd) ||
			session_locked(dd->server)) {
		slide_end(dd);
		return;
	}
	if (!dd->timer) {
		dd->timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(dd->server->wl_display), slide_step, dd);
	}
	dd->sliding = dd->timer != NULL;
	dd->slide_from = dd->out;
	dd->slide_start = now_ms();
	if (!dd->sliding) {
		slide_end(dd);
		return;
	}
	slide_step(dd);
}

/* ---- Shown and hidden ------------------------------------------------- */

void dropdown_coming(struct view *view) {
	struct dropdown *dd = view->dropdown;
	/* Turned round on its way out, it stays on that monitor. */
	if (!dd->sliding) {
		pick_output(dd);
		dd->out = 1;
	}
	resize(dd);
	slide(dd, false);
}

void dropdown_going(struct view *view) {
	struct dropdown *dd = view->dropdown;
	wlr_scene_node_set_enabled(&view->frame->tree->node, true);
	slide(dd, true);
}

void dropdown_committed(struct view *view) {
	if (view->dropdown && view->mapped) {
		place(view->dropdown);
	}
}

/* ---- Its window ------------------------------------------------------- */

/* Whether process pid was started with the mark for dd. */
static bool has_mark(const struct dropdown *dd, pid_t pid) {
	char path[64], want[DROPDOWN_NAME_MAX + 40];
	if (pid <= 1) {
		return false;
	}
	snprintf(path, sizeof(path), "/proc/%ld/environ", (long)pid);
	int len = snprintf(want, sizeof(want), MARK "=%s:%u", dd->name, dd->mark);
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	FILE *f = fd >= 0 ? fdopen(fd, "r") : NULL;
	if (!f) {
		if (fd >= 0) {
			close(fd);
		}
		return false;
	}
	/* One variable at a time; a long one is only read past. */
	bool found = false;
	int c, n = 0;
	while (!found && (c = fgetc(f)) != EOF) {
		if (c == '\0') {
			found = n == len;
			n = 0;
		} else {
			n = n >= 0 && n < len && c == want[n] ? n + 1 : -1;
		}
	}
	fclose(f);
	return found;
}

/* Whether app_id could be the app command runs, when nothing better tells:
 * "org.gnome.Terminal" for gnome-terminal, "foot" for footclient. */
static bool sounds_like(const char *app_id, const char *command) {
	const char *dot = app_id ? strrchr(app_id, '.') : NULL;
	const char *app = dot ? dot + 1 : app_id;
	size_t end = strcspn(command, " \t;&|"), at = end;
	while (at > 0 && command[at - 1] != '/') {
		at--;
	}
	size_t n = app ? strlen(app) : 0, len = end - at;
	return n >= 3 && n <= len &&
		(strncasecmp(command + at, app, n) == 0 ||
		strncasecmp(command + end - n, app, n) == 0);
}

static const char *command_of(const struct dropdown *dd) {
	const struct dropdown_spec *s = spec_of(dd);
	return !s ? NULL : s->command ? s->command :
		strcasecmp(s->name, DROPDOWN_TERMINAL) == 0 ?
		dd->server->settings.terminal : NULL;
}

static bool is_window_of(struct dropdown *dd, struct view *view, pid_t pid) {
	const struct dropdown_spec *s = spec_of(dd);
	const char *app_id = view->impl->get_app_id(view);
	const char *command = command_of(dd);
	if (!s || !command) {
		return false;
	}
	if (s->app_id) {
		return app_id && strcasecmp(app_id, s->app_id) == 0;
	}
	return has_mark(dd, pid) || sounds_like(app_id, command);
}

bool dropdown_claim(struct view *view) {
	if (view->dropdown) {
		return true;
	}
	struct dropdown *dd, *found = NULL;
	pid_t pid = 0;
	wl_list_for_each(dd, &view->server->dropdowns, link) {
		if (!dd->starting || dd->view ||
				now_ms() - dd->started > START_TIME) {
			continue;
		}
		if (!pid) {
			pid = view->impl->get_pid(view);
		}
		if (is_window_of(dd, view, pid) &&
				!view->impl->get_parent(view)) {
			found = dd;
			break;
		}
	}
	if (!found) {
		return false;
	}
	found->starting = false;
	found->view = view;
	view->dropdown = found;
	if (view->rule_decor < 0) {
		view->rule_decor = 1;
	}
	pick_output(found);
	frame_set_attach(view->frame, attach_for(spec_of(found)));
	view->impl->update_decoration(view);
	if (view->impl->set_tiled) {
		view->impl->set_tiled(view, true);
	}
	resize(found);
	return true;
}

/* What it may do: its place is the settings', so only close and hide. */
static void hold(struct view *view) {
	view->rule_deny = RULE_DENY_MAXIMIZE | RULE_DENY_FULLSCREEN |
		RULE_DENY_ICONIFY | RULE_DENY_ACTIVATE | RULE_DENY_MOVE |
		RULE_DENY_RESIZE;
	view->rule_allowed = RULE_ACT_CLOSE | RULE_ACT_ICONIFY;
}

void dropdown_map(struct view *view, const struct rule_props *rp) {
	struct visiwm_server *server = view->server;
	struct frame *f = view->frame;
	view->mapped = true;
	f->workspace = server->workspace;
	f->sticky = true;
	frame_set_scale(f, frame_scale(server));
	apply_window_rules(view, rp);
	hold(view);
	frame_set_dialog(view);
	frame_update(f);
	view_set_layer(view, FRAME_LAYER_ABOVE);
	/* Focusing an iconified window brings it back, here from the edge. */
	f->iconified = true;
	focus_raise(view);
}

/* It is a window like any other from now on. */
static void release(struct dropdown *dd) {
	struct view *view = dd->view;
	dd->sliding = false;
	dd->out = 0;
	place(dd);
	if (dd->timer) {
		wl_event_source_timer_update(dd->timer, 0);
	}
	dd->view = NULL;
	view->dropdown = NULL;
	view->rule_deny = 0;
	view->rule_allowed = RULE_ACT_ALL;
	wlr_scene_node_set_enabled(&view->frame->tree->node,
		!view->frame->iconified);
	if (view->impl->set_tiled) {
		view->impl->set_tiled(view, false);
	}
	frame_set_attach(view->frame, FRAME_ATTACH_NONE);
	view_set_layer(view, FRAME_LAYER_NORMAL);
	view_set_sticky(view, false);
	foreign_sync(dd->server);
}

void dropdown_gone(struct view *view) {
	struct dropdown *dd = view->dropdown;
	if (!dd) {
		return;
	}
	view->dropdown = NULL;
	view->frame->sticky = false;
	frame_set_attach(view->frame, FRAME_ATTACH_NONE);
	dd->view = NULL;
	dd->sliding = false;
	if (dd->timer) {
		wl_event_source_timer_update(dd->timer, 0);
	}
}

/* ---- The key, and the settings ---------------------------------------- */

void dropdown_toggle(struct visiwm_server *server, const char *name) {
	const struct dropdown_spec *s =
		dropdown_find(&server->settings.dropdowns, name);
	if (!s) {
		wlr_log(WLR_ERROR, "ToggleDropDown: no drop-down app called \"%s\"",
			name);
		return;
	}
	struct dropdown *dd = NULL, *it;
	wl_list_for_each(it, &server->dropdowns, link) {
		if (strcasecmp(it->name, s->name) == 0) {
			dd = it;
		}
	}
	if (!dd) {
		dd = calloc(1, sizeof(*dd));
		if (!dd) {
			return;
		}
		dd->server = server;
		dd->name = strdup(s->name);
		wl_list_insert(&server->dropdowns, &dd->link);
	}
	if (dd->view && dd->view->mapped) {
		if (dd->view->frame->iconified) {
			focus_raise(dd->view);
		} else {
			view_iconify(dd->view);
		}
		return;
	}
	const char *command = command_of(dd);
	if (!command) {
		wlr_log(WLR_ERROR, "ToggleDropDown: %s has no Command", s->name);
		return;
	}
	if (dd->view || (dd->starting && now_ms() - dd->started < START_TIME)) {
		return; /* on its way */
	}
	dd->starting = true;
	dd->started = now_ms();
	dd->mark = ++server->dropdown_marks;
	char value[DROPDOWN_NAME_MAX + 20];
	snprintf(value, sizeof(value), "%s:%u", dd->name, dd->mark);
	spawn_with(command, MARK, value);
}

bool dropdown_refuses(enum action_type type) {
	switch (type) {
	case ACTION_LOWER: case ACTION_RAISELOWER: case ACTION_SENDTODESKTOP:
	case ACTION_TAKETODESKTOP: case ACTION_MOVECLIENTREL:
	case ACTION_DETACH: case ACTION_DETACHSPLITHORZ:
	case ACTION_DETACHSPLITVERT: case ACTION_TOGGLEMARKED:
	case ACTION_ATTACHMARKED: case ACTION_TOGGLETAGGED:
	case ACTION_ATTACHCLIENTINNEXTFRAME: case ACTION_ATTACHCLIENTINPREVFRAME:
	case ACTION_GROUPINGDRAG:
		return true;
	default:
		return false;
	}
}

void dropdowns_arrange(struct visiwm_server *server) {
	struct dropdown *dd;
	wl_list_for_each(dd, &server->dropdowns, link) {
		if (dd->view && dd->view->mapped) {
			resize(dd);
			place(dd);
		}
	}
}

void dropdowns_configure(struct visiwm_server *server) {
	struct dropdown *dd;
	wl_list_for_each(dd, &server->dropdowns, link) {
		if (!dd->view) {
			continue;
		}
		if (!spec_of(dd)) {
			release(dd);
			continue;
		}
		struct view *view = dd->view;
		if (view->mapped) {
			struct rule_props rp;
			rules_match(&server->settings.rules,
				view->impl->get_app_id(view), view->impl->get_title(view),
				view->impl->get_type(view), RULE_ON_RELOAD, false, &rp);
			apply_window_rules(view, &rp);
			hold(view);
			if (!view->frame->iconified) {
				pick_output(dd);
			}
		}
	}
	dropdowns_arrange(server);
}

void dropdowns_finish(struct visiwm_server *server) {
	struct dropdown *dd, *tmp;
	wl_list_for_each_safe(dd, tmp, &server->dropdowns, link) {
		if (dd->view) {
			dd->view->dropdown = NULL;
		}
		if (dd->timer) {
			wl_event_source_remove(dd->timer);
		}
		wl_list_remove(&dd->link);
		free(dd->name);
		free(dd);
	}
}
