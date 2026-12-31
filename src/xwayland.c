// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. X11 apps through XWayland: the second kind of view (view.h).
 *
 * An X window that the window manager manages gets a frame, rules and
 * focus like any other. One that manages itself (override-redirect: X11
 * menus, tooltips, drop-downs) is drawn where it asks, over the windows,
 * and gets the keyboard only if its type says it wants it.
 *
 * X11 apps place their own menus from where they think their window is,
 * so every managed window is told its place on screen whenever its frame
 * moves (view_impl.moved).
 */

#define _POSIX_C_SOURCE 200809L
#include "server.h"
#include <ctype.h>
#include <wlr/xwayland.h>

struct xwl_view {
	struct view view;
	struct wlr_xwayland_surface *xs;
	bool managed;                 /* view and frame made: first managed map */
	struct wlr_scene_tree *or_tree; /* while shown override-redirect */
	int width, height;            /* the size it was last asked to be */
	struct wlr_box sent;          /* the last configure sent */

	struct wl_listener destroy, associate, dissociate, map, unmap;
	struct wl_listener request_configure, request_move, request_resize;
	struct wl_listener request_minimize, request_maximize, request_fullscreen;
	struct wl_listener request_activate, set_title, set_decorations;
	struct wl_listener set_geometry;
	/* view.content went, perhaps with its frame. */
	struct wl_listener content_destroy;
};

static const struct view_impl xwl_view_impl;

static struct xwl_view *xwl(struct view *view) {
	struct xwl_view *xv = wl_container_of(view, xv, view);
	return xv;
}

/* ---- The view interface --------------------------------------------------- */

static struct wlr_surface *xwl_surface(struct view *view) {
	return xwl(view)->xs->surface;
}

static void xwl_get_geometry(struct view *view, struct wlr_box *box) {
	struct wlr_xwayland_surface *xs = xwl(view)->xs;
	*box = (struct wlr_box){ 0, 0, xs->width, xs->height };
}

static void xwl_get_size_limits(struct view *view, int *min_width,
		int *min_height, int *max_width, int *max_height) {
	xcb_size_hints_t *h = xwl(view)->xs->size_hints;
	*min_width = *min_height = *max_width = *max_height = 0;
	if (!h) {
		return;
	}
	if (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) {
		*min_width = h->min_width > 0 ? h->min_width : 0;
		*min_height = h->min_height > 0 ? h->min_height : 0;
	}
	if (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) {
		*max_width = h->max_width > 0 ? h->max_width : 0;
		*max_height = h->max_height > 0 ? h->max_height : 0;
	}
}

static void xwl_get_target_size(struct view *view, int *width, int *height) {
	struct xwl_view *xv = xwl(view);
	*width = xv->width > 0 ? xv->width : xv->xs->width;
	*height = xv->height > 0 ? xv->height : xv->xs->height;
}

static const char *xwl_get_title(struct view *view) {
	return xwl(view)->xs->title;
}

static const char *xwl_get_app_id(struct view *view) {
	return xwl(view)->xs->class;
}

/* Tell the X window its size and its place on screen, if either changed.
 * X11 coordinates are 16-bit: anything beyond is clamped. */
static void configure(struct xwl_view *xv) {
	if (!xv->view.content) {
		return;
	}
	int x, y;
	wlr_scene_node_coords(&xv->view.content->node, &x, &y);
	int w, h;
	xwl_get_target_size(&xv->view, &w, &h);
	struct wlr_box b = {
		x < INT16_MIN ? INT16_MIN : x > INT16_MAX ? INT16_MAX : x,
		y < INT16_MIN ? INT16_MIN : y > INT16_MAX ? INT16_MAX : y,
		w < 1 ? 1 : w > UINT16_MAX ? UINT16_MAX : w,
		h < 1 ? 1 : h > UINT16_MAX ? UINT16_MAX : h,
	};
	if (!wlr_box_equal(&b, &xv->sent)) {
		xv->sent = b;
		int old_w = xv->xs->width, old_h = xv->xs->height;
		wlr_xwayland_surface_configure(xv->xs, b.x, b.y, b.width, b.height);
		/* X11 has no commit to hang this on, as Wayland windows do: the
		 * frame follows the size here. Its own call back lands above with
		 * the same box, so this doesn't recurse. */
		if (xv->view.frame && (xv->xs->width != old_w ||
				xv->xs->height != old_h)) {
			frame_update(xv->view.frame);
		}
	}
}

