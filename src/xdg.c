// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. xdg-shell windows, their decorations, popups and activation.
 *
 * Split from visiwm.c, which was adapted from tinywl (wlroots 0.17.1).
 * See LICENSE.
 *
 * tinywl's notice, which applies to the code taken from it:
 *
 * Copyright (c) 2017, 2018 Drew DeVault
 * Copyright (c) 2014 Jari Vetoniemi
 * Copyright (c) 2023 The wlroots contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#define _POSIX_C_SOURCE 200809L
#include "server.h"

static void kde_decoration_mode(struct wl_listener *listener, void *data);
static void kde_decoration_destroy(struct wl_listener *listener, void *data);
static const struct view_impl xdg_view_impl;

/* ---- xdg-shell windows ------------------------------------------------- */

/* An xdg-shell window: the view functions below, and its listeners. */
struct xdg_view {
	struct view view;
	struct wlr_xdg_toplevel *xdg_toplevel;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
	struct wl_listener request_minimize;
	struct wl_listener set_title;

	/* What the app asked for through xdg-decoration, if anything. */
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wl_listener decoration_request_mode;
	struct wl_listener decoration_destroy;
	/* Its KDE server-decoration object, if it made one. */
	struct wlr_server_decoration *kde_decoration;
	struct wl_listener kde_decoration_mode;
	struct wl_listener kde_decoration_destroy;
};

static struct wlr_surface *xdg_view_surface(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	return xv->xdg_toplevel->base->surface;
}

static void xdg_view_get_geometry(struct view *view, struct wlr_box *box) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	*box = xv->xdg_toplevel->base->geometry;
}

static void xdg_view_get_size_limits(struct view *view, int *min_width,
		int *min_height, int *max_width, int *max_height) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	struct wlr_xdg_toplevel_state *cur = &xv->xdg_toplevel->current;
	*min_width = cur->min_width;
	*min_height = cur->min_height;
	*max_width = cur->max_width;
	*max_height = cur->max_height;
}

static void xdg_view_get_target_size(struct view *view, int *width,
		int *height) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	struct wlr_xdg_surface *base = xv->xdg_toplevel->base;
	const struct wlr_xdg_toplevel_configure *c = &xv->xdg_toplevel->scheduled;
	bool pending = base->configure_idle || !wl_list_empty(&base->configure_list);
	if (pending && c->width > 0 && c->height > 0) {
		*width = c->width;
		*height = c->height;
	} else {
		*width = base->geometry.width;
		*height = base->geometry.height;
	}
}

static const char *xdg_view_get_app_id(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	return xv->xdg_toplevel->app_id;
}

static const char *xdg_view_get_title(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	return xv->xdg_toplevel->title;
}

/* Before its first commit, and again after it unmaps, a window can't take a
 * configure: wlroots aborts on one. Mapping sends it all of this anyway. */
static bool can_configure(struct xdg_view *xv) {
	return xv->xdg_toplevel->base->initialized;
}

static void xdg_view_set_size(struct view *view, int width, int height) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	if (!can_configure(xv)) {
		return;
	}
	/* 0 leaves the size to the app; below that is a protocol error. */
	wlr_xdg_toplevel_set_size(xv->xdg_toplevel, width < 0 ? 1 : width,
		height < 0 ? 1 : height);
}

static void xdg_view_set_activated(struct view *view, bool activated) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	if (can_configure(xv)) {
		wlr_xdg_toplevel_set_activated(xv->xdg_toplevel, activated);
	}
}

/* Maximized one way only, the app is told it is tiled on those two
 * sides, if it is new enough to know about tiling. */
static void xdg_view_set_maximized(struct view *view, bool horizontal,
		bool vertical) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	if (!can_configure(xv)) {
		return;
	}
	wlr_xdg_toplevel_set_maximized(xv->xdg_toplevel, horizontal && vertical);
	if (wl_resource_get_version(xv->xdg_toplevel->resource) >=
			XDG_TOPLEVEL_STATE_TILED_LEFT_SINCE_VERSION) {
		uint32_t edges = 0;
		if (horizontal != vertical) {
			edges = horizontal ? WLR_EDGE_LEFT | WLR_EDGE_RIGHT :
				WLR_EDGE_TOP | WLR_EDGE_BOTTOM;
		}
		wlr_xdg_toplevel_set_tiled(xv->xdg_toplevel, edges);
	}
}

