// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. The pointer and the seat: moving, resizing, frame buttons, mouse
 * bindings, selections and drag and drop.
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
#include "screenshot.h"
#include "server.h"

static void process_cursor_motion(struct visiwm_server *server, uint32_t time);
static void grab_unmaximize(struct view *view, uint32_t edges);

void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, request_cursor);
	/* This event is raised by the seat when a client provides a cursor image */
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	struct wlr_seat_client *focused_client =
		server->seat->pointer_state.focused_client;
	/* This can be sent by any client, so we check to make sure this one is
	 * actually has pointer focus first. */
	if (focused_client == event->seat_client) {
		/* Once we've vetted the client, we can tell the cursor to use the
		 * provided surface as the cursor image. It will set the hardware cursor
		 * on the output that it's currently on and continue to do so as the
		 * cursor moves between outputs. */
		wlr_cursor_set_surface(server->cursor, event->surface,
				event->hotspot_x, event->hotspot_y);
	}
}

void seat_request_set_selection(struct wl_listener *listener, void *data) {
	/* This event is raised by the seat when a client wants to set the selection,
	 * usually when the user copies something. wlroots allows compositors to
	 * ignore such requests if they so choose, but in tinywl we always honor
	 */
	struct visiwm_server *server = wl_container_of(
			listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

/* The primary selection: text is selected, for a middle click to paste.
 * wlroots has checked the serial already. */
void seat_request_set_primary(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, request_set_primary);
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(server->seat, event->source,
		event->serial);
}

/* An app wants to start a drag and drop: only with the button that is held
 * down on it now, and not while VisiWM moves a window with it. */
void seat_request_start_drag(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, request_start_drag);
	struct wlr_seat_request_start_drag_event *event = data;
	if (!server->seat->drag && !session_locked(server) &&
			server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH &&
			wlr_seat_validate_pointer_grab_serial(server->seat,
				event->origin, event->serial)) {
		wlr_seat_start_pointer_drag(server->seat, event->drag,
			event->serial);
		return;
	}
	/* This also tells the app that the drag is canceled. */
	wlr_data_source_destroy(event->drag->source);
}

void seat_start_drag(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, start_drag);
	struct wlr_drag *drag = data;
	wl_signal_add(&drag->events.destroy, &server->drag_destroy);
	if (drag->icon) {
		/* It goes away with the icon. */
		wlr_scene_drag_icon_create(server->drag_tree, drag->icon);
		wlr_scene_node_set_position(&server->drag_tree->node,
			server->cursor->x, server->cursor->y);
	}
}

/* The drag is over. While it lasted the seat ignored focus changes, and no
 * window had the pointer, so bring both up to date. */