static void xwl_set_size(struct view *view, int width, int height) {
	struct xwl_view *xv = xwl(view);
	xv->width = width;
	xv->height = height;
	configure(xv);
}

static void xwl_moved(struct view *view) {
	configure(xwl(view));
}

static void xwl_set_activated(struct view *view, bool activated) {
	struct wlr_xwayland_surface *xs = xwl(view)->xs;
	wlr_xwayland_surface_activate(xs, activated);
	if (activated) {
		wlr_xwayland_surface_restack(xs, NULL, XCB_STACK_MODE_ABOVE);
	}
}

static void xwl_set_maximized(struct view *view, bool horizontal,
		bool vertical) {
	wlr_xwayland_surface_set_maximized(xwl(view)->xs, horizontal && vertical,
		horizontal && vertical);
}

static void xwl_set_fullscreen(struct view *view, bool fullscreen) {
	wlr_xwayland_surface_set_fullscreen(xwl(view)->xs, fullscreen);
}

static void xwl_close(struct view *view) {
	wlr_xwayland_surface_close(xwl(view)->xs);
}

static bool xwl_is_dialog(struct view *view) {
	struct wlr_xwayland_surface *xs = xwl(view)->xs;
	return xs->parent != NULL || xs->modal;
}

/* ICCCM 4.1.2.3: the aspect ratio and the resize steps count from the
 * base size (or the minimum size if there is no base). The ratio is kept
 * by shrinking the side that is too long, then each side is rounded down
 * to a whole step, so a terminal resizes by whole character cells. */
static void xwl_constrain_size(struct view *view, int *width, int *height) {
	xcb_size_hints_t *h = xwl(view)->xs->size_hints;
	if (!h) {
		return;
	}
	int bw = 0, bh = 0;
	if (h->flags & XCB_ICCCM_SIZE_HINT_BASE_SIZE) {
		bw = h->base_width;
		bh = h->base_height;
	} else if (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) {
		bw = h->min_width;
		bh = h->min_height;
	}
	bw = bw > 0 ? bw : 0;
	bh = bh > 0 ? bh : 0;
	long w = *width - bw, hh = *height - bh;
	if (w <= 0 || hh <= 0) {
		return;
	}
	if ((h->flags & XCB_ICCCM_SIZE_HINT_P_ASPECT) &&
			h->min_aspect_num > 0 && h->min_aspect_den > 0 &&
			h->max_aspect_num > 0 && h->max_aspect_den > 0) {
		/* w/h below min: too tall. Above max: too wide. */
		if (w * h->min_aspect_den < hh * h->min_aspect_num) {
			hh = w * h->min_aspect_den / h->min_aspect_num;
		} else if (w * h->max_aspect_den > hh * h->max_aspect_num) {
			w = hh * h->max_aspect_num / h->max_aspect_den;
		}
	}
	if (h->flags & XCB_ICCCM_SIZE_HINT_P_RESIZE_INC) {
		if (h->width_inc > 1) {
			w -= w % h->width_inc;
		}
		if (h->height_inc > 1) {
			hh -= hh % h->height_inc;
		}
	}
	if (w > 0 && hh > 0) {
		*width = bw + (int)w;
		*height = bh + (int)hh;
	}
}

/* _NET_WM_WINDOW_TYPE_<name>, looked up once XWayland is ready. wlroots
 * keeps its own atoms private, so VisiWM asks the X server. */
