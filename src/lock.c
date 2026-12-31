// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. Locking the session (ext-session-lock: swaylock and others),
 * and idle: telling idle daemons about activity, and idle inhibitors.
 *
 * Locking is security-sensitive (docs/feature-plan.md §19), so it fails
 * closed:
 * - The moment a lock is asked for, every window, panel and popup is
 *   hidden and an opaque cover goes over each monitor. The locker hears
 *   "locked" only once each lit monitor has drawn a frame like that.
 * - While locked, no window or panel can get the keyboard or the pointer:
 *   input goes only to the lock surfaces, and no binding runs. Only the
 *   switch to another virtual terminal still works.
 * - Only the locker's unlock request unlocks. If the locker dies without
 *   one, the session stays locked (the cover turns to Lock Abandoned), and
 *   a new locker may take over: run it from another terminal with this
 *   session's WAYLAND_DISPLAY.
 * - A second locker is refused while a live one holds the lock.
 */

#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <pango/pangocairo.h>
#include "server.h"

struct lock_surface {
	struct wl_list link;
	struct visiwm_lock *lock;
	struct wlr_session_lock_surface_v1 *wlr;
	struct wlr_scene_tree *tree;
	struct wl_listener map, destroy;
};

struct visiwm_lock {
	struct visiwm_server *server;
	struct wlr_session_lock_v1 *wlr;   /* NULL once the locker died */
	bool confirmed;                    /* "locked" was sent */
	struct wl_list surfaces;           /* struct lock_surface */
	struct wlr_scene_tree *covers;
	struct wl_listener new_surface, unlock, destroy;
};

bool session_locked(struct visiwm_server *server) {
	return server->lock != NULL;
}

/* ---- The lock program's look ----------------------------------------------- */

/* The family that font comes to on this system. swaylock takes one name, not
 * a list to choose from. */
static char *font_family(const char *font) {
	PangoFontMap *map = pango_cairo_font_map_new();
	PangoContext *context = pango_font_map_create_context(map);
	PangoFontDescription *want = pango_font_description_from_string(font);
	PangoFont *found = pango_font_map_load_font(map, context, want);
	char *name = NULL;
	if (found) {
		PangoFontDescription *is = pango_font_describe(found);
		const char *family = pango_font_description_get_family(is);
		name = family ? strdup(family) : NULL;
		pango_font_description_free(is);
		g_object_unref(found);
	}
	pango_font_description_free(want);
	g_object_unref(context);
	g_object_unref(map);
	return name;
}

static void put_color(struct ctl_reply *reply, const char *key,
		const struct theme_color *c) {
	ctl_printf(reply, "%s=%02x%02x%02x%02x\n", key, (int)lround(c->r * 255),
		(int)lround(c->g * 255), (int)lround(c->b * 255),
		(int)lround(c->a * 255));
}

/* A settings file for swaylock in the theme's look, for visiwm-lock. */
void lock_describe(struct visiwm_server *server, struct ctl_reply *reply) {
	const struct theme *t = server->theme;
	const struct theme_color none = {0};
	/* See-through, over the cover VisiWM draws. */
	put_color(reply, "color", &none);
	char *family = font_family(t->lock.font);
	if (family && !strpbrk(family, "\n\r")) {
		ctl_printf(reply, "font=%s\n", family);
	}
	free(family);
	ctl_printf(reply, "indicator-idle-visible\nindicator-radius=%d\n"
		"indicator-thickness=%d\n", t->lock.radius, t->lock.thickness);
	const struct {
		const char *key;
		const struct theme_color *color;
	} colors[] = {
		{"inside-color", &t->lock.fill},
		{"inside-clear-color", &t->lock.fill},
		{"inside-caps-lock-color", &t->lock.fill},
		{"inside-ver-color", &t->lock.fill},
		{"inside-wrong-color", &t->lock.fill},
		{"ring-color", &t->lock.ring},
		{"ring-clear-color", &t->lock.erase},
		{"ring-caps-lock-color", &t->lock.ring},
		{"ring-ver-color", &t->lock.key},
		{"ring-wrong-color", &t->lock.wrong},
		{"key-hl-color", &t->lock.key},
		{"caps-lock-key-hl-color", &t->lock.key},
		{"bs-hl-color", &t->lock.erase},
		{"caps-lock-bs-hl-color", &t->lock.erase},
		{"line-color", &none},
		{"line-clear-color", &none},
		{"line-caps-lock-color", &none},
		{"line-ver-color", &none},
		{"line-wrong-color", &none},
		{"separator-color", &none},
		{"text-color", &t->lock.text},
		{"text-clear-color", &t->lock.text},
		{"text-caps-lock-color", &t->lock.text},
		{"text-ver-color", &t->lock.text},
		{"text-wrong-color", &t->lock.wrong},
		{"layout-bg-color", &t->lock.fill},
		{"layout-border-color", &t->lock.ring},
		{"layout-text-color", &t->lock.text},
	};
	for (size_t i = 0; i < sizeof(colors) / sizeof(colors[0]); i++) {
		put_color(reply, colors[i].key, colors[i].color);
	}
}