void seat_drag_destroy(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, drag_destroy);
	wl_list_remove(&server->drag_destroy.link);
	struct wlr_seat *seat = server->seat;
	struct view *view = focused_view(server);
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (session_locked(server)) {
		return;
	}
	if (view && keyboard && frame_on_screen(server, view->frame)) {
		wlr_seat_keyboard_notify_enter(seat, view->impl->surface(view),
			keyboard->keycodes, keyboard->num_keycodes,
			&keyboard->modifiers);
	} else if (!view) {
		wlr_seat_keyboard_notify_clear_focus(seat);
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	process_cursor_motion(server, now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

/* Give the pointer to whatever is under it after a menu closed. While a
 * button is held this waits: the click that closed the menu is not the
 * window's. */
static void refresh_pointer(struct visiwm_server *server) {
	if (!server->pointer_stale || server->press.active) {
		return;
	}
	server->pointer_stale = false;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	process_cursor_motion(server, now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

void pointer_refresh(struct visiwm_server *server) {
	server->pointer_stale = true;
	refresh_pointer(server);
}

void pointer_idle(void *data) {
	struct visiwm_server *server = data;
	server->pointer_idle = NULL;
	refresh_pointer(server);
}

/* An open menu closed. While it was open, no other app's window could have
 * the pointer. The menu may be half destroyed here, so update later. */
void seat_pointer_grab_end(struct wl_listener *listener, void *data) {
	struct visiwm_server *server = wl_container_of(
			listener, server, pointer_grab_end);
	pointer_refresh_later(server);
}

/* Give the pointer to whatever is under it once the loop is idle, such as
 * after the windows shown changed. */
void pointer_refresh_later(struct visiwm_server *server) {
	server->pointer_stale = true;
	if (!server->pointer_idle) {
		server->pointer_idle = wl_event_loop_add_idle(
			wl_display_get_event_loop(server->wl_display), pointer_idle,
			server);
	}
}

/* What is under the pointer at lx, ly: the view whose frame holds it, and
 * the app's own surface if the pointer is over one rather than the frame. */
struct view *view_at(struct visiwm_server *server, double lx,
		double ly, struct wlr_scene_node **node_out,
		struct wlr_surface **surface, double *sx, double *sy) {
	*surface = NULL;
	/* Not the whole scene: a drag icon is always under the pointer. */
	struct wlr_scene_tree *const order[] = {
		server->overlay_tree, server->layer_popup_tree,
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY],
		server->unmanaged_tree,
		server->view_tree,
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM],
		server->shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND],
	};
	struct wlr_scene_node *node = NULL;
	for (size_t i = 0; !node && i < sizeof(order) / sizeof(order[0]); i++) {
		node = wlr_scene_node_at(&order[i]->node, lx, ly, sx, sy);
	}
	if (node_out) {
		*node_out = node;
	}
	if (node == NULL) {
		return NULL;
	}
	if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_surface *scene_surface =
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
		if (scene_surface) {
			*surface = scene_surface->surface;
		}
	}
	/* Layer-shell surfaces and their popups are no window. */
	for (struct wlr_scene_tree *t = node->parent; t; t = t->node.parent) {
		if (t == server->layer_popup_tree) {
			return NULL;
		}
		for (int i = 0; i < 4; i++) {
			if (t == server->shell_layers[i]) {
				return NULL;
			}
		}
	}
	/* Walk up to the frame's tree, the only tree whose data we set. */
	struct wlr_scene_tree *tree = node->parent;
	while (tree != NULL && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	if (tree == NULL) {
		return NULL;
	}
	struct frame *frame = tree->node.data;
	if (frame->iconified) {
		/* A drop-down app sliding away: nothing to point at any more. */
		*surface = NULL;
		return NULL;
	}
	return frame->view;
}

void reset_cursor_mode(struct visiwm_server *server) {
	/* Reset the cursor mode to passthrough. */
	server->cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server->grabbed_view = NULL;
	server->grab_button = 0;
	server->grab_keys = false;
	stop_repeat(server);
}

static struct snap_box to_snap_box(struct place_box b) {
	return (struct snap_box){ b.x, b.y, b.width, b.height };
}

/* What a grabbed window snaps to: the edges of the screen under the
 * pointer (else its own), and the other windows. Free in->others. */
static void snap_input(struct view *view, struct snap_input *in) {
	struct visiwm_server *server = view->server;
	struct wlr_output *under = wlr_output_layout_output_at(
		server->output_layout, server->cursor->x, server->cursor->y);
	struct wlr_box area, screen;
	if (under) {
		area = output_usable(server, under);
		screen = output_box(server, under);
	} else {
		area = output_area(view);
		screen = output_full(view);
	}
	/* The usable area first, then the screen's own edge. */
	in->area = (struct snap_box){ area.x, area.y, area.width, area.height };
	in->screen = (struct snap_box){ screen.x, screen.y, screen.width,
		screen.height };
	size_t n;
	struct place_box *others = other_frames(view, &n);
	struct snap_box *boxes = n ? calloc(n, sizeof(*boxes)) : NULL;
	for (size_t i = 0; boxes && i < n; i++) {
		boxes[i] = to_snap_box(others[i]);
	}
	free(others);
	in->others = boxes;
	in->nothers = boxes ? n : 0;
}

static void process_cursor_move(struct visiwm_server *server, uint32_t time) {
	/* Move the grabbed view's frame to the new position, snapped. */
	struct view *view = server->grabbed_view;
	struct snap_box prev = to_snap_box(frame_place_box(view));
	struct snap_box want = prev;
	want.x = server->cursor->x - server->grab_x;
	want.y = server->cursor->y - server->grab_y;
	struct snap_input in;
	snap_input(view, &in);
	snap_move(&in, &server->settings.snap, prev, &want);
	free((void *)in.others);
	frame_set_position(view->frame, want.x, want.y);
}

/* The smallest and largest size this view may be resized to: the app's own
 * limits (0 means none), and the theme's MinimumSize while it has a frame.
 * An app whose largest size is smaller than the theme's minimum gets it. */
static void view_size_limits(struct view *view, int *min_w, int *min_h,
		int *max_w, int *max_h) {
	view->impl->get_size_limits(view, min_w, min_h, max_w, max_h);
	if (view->frame->decorated) {
		const struct theme *theme = view->frame->theme;
		int tw = theme->min_width, th = theme->min_height;
		if (*max_w > 0 && *max_w < tw) {
			tw = *max_w;
		}
		if (*max_h > 0 && *max_h < th) {
			th = *max_h;
		}
		if (*min_w < tw) {
			*min_w = tw;
		}
		if (*min_h < th) {
			*min_h = th;
		}
	}
}

static int clamp_size(int size, int min, int max) {
	if (max > 0 && size > max) {
		size = max;
	}
	if (size < min) {
		size = min;
	}
	return size < 1 ? 1 : size;
}

/* The window's own box, without its frame, in layout coordinates. */
struct wlr_box view_box(struct view *view) {
	struct wlr_box geo;
	view->impl->get_geometry(view, &geo);
	struct theme_box b = frame_border(view->frame);
	int x, y;
	frame_get_position(view->frame, &x, &y);
	return (struct wlr_box){x + b.left, y + b.top, geo.width, geo.height};
}

static void process_cursor_resize(struct visiwm_server *server, uint32_t time) {
	/*
	 * Resizing the grabbed view can be a little bit complicated, because we
	 * could be resizing from any corner or edge. This not only resizes the
	 * view on one or two axes, but can also move the view if you resize
	 * from the top or left edges (or top-left corner).
	 *
	 * Note that some shortcuts are taken here. In a more fleshed-out
	 * compositor, you'd wait for the client to prepare a buffer at the new
	 * size, then commit any movement that was prepared.
	 */
	struct view *view = server->grabbed_view;
	double border_x = server->cursor->x - server->grab_x;
	double border_y = server->cursor->y - server->grab_y;
	int new_left = server->grab_geobox.x;
	int new_right = server->grab_geobox.x + server->grab_geobox.width;
	int new_top = server->grab_geobox.y;
	int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

	if (server->resize_edges & WLR_EDGE_TOP) {
		new_top = border_y;
		if (new_top >= new_bottom) {
			new_top = new_bottom - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
		new_bottom = border_y;
		if (new_bottom <= new_top) {
			new_bottom = new_top + 1;
		}
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		new_left = border_x;
		if (new_left >= new_right) {
			new_left = new_right - 1;
		}
	} else if (server->resize_edges & WLR_EDGE_RIGHT) {
		new_right = border_x;
		if (new_right <= new_left) {
			new_right = new_left + 1;
		}
	}

	/* Snap the dragged edges, using the frame's outer box. */
	struct theme_box fb = frame_border(view->frame);
	unsigned snap_edges =
		(server->resize_edges & WLR_EDGE_LEFT ? SNAP_LEFT : 0) |
		(server->resize_edges & WLR_EDGE_RIGHT ? SNAP_RIGHT : 0) |
		(server->resize_edges & WLR_EDGE_TOP ? SNAP_TOP : 0) |
		(server->resize_edges & WLR_EDGE_BOTTOM ? SNAP_BOTTOM : 0);
	struct snap_box want = { new_left - fb.left, new_top - fb.top,
		new_right - new_left + fb.left + fb.right,
		new_bottom - new_top + fb.top + fb.bottom };
	struct snap_input in;
	snap_input(view, &in);
	snap_resize(&in, &server->settings.snap, snap_edges,
		to_snap_box(frame_place_box(view)), &want);
	free((void *)in.others);
	new_left = want.x + fb.left;
	new_top = want.y + fb.top;
	new_right = want.x + want.width - fb.right;
	new_bottom = want.y + want.height - fb.bottom;

	/* Respect the size limits. Keep the edge that is not being dragged
	 * fixed. */
	int min_w, min_h, max_w, max_h;
	view_size_limits(view, &min_w, &min_h, &max_w, &max_h);
	int w = clamp_size(new_right - new_left, min_w, max_w);
	int h = clamp_size(new_bottom - new_top, min_h, max_h);
	if (view->impl->constrain_size) {
		view->impl->constrain_size(view, &w, &h);
		w = clamp_size(w, min_w, max_w);
		h = clamp_size(h, min_h, max_h);
	}
	if (server->resize_edges & WLR_EDGE_LEFT) {
		new_left = new_right - w;
	} else {
		new_right = new_left + w;
	}
	if (server->resize_edges & WLR_EDGE_TOP) {
		new_top = new_bottom - h;
	} else {
		new_bottom = new_top + h;
	}

	struct theme_box b = frame_border(view->frame);
	frame_set_position(view->frame, new_left - b.left, new_top - b.top);
	view->impl->set_size(view, new_right - new_left, new_bottom - new_top);
}

/* End a move or resize, or drop a dragged tab. A maximized side dragged
 * away stays at its new size; one dragged back to the screen's edges is
 * maximized again. */
static void end_grab(struct visiwm_server *server) {
	if (server->cursor_mode == TINYWL_CURSOR_GROUP) {
		drop_tab(server); /* before the mode and the tab are forgotten */
	}
	struct view *view = server->grabbed_view;
	/* It may be on another monitor now. */
	foreign_sync(server);
	if (server->cursor_mode == TINYWL_CURSOR_RESIZE && view &&
			server->grab_max) {
		struct frame *f = view->frame;
		struct wlr_box area = output_area(view);
		struct wlr_box box = view_box(view);
		/* The size it was last asked to be, which it may not be yet. */
		view->impl->get_target_size(view, &box.width, &box.height);
		struct theme_box b = frame_border(f);
		unsigned back = 0;
		if (server->grab_max & FRAME_MAX_HORIZONTAL) {
			if (box.x - b.left == area.x && box.x + box.width + b.right ==
					area.x + area.width) {
				back |= FRAME_MAX_HORIZONTAL;
			} else {
				f->restore.x = box.x;
				f->restore.width = box.width;
			}
		}
		if (server->grab_max & FRAME_MAX_VERTICAL) {
			if (box.y - b.top == area.y && box.y + box.height + b.bottom ==
					area.y + area.height) {
				back |= FRAME_MAX_VERTICAL;
			} else {
				f->restore.y = box.y;
				f->restore.height = box.height;
			}
		}
		if (back) {
			f->maximized |= back;
			view->impl->set_maximized(view,
				f->maximized & FRAME_MAX_HORIZONTAL,
				f->maximized & FRAME_MAX_VERTICAL);
			frame_update_buttons(f);
		}
	}
	server->grab_max = 0;
	reset_cursor_mode(server);
}

/* Esc: put the grabbed frame back as it was before the grab. */
static void cancel_grab(struct visiwm_server *server) {
	struct view *view = server->grabbed_view;
	if (view) {
		struct frame *f = view->frame;
		f->restore = server->grab_orig.restore;
		if (f->maximized != server->grab_orig.maximized) {
			f->maximized = server->grab_orig.maximized;
			view->impl->set_maximized(view,
				f->maximized & FRAME_MAX_HORIZONTAL,
				f->maximized & FRAME_MAX_VERTICAL);
			frame_update_variant(f);
			frame_update_buttons(f);
		}
		frame_set_position(f, server->grab_orig.x, server->grab_orig.y);
		view->impl->set_size(view, server->grab_orig.width,
			server->grab_orig.height);
	}
	server->grab_max = 0;
	reset_cursor_mode(server);
}

void stop_repeat(struct visiwm_server *server) {
	server->repeat_keycode = 0;
	server->repeat_keyboard = NULL;
	if (server->repeat_timer) {
		wl_event_source_timer_update(server->repeat_timer, 0);
	}
}

void start_repeat(struct visiwm_keyboard *keyboard, uint32_t keycode) {
	struct visiwm_server *server = keyboard->server;
	if (server->repeat_keycode != keycode && server->repeat_timer &&
			keyboard->wlr_keyboard->repeat_info.rate > 0 &&
			keyboard->wlr_keyboard->repeat_info.delay > 0) {
		server->repeat_keycode = keycode;
		server->repeat_keyboard = keyboard;
		wl_event_source_timer_update(server->repeat_timer,
			keyboard->wlr_keyboard->repeat_info.delay);
	}
}

int repeat_key(void *data) {
	struct visiwm_server *server = data;
	struct visiwm_keyboard *keyboard = server->repeat_keyboard;
	if (!keyboard || (!server->grab_keys && !server->dialog)) {
		return 0;
	}
	int32_t rate = keyboard->wlr_keyboard->repeat_info.rate;
	uint32_t keycode = server->repeat_keycode;
	if (server->dialog) {
		dialog_key(server, xkb_state_key_get_one_sym(
			keyboard->wlr_keyboard->xkb_state, keycode),
			wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
		if (!server->dialog) {
			stop_repeat(server);
			return 0;
		}
	} else {
		grab_key(keyboard, keycode);
	}
	if (server->repeat_keycode == keycode && rate > 0) {
		wl_event_source_timer_update(server->repeat_timer, 1000 / rate);
	}
	return 0;
}

/* One arrow step of a keyboard move: dx, dy are -1, 0 or 1. Shift jumps
 * to the next edge that way. */
static void key_move(struct visiwm_server *server, int dx, int dy,
		int step, bool jump) {
	struct view *view = server->grabbed_view;
	int x, y;
	frame_get_position(view->frame, &x, &y);
	if (jump) {
		struct snap_input in;
		snap_input(view, &in);
		struct snap_box box = to_snap_box(frame_place_box(view));
		unsigned edge = dx > 0 ? SNAP_RIGHT : dx < 0 ? SNAP_LEFT :
			dy > 0 ? SNAP_BOTTOM : SNAP_TOP;
		int line = snap_next_line(&in, box, edge);
		free((void *)in.others);
		x += dx > 0 ? line - (box.x + box.width) : dx < 0 ? line - box.x : 0;
		y += dy > 0 ? line - (box.y + box.height) : dy < 0 ? line - box.y : 0;
	} else {
		x += dx * step;
		y += dy * step;
	}
	frame_set_position(view->frame, x, y);
}

/* One arrow step of a keyboard resize. The first arrow each way picks
 * the side that moves; after that, the arrow toward it grows the window
 * and the other shrinks it. Shift jumps to the next edge. */
static void key_resize(struct visiwm_server *server, int dx, int dy,
		int step, bool jump) {
	struct view *view = server->grabbed_view;
	struct frame *f = view->frame;
	uint32_t *edges = &server->resize_edges;
	uint32_t axis = dx ? WLR_EDGE_LEFT | WLR_EDGE_RIGHT :
		WLR_EDGE_TOP | WLR_EDGE_BOTTOM;
	uint32_t toward = dx > 0 ? WLR_EDGE_RIGHT : dx < 0 ? WLR_EDGE_LEFT :
		dy > 0 ? WLR_EDGE_BOTTOM : WLR_EDGE_TOP;
	if (dy && f->shaded) {
		return;
	}
	if (!(*edges & axis)) {
		*edges |= toward;
		grab_unmaximize(view, toward);
	}
	uint32_t side = *edges & axis;
	struct wlr_box *g = &server->grab_geobox;
	int l = g->x, t = g->y, r = g->x + g->width, b = g->y + g->height;
	int *e = side == WLR_EDGE_LEFT ? &l : side == WLR_EDGE_RIGHT ? &r :
		side == WLR_EDGE_TOP ? &t : &b;
	int d = dx ? dx : dy;
	if (jump) {
		/* Jump that side of the frame's outer box, from where it is. */
		struct theme_box fb = frame_border(f);
		struct snap_input in;
		snap_input(view, &in);
		struct snap_box box = { l - fb.left, t - fb.top,
			r - l + fb.left + fb.right, b - t + fb.top + fb.bottom };
		int out = side == WLR_EDGE_LEFT ? box.x :
			side == WLR_EDGE_RIGHT ? box.x + box.width :
			side == WLR_EDGE_TOP ? box.y : box.y + box.height;
		/* A thin box at that side, looking the arrow's way. */
		struct snap_box at = dx ? (struct snap_box){ out, box.y, 0,
			box.height } : (struct snap_box){ box.x, out, box.width, 0 };
		int line = snap_next_line(&in, at, toward);
		free((void *)in.others);
		*e += line - out;
	} else {
		*e += d * step;
	}

	int min_w, min_h, max_w, max_h;
	view_size_limits(view, &min_w, &min_h, &max_w, &max_h);
	int w = clamp_size(r - l, min_w, max_w);
	int h = clamp_size(b - t, min_h, max_h);
	if (*edges & WLR_EDGE_LEFT) {
		l = r - w;
	} else {
		r = l + w;
	}
	if (*edges & WLR_EDGE_TOP) {
		t = b - h;
	} else {
		b = t + h;
	}
	*g = (struct wlr_box){ l, t, r - l, b - t };
	struct theme_box fb = frame_border(f);
	frame_set_position(f, l - fb.left, t - fb.top);
	view->impl->set_size(view, r - l, b - t);
}

/* A key during a move or resize. Esc cancels it and Enter ends it; in
 * one the keyboard drives, the arrows move or resize (Ctrl for 1 px,
 * Shift to the next edge), and no other key gets through. Returns true
 * if the key was used. */
bool grab_key(struct visiwm_keyboard *keyboard, uint32_t keycode) {
	struct visiwm_server *server = keyboard->server;
	if ((server->cursor_mode != TINYWL_CURSOR_MOVE &&
			server->cursor_mode != TINYWL_CURSOR_RESIZE) ||
			!server->grabbed_view) {
		return false;
	}
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state,
		keycode, &syms);
	for (int i = 0; i < nsyms; i++) {
		int dx = 0, dy = 0;
		switch (syms[i]) {
		case XKB_KEY_Escape:
			cancel_grab(server);
			wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr,
				"default");
			return true;
		case XKB_KEY_Return:
		case XKB_KEY_KP_Enter:
			end_grab(server);
			wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr,
				"default");
			return true;
		case XKB_KEY_Left:  case XKB_KEY_KP_Left:  dx = -1; break;
		case XKB_KEY_Right: case XKB_KEY_KP_Right: dx = 1;  break;
		case XKB_KEY_Up:    case XKB_KEY_KP_Up:    dy = -1; break;
		case XKB_KEY_Down:  case XKB_KEY_KP_Down:  dy = 1;  break;
		default:
			continue;
		}
		if (!server->grab_keys) {
			return false;
		}
		int step = mods & WLR_MODIFIER_CTRL ? 1 : 8;
		bool jump = mods & WLR_MODIFIER_SHIFT;
		if (server->cursor_mode == TINYWL_CURSOR_MOVE) {
			key_move(server, dx, dy, step, jump);
		} else {
			key_resize(server, dx, dy, step, jump);
		}
		start_repeat(keyboard, keycode);
		return true;
	}
	/* Other keys: kept from apps during a keyboard grab, so a stray key
	 * isn't typed into the window being moved. Modifiers pass. */
	return server->grab_keys && !is_modifier_key(keyboard, keycode);
}