static void xdg_view_set_fullscreen(struct view *view, bool fullscreen) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	if (can_configure(xv)) {
		wlr_xdg_toplevel_set_fullscreen(xv->xdg_toplevel, fullscreen);
	}
}

static void xdg_view_close(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	wlr_xdg_toplevel_send_close(xv->xdg_toplevel);
}

static bool xdg_view_is_dialog(struct view *view);

static const char *xdg_view_get_type(struct view *view) {
	return xdg_view_is_dialog(view) ? "dialog" : "normal";
}

static bool xdg_view_is_dialog(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	return xv->xdg_toplevel->parent != NULL;
}

static struct view *xdg_view_get_parent(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	struct wlr_xdg_toplevel *parent = xv->xdg_toplevel->parent;
	struct view *v;
	if (parent == NULL) {
		return NULL;
	}
	wl_list_for_each(v, &view->server->views, link) {
		if (v->impl != &xdg_view_impl) {
			continue; /* an X window is never an xdg window's parent */
		}
		struct xdg_view *pv = wl_container_of(v, pv, view);
		if (v->mapped && pv->xdg_toplevel == parent) {
			return v;
		}
	}
	return NULL;
}

static void xdg_view_update_decoration(struct xdg_view *xv);

static void xdg_view_redecorate(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	xdg_view_update_decoration(xv);
}

static pid_t xdg_view_get_pid(struct view *view) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	pid_t pid = 0;
	wl_client_get_credentials(
		wl_resource_get_client(xv->xdg_toplevel->resource), &pid, NULL, NULL);
	return pid;
}

static void xdg_view_set_tiled(struct view *view, bool tiled) {
	struct xdg_view *xv = wl_container_of(view, xv, view);
	if (can_configure(xv) &&
			wl_resource_get_version(xv->xdg_toplevel->resource) >=
			XDG_TOPLEVEL_STATE_TILED_LEFT_SINCE_VERSION) {
		wlr_xdg_toplevel_set_tiled(xv->xdg_toplevel, tiled ? WLR_EDGE_TOP |
			WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT : 0);
	}
}

static const struct view_impl xdg_view_impl = {
	.surface = xdg_view_surface,
	.get_geometry = xdg_view_get_geometry,
	.get_size_limits = xdg_view_get_size_limits,
	.get_target_size = xdg_view_get_target_size,
	.get_title = xdg_view_get_title,
	.get_app_id = xdg_view_get_app_id,
	.set_size = xdg_view_set_size,
	.set_activated = xdg_view_set_activated,
	.set_maximized = xdg_view_set_maximized,
	.set_fullscreen = xdg_view_set_fullscreen,
	.close = xdg_view_close,
	.is_dialog = xdg_view_is_dialog,
	.get_type = xdg_view_get_type,
	.get_parent = xdg_view_get_parent,
	.update_decoration = xdg_view_redecorate,
	.get_pid = xdg_view_get_pid,
	.set_tiled = xdg_view_set_tiled,
};

/*
 * Decorations. A Wayland app normally draws its own titlebar ("client-side
 * decorations"). Two protocols let it ask the compositor to draw one
 * instead: xdg-decoration, and KDE's older server-decoration, which some
 * GTK3 and Qt apps still use. VisiWM prefers to draw the frame, but an app
 * that insists on its own titlebar, or never asks, gets no frame: never two
 * titlebars.
 */
static void xdg_view_update_decoration(struct xdg_view *xv) {
	bool decorated = false;
	int rule = xv->view.rule_decor;
	if (xv->decoration) {
		/* With xdg-decoration the compositor decides. We say server-side
		 * unless the app asked for client-side and no rule says Decor = yes.
		 * A configure may only be sent once the surface has made its first
		 * commit. */
		enum wlr_xdg_toplevel_decoration_v1_mode mode = rule != 1 &&
			xv->decoration->requested_mode ==
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE ?
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE :
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
		if (xv->xdg_toplevel->base->initialized) {
			wlr_xdg_toplevel_decoration_v1_set_mode(xv->decoration, mode);
		}
		decorated = mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
	} else if (xv->kde_decoration) {
		decorated = xv->kde_decoration->mode ==
			WLR_SERVER_DECORATION_MANAGER_MODE_SERVER;
	}
	if (rule >= 0) {
		decorated = rule; /* Decor = no: server-side, but no frame */
	}
	xv->view.decorated = decorated;
	frame_update_decorated(xv->view.frame);
}