static const char *const type_names[] = {
	"normal", "dialog", "utility", "toolbar", "splash", "menu",
	"dropdown_menu", "popup_menu", "tooltip", "notification", "combo", "dnd",
	"dock", "desktop",
};
#define NTYPES (sizeof(type_names) / sizeof(type_names[0]))
static xcb_atom_t type_atoms[NTYPES];

static void load_type_atoms(const char *display) {
	xcb_connection_t *c = xcb_connect(display, NULL);
	if (xcb_connection_has_error(c)) {
		wlr_log(WLR_ERROR, "Can't read X11 window types; type= rules "
			"see X11 windows as normal or dialog");
		xcb_disconnect(c);
		return;
	}
	xcb_intern_atom_cookie_t cookies[NTYPES];
	for (size_t i = 0; i < NTYPES; i++) {
		char name[64] = "_NET_WM_WINDOW_TYPE_";
		size_t n = strlen(name);
		for (const char *p = type_names[i]; *p && n < sizeof(name) - 1; p++) {
			name[n++] = (char)toupper((unsigned char)*p);
		}
		name[n] = '\0';
		cookies[i] = xcb_intern_atom(c, 0, (uint16_t)n, name);
	}
	for (size_t i = 0; i < NTYPES; i++) {
		xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, cookies[i], NULL);
		type_atoms[i] = r ? r->atom : XCB_ATOM_NONE;
		free(r);
	}
	xcb_disconnect(c);
}

/* The first type the app lists that VisiWM knows, as the spec says. */
static const char *xwl_get_type(struct view *view) {
	struct wlr_xwayland_surface *xs = xwl(view)->xs;
	for (size_t i = 0; i < xs->window_type_len; i++) {
		for (size_t j = 0; j < NTYPES; j++) {
			if (type_atoms[j] != XCB_ATOM_NONE &&
					xs->window_type[i] == type_atoms[j]) {
				return type_names[j];
			}
		}
	}
	return xwl_is_dialog(view) ? "dialog" : "normal";
}

static struct view *xwl_get_parent(struct view *view) {
	struct wlr_xwayland_surface *parent = xwl(view)->xs->parent;
	if (!parent) {
		return NULL;
	}
	struct view *v;
	wl_list_for_each(v, &view->server->views, link) {
		if (v->impl == &xwl_view_impl && v->mapped && xwl(v)->xs == parent) {
			return v;
		}
	}
	return NULL;
}

/* A frame unless the app's Motif hints ask for none, or a rule decides. */
static void xwl_update_decoration(struct view *view) {
	int rule = view->rule_decor;
	view->decorated = rule >= 0 ? rule :
		xwl(view)->xs->decorations == WLR_XWAYLAND_SURFACE_DECORATIONS_ALL;
	frame_update_decorated(view->frame);
}

static pid_t xwl_get_pid(struct view *view) {
	return xwl(view)->xs->pid;
}

static const struct view_impl xwl_view_impl = {
	.surface = xwl_surface,
	.get_geometry = xwl_get_geometry,
	.get_size_limits = xwl_get_size_limits,
	.get_target_size = xwl_get_target_size,
	.get_title = xwl_get_title,
	.get_app_id = xwl_get_app_id,
	.set_size = xwl_set_size,
	.set_activated = xwl_set_activated,
	.set_maximized = xwl_set_maximized,
	.set_fullscreen = xwl_set_fullscreen,
	.close = xwl_close,
	.is_dialog = xwl_is_dialog,
	.get_type = xwl_get_type,
	.constrain_size = xwl_constrain_size,
	.get_parent = xwl_get_parent,
	.update_decoration = xwl_update_decoration,
	.moved = xwl_moved,
	.get_pid = xwl_get_pid,
};

/* ---- Override-redirect windows -------------------------------------------- */