/* The frame button under the pointer; frame is NULL for none. */
static struct button_ref button_under_cursor(struct visiwm_server *server) {
	double sx, sy;
	struct wlr_surface *surface;
	struct view *view = view_at(server, server->cursor->x, server->cursor->y,
		NULL, &surface, &sx, &sy);
	if (!view || surface) {
		return (struct button_ref){0};
	}
	struct frame_hit hit = frame_hit_at(view->frame, server->cursor->x,
		server->cursor->y);
	if (hit.part != FRAME_PART_BUTTON) {
		return (struct button_ref){0};
	}
	return (struct button_ref){view->frame, hit.button};
}

static bool same_button(struct button_ref a, struct button_ref b) {
	return a.frame == b.frame && (!a.frame || a.kind == b.kind);
}

static void set_button(struct button_ref ref, bool hover, bool pressed) {
	if (ref.frame) {
		frame_set_button_state(ref.frame, ref.kind, hover, pressed);
	}
}

/* Let go of the pressed button, if any. */
static void release_button(struct visiwm_server *server) {
	set_button(server->button_pressed, false, false);
	server->button_pressed = (struct button_ref){0};
	server->button_hover = (struct button_ref){0};
}

/* Light the button under the pointer. While one is held down, it shows
 * pressed only while the pointer is still over it. */