static void xdg_decoration_request_mode(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, decoration_request_mode);
	xdg_view_update_decoration(xv);
}

static void xdg_decoration_destroy(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, decoration_destroy);
	wl_list_remove(&xv->decoration_request_mode.link);
	wl_list_remove(&xv->decoration_destroy.link);
	xv->decoration = NULL;
	xdg_view_update_decoration(xv);
}

static void kde_decoration_mode(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, kde_decoration_mode);
	xdg_view_update_decoration(xv);
}

static void kde_decoration_destroy(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, kde_decoration_destroy);
	wl_list_remove(&xv->kde_decoration_mode.link);
	wl_list_remove(&xv->kde_decoration_destroy.link);
	xv->kde_decoration = NULL;
	xdg_view_update_decoration(xv);
}

/* The xdg_view of an xdg surface: its data is the view's content tree, which
 * sits directly in the frame's tree. */
static struct xdg_view *xdg_view_from_surface(struct wlr_xdg_surface *surface) {
	if (surface == NULL || surface->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL ||
			surface->data == NULL) {
		return NULL;
	}
	struct wlr_scene_tree *content = surface->data;
	struct frame *frame = content->node.parent->node.data;
	struct view *view;
	wl_list_for_each(view, &frame->views, tab_link) {
		if (view->content == content) {
			struct xdg_view *xv = wl_container_of(view, xv, view);
			return xv;
		}
	}
	return NULL;
}

void server_new_xdg_decoration(struct wl_listener *listener, void *data) {
	struct wlr_xdg_toplevel_decoration_v1 *decoration = data;
	struct xdg_view *xv = xdg_view_from_surface(decoration->toplevel->base);
	if (xv == NULL || xv->decoration) {
		return;
	}
	xv->decoration = decoration;
	xv->decoration_request_mode.notify = xdg_decoration_request_mode;
	wl_signal_add(&decoration->events.request_mode, &xv->decoration_request_mode);
	xv->decoration_destroy.notify = xdg_decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &xv->decoration_destroy);
	xdg_view_update_decoration(xv);
}

/* A token made for a click or a key on a panel, such as one of the
 * systembar's notifications, may be handed to any app: that is what was
 * clicked for. Noted now, as the panel may be gone when it is used. */
void server_new_activation_token(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, new_activation_token);
	struct wlr_xdg_activation_token_v1 *token = data;
	if (token->seat && token->surface &&
			surface_is_layer(token->surface)) {
		token->data = server;
	}
}

/* Whether to grant an activation request. The token must come from a real
 * input event, from the app that has focus or one in the same family as the
 * window, so an app can't take focus on its own. Refused, the window asks
 * for attention instead. (Openbox's focus-stealing rules, adapted.) */
static bool activation_allowed(struct view *view,
		struct wlr_xdg_activation_token_v1 *token) {
	struct view *focused = focused_view(view->server);
	if (focused == NULL) {
		return true;
	}
	if (token->seat == NULL) {
		return false;
	}
	if (view_root(view) == view_root(focused) || token->data) {
		return true;
	}
	if (token->surface == NULL) {
		return false;
	}
	struct wlr_surface *fs = focused->impl->surface(focused);
	return wl_resource_get_client(token->surface->resource) ==
		wl_resource_get_client(fs->resource);
}

void server_request_activate(struct wl_listener *listener,
		void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct xdg_view *xv = xdg_view_from_surface(
		wlr_xdg_surface_try_from_wlr_surface(event->surface));
	if (xv == NULL || !xv->view.mapped) {
		return;
	}
	struct view *view = &xv->view;
	if (view == focused_view(server)) {
		return;
	}
	if (!(view->rule_deny & RULE_DENY_ACTIVATE) &&
			activation_allowed(view, event->token)) {
		focus_raise(view);
	} else {
		frame_set_attention(view->frame, true);
	}
}

void server_new_kde_decoration(struct wl_listener *listener, void *data) {
	struct wlr_server_decoration *decoration = data;
	struct xdg_view *xv = xdg_view_from_surface(
		wlr_xdg_surface_try_from_wlr_surface(decoration->surface));
	if (xv == NULL || xv->kde_decoration) {
		return;
	}
	xv->kde_decoration = decoration;
	xv->kde_decoration_mode.notify = kde_decoration_mode;
	wl_signal_add(&decoration->events.mode, &xv->kde_decoration_mode);
	xv->kde_decoration_destroy.notify = kde_decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &xv->kde_decoration_destroy);
	xdg_view_update_decoration(xv);
}




