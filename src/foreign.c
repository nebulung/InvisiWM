// SPDX-License-Identifier: GPL-2.0-or-later
/* wlr-foreign-toplevel-management: the windows, for taskbars and docks.
 * Each shown window has a handle with its title, app id, state and
 * monitor; a taskbar can ask for a window to be focused, iconified,
 * maximised, made fullscreen or closed. Every tab is a window of its own.
 * Changes are gathered and sent once the event loop is idle. */
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include "server.h"

struct foreign_toplevel {
	struct view *view;
	struct wlr_foreign_toplevel_handle_v1 *handle;
	struct wlr_output *output;
	struct wl_listener maximize, minimize, activate, fullscreen, close;
};

struct view *foreign_view(struct visiwm_server *server, const void *handle) {
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (handle && view->foreign && view->foreign->handle == handle) {
			return view;
		}
	}
	return NULL;
}

static void handle_maximize(struct wl_listener *listener, void *data) {
	struct foreign_toplevel *ft = wl_container_of(listener, ft, maximize);
	const struct wlr_foreign_toplevel_handle_v1_maximized_event *e = data;
	view_maximize(ft->view, e->maximized ?
		FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL : 0);
}

static void handle_minimize(struct wl_listener *listener, void *data) {
	struct foreign_toplevel *ft = wl_container_of(listener, ft, minimize);
	const struct wlr_foreign_toplevel_handle_v1_minimized_event *e = data;
	if (e->minimized) {
		view_iconify(ft->view);
	} else {
		focus_raise(ft->view);
	}
}

static void handle_activate(struct wl_listener *listener, void *data) {
	struct foreign_toplevel *ft = wl_container_of(listener, ft, activate);
	/* It may be on another workspace, iconified, or a hidden tab. */
	focus_raise(ft->view);
}

static void handle_fullscreen(struct wl_listener *listener, void *data) {
	struct foreign_toplevel *ft = wl_container_of(listener, ft, fullscreen);
	const struct wlr_foreign_toplevel_handle_v1_fullscreen_event *e = data;
	view_set_fullscreen(ft->view, e->fullscreen);
}

static void handle_close(struct wl_listener *listener, void *data) {
	struct foreign_toplevel *ft = wl_container_of(listener, ft, close);
	ft->view->impl->close(ft->view);
}

static struct foreign_toplevel *foreign_create(struct view *view) {
	struct visiwm_server *server = view->server;
	struct foreign_toplevel *ft = calloc(1, sizeof(*ft));
	if (!ft) {
		return NULL;
	}
	ft->handle = wlr_foreign_toplevel_handle_v1_create(server->foreign_mgr);
	if (!ft->handle) {
		free(ft);
		return NULL;
	}
	ft->view = view;
	ft->maximize.notify = handle_maximize;
	wl_signal_add(&ft->handle->events.request_maximize, &ft->maximize);
	ft->minimize.notify = handle_minimize;
	wl_signal_add(&ft->handle->events.request_minimize, &ft->minimize);
	ft->activate.notify = handle_activate;
	wl_signal_add(&ft->handle->events.request_activate, &ft->activate);
	ft->fullscreen.notify = handle_fullscreen;
	wl_signal_add(&ft->handle->events.request_fullscreen, &ft->fullscreen);
	ft->close.notify = handle_close;
	wl_signal_add(&ft->handle->events.request_close, &ft->close);
	return ft;
}

/* The window is gone or hidden from apps: its handle goes. */
void foreign_view_gone(struct view *view) {
	struct foreign_toplevel *ft = view->foreign;
	if (!ft) {
		return;
	}
	wl_list_remove(&ft->maximize.link);
	wl_list_remove(&ft->minimize.link);
	wl_list_remove(&ft->activate.link);
	wl_list_remove(&ft->fullscreen.link);
	wl_list_remove(&ft->close.link);
	wlr_foreign_toplevel_handle_v1_destroy(ft->handle);
	free(ft);
	view->foreign = NULL;
}

static void update(struct view *view, struct view *focused) {
	struct visiwm_server *server = view->server;
	if (!view->foreign) {
		view->foreign = foreign_create(view);
		if (!view->foreign) {
			return;
		}
	}
	struct foreign_toplevel *ft = view->foreign;
	struct wlr_foreign_toplevel_handle_v1 *h = ft->handle;
	const char *title = view_title(view);
	const char *app_id = view->impl->get_app_id(view);
	app_id = app_id ? app_id : "";
	if (!h->title || strcmp(h->title, title) != 0) {
		wlr_foreign_toplevel_handle_v1_set_title(h, title);
	}
	if (!h->app_id || strcmp(h->app_id, app_id) != 0) {
		wlr_foreign_toplevel_handle_v1_set_app_id(h, app_id);
	}
	const struct frame *f = view->frame;
	wlr_foreign_toplevel_handle_v1_set_maximized(h,
		f->maximized == (FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL));
	wlr_foreign_toplevel_handle_v1_set_minimized(h, f->iconified);
	wlr_foreign_toplevel_handle_v1_set_fullscreen(h, f->fullscreen);
	wlr_foreign_toplevel_handle_v1_set_activated(h, view == focused &&
		frame_on_screen(server, f));
	struct view *parent = view->impl->get_parent(view);
	wlr_foreign_toplevel_handle_v1_set_parent(h,
		parent && parent->foreign ? parent->foreign->handle : NULL);

	struct wlr_box box = view_box(view);
	double x, y;
	wlr_output_layout_closest_point(server->output_layout, NULL,
		box.x + box.width / 2.0, box.y + box.height / 2.0, &x, &y);
	struct wlr_output *output =
		wlr_output_layout_output_at(server->output_layout, x, y);
	if (output != ft->output) {
		if (ft->output) {
			wlr_foreign_toplevel_handle_v1_output_leave(h, ft->output);
		}
		if (output) {
			wlr_foreign_toplevel_handle_v1_output_enter(h, output);
		}
		ft->output = output;
	}
}

static void sync_idle(void *data) {
	struct visiwm_server *server = data;
	server->foreign_idle = NULL;
	/* The bar, and anything else watching the control socket. */
	ctl_broadcast(server->ctl, "changed\n");
	menu_pinned_refresh(server);
	/* What is shown changed, so which idle inhibitors count may have. */
	idle_update(server);
	struct view *focused = focused_view(server);
	/* Parents first, so a dialog can name its parent's handle: the views
	 * list has them in focus order, so two rounds settle it. */
	for (int round = 0; round < 2; round++) {
		struct view *view;
		wl_list_for_each(view, &server->views, link) {
			if (view->mapped) {
				update(view, focused);
			}
		}
	}
}

/* Something about the windows changed: tell taskbars soon. */
void foreign_sync(struct visiwm_server *server) {
	if (!server->foreign_mgr || server->foreign_idle) {
		return;
	}
	server->foreign_idle = wl_event_loop_add_idle(
		wl_display_get_event_loop(server->wl_display), sync_idle, server);
}

/* A monitor is going: forget it, so it is never named again. */
void foreign_output_gone(struct visiwm_server *server,
		struct wlr_output *output) {
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (view->foreign && view->foreign->output == output) {
			wlr_foreign_toplevel_handle_v1_output_leave(
				view->foreign->handle, output);
			view->foreign->output = NULL;
		}
	}
	foreign_sync(server);
}

void foreign_init(struct visiwm_server *server) {
	server->foreign_mgr =
		wlr_foreign_toplevel_manager_v1_create(server->wl_display);
}