static void update_buttons(struct visiwm_server *server) {
	struct button_ref under = button_under_cursor(server);
	if (server->button_pressed.frame) {
		bool over = same_button(under, server->button_pressed);
		set_button(server->button_pressed, over, over);
		return;
	}
	if (!same_button(under, server->button_hover)) {
		set_button(server->button_hover, false, false);
		set_button(under, true, false);
		server->button_hover = under;
	}
}

/* Forget a frame that is going away or being hidden. */
void forget_buttons(struct visiwm_server *server,
		struct frame *frame) {
	if (server->button_hover.frame == frame) {
		server->button_hover = (struct button_ref){0};
	}
	if (server->button_pressed.frame == frame) {
		server->button_pressed = (struct button_ref){0};
	}
}

uint32_t keyboard_mods(struct visiwm_server *server) {
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
	return keyboard ? wlr_keyboard_get_modifiers(keyboard) &
		SETTINGS_MOD_MASK : 0;
}

/* Run the binding for this event, if there is one. */
static void fire_mouse(struct visiwm_server *server,
		enum mouse_context context, enum mouse_event event, uint32_t mods,
		uint32_t button, struct view *view) {
	const struct mouse_binding *b = settings_find_mouse(&server->settings,
		context, event, mods, button);
	if (b) {
		run_actions(server, &b->actions, view, context);
	}
}