/* ---- Covers and lock surfaces --------------------------------------------- */

/* The wallpaper over a cover, and the theme's shade over that. Only the
 * picture VisiWM drew: never a window, nor another program's wallpaper. */
static void add_wallpaper(struct visiwm_lock *lock, struct visiwm_output *o,
		const struct wlr_box *b) {
	const struct theme *t = lock->server->theme;
	struct wlr_buffer *picture = t->lock.blur > 0 ?
		wallpaper_blurred(o, t->lock.blur) : wallpaper_shown(o);
	struct wlr_scene_buffer *node = picture ?
		wlr_scene_buffer_create(lock->covers, picture) : NULL;
	if (!node) {
		return;
	}
	wlr_scene_buffer_set_dest_size(node, b->width, b->height);
	wlr_scene_node_set_position(&node->node, b->x, b->y);
	const struct theme_color *c = &t->lock.shade;
	const float rgba[4] = { c->r * c->a, c->g * c->a, c->b * c->a, c->a };
	struct wlr_scene_rect *r = c->a > 0 ? wlr_scene_rect_create(
		lock->covers, b->width, b->height, rgba) : NULL;
	if (r) {
		wlr_scene_node_set_position(&r->node, b->x, b->y);
	}
}

/* An opaque cover over each monitor in the layout. */
void lock_draw_covers(struct visiwm_server *server) {
	struct visiwm_lock *lock = server->lock;
	if (!lock) {
		return;
	}
	struct wlr_scene_node *n, *tmp;
	wl_list_for_each_safe(n, tmp, &lock->covers->children, link) {
		wlr_scene_node_destroy(n);
	}
	const struct theme_color *c = lock->wlr ?
		&server->theme->lock.color : &server->theme->lock.abandoned;
	const float rgba[4] = { c->r, c->g, c->b, 1 };
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_box b = output_box(server, o->wlr_output);
		if (b.width <= 0 || b.height <= 0) {
			continue;
		}
		struct wlr_scene_rect *r = wlr_scene_rect_create(lock->covers,
			b.width, b.height, rgba);
		if (r) {
			wlr_scene_node_set_position(&r->node, b.x, b.y);
		}
		if (lock->wlr && server->theme->lock.wallpaper) {
			add_wallpaper(lock, o, &b);
		}
	}
}

/* The covers, and each lock surface sized to its monitor. */
static void arrange(struct visiwm_lock *lock) {
	struct visiwm_server *server = lock->server;
	lock_draw_covers(server);
	struct lock_surface *ls;
	wl_list_for_each(ls, &lock->surfaces, link) {
		struct wlr_box b = output_box(server, ls->wlr->output);
		if (b.width > 0 && b.height > 0) {
			wlr_scene_node_set_position(&ls->tree->node, b.x, b.y);
			wlr_session_lock_surface_v1_configure(ls->wlr, b.width, b.height);
		}
		wlr_scene_node_set_enabled(&ls->tree->node, b.width > 0);
	}
}

void lock_arrange(struct visiwm_server *server) {
	if (server->lock) {
		arrange(server->lock);
	}
}

static void keyboard_to(struct visiwm_server *server,
		struct wlr_surface *surface) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
	if (!surface) {
		wlr_seat_keyboard_notify_clear_focus(server->seat);
	} else if (kb) {
		wlr_seat_keyboard_notify_enter(server->seat, surface, kb->keycodes,
			kb->num_keycodes, &kb->modifiers);
	} else {
		wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, NULL);
	}
}

