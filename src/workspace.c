// SPDX-License-Identifier: GPL-2.0-or-later
/* Workspaces, shared by every monitor, in a grid filled a row at a time.
 * A frame is on one workspace, or on all of them while sticky; its scene
 * tree is shown only when it is on the one shown and not iconified. */
#include "server.h"

static uint32_t now_ms(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint32_t)(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

bool frame_here(struct trinitywm_server *server, const struct frame *f) {
	return f->sticky || f->workspace == server->workspace;
}

bool frame_on_screen(struct trinitywm_server *server, const struct frame *f) {
	return !f->iconified && !server->showing_desktop && frame_here(server, f);
}

void frame_update_shown(struct trinitywm_server *server, struct frame *f) {
	foreign_sync(server);
	bool shown = frame_on_screen(server, f) && f->view && f->view->mapped;
	if (!shown) {
		forget_buttons(server, f);
	}
	wlr_scene_node_set_enabled(&f->tree->node, shown);
}

const char *workspace_name(struct trinitywm_server *server, int ws,
		char *buf, size_t size) {
	const char *name = ws >= 0 && ws < SETTINGS_MAX_WORKSPACES ?
		server->settings.workspace_names[ws] : NULL;
	if (name) {
		return name;
	}
	snprintf(buf, size, "Workspace %d", ws + 1);
	return buf;
}

/* The grid's width: rows are filled first. */
static int grid_cols(struct trinitywm_server *server) {
	int n = server->workspace_count;
	int rows = server->settings.workspace_rows;
	rows = rows < 1 ? 1 : rows > n ? n : rows;
	return (n + rows - 1) / rows;
}

/* The workspace's name over a grid of every workspace, for PopupTime ms. */
static void workspace_popup_show(struct trinitywm_server *server) {
	int ms = server->settings.workspace_popup_time;
	if (ms <= 0 || !server->workspace_popup) {
		return;
	}
	char buf[32];
	struct popup_content c = {
		.title = workspace_name(server, server->workspace, buf, sizeof(buf)),
		.selected = -1,
		.cells = server->workspace_count,
		.cols = grid_cols(server),
		.current = server->workspace,
	};
	popup_show_centred(server->workspace_popup, server->theme, &c,
		frame_scale(server), active_output_box(server));
	if (server->workspace_popup_timer) {
		wl_event_source_timer_update(server->workspace_popup_timer, ms);
	}
}

int workspace_popup_timeout(void *data) {
	struct trinitywm_server *server = data;
	popup_hide(server->workspace_popup);
	return 0;
}

/* Step from ws along a row or a column of the grid. Rows are filled
 * first, so the last row may be short. */
static int grid_step(struct trinitywm_server *server, int ws, int dx,
		int dy) {
	int n = server->workspace_count;
	int cols = grid_cols(server);
	int row = ws / cols, col = ws % cols;
	bool wrap = server->settings.workspace_wrap;
	if (dx) {
		int in_row = row * cols + cols > n ? n - row * cols : cols;
		col += dx;
		if (col < 0 || col >= in_row) {
			if (!wrap) {
				return ws;
			}
			col = (col + in_row) % in_row;
		}
	} else {
		/* The rows that have this column. */
		int in_col = (n - col + cols - 1) / cols;
		row += dy;
		if (row < 0 || row >= in_col) {
			if (!wrap) {
				return ws;
			}
			row = (row + in_col) % in_col;
		}
	}
	return row * cols + col;
}

int workspace_target(struct trinitywm_server *server, int value) {
	int n = server->workspace_count, ws = server->workspace;
	switch (value) {
	case ACTION_WS_NEXT:
		return ws + 1 < n ? ws + 1 :
			server->settings.workspace_wrap ? 0 : ws;
	case ACTION_WS_PREVIOUS:
		return ws > 0 ? ws - 1 :
			server->settings.workspace_wrap ? n - 1 : ws;
	case ACTION_WS_LEFT:  return grid_step(server, ws, -1, 0);
	case ACTION_WS_RIGHT: return grid_step(server, ws, 1, 0);
	case ACTION_WS_UP:    return grid_step(server, ws, 0, -1);
	case ACTION_WS_DOWN:  return grid_step(server, ws, 0, 1);
	case ACTION_WS_LAST:
		return server->last_workspace < n ? server->last_workspace : ws;
	}
	return value >= 1 && value <= n ? value - 1 : -1;
}

void workspace_switch(struct trinitywm_server *server, int ws, bool refocus) {
	foreign_sync(server); /* the bar shows the workspaces */
	if (ws < 0 || ws >= server->workspace_count || ws == server->workspace) {
		return;
	}
	cycle_end(server);
	server->showing_desktop = false;
	/* A window being dragged comes along; other grabs end. */
	struct view *grabbed = server->grabbed_view;
	if (grabbed && server->cursor_mode == TINYWL_CURSOR_MOVE &&
			!server->grab_keys) {
		grabbed->frame->workspace = ws;
	} else if (grabbed && !grabbed->frame->sticky) {
		reset_cursor_mode(server);
	}
	uint32_t now = now_ms();
	if (now - server->workspace_since >=
			(uint32_t)server->settings.workspace_last_delay) {
		server->last_workspace = server->workspace;
	}
	server->workspace = ws;
	server->workspace_since = now;
	wallpaper_arrange(server);

	struct view *focused = focused_view(server);
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		frame_update_shown(server, f);
	}
	if (refocus) {
		if (focused && !frame_here(server, focused->frame)) {
			unfocus_all(server);
			focused = NULL;
		}
		if (!focused) {
			focus_fallback(server);
		}
	}
	/* Other windows are under the pointer now. */
	pointer_refresh_later(server);
	workspace_popup_show(server);
	wlr_log(WLR_DEBUG, "workspace %d of %d", ws + 1,
		server->workspace_count);
}