static void or_map(struct xwl_view *xv) {
	struct visiwm_server *server = xv->view.server;
	struct wlr_xwayland_surface *xs = xv->xs;
	xv->or_tree = wlr_scene_subsurface_tree_create(server->unmanaged_tree,
		xs->surface);
	if (!xv->or_tree) {
		return;
	}
	wlr_scene_node_set_position(&xv->or_tree->node, xs->x, xs->y);
	if (wlr_xwayland_surface_override_redirect_wants_focus(xs) && !session_locked(server)) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
		if (kb) {
			wlr_seat_keyboard_notify_enter(server->seat, xs->surface,
				kb->keycodes, kb->num_keycodes, &kb->modifiers);
		}
	}
}

static void or_unmap(struct xwl_view *xv) {
	struct visiwm_server *server = xv->view.server;
	if (xv->or_tree) {
		wlr_scene_node_destroy(&xv->or_tree->node);
		xv->or_tree = NULL;
	}
	if (server->seat->keyboard_state.focused_surface == xv->xs->surface &&
			!session_locked(server)) {
		keyboard_refocus(server);
	}
}

static void handle_set_geometry(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, set_geometry);
	if (xv->or_tree) {
		wlr_scene_node_set_position(&xv->or_tree->node, xv->xs->x, xv->xs->y);
	}
}

/* ---- Managed windows ------------------------------------------------------ */

static void make_view(struct xwl_view *xv) {
	struct visiwm_server *server = xv->view.server;
	struct view *view = &xv->view;
	view->impl = &xwl_view_impl;
	view->rule_decor = -1;
	view->rule_allowed = RULE_ACT_ALL;
	view->opacity_focused = view->opacity_unfocused = 1;
	view->id = ++server->last_view_id;
	wl_list_init(&view->link);
	new_frame(server, FRAME_LAYER_NORMAL, view, server->theme);
	xv->managed = true;
}

static void handle_content_destroy(struct wl_listener *listener,
		void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, content_destroy);
	wl_list_remove(&xv->content_destroy.link);
	xv->view.content = NULL;
}

static void managed_map(struct xwl_view *xv) {
	struct view *view = &xv->view;
	struct wlr_xwayland_surface *xs = xv->xs;
	if (!xv->managed) {
		make_view(xv);
	}
	if (!view->content) {
		view->content = wlr_scene_subsurface_tree_create(view->frame->tree,
			xs->surface);
		if (!view->content) {
			return;
		}
		xv->content_destroy.notify = handle_content_destroy;
		wl_signal_add(&view->content->node.events.destroy,
			&xv->content_destroy);
	}
	xv->width = xs->width;
	xv->height = xs->height;
	xv->sent = (struct wlr_box){0};
	xwl_update_decoration(view);
	view_map(view, xs->fullscreen, xs->maximized_horz && xs->maximized_vert);
	configure(xv);
}

/* ---- Events --------------------------------------------------------------- */

static void handle_map(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, map);
	if (xv->xs->override_redirect) {
		or_map(xv);
	} else {
		managed_map(xv);
	}
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, unmap);
	if (xv->or_tree) {
		or_unmap(xv);
	}
	if (xv->managed && xv->view.mapped) {
		view_unmap(&xv->view);
	}
}

static void handle_associate(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, associate);
	xv->map.notify = handle_map;
	wl_signal_add(&xv->xs->surface->events.map, &xv->map);
	xv->unmap.notify = handle_unmap;
	wl_signal_add(&xv->xs->surface->events.unmap, &xv->unmap);
	/* X and Wayland are separate sockets, so the picture can get here before
	 * the two are paired. wlroots then waits for another commit to map it,
	 * and a window that draws only once would never show. */
	if (wlr_surface_has_buffer(xv->xs->surface)) {
		wlr_surface_map(xv->xs->surface);
	}
}

static void handle_dissociate(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, dissociate);
	wl_list_remove(&xv->map.link);
	wl_list_remove(&xv->unmap.link);
	/* The surface goes: so does what shows it. */
	if (xv->view.content) {
		/* content_destroy clears view.content. */
		wlr_scene_node_destroy(&xv->view.content->node);
	}
}