/* The keyboard goes to a shown lock surface: the one on the monitor with
 * the pointer if it has one. */
static void focus_some_surface(struct visiwm_lock *lock) {
	struct visiwm_server *server = lock->server;
	struct wlr_output *here = wlr_output_layout_output_at(
		server->output_layout, server->cursor->x, server->cursor->y);
	struct wlr_surface *pick = NULL;
	struct lock_surface *ls;
	wl_list_for_each(ls, &lock->surfaces, link) {
		if (!ls->wlr->surface->mapped) {
			continue;
		}
		if (!pick || ls->wlr->output == here) {
			pick = ls->wlr->surface;
		}
	}
	keyboard_to(server, pick);
}

static bool is_lock_surface(struct visiwm_lock *lock,
		struct wlr_surface *surface) {
	struct lock_surface *ls;
	wl_list_for_each(ls, &lock->surfaces, link) {
		if (ls->wlr->surface == surface) {
			return true;
		}
	}
	return false;
}

static void surface_map(struct wl_listener *listener, void *data) {
	struct lock_surface *ls = wl_container_of(listener, ls, map);
	struct visiwm_server *server = ls->lock->server;
	struct wlr_surface *f = server->seat->keyboard_state.focused_surface;
	if (!f || !is_lock_surface(ls->lock, f)) {
		focus_some_surface(ls->lock);
	}
	lock_cursor_motion(server, 0);
}

static void surface_destroy(struct wl_listener *listener, void *data) {
	struct lock_surface *ls = wl_container_of(listener, ls, destroy);
	struct visiwm_lock *lock = ls->lock;
	struct visiwm_server *server = lock->server;
	bool had_keyboard =
		server->seat->keyboard_state.focused_surface == ls->wlr->surface;
	wl_list_remove(&ls->map.link);
	wl_list_remove(&ls->destroy.link);
	wl_list_remove(&ls->link);
	/* The scene tree goes with the surface. */
	free(ls);
	if (had_keyboard) {
		focus_some_surface(lock);
	}
}

static void new_surface(struct wl_listener *listener, void *data) {
	struct visiwm_lock *lock = wl_container_of(listener, lock, new_surface);
	struct wlr_session_lock_surface_v1 *wlr = data;
	struct lock_surface *ls = calloc(1, sizeof(*ls));
	if (!ls) {
		wl_resource_post_no_memory(wlr->resource);
		return;
	}
	ls->tree = wlr_scene_subsurface_tree_create(lock->server->lock_tree,
		wlr->surface);
	if (!ls->tree) {
		free(ls);
		wl_resource_post_no_memory(wlr->resource);
		return;
	}
	ls->lock = lock;
	ls->wlr = wlr;
	ls->map.notify = surface_map;
	wl_signal_add(&wlr->surface->events.map, &ls->map);
	ls->destroy.notify = surface_destroy;
	wl_signal_add(&wlr->events.destroy, &ls->destroy);
	wl_list_insert(&lock->surfaces, &ls->link);
	arrange(lock);
}

/* ---- Locking and unlocking ------------------------------------------------ */

/* Everything but the lock goes out of sight, or comes back. */
static void show_desktop_trees(struct visiwm_server *server, bool on) {
	struct wlr_scene_tree *trees[] = {
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND],
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM],
		server->view_tree,    /* windows, and the top layer */
		server->unmanaged_tree,
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY],
		server->layer_popup_tree,
		server->overlay_tree,
		server->drag_tree,
	};
	for (size_t i = 0; i < sizeof(trees) / sizeof(trees[0]); i++) {
		wlr_scene_node_set_enabled(&trees[i]->node, on);
	}
	wlr_scene_node_set_enabled(&server->lock_tree->node, !on);
	wlr_scene_node_raise_to_top(&server->lock_tree->node);
}

/* Each lit monitor in the layout has drawn a covered frame: tell the
 * locker the session is locked. */