static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, map);
	view_map(&xv->view, xv->xdg_toplevel->requested.fullscreen,
		xv->xdg_toplevel->requested.maximized);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, unmap);
	view_unmap(&xv->view);
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
	/* Called every time the app commits a new state, such as a new size. */
	struct xdg_view *xv = wl_container_of(listener, xv, commit);
	if (xv->xdg_toplevel->base->initial_commit) {
		/* A configure may be sent now, and the app waits for one before it
		 * draws. The size is left to it. */
		wlr_xdg_surface_schedule_configure(xv->xdg_toplevel->base);
		if (xv->decoration) {
			xdg_view_update_decoration(xv);
		}
		/* A drop-down app is given its size before it first draws. */
		dropdown_claim(&xv->view);
	}
	frame_update(xv->view.frame);
	dropdown_committed(&xv->view);
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
	/* Called when the xdg_toplevel is destroyed. */
	struct xdg_view *xv = wl_container_of(listener, xv, destroy);

	wl_list_remove(&xv->map.link);
	wl_list_remove(&xv->unmap.link);
	wl_list_remove(&xv->commit.link);
	wl_list_remove(&xv->destroy.link);
	wl_list_remove(&xv->request_move.link);
	wl_list_remove(&xv->request_resize.link);
	wl_list_remove(&xv->request_maximize.link);
	wl_list_remove(&xv->request_fullscreen.link);
	wl_list_remove(&xv->request_minimize.link);
	wl_list_remove(&xv->set_title.link);
	/* The decoration objects may outlive the window: stop listening. */
	if (xv->decoration) {
		wl_list_remove(&xv->decoration_request_mode.link);
		wl_list_remove(&xv->decoration_destroy.link);
	}
	if (xv->kde_decoration) {
		wl_list_remove(&xv->kde_decoration_mode.link);
		wl_list_remove(&xv->kde_decoration_destroy.link);
	}
	/* The app may keep the surface, and even make a new window of it. */
	xv->xdg_toplevel->base->data = NULL;
	view_destroy(&xv->view);
	free(xv);
}

static void xdg_toplevel_request_move(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * move, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct xdg_view *xv = wl_container_of(listener, xv, request_move);
	if (xv->view.rule_deny & RULE_DENY_MOVE) {
		return;
	}
	begin_interactive(&xv->view, TINYWL_CURSOR_MOVE, 0);
}

static void xdg_toplevel_request_resize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to begin an interactive
	 * resize, typically because the user clicked on their client-side
	 * decorations. Note that a more sophisticated compositor should check the
	 * provided serial against a list of button press serials sent to this
	 * client, to prevent the client from requesting this whenever they want. */
	struct wlr_xdg_toplevel_resize_event *event = data;
	struct xdg_view *xv = wl_container_of(listener, xv, request_resize);
	if (xv->view.rule_deny & RULE_DENY_RESIZE) {
		return;
	}
	begin_interactive(&xv->view, TINYWL_CURSOR_RESIZE, event->edges);
}

static void xdg_toplevel_request_maximize(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a client would like to maximize itself,
	 * typically because the user clicked on the maximize button on
	 * client-side decorations. A per-app rule can deny it. */
	struct xdg_view *xv = wl_container_of(listener, xv, request_maximize);
	if (xv->view.mapped && !(xv->view.rule_deny & RULE_DENY_MAXIMIZE)) {
		view_maximize(&xv->view, xv->xdg_toplevel->requested.maximized ?
			FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL : 0);
	}
	/* Before it is shown, the request is kept and applied at map. Either
	 * way the protocol wants an answer. */
	if (xv->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(xv->xdg_toplevel->base);
	}
}

static void xdg_toplevel_request_fullscreen(
		struct wl_listener *listener, void *data) {
	/* Just as with request_maximize, we must send a configure here. */
	struct xdg_view *xv = wl_container_of(listener, xv, request_fullscreen);
	if (xv->view.mapped && !(xv->view.rule_deny & RULE_DENY_FULLSCREEN)) {
		view_set_fullscreen(&xv->view,
			xv->xdg_toplevel->requested.fullscreen);
	}
	if (xv->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(xv->xdg_toplevel->base);
	}
}

