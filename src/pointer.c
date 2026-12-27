// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * TrinityWM. Pointer constraints (locking or confining the pointer) and
 * relative pointer motion, for games and 3D apps.
 *
 * A constraint is live only while its surface has the keyboard and the
 * session is not locked, so switching windows by key, or a lock, frees the
 * pointer at once. It starts only once the pointer is over its surface and
 * inside its region. TrinityWM's own grabs (move, resize, key grabs) move
 * the pointer freely.
 */

#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <wlr/util/region.h>
#include "server.h"

struct constraint {
	struct trinitywm_server *server;
	struct wlr_pointer_constraint_v1 *wlr;
	struct wl_listener set_region, destroy;
};

/* A locked pointer may say where the cursor should be when it is freed. */
static void warp_to_hint(struct trinitywm_server *server,
		struct wlr_pointer_constraint_v1 *c) {
	struct wlr_seat_pointer_state *ps = &server->seat->pointer_state;
	if (c->type != WLR_POINTER_CONSTRAINT_V1_LOCKED ||
			!(c->current.committed &
				WLR_POINTER_CONSTRAINT_V1_STATE_CURSOR_HINT) ||
			ps->focused_surface != c->surface) {
		return;
	}
	double x = c->current.cursor_hint.x, y = c->current.cursor_hint.y;
	wlr_cursor_warp(server->cursor, NULL,
		server->cursor->x - ps->sx + x, server->cursor->y - ps->sy + y);
	wlr_seat_pointer_warp(server->seat, x, y);
}

static void deactivate(struct trinitywm_server *server) {
	struct wlr_pointer_constraint_v1 *c = server->active_constraint;
	if (!c) {
		return;
	}
	server->active_constraint = NULL;
	warp_to_hint(server, c);
	wlr_pointer_constraint_v1_send_deactivated(c);   /* may destroy c */
}

static bool may_start(struct trinitywm_server *server,
		struct wlr_pointer_constraint_v1 *c) {
	struct wlr_seat_pointer_state *ps = &server->seat->pointer_state;
	return ps->focused_surface == c->surface &&
		pixman_region32_contains_point(&c->region,
			(int)floor(ps->sx), (int)floor(ps->sy), NULL);
}

void pointer_constraint_update(struct trinitywm_server *server) {
	struct wlr_surface *focus = server->seat->keyboard_state.focused_surface;
	struct wlr_pointer_constraint_v1 *c = NULL;
	if (focus && !session_locked(server)) {
		c = wlr_pointer_constraints_v1_constraint_for_surface(
			server->pointer_constraints, focus, server->seat);
	}
	if (c == server->active_constraint) {
		return;
	}
	deactivate(server);
	if (c && may_start(server, c)) {
		server->active_constraint = c;
		wlr_pointer_constraint_v1_send_activated(c);
	}
}

void pointer_motion(struct trinitywm_server *server,
		struct wlr_input_device *device, uint32_t time_msec,
		double dx, double dy, double dx_raw, double dy_raw) {
	wlr_relative_pointer_manager_v1_send_relative_motion(
		server->relative_pointer_mgr, server->seat,
		(uint64_t)time_msec * 1000, dx, dy, dx_raw, dy_raw);
	pointer_constraint_update(server);
	struct wlr_pointer_constraint_v1 *c = server->active_constraint;
	if (c && server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH &&
			!server->grab_keys) {
		if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) {
			return;
		}
		struct wlr_seat_pointer_state *ps = &server->seat->pointer_state;
		double x, y;
		if (wlr_region_confine(&c->region, ps->sx, ps->sy,
				ps->sx + dx, ps->sy + dy, &x, &y)) {
			dx = x - ps->sx;
			dy = y - ps->sy;
		}
	}
	wlr_cursor_move(server->cursor, device, dx, dy);
}

const char *pointer_state(struct trinitywm_server *server) {
	struct wlr_pointer_constraint_v1 *c = server->active_constraint;
	return !c ? "free" :
		c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED ? "locked" : "confined";
}

static void constraint_set_region(struct wl_listener *listener, void *data) {
	struct constraint *k = wl_container_of(listener, k, set_region);
	(void)data;
	pointer_constraint_update(k->server);
}

static void constraint_destroy(struct wl_listener *listener, void *data) {
	struct constraint *k = wl_container_of(listener, k, destroy);
	(void)data;
	wl_list_remove(&k->set_region.link);
	wl_list_remove(&k->destroy.link);
	if (k->server->active_constraint == k->wlr) {
		k->server->active_constraint = NULL;
		warp_to_hint(k->server, k->wlr);
	}
	free(k);
}

static void new_constraint(struct wl_listener *listener, void *data) {
	struct trinitywm_server *server =
		wl_container_of(listener, server, new_constraint);
	struct wlr_pointer_constraint_v1 *wlr = data;
	struct constraint *k = calloc(1, sizeof(*k));
	if (!k) {
		return;   /* never activated: the pointer stays free */
	}
	k->server = server;
	k->wlr = wlr;
	k->set_region.notify = constraint_set_region;
	wl_signal_add(&wlr->events.set_region, &k->set_region);
	k->destroy.notify = constraint_destroy;
	wl_signal_add(&wlr->events.destroy, &k->destroy);
	pointer_constraint_update(server);
}

static void keyboard_focus_change(struct wl_listener *listener, void *data) {
	struct trinitywm_server *server =
		wl_container_of(listener, server, constraint_focus_change);
	(void)data;
	pointer_constraint_update(server);
}

void pointer_init(struct trinitywm_server *server) {
	struct wl_display *d = server->wl_display;
	server->relative_pointer_mgr = wlr_relative_pointer_manager_v1_create(d);
	server->pointer_constraints = wlr_pointer_constraints_v1_create(d);
	server->new_constraint.notify = new_constraint;
	wl_signal_add(&server->pointer_constraints->events.new_constraint,
		&server->new_constraint);
	server->constraint_focus_change.notify = keyboard_focus_change;
	wl_signal_add(&server->seat->keyboard_state.events.focus_change,
		&server->constraint_focus_change);
}

/* At exit, after the clients are gone. */
void pointer_finish(struct trinitywm_server *server) {
	wl_list_remove(&server->new_constraint.link);
	wl_list_remove(&server->constraint_focus_change.link);
}