static void check_confirmed(struct visiwm_lock *lock) {
	if (lock->confirmed || !lock->wlr) {
		return;
	}
	struct visiwm_output *o;
	wl_list_for_each(o, &lock->server->outputs, link) {
		if (o->wlr_output->enabled && !o->lock_shown &&
				wlr_output_layout_get(lock->server->output_layout,
					o->wlr_output)) {
			return;
		}
	}
	lock->confirmed = true;
	wlr_session_lock_v1_send_locked(lock->wlr);
	wlr_log(WLR_INFO, "Session locked");
}

void lock_output_drawn(struct visiwm_output *output) {
	struct visiwm_lock *lock = output->server->lock;
	if (lock && !lock->confirmed) {
		output->lock_shown = true;
		check_confirmed(lock);
	}
}

void lock_output_gone(struct visiwm_server *server) {
	if (server->lock) {
		check_confirmed(server->lock);
	}
}

static void lock_unlock(struct wl_listener *listener, void *data);
static void lock_destroy(struct wl_listener *listener, void *data);

static void attach(struct visiwm_lock *lock,
		struct wlr_session_lock_v1 *wlr) {
	lock->wlr = wlr;
	lock->new_surface.notify = new_surface;
	wl_signal_add(&wlr->events.new_surface, &lock->new_surface);
	lock->unlock.notify = lock_unlock;
	wl_signal_add(&wlr->events.unlock, &lock->unlock);
	lock->destroy.notify = lock_destroy;
	wl_signal_add(&wlr->events.destroy, &lock->destroy);
}

static void detach(struct visiwm_lock *lock) {
	wl_list_remove(&lock->new_surface.link);
	wl_list_remove(&lock->unlock.link);
	wl_list_remove(&lock->destroy.link);
	lock->wlr = NULL;
}

/* The locker unlocked: everything comes back. */
static void lock_unlock(struct wl_listener *listener, void *data) {
	struct visiwm_lock *lock = wl_container_of(listener, lock, unlock);
	struct visiwm_server *server = lock->server;
	detach(lock);
	/* Its surfaces go when it is destroyed, right after this. */
	struct lock_surface *ls, *tmp;
	wl_list_for_each_safe(ls, tmp, &lock->surfaces, link) {
		wl_list_remove(&ls->map.link);
		wl_list_remove(&ls->destroy.link);
		wl_list_remove(&ls->link);
		wlr_scene_node_destroy(&ls->tree->node);
		free(ls);
	}
	wlr_scene_node_destroy(&lock->covers->node);
	free(lock);
	server->lock = NULL;
	show_desktop_trees(server, true);
	wlr_log(WLR_INFO, "Session unlocked");
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	wlr_seat_pointer_notify_clear_focus(server->seat);
	keyboard_refocus(server);
	pointer_refresh(server);
	idle_update(server);
}

/* The locker went away without unlocking: stay locked. */
static void lock_destroy(struct wl_listener *listener, void *data) {
	struct visiwm_lock *lock = wl_container_of(listener, lock, destroy);
	detach(lock);
	wlr_log(WLR_ERROR, "The locker died without unlocking; the session "
		"stays locked until another locker unlocks it");
	arrange(lock);
	wlr_seat_keyboard_notify_clear_focus(lock->server->seat);
	wlr_seat_pointer_notify_clear_focus(lock->server->seat);
}

static void new_lock(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, new_lock);
	struct wlr_session_lock_v1 *wlr = data;
	struct visiwm_lock *lock = server->lock;
	if (lock && lock->wlr) {
		wlr_log(WLR_INFO, "Refused a second locker");
		wlr_session_lock_v1_destroy(wlr);
		return;
	}
	if (lock) {
		/* Taking over from a dead locker: the screens are already
		 * covered. */
		attach(lock, wlr);
		arrange(lock);
		lock->confirmed = true;
		wlr_session_lock_v1_send_locked(wlr);
		wlr_log(WLR_INFO, "A new locker took over the lock");
		return;
	}
	lock = calloc(1, sizeof(*lock));
	struct wlr_scene_tree *covers = lock ?
		wlr_scene_tree_create(server->lock_tree) : NULL;
	if (!covers) {
		/* Fail closed would leave nothing to unlock with; refuse, so the
		 * locker can report it. */
		free(lock);
		wlr_log(WLR_ERROR, "Out of memory: refused a locker");
		wlr_session_lock_v1_destroy(wlr);
		return;
	}
	lock->server = server;
	lock->covers = covers;
	wl_list_init(&lock->surfaces);
	attach(lock, wlr);
	server->lock = lock;

	/* Stop whatever was going on, and take input away from everything. */
	input_cancel(server);
	wlr_seat_keyboard_notify_clear_focus(server->seat);
	wlr_seat_pointer_notify_clear_focus(server->seat);
	wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	show_desktop_trees(server, false);
	arrange(lock);
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		o->lock_shown = false;
		wlr_output_schedule_frame(o->wlr_output);
	}
	check_confirmed(lock); /* with no lit monitor, at once */
	idle_update(server);
}