/* An event of the button held down. */
static void fire_press(struct visiwm_server *server, enum mouse_event event) {
	fire_mouse(server, server->press.context, event, server->press.mods,
		server->press.button, server->press.view);
}

/* FocusDelay is up: the window's Enter actions run. */
int enter_timeout(void *data) {
	struct visiwm_server *server = data;
	struct view *view = server->enter_pending;
	server->enter_pending = NULL;
	if (view && view->mapped && !server->cycle.active) {
		fire_mouse(server, MOUSE_FRAME, MOUSE_ENTER, keyboard_mods(server), 0,
			view);
	}
	return 0;
}

/* Enter and Leave, when the pointer moves onto another window or the
 * desktop. */
static void update_hover(struct visiwm_server *server, struct view *view) {
	if (server->cycle.active) {
		return; /* the keys choose: no Enter may focus another */
	}
	if (server->hover_known && server->hover_view == view) {
		return;
	}
	uint32_t mods = keyboard_mods(server);
	if (server->enter_pending) {
		/* Left before its Enter ran: neither runs. */
		server->enter_pending = NULL;
		wl_event_source_timer_update(server->enter_timer, 0);
	} else if (server->hover_known) {
		struct view *old = server->hover_view;
		fire_mouse(server, old ? MOUSE_FRAME : MOUSE_ROOT, MOUSE_LEAVE, mods,
			0, old);
	}
	server->hover_known = true;
	server->hover_view = view;
	if (view && server->settings.focus_delay > 0) {
		server->enter_pending = view;
		wl_event_source_timer_update(server->enter_timer,
			server->settings.focus_delay);
		return;
	}
	fire_mouse(server, view ? MOUSE_FRAME : MOUSE_ROOT, MOUSE_ENTER, mods, 0,
		view);
}

/* The mouse context under the pointer, and the window there, if any. */
static enum mouse_context context_at(struct visiwm_server *server,
		struct view **view_out) {
	double sx, sy;
	struct wlr_surface *surface;
	struct view *view = view_at(server, server->cursor->x, server->cursor->y,
		NULL, &surface, &sx, &sy);
	*view_out = view;
	if (!view && surface && surface_is_layer(surface) &&
			!surface_is_background(surface)) {
		/* A panel: its own clicks, like a window's inside. */
		return MOUSE_CLIENT;
	}
	if (!view) {
		return MOUSE_ROOT;
	}
	if (surface) {
		return MOUSE_CLIENT;
	}
	struct frame_hit hit = frame_hit_at(view->frame, server->cursor->x,
		server->cursor->y);
	switch (hit.part) {
	case FRAME_PART_BUTTON: {
		static const enum mouse_context contexts[THEME_BUTTON_KINDS] = {
			MOUSE_CLOSE, MOUSE_MAXIMIZE, MOUSE_ICONIFY, MOUSE_SHADE,
			MOUSE_ICON, MOUSE_ALLDESKTOPS, MOUSE_ABOVE,
		};
		return contexts[hit.button];
	}
	case FRAME_PART_TITLEBAR:
		if (hit.tab) {
			*view_out = hit.tab; /* actions go to the tab clicked */
		}
		return MOUSE_TITLEBAR;
	case FRAME_PART_BORDER:   return MOUSE_BORDER;
	case FRAME_PART_NONE:     return MOUSE_FRAME;
	case FRAME_PART_RESIZE:   break;
	}
	static const struct { uint32_t edges; enum mouse_context context; } map[] = {
		{ WLR_EDGE_TOP, MOUSE_TOP }, { WLR_EDGE_BOTTOM, MOUSE_BOTTOM },
		{ WLR_EDGE_LEFT, MOUSE_LEFT }, { WLR_EDGE_RIGHT, MOUSE_RIGHT },
		{ WLR_EDGE_TOP | WLR_EDGE_LEFT, MOUSE_TLCORNER },
		{ WLR_EDGE_TOP | WLR_EDGE_RIGHT, MOUSE_TRCORNER },
		{ WLR_EDGE_BOTTOM | WLR_EDGE_LEFT, MOUSE_BLCORNER },
		{ WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT, MOUSE_BRCORNER },
	};
	for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
		if (map[i].edges == hit.edges) {
			return map[i].context;
		}
	}
	return MOUSE_FRAME;
}

/* Whether VisiWM keeps this button from the app. Clicks on the frame
 * always stay with VisiWM. Inside the app they reach it, as in Openbox,
 * unless the button is bound in a context Client falls back to, such as
 * Frame with Mod held. */
static bool mouse_swallows(const struct settings *s,
		enum mouse_context context, uint32_t mods, uint32_t button) {
	if (context != MOUSE_CLIENT) {
		return true;
	}
	for (int c = context; c >= 0; c = settings_mouse_fallback(c)) {
		for (size_t i = 0; i < s->nbuttons; i++) {
			const struct mouse_binding *b = &s->buttons[i];
			if ((int)b->context == c && b->button == button &&
					b->mods == mods && b->event <= MOUSE_DRAG) {
				return c != MOUSE_CLIENT;
			}
		}
	}
	return false;
}

struct surface_search {
	struct wlr_surface *surface;
	bool found;
	int x, y;
};