static void xdg_toplevel_request_minimize(
		struct wl_listener *listener, void *data) {
	struct xdg_view *xv = wl_container_of(listener, xv, request_minimize);
	if (!(xv->view.rule_deny & RULE_DENY_ICONIFY)) {
		view_iconify(&xv->view);
	}
}

static void xdg_toplevel_set_title(struct wl_listener *listener, void *data) {
	/* The app changed its title: redraw the frame with the new one. */
	struct xdg_view *xv = wl_container_of(listener, xv, set_title);
	update_shown_title(&xv->view);
	frame_update(xv->view.frame);
	cycle_update(xv->view.server);
}

/* An app's popup, such as a menu, and its listeners. */
struct xdg_popup {
	struct visiwm_server *server;
	struct wlr_xdg_popup *wlr_popup;
	struct wlr_scene_tree *tree;
	struct wl_listener commit;
	struct wl_listener reposition;
	struct wl_listener destroy;
	struct wl_listener tree_destroy;
};

/* Keep a popup on the monitor it opens on, flipping, sliding or shrinking
 * it as the app allows. */
static void popup_unconstrain(struct xdg_popup *popup) {
	struct wlr_output_layout *layout = popup->server->output_layout;
	struct wlr_xdg_popup *wp = popup->wlr_popup;
	/* Up through any parent menus to the window or panel. */
	struct wlr_xdg_surface *top = wp->base;
	struct wlr_surface *parent = NULL;
	while (top && top->role == WLR_XDG_SURFACE_ROLE_POPUP) {
		parent = top->popup->parent;
		top = parent ? wlr_xdg_surface_try_from_wlr_surface(parent) : NULL;
	}
	struct wlr_box area;
	if (!top && parent && layer_popup_area(parent, &area)) {
		wlr_xdg_popup_unconstrain_from_box(wp, &area);
		return;
	}
	struct xdg_view *xv = top && top->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL ?
		xdg_view_from_surface(top) : NULL;
	if (!xv) {
		return;
	}
	/* Where the window's surface starts, in layout coordinates. */
	struct wlr_box box = view_box(&xv->view), geo;
	xv->view.impl->get_geometry(&xv->view, &geo);
	int left = box.x - geo.x, top_edge = box.y - geo.y;
	/* The monitor with what the popup belongs to, such as a menu button. */
	const struct wlr_box *anchor = &wp->scheduled.rules.anchor_rect;
	int ax, ay;
	wlr_xdg_popup_get_toplevel_coords(wp, anchor->x + anchor->width / 2,
		anchor->y + anchor->height / 2, &ax, &ay);
	double x, y;
	wlr_output_layout_closest_point(layout, NULL, left + ax, top_edge + ay,
		&x, &y);
	area = output_box(popup->server,
		wlr_output_layout_output_at(layout, x, y));
	if (area.width <= 0 || area.height <= 0) {
		return;
	}
	area.x -= left;
	area.y -= top_edge;
	wlr_xdg_popup_unconstrain_from_box(wp, &area);
}

/* On its first commit a popup can take a configure, and waits for one. */
static void popup_commit(struct wl_listener *listener, void *data) {
	struct xdg_popup *popup = wl_container_of(listener, popup, commit);
	if (popup->wlr_popup->base->initial_commit) {
		popup_unconstrain(popup);
		wlr_xdg_surface_schedule_configure(popup->wlr_popup->base);
	}
}

/* Before the first commit it can't take a configure, and that commit fits
 * it anyway. */
static void popup_reposition(struct wl_listener *listener, void *data) {
	struct xdg_popup *popup = wl_container_of(listener, popup, reposition);
	if (popup->wlr_popup->base->initialized) {
		popup_unconstrain(popup);
	}
}

/* Its window's frame went first. */
static void popup_tree_destroy(struct wl_listener *listener, void *data) {
	struct xdg_popup *popup = wl_container_of(listener, popup, tree_destroy);
	wl_list_remove(&popup->tree_destroy.link);
	wl_list_init(&popup->tree_destroy.link);
	popup->wlr_popup->base->data = NULL;
	popup->tree = NULL;
}