/* ---- Input while locked --------------------------------------------------- */

static struct wlr_surface *surface_at(struct visiwm_server *server,
		double *sx, double *sy) {
	struct wlr_scene_node *n = wlr_scene_node_at(&server->lock_tree->node,
		server->cursor->x, server->cursor->y, sx, sy);
	if (!n || n->type != WLR_SCENE_NODE_BUFFER) {
		return NULL;
	}
	struct wlr_scene_surface *ss =
		wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(n));
	return ss && is_lock_surface(server->lock, ss->surface) ?
		ss->surface : NULL;
}

void lock_cursor_motion(struct visiwm_server *server, uint32_t time) {
	double sx, sy;
	struct wlr_surface *s = surface_at(server, &sx, &sy);
	if (s) {
		wlr_seat_pointer_notify_enter(server->seat, s, sx, sy);
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
	} else {
		wlr_seat_pointer_notify_clear_focus(server->seat);
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
}

/* A click on a lock surface gives it the keyboard. */
void lock_cursor_button(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		double sx, sy;
		struct wlr_surface *s = surface_at(server, &sx, &sy);
		if (s && s != server->seat->keyboard_state.focused_surface) {
			keyboard_to(server, s);
		}
	}
	wlr_seat_pointer_notify_button(server->seat, event->time_msec,
		event->button, event->state);
}

/* A hidden window's menu, or anything else, started a seat grab while
 * locked: end it as soon as the request that started it is done (ending
 * it inside the request could free what the request still uses). */
static void end_grabs(void *data) {
	struct visiwm_server *server = data;
	server->lock_grab_idle = NULL;
	if (server->lock) {
		wlr_log(WLR_INFO, "Ended a seat grab made while locked");
		wlr_seat_pointer_end_grab(server->seat);
		wlr_seat_keyboard_end_grab(server->seat);
		wlr_seat_touch_end_grab(server->seat);
	}
}

static void grab_begun(struct visiwm_server *server) {
	if (server->lock && !server->lock_grab_idle) {
		server->lock_grab_idle = wl_event_loop_add_idle(
			wl_display_get_event_loop(server->wl_display), end_grabs, server);
	}
}

static void pointer_grab(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, lock_pointer_grab);
	grab_begun(server);
}

static void keyboard_grab(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, lock_keyboard_grab);
	grab_begun(server);
}

static void touch_grab(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, lock_touch_grab);
	grab_begun(server);
}

void lock_watch_seat(struct visiwm_server *server) {
	struct wlr_seat *seat = server->seat;
	server->lock_pointer_grab.notify = pointer_grab;
	wl_signal_add(&seat->events.pointer_grab_begin, &server->lock_pointer_grab);
	server->lock_keyboard_grab.notify = keyboard_grab;
	wl_signal_add(&seat->events.keyboard_grab_begin,
		&server->lock_keyboard_grab);
	server->lock_touch_grab.notify = touch_grab;
	wl_signal_add(&seat->events.touch_grab_begin, &server->lock_touch_grab);
}

/* For visiwm-ctl session. */
void lock_status(struct visiwm_server *server, struct ctl_reply *reply) {
	const char *state = !server->lock ? "unlocked" :
		!server->lock->wlr ? "abandoned" :
		server->lock->confirmed ? "locked" : "locking";
	ctl_printf(reply, "lock\t%s\n", state);
	/* Who has the keyboard: what the seat says, not what should. */
	struct wlr_surface *f = server->seat->keyboard_state.focused_surface;
	ctl_printf(reply, "keyboard\t%s\n", !f ? "none" :
		server->lock && is_lock_surface(server->lock, f) ? "lock" :
		surface_is_layer(f) ? "panel" : "window");
	ctl_printf(reply, "idle-inhibit\t%s\n",
		server->idle_inhibited ? "yes" : "no");
}