static void match_surface(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	struct surface_search *search = data;
	struct wlr_scene_surface *scene_surface =
		wlr_scene_surface_try_from_buffer(buffer);
	if (scene_surface && scene_surface->surface == search->surface) {
		search->found = true;
		search->x = sx;
		search->y = sy;
	}
}

/* The surface an app's button press went to, while any button it saw pressed
 * is still down, with the pointer's place on it in sx, sy. NULL if there is
 * none, it is gone or hidden, or a grab decides instead: a drag and drop or
 * an open menu, which the pointer must be able to enter. */
static struct wlr_surface *held_surface(struct visiwm_server *server,
		double *sx, double *sy) {
	struct wlr_seat *seat = server->seat;
	struct surface_search search = {
		.surface = seat->pointer_state.focused_surface,
	};
	if (!search.surface || seat->pointer_state.button_count == 0 ||
			wlr_seat_pointer_has_grab(seat)) {
		return NULL;
	}
	wlr_scene_node_for_each_buffer(&server->scene->tree.node, match_surface,
		&search);
	if (!search.found) {
		return NULL;
	}
	*sx = server->cursor->x - search.x;
	*sy = server->cursor->y - search.y;
	return search.surface;
}

static void process_cursor_motion(struct visiwm_server *server, uint32_t time) {
	if (session_locked(server)) {
		lock_cursor_motion(server, time);
		return;
	}
	wlr_scene_node_set_position(&server->drag_tree->node, server->cursor->x,
		server->cursor->y);
	if (server->menu) {
		/* An open menu has the pointer; no window sees it. */
		menu_motion(server);
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		wlr_seat_pointer_clear_focus(server->seat);
		return;
	}
	if (dialog_motion(server) || overview_motion(server)) {
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		wlr_seat_pointer_clear_focus(server->seat);
		return;
	}
	if (screenshot_motion(server)) {
		return;
	}
	/* If the mode is non-passthrough, delegate to those functions. */
	if (server->grab_keys) {
		return;
	} else if (server->cursor_mode == TINYWL_CURSOR_MOVE) {
		process_cursor_move(server, time);
		return;
	} else if (server->cursor_mode == TINYWL_CURSOR_RESIZE) {
		process_cursor_resize(server, time);
		return;
	} else if (server->cursor_mode == TINYWL_CURSOR_GROUP) {
		return;
	}
	if (server->press.active && !server->press.dragged) {
		double dx = server->cursor->x - server->press.x;
		double dy = server->cursor->y - server->press.y;
		double t = server->settings.drag_threshold;
		if ((dx != 0 || dy != 0) && dx * dx + dy * dy >= t * t) {
			server->press.dragged = true;
			if (server->button_pressed.frame) {
				set_button(server->button_pressed, false, false);
				server->button_pressed = (struct button_ref){0};
			}
			fire_press(server, MOUSE_DRAG);
			if (server->cursor_mode != TINYWL_CURSOR_PASSTHROUGH) {
				/* Catch up with the pointer from where it was pressed. */
				server->grab_x -= dx;
				server->grab_y -= dy;
				process_cursor_motion(server, time);
				return;
			}
		}
	}
	double sx, sy;
	if (held_surface(server, &sx, &sy)) {
		/* The app has the button: it sees the pointer wherever it goes, so
		 * a selection or scrollbar works past the window's edge. */
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
		return;
	}
	update_buttons(server);
	if (server->press.active && server->press.swallowed) {
		/* VisiWM has the button: apps don't see the pointer. */
		return;
	}

	/* Otherwise, find the view under the pointer and send the event along. */
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *surface = NULL;
	struct wlr_scene_node *node;
	struct view *view = view_at(server, server->cursor->x, server->cursor->y,
		&node, &surface, &sx, &sy);
	menu_pinned_motion(server, node);
	if (!server->press.active) {
		update_hover(server, view);
	}
	if (!surface) {
		/* Over the desktop or a frame: show the default cursor image, or
		 * arrows over a frame's resize zone. This is what makes the cursor
		 * image appear when you move it around the screen, not over any
		 * app. */
		const char *image = "default";
		if (view) {
			struct frame_hit hit = frame_hit_at(view->frame,
				server->cursor->x, server->cursor->y);
			if (hit.part == FRAME_PART_RESIZE) {
				image = wlr_xcursor_get_resize_name(hit.edges);
			}
		}
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, image);
	}
	if (surface) {
		/*
		 * Send pointer enter and motion events.
		 *
		 * The enter event gives the surface "pointer focus", which is distinct
		 * from keyboard focus. You get pointer focus by moving the pointer over
		 * a window.
		 *
		 * Note that wlroots will avoid sending duplicate enter/motion events if
		 * the surface has already has pointer focus or if the client is already
		 * aware of the coordinates passed.
		 */
		wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(seat, time, sx, sy);
	} else {
		/* Clear pointer focus so future button events and such are not sent to
		 * the last client to have the cursor over it. */
		wlr_seat_pointer_clear_focus(seat);
	}
}

void server_cursor_motion(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a _relative_
	 * pointer motion event (i.e. a delta) */
	struct visiwm_server *server =
		wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	/* The cursor doesn't move unless we tell it to. The cursor automatically
	 * handles constraining the motion to the output layout, as well as any
	 * special configuration applied for the specific input device which
	 * generated the event. You can pass NULL for the device if you want to move
	 * the cursor around without any input. */
	pointer_motion(server, &event->pointer->base, event->time_msec,
		event->delta_x, event->delta_y,
		event->unaccel_dx, event->unaccel_dy);
	idle_activity(server);
	process_cursor_motion(server, event->time_msec);
}

void server_cursor_motion_absolute(
		struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an _absolute_
	 * motion event, from 0..1 on each axis. This happens, for example, when
	 * wlroots is running under a Wayland window rather than KMS+DRM, and you
	 * move the mouse over the window. You could enter the window from any edge,
	 * so we have to warp the mouse there. There is also some hardware which
	 * emits these events. */
	struct visiwm_server *server =
		wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	double lx, ly;
	wlr_cursor_absolute_to_layout_coords(server->cursor, &event->pointer->base,
		event->x, event->y, &lx, &ly);
	double dx = lx - server->cursor->x, dy = ly - server->cursor->y;
	pointer_motion(server, &event->pointer->base, event->time_msec,
		dx, dy, dx, dy);
	idle_activity(server);
	process_cursor_motion(server, event->time_msec);
}