void view_send_to_workspace(struct view *view, int ws, bool follow) {
	struct trinitywm_server *server = view->server;
	if (ws < 0 || ws >= server->workspace_count) {
		return;
	}
	struct frame *f = view->frame;
	struct view *focused = focused_view(server);
	bool was_focused = focused && focused->frame == f;
	if (f->sticky) {
		f->sticky = false;
		frame_update_buttons(f);
	}
	f->workspace = ws;
	if (follow) {
		workspace_switch(server, ws, false);
		if (was_focused) {
			raise_view(f->view);
		} else {
			focus_raise(f->view);
		}
		return;
	}
	frame_update_shown(server, f);
	if (was_focused && !frame_here(server, f)) {
		f->view->impl->set_activated(f->view, false);
		frame_set_focused(f, false);
		focus_fallback(server);
	}
}

void view_set_sticky(struct view *view, bool sticky) {
	struct trinitywm_server *server = view->server;
	struct frame *f = view->frame;
	if (f->sticky == sticky) {
		return;
	}
	f->sticky = sticky;
	if (!sticky) {
		/* It stays where you see it. */
		f->workspace = server->workspace;
	}
	frame_update_buttons(f);
	frame_update_shown(server, f);
}

void workspaces_configure(struct trinitywm_server *server) {
	foreign_sync(server); /* the bar shows the workspaces */
	int n = server->settings.workspaces;
	server->workspace_count = n;
	if (server->last_workspace >= n) {
		server->last_workspace = n - 1;
	}
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		if (f->workspace >= n) {
			f->workspace = n - 1;
		}
	}
	if (server->workspace >= n) {
		/* Its windows are on the last one now: go there with them. */
		wlr_log(WLR_INFO, "workspace %d is gone; on %d now",
			server->workspace + 1, n);
		server->workspace = n - 1;
		server->workspace_since = now_ms();
	}
	wl_list_for_each(f, &server->frames, link) {
		frame_update_shown(server, f);
	}
	pointer_refresh_later(server);
}

static void update_all_shown(struct trinitywm_server *server) {
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		frame_update_shown(server, f);
	}
	pointer_refresh_later(server);
}

/* After the windows moved between workspaces: drop focus from a window
 * that is no longer here, and give it to one that is. */
static void refocus_here(struct trinitywm_server *server) {
	update_all_shown(server);
	struct view *focused = focused_view(server);
	if (focused && !frame_on_screen(server, focused->frame)) {
		unfocus_all(server);
		focused = NULL;
	}
	if (!focused) {
		focus_fallback(server);
	}
}

/* A new, empty workspace: at the end, or where the one shown is, which
 * moves it and those after it one along. Until the next reload. */
void workspace_add(struct trinitywm_server *server, bool current) {
	foreign_sync(server); /* the bar shows the workspaces */
	int n = server->workspace_count;
	if (n >= SETTINGS_MAX_WORKSPACES) {
		wlr_log(WLR_INFO, "AddDesktop: there are %d workspaces already", n);
		return;
	}
	cycle_end(server);
	int at = current ? server->workspace : n;
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		if (f->workspace >= at) {
			f->workspace++;
		}
	}
	if (server->last_workspace >= at) {
		server->last_workspace++;
	}
	server->workspace_count = n + 1;
	refocus_here(server);
	workspace_popup_show(server);
}

/* Take a workspace away, the last or the one shown. Its windows go to
 * the one before it, or after it for the first. Until the next reload. */
void workspace_remove(struct trinitywm_server *server, bool current) {
	foreign_sync(server); /* the bar shows the workspaces */
	int n = server->workspace_count;
	if (n <= 1) {
		return;
	}
	cycle_end(server);
	int at = current ? server->workspace : n - 1;
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		if (f->workspace > at || (f->workspace == at && at > 0)) {
			f->workspace--;
		}
	}
	int *ws[] = { &server->workspace, &server->last_workspace };
	for (int i = 0; i < 2; i++) {
		if (*ws[i] > at || (*ws[i] == at && at > 0)) {
			(*ws[i])--;
		}
	}
	server->workspace_count = n - 1;
	refocus_here(server);
	workspace_popup_show(server);
}

/* Hide every window to show the desktop. Focusing a window, a new
 * window, or going to another workspace ends it. */
void show_desktop(struct trinitywm_server *server, bool on) {
	if (server->showing_desktop == on) {
		return;
	}
	cycle_end(server);
	server->showing_desktop = on;
	if (on) {
		update_all_shown(server);
		unfocus_all(server);
	} else {
		refocus_here(server);
	}
}

/* For focus_view: the window comes back with the rest. */
void show_desktop_end(struct trinitywm_server *server) {
	if (server->showing_desktop) {
		server->showing_desktop = false;
		update_all_shown(server);
	}
}