static void handle_request_configure(struct wl_listener *listener,
		void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_configure);
	struct wlr_xwayland_surface_configure_event *ev = data;
	struct view *view = &xv->view;
	if (!xv->managed || !view->mapped) {
		/* Not shown yet: as it asks. */
		wlr_xwayland_surface_configure(xv->xs, ev->x, ev->y, ev->width,
			ev->height);
		return;
	}
	struct frame *f = view->frame;
	if (!f->maximized && !f->fullscreen && !(view->rule_deny &
			RULE_DENY_RESIZE)) {
		/* Its size, not its place: the frame stays where it is. */
		xv->width = ev->width;
		xv->height = ev->height;
	}
	xv->sent = (struct wlr_box){0}; /* it must hear an answer */
	configure(xv);
}

static void handle_request_move(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_move);
	if (xv->managed && xv->view.mapped &&
			!(xv->view.rule_deny & RULE_DENY_MOVE)) {
		begin_interactive(&xv->view, TINYWL_CURSOR_MOVE, 0);
	}
}

static void handle_request_resize(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_resize);
	struct wlr_xwayland_resize_event *ev = data;
	if (xv->managed && xv->view.mapped &&
			!(xv->view.rule_deny & RULE_DENY_RESIZE)) {
		begin_interactive(&xv->view, TINYWL_CURSOR_RESIZE, ev->edges);
	}
}

static void handle_request_maximize(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_maximize);
	struct wlr_xwayland_surface *xs = xv->xs;
	if (xv->managed && xv->view.mapped &&
			!(xv->view.rule_deny & RULE_DENY_MAXIMIZE)) {
		view_maximize(&xv->view,
			(xs->maximized_horz ? FRAME_MAX_HORIZONTAL : 0) |
			(xs->maximized_vert ? FRAME_MAX_VERTICAL : 0));
	}
}

static void handle_request_fullscreen(struct wl_listener *listener,
		void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_fullscreen);
	if (xv->managed && xv->view.mapped &&
			!(xv->view.rule_deny & RULE_DENY_FULLSCREEN)) {
		view_set_fullscreen(&xv->view, xv->xs->fullscreen);
	}
}

static void handle_request_minimize(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_minimize);
	struct wlr_xwayland_minimize_event *ev = data;
	if (ev->minimize && xv->managed && xv->view.mapped &&
			!(xv->view.rule_deny & RULE_DENY_ICONIFY)) {
		view_iconify(&xv->view);
	}
}

/* _NET_ACTIVE_WINDOW. Every X11 app is the same Wayland client, so only a
 * window of the focused one's own family may take focus; any other asks
 * for attention. */
static void handle_request_activate(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, request_activate);
	struct view *view = &xv->view;
	if (!xv->managed || !view->mapped) {
		return;
	}
	struct view *focused = focused_view(view->server);
	if (view == focused) {
		return;
	}
	if (!(view->rule_deny & RULE_DENY_ACTIVATE) &&
			(!focused || view_root(view) == view_root(focused))) {
		focus_raise(view);
	} else {
		frame_set_attention(view->frame, true);
	}
}

static void handle_set_title(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, set_title);
	if (!xv->managed) {
		return;
	}
	update_shown_title(&xv->view);
	frame_update(xv->view.frame);
	cycle_update(xv->view.server);
}