static void start_press(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	struct view *view;
	enum mouse_context context = context_at(server, &view);
	uint32_t mods = keyboard_mods(server);
	bool swallowed = mouse_swallows(&server->settings, context, mods,
		event->button);
	server->press.active = true;
	server->press.dragged = false;
	server->press.swallowed = swallowed;
	server->press.button = event->button;
	server->press.mods = mods;
	server->press.context = context;
	server->press.view = view;
	server->press.x = server->cursor->x;
	server->press.y = server->cursor->y;
	struct button_ref button = button_under_cursor(server);
	if (button.frame) {
		/* Shown pressed while the pointer stays over it. */
		set_button(server->button_hover, false, false);
		server->button_pressed = button;
		update_buttons(server);
	}
	/* Focus first, then the click: an app only learns what a middle click
	 * would paste when it gets the keyboard. But an open menu sees the click
	 * first, because no window can get the keyboard until it closes. */
	bool menu = wlr_seat_pointer_has_grab(server->seat);
	if (!menu) {
		fire_press(server, MOUSE_PRESS);
	}
	if (!swallowed) {
		wlr_seat_pointer_notify_button(server->seat, event->time_msec,
			event->button, event->state);
	}
	if (menu) {
		fire_press(server, MOUSE_PRESS);
	}
}

/* Send a button to the app. After its last button comes up outside the
 * surface, the pointer belongs to whatever is under it again. */
static void forward_button(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	double sx, sy;
	struct wlr_surface *held = held_surface(server, &sx, &sy), *under;
	wlr_seat_pointer_notify_button(server->seat, event->time_msec,
		event->button, event->state);
	if (held && server->seat->pointer_state.button_count == 0 &&
			server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH) {
		view_at(server, server->cursor->x, server->cursor->y, NULL, &under,
			&sx, &sy);
		if (under != held) {
			process_cursor_motion(server, event->time_msec);
		}
	}
}

/* The held button was let go. A Click is a press and release in the same
 * place without a drag; two within DoubleClickTime make a DoubleClick. */
static void end_press(struct visiwm_server *server,
		struct wlr_pointer_button_event *event, bool may_click) {
	fire_press(server, MOUSE_RELEASE);
	struct view *view;
	if (may_click && !server->press.dragged &&
			context_at(server, &view) == server->press.context &&
			view == server->press.view) {
		fire_press(server, MOUSE_CLICK);
		struct last_click *last = &server->last_click;
		if (last->button == server->press.button &&
				last->context == server->press.context &&
				last->view == view && event->time_msec - last->time <=
				(uint32_t)server->settings.double_click_time) {
			fire_press(server, MOUSE_DOUBLECLICK);
			last->button = 0;
		} else {
			last->button = server->press.button;
			last->time = event->time_msec;
			last->context = server->press.context;
			last->view = view;
		}
	}
	if (server->button_pressed.frame) {
		release_button(server);
		update_buttons(server);
	}
	server->press.active = false;
	if (!server->press.swallowed) {
		forward_button(server, event);
	}
	if (server->cursor_mode != TINYWL_CURSOR_PASSTHROUGH) {
		end_grab(server);
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
	}
	refresh_pointer(server);
}

void server_cursor_button(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits a button
	 * event. */
	struct visiwm_server *server =
		wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *event = data;
	idle_activity(server);
	server->tap_keycode = 0; /* Super+click is no tap of Super */
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		host_keys_check(server);
	}
	if (session_locked(server)) {
		lock_cursor_button(server, event);
		return;
	}

	if (server->dialog || server->menu || server->overview ||
			server->menu_swallow_button) {
		bool ends_press = event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
			server->press.active && event->button == server->press.button;
		if (dialog_button(server, event) || overview_button(server, event) ||
				menu_button(server, event)) {
			if (ends_press) {
				end_press(server, event, false);
			}
			return;
		}
	}
	if (screenshot_button(server, event)) {
		return;
	}
	/* During a grab a binding started, no button reaches the client;
	 * releasing the grab's button ends it. */
	if (server->grab_button) {
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED &&
				event->button == server->grab_button) {
			end_grab(server);
			end_press(server, event, false);
		}
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED &&
			!server->press.active &&
			server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH &&
			!wlr_seat_pointer_has_grab(server->seat) &&
			menu_pinned_press(server, event)) {
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && !server->press.active) {
		double sx, sy;
		struct wlr_surface *surface;
		view_at(server, server->cursor->x, server->cursor->y, NULL,
			&surface, &sx, &sy);
		layer_clicked(server, surface);
		start_press(server, event);
	} else if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && server->press.active &&
			event->button == server->press.button) {
		end_press(server, event, true);
	} else if (!server->press.active || !server->press.swallowed) {
		/* Another button while one is held goes where the first went. */
		forward_button(server, event);
	}
}

void server_cursor_axis(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an axis event,
	 * for example when you move the scroll wheel. */
	struct visiwm_server *server =
		wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	idle_activity(server);
	server->tap_keycode = 0;
	host_keys_check(server);
	if (session_locked(server)) {
		wlr_seat_pointer_notify_axis(server->seat, event->time_msec,
			event->orientation, event->delta, event->delta_discrete,
			event->source, event->relative_direction);
		return;
	}
	if (screenshot_picking(server) || dialog_scroll(server, event) ||
			server->overview) {
		return;
	}
	if (menu_takes_scroll(server)) {
		if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL &&
				event->delta_discrete) {
			if ((server->scroll_acc < 0) != (event->delta_discrete < 0)) {
				server->scroll_acc = 0;
			}
			server->scroll_acc += event->delta_discrete;
			int steps = server->scroll_acc / 120;
			server->scroll_acc -= steps * 120;
			if (steps) {
				menu_scroll(server, steps);
			}
		}
		return;
	}
	/* A mouse wheel's steps act as the buttons Up and Down. */
	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL &&
			event->source == WL_POINTER_AXIS_SOURCE_WHEEL && event->delta_discrete &&
			!server->press.active &&
			server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH) {
		if ((server->scroll_acc < 0) != (event->delta_discrete < 0)) {
			server->scroll_acc = 0;
		}
		server->scroll_acc += event->delta_discrete;
		uint32_t button = event->delta_discrete < 0 ?
			SETTINGS_BUTTON_UP : SETTINGS_BUTTON_DOWN;
		struct view *view;
		enum mouse_context context = context_at(server, &view);
		uint32_t mods = keyboard_mods(server);
		bool swallowed = mouse_swallows(&server->settings, context, mods,
			button);
		while (abs(server->scroll_acc) >= 120) {
			server->scroll_acc += server->scroll_acc < 0 ? 120 : -120;
			fire_mouse(server, context, MOUSE_PRESS, mods, button, view);
			fire_mouse(server, context, MOUSE_RELEASE, mods, button, view);
			fire_mouse(server, context, MOUSE_CLICK, mods, button, view);
		}
		if (swallowed) {
			return;
		}
	}
	/* Notify the client with pointer focus of the axis event. */
	wlr_seat_pointer_notify_axis(server->seat,
			event->time_msec, event->orientation, event->delta,
			event->delta_discrete, event->source,
			event->relative_direction);
}