/* ---- Idle ----------------------------------------------------------------- */

struct idle_inhibitor {
	struct wl_list link;
	struct visiwm_server *server;
	struct wlr_idle_inhibitor_v1 *wlr;
	struct wl_listener destroy;
};

void idle_activity(struct visiwm_server *server) {
	wlr_idle_notifier_v1_notify_activity(server->idle_notifier, server->seat);
}

/* An inhibitor counts only while its window is shown: on this workspace,
 * not iconified, its frame's shown tab. Never while locked, so no app can
 * keep the screen from blanking under the lock. */
static bool inhibitor_counts(struct visiwm_server *server,
		struct idle_inhibitor *in) {
	if (server->lock) {
		return false;
	}
	struct wlr_surface *root = wlr_surface_get_root_surface(in->wlr->surface);
	if (surface_is_layer(root)) {
		return root->mapped;
	}
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (view->mapped && view->impl->surface(view) == root) {
			return view->frame->view == view &&
				frame_on_screen(server, view->frame);
		}
	}
	return false;
}

void idle_update(struct visiwm_server *server) {
	bool inhibited = false;
	struct idle_inhibitor *in;
	wl_list_for_each(in, &server->idle_inhibitors, link) {
		if (inhibitor_counts(server, in)) {
			inhibited = true;
			break;
		}
	}
	if (inhibited != server->idle_inhibited) {
		server->idle_inhibited = inhibited;
		wlr_idle_notifier_v1_set_inhibited(server->idle_notifier, inhibited);
	}
}

static void inhibitor_destroy(struct wl_listener *listener, void *data) {
	struct idle_inhibitor *in = wl_container_of(listener, in, destroy);
	struct visiwm_server *server = in->server;
	wl_list_remove(&in->destroy.link);
	wl_list_remove(&in->link);
	free(in);
	idle_update(server);
}

static void new_inhibitor(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, new_idle_inhibitor);
	struct wlr_idle_inhibitor_v1 *wlr = data;
	struct idle_inhibitor *in = calloc(1, sizeof(*in));
	if (!in) {
		return; /* It just doesn't count. */
	}
	in->server = server;
	in->wlr = wlr;
	in->destroy.notify = inhibitor_destroy;
	wl_signal_add(&wlr->events.destroy, &in->destroy);
	wl_list_insert(&server->idle_inhibitors, &in->link);
	idle_update(server);
}

/* At exit, after the clients are gone. */
void lock_finish(struct visiwm_server *server) {
	wl_list_remove(&server->new_lock.link);
	wl_list_remove(&server->new_idle_inhibitor.link);
	wl_list_remove(&server->lock_pointer_grab.link);
	wl_list_remove(&server->lock_keyboard_grab.link);
	wl_list_remove(&server->lock_touch_grab.link);
	if (server->lock_grab_idle) {
		wl_event_source_remove(server->lock_grab_idle);
	}
	if (server->lock) {
		if (server->lock->wlr) {
			detach(server->lock);
		}
		free(server->lock);   /* its covers go with the scene */
		server->lock = NULL;
	}
}

void lock_init(struct visiwm_server *server) {
	struct wl_display *d = server->wl_display;
	server->lock_tree = wlr_scene_tree_create(&server->scene->tree);
	wlr_scene_node_set_enabled(&server->lock_tree->node, false);
	server->lock_mgr = wlr_session_lock_manager_v1_create(d);
	server->new_lock.notify = new_lock;
	wl_signal_add(&server->lock_mgr->events.new_lock, &server->new_lock);

	server->idle_notifier = wlr_idle_notifier_v1_create(d);
	wl_list_init(&server->idle_inhibitors);
	server->idle_inhibit_mgr = wlr_idle_inhibit_v1_create(d);
	server->new_idle_inhibitor.notify = new_inhibitor;
	wl_signal_add(&server->idle_inhibit_mgr->events.new_inhibitor,
		&server->new_idle_inhibitor);
}