static void handle_set_decorations(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, set_decorations);
	if (xv->managed) {
		xwl_update_decoration(&xv->view);
	}
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct xwl_view *xv = wl_container_of(listener, xv, destroy);
	if (xv->xs->surface) {
		/* Still associated: dissociate first. */
		handle_unmap(&xv->unmap, NULL);
		handle_dissociate(&xv->dissociate, NULL);
	}
	wl_list_remove(&xv->destroy.link);
	wl_list_remove(&xv->associate.link);
	wl_list_remove(&xv->dissociate.link);
	wl_list_remove(&xv->request_configure.link);
	wl_list_remove(&xv->request_move.link);
	wl_list_remove(&xv->request_resize.link);
	wl_list_remove(&xv->request_minimize.link);
	wl_list_remove(&xv->request_maximize.link);
	wl_list_remove(&xv->request_fullscreen.link);
	wl_list_remove(&xv->request_activate.link);
	wl_list_remove(&xv->set_title.link);
	wl_list_remove(&xv->set_decorations.link);
	wl_list_remove(&xv->set_geometry.link);
	if (xv->or_tree) {
		wlr_scene_node_destroy(&xv->or_tree->node);
	}
	if (xv->managed) {
		if (xv->view.mapped) {
			view_unmap(&xv->view);
		}
		view_destroy(&xv->view);
	}
	free(xv);
}

static void new_surface(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, xwayland_new_surface);
	struct wlr_xwayland_surface *xs = data;
	struct xwl_view *xv = calloc(1, sizeof(*xv));
	if (!xv) {
		wlr_xwayland_surface_close(xs);
		return;
	}
	xv->xs = xs;
	xv->view.server = server;
	xv->view.impl = &xwl_view_impl;
#define LISTEN(signal, handler) \
	(xv->signal.notify = handler, wl_signal_add(&xs->events.signal, &xv->signal))
	LISTEN(destroy, handle_destroy);
	LISTEN(associate, handle_associate);
	LISTEN(dissociate, handle_dissociate);
	LISTEN(request_configure, handle_request_configure);
	LISTEN(request_move, handle_request_move);
	LISTEN(request_resize, handle_request_resize);
	LISTEN(request_minimize, handle_request_minimize);
	LISTEN(request_maximize, handle_request_maximize);
	LISTEN(request_fullscreen, handle_request_fullscreen);
	LISTEN(request_activate, handle_request_activate);
	LISTEN(set_title, handle_set_title);
	LISTEN(set_decorations, handle_set_decorations);
	LISTEN(set_geometry, handle_set_geometry);
#undef LISTEN
}

static void ready(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, xwayland_ready);
	wlr_xwayland_set_seat(server->xwayland, server->seat);
	load_type_atoms(server->xwayland->display_name);
	/* The pointer over X11 windows that set no cursor of their own. */
	wlr_xcursor_manager_load(server->cursor_mgr, 1);
	struct wlr_xcursor *xc =
		wlr_xcursor_manager_get_xcursor(server->cursor_mgr, "default", 1);
	if (xc && xc->image_count > 0) {
		struct wlr_xcursor_image *img = xc->images[0];
		wlr_xwayland_set_cursor(server->xwayland, img->buffer,
			img->width * 4, img->width, img->height, img->hotspot_x,
			img->hotspot_y);
	}
}

void xwayland_init(struct visiwm_server *server) {
	if (!server->settings.xwayland) {
		unsetenv("DISPLAY");
		return;
	}
	/* Lazy: the X server starts when the first X11 app connects. */
	server->xwayland = wlr_xwayland_create(server->wl_display,
		server->compositor, true);
	if (!server->xwayland) {
		wlr_log(WLR_ERROR, "Can't start XWayland; X11 apps won't run");
		unsetenv("DISPLAY");
		return;
	}
	server->xwayland_ready.notify = ready;
	wl_signal_add(&server->xwayland->events.ready, &server->xwayland_ready);
	server->xwayland_new_surface.notify = new_surface;
	wl_signal_add(&server->xwayland->events.new_surface,
		&server->xwayland_new_surface);
	setenv("DISPLAY", server->xwayland->display_name, true);
	wlr_log(WLR_INFO, "XWayland on DISPLAY=%s", server->xwayland->display_name);
}

void xwayland_finish(struct visiwm_server *server) {
	if (!server->xwayland) {
		return;
	}
	wl_list_remove(&server->xwayland_ready.link);
	wl_list_remove(&server->xwayland_new_surface.link);
	wlr_xwayland_destroy(server->xwayland);
	server->xwayland = NULL;
}