void server_cursor_frame(struct wl_listener *listener, void *data) {
	/* This event is forwarded by the cursor when a pointer emits an frame
	 * event. Frame events are sent after regular pointer events to group
	 * multiple events together. For instance, two axis events may happen at the
	 * same time, in which case a frame event won't be sent in between. */
	struct visiwm_server *server =
		wl_container_of(listener, server, cursor_frame);
	/* Notify the client with pointer focus of the frame event. */
	wlr_seat_pointer_notify_frame(server->seat);
}

void input_cancel(struct visiwm_server *server) {
	/* Menus' grabs (popups get popup_done) and drags. */
	wlr_seat_pointer_end_grab(server->seat);
	wlr_seat_keyboard_end_grab(server->seat);
	wlr_seat_touch_end_grab(server->seat);
	if (server->cursor_mode == TINYWL_CURSOR_MOVE ||
			server->cursor_mode == TINYWL_CURSOR_RESIZE) {
		cancel_grab(server);
	}
	if (server->button_pressed.frame) {
		release_button(server);
	}
	server->button_pressed = (struct button_ref){0};
	server->press.active = false;
	reset_cursor_mode(server);
	reset_chains(server, 0);
	cycle_cancel(server);
	popup_hide(server->workspace_popup);
	screenshot_cancel(server);
	menu_close(server);
	dialog_close(server);
	overview_close(server);
}

void begin_interactive(struct view *view,
		enum visiwm_cursor_mode mode, uint32_t edges) {
	/* This function sets up an interactive move or resize operation, where the
	 * compositor stops propegating pointer events to clients and instead
	 * consumes them itself, to move or resize windows. */
	struct visiwm_server *server = view->server;
	struct wlr_surface *focused_surface =
		server->seat->pointer_state.focused_surface;
	if (focused_surface == NULL || view->impl->surface(view) !=
			wlr_surface_get_root_surface(focused_surface)) {
		/* Deny move/resize requests from unfocused clients. */
		return;
	}
	start_grab(view, mode, edges);
}

/* Dragging a maximized side unmaximizes that way only; end_grab
 * maximizes it again if it is dragged back. */
static void grab_unmaximize(struct view *view, uint32_t edges) {
	struct frame *f = view->frame;
	unsigned dragged =
		(edges & (WLR_EDGE_LEFT | WLR_EDGE_RIGHT) ?
			FRAME_MAX_HORIZONTAL : 0) |
		(edges & (WLR_EDGE_TOP | WLR_EDGE_BOTTOM) ?
			FRAME_MAX_VERTICAL : 0);
	dragged &= f->maximized;
	if (dragged) {
		view->server->grab_max |= dragged;
		f->maximized &= ~dragged;
		view->impl->set_maximized(view,
			f->maximized & FRAME_MAX_HORIZONTAL,
			f->maximized & FRAME_MAX_VERTICAL);
		frame_update_buttons(f);
	}
}

void start_grab(struct view *view, enum visiwm_cursor_mode mode,
		uint32_t edges) {
	struct visiwm_server *server = view->server;
	struct frame *f = view->frame;
	if (mode == TINYWL_CURSOR_GROUP) {
		/* The tab itself is dragged; it is dropped in end_grab. */
		server->grabbed_view = view;
		server->cursor_mode = mode;
		wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "grabbing");
		return;
	}
	view = f->view;
	if (f->fullscreen) {
		return;
	}
	server->grab_max = 0;
	frame_get_position(f, &server->grab_orig.x, &server->grab_orig.y);
	view->impl->get_target_size(view, &server->grab_orig.width,
		&server->grab_orig.height);
	server->grab_orig.maximized = f->maximized;
	server->grab_orig.restore = f->restore;
	if (mode == TINYWL_CURSOR_MOVE && f->maximized) {
		/* Moving a maximized window restores it under the pointer: at the
		 * same place across it, and with its top where it was. */
		struct wlr_box cur = view_box(view);
		struct wlr_box *r = &f->restore;
		if (server->grab_keys) {
			/* From the keyboard it goes back to where it was. */
		} else if (f->maximized & FRAME_MAX_HORIZONTAL) {
			double across = cur.width > 0 ?
				(server->cursor->x - cur.x) / cur.width : 0.5;
			r->x = server->cursor->x - across * r->width;
		}
		if ((f->maximized & FRAME_MAX_VERTICAL) && !server->grab_keys) {
			r->y = cur.y;
		}
		view_maximize(view, 0);
	} else if (mode == TINYWL_CURSOR_RESIZE) {
		if (f->shaded) {
			/* A shaded window only gets wider or narrower. */
			edges &= WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
			if (!edges && !server->grab_keys) {
				return;
			}
		}
		grab_unmaximize(view, edges);
	}
	server->grabbed_view = view;
	server->cursor_mode = mode;

	if (mode == TINYWL_CURSOR_MOVE) {
		int x, y;
		frame_get_position(view->frame, &x, &y);
		server->grab_x = server->cursor->x - x;
		server->grab_y = server->cursor->y - y;
	} else {
		struct wlr_box box = view_box(view);
		double border_x = box.x + ((edges & WLR_EDGE_RIGHT) ? box.width : 0);
		double border_y = box.y + ((edges & WLR_EDGE_BOTTOM) ? box.height : 0);
		server->grab_x = server->cursor->x - border_x;
		server->grab_y = server->cursor->y - border_y;
		server->grab_geobox = box;
		server->resize_edges = edges;
	}
}