static void popup_handle_destroy(struct wl_listener *listener, void *data) {
	struct xdg_popup *popup = wl_container_of(listener, popup, destroy);
	/* The app may keep the surface and make a new popup of it, which gets
	 * a tree of its own. */
	if (popup->tree) {
		wlr_scene_node_destroy(&popup->tree->node);
	}
	wl_list_remove(&popup->tree_destroy.link);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->reposition.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

void server_new_xdg_popup(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new popup. */
	struct visiwm_server *server =
		wl_container_of(listener, server, new_xdg_popup);
	struct wlr_xdg_popup *wlr_popup = data;

	/* We must add xdg popups to the scene graph so they get rendered. The
	 * wlroots scene graph provides a helper for this, but to use it we must
	 * provide the proper parent scene node of the xdg popup. To enable this,
	 * we always set the user data field of xdg_surfaces to the corresponding
	 * scene node. A popup's position is relative to its parent, so it opens
	 * in the right place whether or not the window has a frame. */
	if (!wlr_popup->parent) {
		/* A layer surface's: layer-shell gives it its parent next, and
		 * layer.c takes it from there. */
		return;
	}
	struct wlr_xdg_surface *parent =
		wlr_xdg_surface_try_from_wlr_surface(wlr_popup->parent);
	if (!parent || !parent->data) {
		return;
	}
	struct xdg_popup *popup = calloc(1, sizeof(*popup));
	if (!popup) {
		return;
	}
	popup->server = server;
	popup->wlr_popup = wlr_popup;
	popup->tree = wlr_scene_xdg_surface_create(parent->data, wlr_popup->base);
	if (!popup->tree) {
		free(popup);
		return;
	}
	wlr_popup->base->data = popup->tree;
	popup->tree_destroy.notify = popup_tree_destroy;
	wl_signal_add(&popup->tree->node.events.destroy, &popup->tree_destroy);
	popup->commit.notify = popup_commit;
	wl_signal_add(&wlr_popup->base->surface->events.commit, &popup->commit);
	popup->reposition.notify = popup_reposition;
	wl_signal_add(&wlr_popup->events.reposition, &popup->reposition);
	popup->destroy.notify = popup_handle_destroy;
	wl_signal_add(&wlr_popup->events.destroy, &popup->destroy);
}

void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	/* This event is raised when a client creates a new toplevel (application
	 * window). */
	struct visiwm_server *server =
		wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;
	struct wlr_xdg_surface *xdg_surface = xdg_toplevel->base;

	/* Allocate an xdg_view for this surface, inside a new frame. The frame
	 * starts undecorated: the app gets a frame only if it asks for one. */
	struct xdg_view *xv = calloc(1, sizeof(*xv));
	struct view *view = &xv->view;
	view->impl = &xdg_view_impl;
	view->rule_decor = -1;
	view->rule_allowed = RULE_ACT_ALL;
	view->opacity_focused = view->opacity_unfocused = 1;
	view->server = server;
	view->id = ++server->last_view_id;
	wl_list_init(&view->link);
	xv->xdg_toplevel = xdg_toplevel;
	struct frame *frame = new_frame(server, FRAME_LAYER_NORMAL, view,
		server->theme);
	view->content = wlr_scene_xdg_surface_create(frame->tree, xdg_surface);
	xdg_surface->data = view->content;

	/* Listen to the various events it can emit */
	xv->map.notify = xdg_toplevel_map;
	wl_signal_add(&xdg_surface->surface->events.map, &xv->map);
	xv->unmap.notify = xdg_toplevel_unmap;
	wl_signal_add(&xdg_surface->surface->events.unmap, &xv->unmap);
	xv->commit.notify = xdg_toplevel_commit;
	wl_signal_add(&xdg_surface->surface->events.commit, &xv->commit);
	xv->destroy.notify = xdg_toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &xv->destroy);

	/* cotd */
	xv->request_move.notify = xdg_toplevel_request_move;
	wl_signal_add(&xdg_toplevel->events.request_move, &xv->request_move);
	xv->request_resize.notify = xdg_toplevel_request_resize;
	wl_signal_add(&xdg_toplevel->events.request_resize, &xv->request_resize);
	xv->request_maximize.notify = xdg_toplevel_request_maximize;
	wl_signal_add(&xdg_toplevel->events.request_maximize,
		&xv->request_maximize);
	xv->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen,
		&xv->request_fullscreen);
	xv->request_minimize.notify = xdg_toplevel_request_minimize;
	wl_signal_add(&xdg_toplevel->events.request_minimize,
		&xv->request_minimize);
	xv->set_title.notify = xdg_toplevel_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &xv->set_title);
}
