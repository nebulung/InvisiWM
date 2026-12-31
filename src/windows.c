// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * InvisiWM. Windows: focus, stacking, states, tabs, rules and placement.
 *
 * Split from invisiwm.c, which was adapted from tinywl (wlroots 0.17.1).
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
#include "remember.h"

/* Show a tab in its frame. The frame's size and state are the window's:
 * the tab is asked to take them, now that it is seen. */
/* Tell the frame whether its shown tab is a dialog, for the theme's
 * Dialog variant. */
/* Take the frame's variant from its shown tab: Dialog if it is one, and
 * any its rules turn on. */
_Static_assert((int)RULE_VARIANTS == (int)THEME_VARIANTS &&
	(int)RULE_VARIANT_BORDERLESS == (int)THEME_VARIANT_BORDERLESS &&
	(int)RULE_VARIANT_DIALOG == (int)THEME_VARIANT_DIALOG,
	"rule variants must follow enum theme_variant");
void frame_set_dialog(struct view *view) {
	struct frame *f = view->frame;
	bool dialog = view->impl->is_dialog(view);
	if (f->view != view) {
		return;
	}
	f->opacity_focused = view->opacity_focused;
	f->opacity_unfocused = view->opacity_unfocused;
	if (f->dialog != dialog || f->rule_variants != view->rule_variants) {
		f->dialog = dialog;
		f->rule_variants = view->rule_variants;
		frame_update_variant(f);
	}
}

/* Rewrite the shown title by the Title rules, after the app changes it. */
void update_shown_title(struct view *view) {
	free(view->shown_title);
	view->shown_title = rules_title(&view->server->settings.rules,
		view->impl->get_app_id(view), view->impl->get_title(view),
		view->impl->get_type(view), view->impl->is_dialog(view));
	foreign_sync(view->server);
}

static void show_tab(struct view *view) {
	struct frame *f = view->frame;
	struct view *old = f->view;
	if (old == view) {
		return;
	}
	int width, height, w, h;
	old->impl->get_target_size(old, &width, &height);
	frame_show_view(f, view);
	frame_set_dialog(view);
	frame_update(f); /* at the tab's own opacity */
	view->impl->set_maximized(view, f->maximized & FRAME_MAX_HORIZONTAL,
		f->maximized & FRAME_MAX_VERTICAL);
	view->impl->set_fullscreen(view, f->fullscreen);
	view->impl->get_target_size(view, &w, &h);
	if (width > 0 && height > 0 && (w != width || h != height)) {
		view->impl->set_size(view, width, height);
	}
}

/* The window to focus when the focused one goes: the first in focus order
 * that is a shown tab and not iconified. */
struct view *next_focus(struct invisiwm_server *server) {
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (view == view->frame->view &&
				frame_on_screen(server, view->frame)) {
			return view;
		}
	}
	return NULL;
}

static void restack_fullscreen(struct invisiwm_server *server);

void focus_view(struct view *view) {
	/* Note: this function only deals with keyboard focus. */
	if (view == NULL) {
		return;
	}
	struct invisiwm_server *server = view->server;
	if (!server->cycle.stepping) {
		cycle_end(server);
	}
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *surface = view->impl->surface(view);
	show_desktop_end(server);
	if (!frame_here(server, view->frame)) {
		workspace_switch(server, view->frame->workspace, false);
	}
	show_tab(view);
	if (view->frame->iconified) {
		/* Focusing an iconified window brings it back. */
		view->frame->iconified = false;
		wlr_scene_node_set_enabled(&view->frame->tree->node, true);
		raise_view(view);
	}
	if (!wl_list_empty(&server->views)) {
		struct view *prev = wl_container_of(server->views.next, prev, link);
		if (prev == view && view->frame->focused &&
				seat->keyboard_state.focused_surface == surface) {
			/* Don't re-focus an already focused view. Its frame isn't
			 * focused if it just moved there as a tab. */
			return;
		}
		if (prev != view) {
			/*
			 * Deactivate the previously focused view. This lets the client
			 * know it no longer has focus and the client will repaint
			 * accordingly, e.g. stop displaying a caret.
			 */
			prev->impl->set_activated(prev, false);
			frame_set_focused(prev->frame, false);
		}
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	/* Being focused answers a request for attention. */
	frame_set_attention(view->frame, false);
	/* To the front of the focus order. Raising is separate. */
	wl_list_remove(&view->link);
	wl_list_insert(&server->views, &view->link);
	/* Activate the new view */
	view->impl->set_activated(view, true);
	frame_set_focused(view->frame, true);
	/*
	 * Tell the seat to have the keyboard enter this surface. wlroots will keep
	 * track of this and automatically send key events to the appropriate
	 * clients without additional work on your part.
	 */
	/* A lock screen or launcher keeps the keyboard; else a panel that had
	 * it gives it up. */
	if (keyboard != NULL && !layer_holds_keyboard(server) &&
			!session_locked(server)) {
		layer_focus_lost(server);
		wlr_seat_keyboard_notify_enter(seat, surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
	restack_fullscreen(server);
	foreign_sync(server);
}

/* The mapped window whose dialog view is, or NULL. */
static struct view *view_parent(struct view *view) {
	return view->impl->get_parent(view);
}

/* Whether view is a dialog of anc, or a dialog of one of its dialogs. */
static bool view_descends(struct view *view, struct view *anc) {
	for (int depth = 0; view && depth < 32; depth++) {
		view = view_parent(view);
		if (view == anc) {
			return true;
		}
	}
	return false;
}

struct view *view_root(struct view *view) {
	struct view *p;
	for (int depth = 0; depth < 32 && (p = view_parent(view)); depth++) {
		view = p;
	}
	return view;
}

/* Raise view's dialogs, and theirs, above it. */
static void raise_dialogs(struct view *view, struct view *last) {
	struct view *v, *tmp;
	wl_list_for_each_safe(v, tmp, &view->server->views, link) {
		if (v != last && v->frame != view->frame && view_parent(v) == view) {
			wlr_scene_node_raise_to_top(&v->frame->tree->node);
			raise_dialogs(v, last);
		}
	}
}

/* Raise the window with its family: its parent and the parent's other
 * dialogs come up too, dialogs stay above their parent, and view ends
 * on top of its family. */
void raise_view(struct view *view) {
	if (view == NULL) {
		return;
	}
	struct view *root = view_root(view);
	wlr_scene_node_raise_to_top(&root->frame->tree->node);
	raise_dialogs(root, view);
	if (view != root) {
		wlr_scene_node_raise_to_top(&view->frame->tree->node);
		raise_dialogs(view, NULL);
	}
}

/* Keep view's dialogs just above it, in their order. */
static void place_dialogs(struct view *view) {
	struct view *v;
	wl_list_for_each(v, &view->server->views, link) {
		struct wlr_scene_node *n = &v->frame->tree->node,
			*pn = &view->frame->tree->node;
		if (v->frame != view->frame && view_parent(v) == view) {
			if (n->parent == pn->parent) {
				wlr_scene_node_place_above(n, pn);
			}
			place_dialogs(v);
		}
	}
}

/* Lower the window's whole family to the bottom of its layer. */
void lower_view(struct view *view) {
	if (view == NULL) {
		return;
	}
	struct view *root = view_root(view);
	wlr_scene_node_lower_to_bottom(&root->frame->tree->node);
	place_dialogs(root);
}

/* Which scene tree a frame belongs in. A fullscreen window is above the
 * rest only while it, or one of its dialogs, has focus: then Alt-Tab
 * away from a game shows the window you went to. */

static struct wlr_scene_tree *frame_layer_tree(struct view *view) {
	struct invisiwm_server *server = view->server;
	struct frame *f = view->frame;
	if (f->fullscreen) {
		struct view *focus = focused_view(server);
		if (focus && (focus->frame == f || view_descends(focus, f->view))) {
			return server->layers[FRAME_LAYER_FULLSCREEN];
		}
	}
	return server->layers[f->layer];
}

/* Move fullscreen windows in or out of the top layer as focus changes. */
static void restack_fullscreen(struct invisiwm_server *server) {
	struct view *v, *focus = focused_view(server);
	wl_list_for_each(v, &server->views, link) {
		if (v != v->frame->view || !v->frame->fullscreen) {
			continue;
		}
		struct wlr_scene_tree *tree = frame_layer_tree(v);
		struct wlr_scene_node *n = &v->frame->tree->node;
		if (n->parent == tree) {
			continue;
		}
		wlr_scene_node_reparent(n, tree);
		if (focus && focus->frame != v->frame &&
				focus->frame->tree->node.parent == tree) {
			/* Out of the top layer: under the window that took focus. */
			wlr_scene_node_place_below(n, &focus->frame->tree->node);
		}
		place_dialogs(v);
	}
}

void focus_raise(struct view *view) {
	focus_view(view);
	raise_view(view);
}

/* The focused view, which is always at the front of the list, or NULL:
 * none, or Unfocus took focus away. */
struct view *focused_view(struct invisiwm_server *server) {
	if (wl_list_empty(&server->views)) {
		return NULL;
	}
	struct view *view = wl_container_of(server->views.next, view, link);
	return view->frame->focused ? view : NULL;
}

/* No window has the keyboard. */
void unfocus_all(struct invisiwm_server *server) {
	struct view *view = focused_view(server);
	if (view) {
		view->impl->set_activated(view, false);
		frame_set_focused(view->frame, false);
	}
	if (!session_locked(server)) { /* the lock screen keeps it */
		wlr_seat_keyboard_notify_clear_focus(server->seat);
	}
	foreign_sync(server);
	restack_fullscreen(server);
}

/* How high a frame is: its layer first, then its place in the layer. */
static bool frame_is_above(struct frame *a, struct frame *b) {
	struct wlr_scene_node *na = &a->tree->node, *nb = &b->tree->node;
	if (na->parent != nb->parent) {
		struct wlr_scene_tree **layers = a->view->server->layers;
		int la = 0, lb = 0;
		for (int i = 0; i < FRAME_LAYERS; i++) {
			la = layers[i] == na->parent ? i : la;
			lb = layers[i] == nb->parent ? i : lb;
		}
		return la > lb;
	}
	for (struct wl_list *l = nb->link.next; l != &nb->parent->children;
			l = l->next) {
		if (l == &na->link) {
			return true;
		}
	}
	return false;
}

static struct wlr_box outer_box(struct view *view);

/* Whether another shown window overlaps view from above. */
bool view_is_covered(struct view *view) {
	struct wlr_box box = outer_box(view), o, both;
	struct view *v;
	wl_list_for_each(v, &view->server->views, link) {
		if (v->frame == view->frame || v != v->frame->view ||
				!frame_on_screen(v->server, v->frame) ||
				!frame_is_above(v->frame, view->frame)) {
			continue;
		}
		o = outer_box(v);
		if (wlr_box_intersection(&both, &box, &o)) {
			return true;
		}
	}
	return false;
}

/* Whether a window's Enter focuses it: sloppy focus. */
static bool focus_follows_mouse(struct invisiwm_server *server) {
	const struct mouse_binding *b = settings_find_mouse(&server->settings,
		MOUSE_FRAME, MOUSE_ENTER, 0, 0);
	for (size_t i = 0; b && i < b->actions.len; i++) {
		if (b->actions.v[i].type == ACTION_FOCUS) {
			return true;
		}
	}
	return false;
}

/* The resize edges of an edge or corner context, or 0. */
static uint32_t context_edges(int context) {
	switch (context) {
	case MOUSE_TOP:      return WLR_EDGE_TOP;
	case MOUSE_BOTTOM:   return WLR_EDGE_BOTTOM;
	case MOUSE_LEFT:     return WLR_EDGE_LEFT;
	case MOUSE_RIGHT:    return WLR_EDGE_RIGHT;
	case MOUSE_TLCORNER: return WLR_EDGE_TOP | WLR_EDGE_LEFT;
	case MOUSE_TRCORNER: return WLR_EDGE_TOP | WLR_EDGE_RIGHT;
	case MOUSE_BLCORNER: return WLR_EDGE_BOTTOM | WLR_EDGE_LEFT;
	case MOUSE_BRCORNER: return WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
	}
	return 0;
}

/* Start dragging view with the pointer: move it, or resize it from the
 * edge or corner clicked, or else the corner nearest the pointer. */
void drag_view(struct invisiwm_server *server, struct view *view,
		bool resize, int context) {
	if (!resize) {
		start_grab(view, TINYWL_CURSOR_MOVE, 0);
		return;
	}
	if (context_edges(context)) {
		start_grab(view, TINYWL_CURSOR_RESIZE, context_edges(context));
		return;
	}
	struct wlr_box box = view_box(view);
	double mid_x = box.x + box.width / 2.0;
	double mid_y = box.y + box.height / 2.0;
	uint32_t edges =
		(server->cursor->x < mid_x ? WLR_EDGE_LEFT : WLR_EDGE_RIGHT) |
		(server->cursor->y < mid_y ? WLR_EDGE_TOP : WLR_EDGE_BOTTOM);
	start_grab(view, TINYWL_CURSOR_RESIZE, edges);
}

/* ---- Window states -------------------------------------------------------- */

/* The monitor a box is on: the one under its middle, or the nearest. */
static struct wlr_output *box_output(struct invisiwm_server *server,
		struct wlr_box box) {
	double x, y;
	wlr_output_layout_closest_point(server->output_layout, NULL,
		box.x + box.width / 2.0, box.y + box.height / 2.0, &x, &y);
	return wlr_output_layout_output_at(server->output_layout, x, y);
}

static struct wlr_output *view_output(struct view *view) {
	return box_output(view->server, view_box(view));
}

/* The usable area of the monitor a window is on, less panels' zones. */
struct wlr_box output_area(struct view *view) {
	struct wlr_output *output = view_output(view);
	return output ? output_usable(view->server, output) : (struct wlr_box){0};
}

/* The whole monitor a window is on. */
struct wlr_box output_full(struct view *view) {
	struct wlr_output *output = view_output(view);
	return output ? output_box(view->server, output) : (struct wlr_box){0};
}

/* Put the window's own box (without its frame) at g, in layout
 * coordinates. The app may take a while to draw at the new size. */
static void set_view_box(struct view *view, struct wlr_box g) {
	struct theme_box b = frame_border(view->frame);
	frame_set_position(view->frame, g.x - b.left, g.y - b.top);
	view->impl->set_size(view, g.width, g.height);
}

/* Remember the window's box before it is first maximised or made
 * fullscreen, to go back to. */
static void save_geometry(struct view *view) {
	if (!view->frame->maximized && !view->frame->fullscreen) {
		struct wlr_box *r = &view->frame->restore;
		*r = view_box(view);
		/* The size it is about to be, if it was just asked to change. */
		view->impl->get_target_size(view, &r->width, &r->height);
	}
}

/* A size InvisiWM picks (maximise, a rule's Geometry) rounded down to the
 * app's resize steps and aspect ratio, as a drag is: a terminal gets whole
 * character cells. Not for fullscreen, which covers the monitor. */
static void fit_steps(struct view *view, int *width, int *height) {
	if (!view->impl->constrain_size) {
		return;
	}
	int w = *width, h = *height;
	view->impl->constrain_size(view, &w, &h);
	if (w >= 1 && h >= 1) {
		*width = w;
		*height = h;
	}
}

/* What is left of size for the app inside its frame, at least 1: a monitor
 * may have less room than the frame's borders take. */
static int inside(int size, int border1, int border2) {
	size -= border1 + border2;
	return size < 1 ? 1 : size;
}

/* Place the window as its state says: fullscreen over its output,
 * maximised ways across it, and its saved box the other ways. */
void apply_geometry(struct view *view) {
	foreign_sync(view->server);
	struct frame *f = view->frame;
	struct wlr_box area = output_area(view);
	if (area.width <= 0 || area.height <= 0) {
		return;
	}
	struct wlr_box g = f->restore;
	if (f->fullscreen) {
		g = output_full(view);
	} else {
		struct theme_box b = frame_border(f);
		if (f->maximized & FRAME_MAX_HORIZONTAL) {
			g.x = area.x + b.left;
			g.width = inside(area.width, b.left, b.right);
		}
		if (f->maximized & FRAME_MAX_VERTICAL) {
			g.y = area.y + b.top;
			g.height = inside(area.height, b.top, b.bottom);
		}
		/* Kept to the app's steps, the spare room goes evenly to both
		 * sides of each way it is maximised. */
		int w = g.width, h = g.height;
		fit_steps(view, &w, &h);
		if (f->maximized & FRAME_MAX_HORIZONTAL) {
			g.x += (g.width - w) / 2;
		}
		if (f->maximized & FRAME_MAX_VERTICAL) {
			g.y += (g.height - h) / 2;
		}
		g.width = w;
		g.height = h;
	}
	set_view_box(view, g);
}

void view_set_layer(struct view *view, enum frame_layer layer) {
	view->frame->layer = layer;
	wlr_scene_node_reparent(&view->frame->tree->node, frame_layer_tree(view));
	place_dialogs(view);
	frame_update_buttons(view->frame);
}

void view_maximize(struct view *view, unsigned ways) {
	foreign_sync(view->server);
	view = view->frame->view; /* the frame's state, through its shown tab */
	struct frame *f = view->frame;
	if (ways == f->maximized) {
		return;
	}
	save_geometry(view);
	f->maximized = ways;
	view->impl->set_maximized(view, ways & FRAME_MAX_HORIZONTAL,
		ways & FRAME_MAX_VERTICAL);
	frame_update_variant(f);
	frame_update_buttons(f);
	if (!f->fullscreen) {
		apply_geometry(view);
	}
}

void view_set_fullscreen(struct view *view, bool fullscreen) {
	foreign_sync(view->server);
	view = view->frame->view;
	struct frame *f = view->frame;
	if (fullscreen == f->fullscreen) {
		return;
	}
	save_geometry(view);
	frame_set_fullscreen(f, fullscreen);
	view->impl->set_fullscreen(view, fullscreen);
	view_set_layer(view, f->layer);
	apply_geometry(view);
}

/* Only a window with a titlebar can be shaded. */
void view_set_shaded(struct view *view, bool shaded) {
	struct frame *f = view->frame;
	if (shaded && (!f->decorated || f->fullscreen)) {
		return;
	}
	if (shaded != f->shaded) {
		frame_set_shaded(f, shaded);
	}
}

/* After the focused window closes or is iconified: with sloppy focus the
 * window under the pointer, else the last one focused. RaiseAfterClose
 * says whether it is raised too. */
void focus_fallback(struct invisiwm_server *server) {
	struct view *next = NULL;
	if (focus_follows_mouse(server)) {
		double sx, sy;
		struct wlr_surface *surface;
		next = view_at(server, server->cursor->x, server->cursor->y, NULL,
			&surface, &sx, &sy);
		next = next ? next->frame->view : NULL;
	}
	if (!next) {
		next = next_focus(server);
	}
	if (!next) {
		if (!session_locked(server)) { /* the lock screen keeps it */
			wlr_seat_keyboard_notify_clear_focus(server->seat);
		}
		return;
	}
	enum settings_raise_after_close r = server->settings.raise_after_close;
	bool raise = r == SETTINGS_RAISE_ALWAYS ||
		(r == SETTINGS_RAISE_IF_COVERED && view_is_covered(next));
	focus_view(next);
	if (raise) {
		raise_view(next);
	}
}

/* Hide the window and give focus to the next one. Focusing it again
 * brings it back. */
void view_iconify(struct view *view) {
	foreign_sync(view->server);
	view = view->frame->view;
	struct invisiwm_server *server = view->server;
	struct frame *f = view->frame;
	if (f->iconified || !view->mapped) {
		return;
	}
	cycle_end(server);
	if (view == server->grabbed_view) {
		reset_cursor_mode(server);
	}
	struct view *focused = focused_view(server);
	bool was_focused = focused && focused->frame == f;
	forget_buttons(server, f);
	f->iconified = true;
	wlr_scene_node_set_enabled(&f->tree->node, false);
	view->impl->set_activated(view, false);
	frame_set_focused(f, false);
	/* Every tab to the back of the focus order. */
	struct view *tab;
	wl_list_for_each(tab, &f->views, tab_link) {
		wl_list_remove(&tab->link);
		wl_list_insert(server->views.prev, &tab->link);
	}
	if (was_focused) {
		focus_fallback(server);
	}
}

/* ---- NextWindow and PreviousWindow --------------------------------------- */

/* Each step really focuses a window, so it looks focused, but the order the
 * steps follow is the one from the start: otherwise the second step would
 * lead back to the first window. Windows passed over go back to where they
 * were in the stacking, or to being iconified. */
static void cycle_start(struct invisiwm_server *server) {
	int n = 0;
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		view->cycle_order = n++;
		view->frame->cycle_iconified = view->frame->iconified;
	}
	n = 0;
	for (int i = 0; i < FRAME_LAYERS; i++) {
		struct wlr_scene_node *node;
		wl_list_for_each(node, &server->layers[i]->children, link) {
			struct frame *f = node->data;
			f->cycle_z = ++n;
		}
	}
	/* Shift only turns the direction round, unless it is all there is. */
	uint32_t mods = keyboard_mods(server);
	server->cycle.mods = mods & ~WLR_MODIFIER_SHIFT ?
		mods & ~WLR_MODIFIER_SHIFT : mods;
	server->cycle.active = true;
}

static struct view *cycle_view(struct invisiwm_server *server, int order) {
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (view->cycle_order == order) {
			return view;
		}
	}
	return NULL;
}

/* Every frame back to its place in the stacking at the start. */
static void cycle_restack(struct invisiwm_server *server) {
	int n = wl_list_length(&server->frames);
	for (int z = 1; z <= n; z++) {
		struct frame *f;
		wl_list_for_each(f, &server->frames, link) {
			if (f->cycle_z == z) {
				wlr_scene_node_raise_to_top(&f->tree->node);
			}
		}
	}
}

/* Keep the window reached. It goes to the front of the focus order, and
 * the rest stay in the order they had. */
void cycle_end(struct invisiwm_server *server) {
	if (!server->cycle.active) {
		return;
	}
	server->cycle.active = false;
	popup_hide(server->cycle_popup);
	struct view *reached = focused_view(server);
	for (int i = wl_list_length(&server->views) - 1; i >= 0; i--) {
		struct view *view = cycle_view(server, i);
		if (view) {
			wl_list_remove(&view->link);
			wl_list_insert(&server->views, &view->link);
		}
	}
	if (reached) {
		wl_list_remove(&reached->link);
		wl_list_insert(&server->views, &reached->link);
	}
}

/* Whether NextWindow can reach view: a frame counts once, as its shown
 * tab, and only on the workspace shown. */
static bool cycle_reaches(struct invisiwm_server *server, struct view *view) {
	return view && view->mapped && view == view->frame->view &&
		frame_here(server, view->frame);
}

/* List the windows NextWindow steps through, in its order, picking out the
 * focused one. Shown only while the modifiers are held. Iconified windows
 * are in brackets, as in Openbox. */
void cycle_popup_update(struct invisiwm_server *server) {
	if (!server->cycle.active || !server->cycle.mods ||
			!server->settings.cycle_popup) {
		popup_hide(server->cycle_popup);
		return;
	}
	int n = wl_list_length(&server->views);
	const char **rows = calloc(n ? n : 1, sizeof(*rows));
	char **owned = calloc(n ? n : 1, sizeof(*owned));
	struct view *focused = focused_view(server);
	int count = 0, selected = -1;
	for (int i = 0; i < n; i++) {
		struct view *view = cycle_view(server, i);
		if (!cycle_reaches(server, view)) {
			continue;
		}
		if (focused && focused->frame == view->frame) {
			selected = count;
		}
		const char *title = view_title(view);
		if (view->frame->iconified) {
			size_t len = strlen(title) + 3;
			owned[count] = malloc(len);
			snprintf(owned[count], len, "(%s)", title);
			title = owned[count];
		}
		rows[count++] = title;
	}
	if (count == 0) {
		popup_hide(server->cycle_popup);
	} else {
		struct popup_content c = { .rows = rows, .nrows = count,
			.selected = selected, .current = -1 };
		popup_show_centred(server->cycle_popup, server->theme, &c,
			frame_scale(server), active_output_box(server));
	}
	for (int i = 0; i < count; i++) {
		free(owned[i]);
	}
	free(owned);
	free(rows);
}

/* Go to the next window in the focus order (step 1), or the previous one
 * (-1), iconified ones too. A frame counts once, as its shown tab. Returns
 * the window reached, or NULL if there is none. */
struct view *cycle_step(struct invisiwm_server *server, int step) {
	if (!server->cycle.active) {
		cycle_start(server);
	}
	int n = wl_list_length(&server->views);
	struct view *from = focused_view(server), *to = NULL;
	int at = from ? from->cycle_order : step > 0 ? -1 : n;
	for (int i = 0; i < n && !to; i++) {
		at = (at + step + n) % n;
		struct view *view = cycle_view(server, at);
		if (cycle_reaches(server, view)) {
			to = view;
		}
	}
	if (to && to != from) {
		server->cycle.stepping = true;
		focus_view(to);
		server->cycle.stepping = false;
		if (from && from->frame->cycle_iconified) {
			forget_buttons(server, from->frame);
			from->frame->iconified = true;
			wlr_scene_node_set_enabled(&from->frame->tree->node, false);
		}
		cycle_restack(server);
		raise_view(to);
	}
	if (!server->cycle.mods) {
		/* No modifier to wait for, as from invisiwm-ctl or a chain. */
		cycle_end(server);
	} else {
		cycle_popup_update(server);
	}
	return to;
}

/* ---- Tabs ---------------------------------------------------------------- */

/* Every frame is made here and goes in destroy_frame(), so that a reload
 * can reach them all. */
struct frame *new_frame(struct invisiwm_server *server,
		enum frame_layer layer, struct view *view, const struct theme *theme) {
	struct frame *f = frame_create(server->layers[layer], view, theme);
	f->workspace = server->workspace;
	wl_list_insert(&server->frames, &f->link);
	return f;
}

void destroy_frame(struct invisiwm_server *server, struct frame *f) {
	forget_buttons(server, f);
	wl_list_remove(&f->link);
	if (server->tagged == f) {
		server->tagged = NULL;
	}
	frame_destroy(f);
}

/* Take a tab out of its frame, showing the next one if it was shown. The
 * caller gives it another frame before the old one may go. */
void take_tab_out(struct view *view) {
	struct frame *f = view->frame;
	if (f->view == view && frame_count_views(f) > 1) {
		show_tab(frame_view_rel(f, view, 1));
		frame_set_focused(f, false); /* any focus leaves with the tab */
	}
	frame_remove_view(f, view);
}

/* Put the window in another frame, after a tab (NULL: at the end), at that
 * frame's size and state. Its old frame goes if left empty. */
void move_to_frame(struct view *view, struct frame *to,
		struct view *after) {
	struct invisiwm_server *server = view->server;
	struct frame *from = view->frame;
	if (from == to) {
		return;
	}
	if (view == server->grabbed_view &&
			server->cursor_mode != TINYWL_CURSOR_GROUP) {
		reset_cursor_mode(server);
	}
	bool had_focus = focused_view(server) == view;
	struct view *shown = to->view;
	int width, height;
	shown->impl->get_target_size(shown, &width, &height);
	take_tab_out(view);
	frame_add_view(to, view, after);
	view->impl->set_maximized(view, to->maximized & FRAME_MAX_HORIZONTAL,
		to->maximized & FRAME_MAX_VERTICAL);
	view->impl->set_fullscreen(view, to->fullscreen);
	view->impl->set_size(view, width, height);
	if (!from->view) {
		destroy_frame(server, from);
	}
	if (had_focus) {
		focus_view(view); /* shows it: the keyboard must not go to a
		                   * hidden tab */
	}
}

/* ---- Per-app rules -------------------------------------------------------- */

static int rule_length(const struct rule_length *len, int span) {
	return len->percent ? span * len->value / 100 : len->value;
}

/* A rule's Geometry: the size is the window's own, without its frame; the
 * position is the frame's, from the left/top or, with -, the right/bottom
 * edge of the usable area. */
static void apply_rule_geometry(struct view *view,
		const struct rule_geometry *g) {
	struct frame *f = view->frame;
	struct wlr_box area = output_area(view);
	if (area.width <= 0 || area.height <= 0) {
		return;
	}
	struct theme_box b = frame_border(f);
	bool held = f->maximized || f->fullscreen;
	struct wlr_box box = f->restore;
	if (!held) {
		box = view_box(view);
		view->impl->get_target_size(view, &box.width, &box.height);
	}
	if (g->has_size) {
		box.width = rule_length(&g->width, area.width);
		box.height = rule_length(&g->height, area.height);
		if (g->width.percent) {
			box.width -= b.left + b.right;
		}
		if (g->height.percent) {
			box.height -= b.top + b.bottom;
		}
		box.width = box.width < 1 ? 1 : box.width;
		box.height = box.height < 1 ? 1 : box.height;
		fit_steps(view, &box.width, &box.height);
	}
	if (g->has_position) {
		int fw = box.width + b.left + b.right;
		int fh = box.height + b.top + b.bottom;
		int x = rule_length(&g->x, area.width);
		int y = rule_length(&g->y, area.height);
		box.x = area.x + (g->x.from_end ? area.width - fw - x : x) + b.left;
		box.y = area.y + (g->y.from_end ? area.height - fh - y : y) + b.top;
		struct place_box fb = place_keep_visible(
			(struct place_box){ box.x - b.left, box.y - b.top, fw, fh },
			(struct place_box){ area.x, area.y, area.width, area.height },
			true);
		box.x = fb.x + b.left;
		box.y = fb.y + b.top;
	}
	if (held) {
		f->restore = box; /* where it goes back to */
	} else {
		set_view_box(view, box);
	}
}

/* Another open window in this group, to join as a tab. */
struct view *group_member(struct view *view, const char *group) {
	struct view *other;
	wl_list_for_each(other, &view->server->views, link) {
		if (other != view && other->mapped && other->group &&
				other->frame != view->frame &&
				strcmp(other->group, group) == 0) {
			return other;
		}
	}
	return NULL;
}

/* ---- Placement ------------------------------------------------------------ */

struct place_box frame_place_box(struct view *view) {
	struct wlr_box box = view_box(view);
	struct theme_box b = frame_border(view->frame);
	return (struct place_box){ box.x - b.left, box.y - b.top,
		box.width + b.left + b.right,
		view->frame->shaded ? b.top : box.height + b.top + b.bottom };
}

/* The outer boxes of the other shown windows, for placing or snapping
 * beside them. The caller frees the list; it is NULL if there are none. */
struct place_box *other_frames(struct view *view, size_t *count) {
	size_t n = 0, cap = 0;
	struct place_box *others = NULL;
	struct view *v;
	wl_list_for_each(v, &view->server->views, link) {
		if (v->frame == view->frame || !v->mapped ||
				v->frame->view != v || !frame_on_screen(v->server, v->frame)) {
			continue;
		}
		if (n == cap) {
			cap = cap ? cap * 2 : 16;
			struct place_box *grown = realloc(others, cap * sizeof(*others));
			if (!grown) {
				break;
			}
			others = grown;
		}
		others[n++] = frame_place_box(v);
	}
	*count = n;
	return others;
}

struct wlr_box output_box(struct invisiwm_server *server,
		struct wlr_output *output) {
	struct wlr_box area = {0};
	if (output) {
		wlr_output_layout_get_box(server->output_layout, output, &area);
	}
	return area;
}

/* The active monitor, for popups and new panels: the one with the window
 * being moved, else the focused window's, else the pointer's, else the
 * first. */
struct wlr_box active_output_box(struct invisiwm_server *server) {
	struct view *view = server->grabbed_view;
	if (!view || server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH) {
		view = focused_view(server);
		if (view && !frame_on_screen(server, view->frame)) {
			view = NULL;
		}
	}
	if (view) {
		struct wlr_box area = output_full(view);
		if (area.width > 0 && area.height > 0) {
			return area;
		}
	}
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, server->cursor->x, server->cursor->y);
	if (!output && !wl_list_empty(&server->outputs)) {
		struct invisiwm_output *o =
			wl_container_of(server->outputs.prev, o, link);
		output = o->wlr_output;
	}
	return output_box(server, output);
}

/* Its name, or "" with no monitor. */
const char *active_output_name(struct invisiwm_server *server) {
	struct wlr_box box = active_output_box(server);
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, box.x + box.width / 2, box.y + box.height / 2);
	return output ? output->name : "";
}

/* The output a rule's Monitor names: a number from 1, in the order the
 * outputs came, or an output's name such as HDMI-A-1. */
static struct wlr_output *find_monitor(struct invisiwm_server *server,
		const char *spec) {
	char *end;
	long n = strtol(spec, &end, 10);
	bool number = end != spec && *end == '\0';
	struct invisiwm_output *o;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (!wlr_output_layout_get(server->output_layout, o->wlr_output)) {
			continue; /* Switched off. */
		}
		if (number ? --n == 0 : strcasecmp(o->wlr_output->name, spec) == 0) {
			return o->wlr_output;
		}
	}
	return NULL;
}

/* The name RememberWindows keeps a window under, or NULL if it doesn't:
 * only an app's own windows, not its dialogs. */
static const char *remember_name(struct view *view) {
	return view->server->settings.remember_windows &&
		!view->impl->is_dialog(view) &&
		strcmp(view->impl->get_type(view), "normal") == 0 ?
		view->impl->get_app_id(view) : NULL;
}

/* Keep a closing window's size and place for the app's next one: the ones
 * it goes back to, if it is maximised or fullscreen. */
static void remember_view(struct view *view) {
	struct invisiwm_server *server = view->server;
	const char *app = remember_name(view);
	struct frame *f = view->frame;
	struct wlr_box box = f->restore;
	if (!f->maximized && !f->fullscreen) {
		box = view_box(f->view);
		f->view->impl->get_target_size(f->view, &box.width, &box.height);
	}
	struct wlr_output *output = app ? box_output(server, box) : NULL;
	char path[4200];
	if (!output || !remember_path(path, sizeof(path), server->nested)) {
		return;
	}
	struct wlr_box full = output_box(server, output);
	struct remembered r = {
		.width = box.width, .height = box.height,
		.x = box.x - full.x, .y = box.y - full.y,
	};
	snprintf(r.monitor, sizeof(r.monitor), "%s", output->name);
	if (!remember_put(path, app, &r)) {
		wlr_log(WLR_DEBUG, "%s's place not kept in %s", app, path);
	}
}

/* Whether another window of the same app is shown with its corner there. */
static bool same_app_at(struct view *view, struct place_box at) {
	const char *app = view->impl->get_app_id(view);
	struct view *v;
	wl_list_for_each(v, &view->server->views, link) {
		const char *other = v->impl->get_app_id(v);
		if (v->frame == view->frame || !v->mapped || v->frame->view != v ||
				!frame_on_screen(v->server, v->frame) ||
				!app || !other || strcmp(app, other) != 0) {
			continue;
		}
		struct place_box o = frame_place_box(v);
		if (o.x == at.x && o.y == at.y) {
			return true;
		}
	}
	return false;
}

static int within(int size, int min, int max) {
	size = max > 0 && size > max ? max : size;
	return size < min ? min : size;
}

/* Open a new window where its app's last one closed, if RememberWindows
 * says so. Else, or if a window of the app is there already, where the
 * Placement list says (the rule's, else the one in General): on its
 * parent's screen, else the one PlaceOn picks. */
void place_new_view(struct view *view, const struct rule_props *rp) {
	struct invisiwm_server *server = view->server;
	struct view *parent = view_parent(view);

	struct wlr_box area;
	struct view *focused = focused_view(server);
	struct wlr_output *monitor = rp->monitor ?
		find_monitor(server, rp->monitor) : NULL;
	/* What is remembered, as far as no rule decides it. */
	struct remembered last;
	char path[4200];
	const char *app = remember_name(view);
	bool known = app && remember_path(path, sizeof(path), server->nested) &&
		remember_find(path, app, &last);
	bool known_size = known && !(rp->has_geometry && rp->geometry.has_size);
	bool known_place = known && !rp->placement.len &&
		!(rp->has_geometry && rp->geometry.has_position);
	struct wlr_output *last_monitor = known_place ?
		find_monitor(server, last.monitor) : NULL;
	if (monitor && monitor != last_monitor) {
		known_place = false;
	} else if (last_monitor) {
		monitor = last_monitor;
	}
	if (monitor) {
		area = output_usable(server, monitor);
	} else if (parent) {
		area = output_area(parent);
	} else if (server->settings.place_on == SETTINGS_PLACE_ON_ACTIVE &&
			focused && focused != view) {
		area = output_area(focused);
	} else if (server->settings.place_on == SETTINGS_PLACE_ON_PRIMARY &&
			!wl_list_empty(&server->outputs)) {
		struct invisiwm_output *o =
			wl_container_of(server->outputs.prev, o, link);
		area = output_usable(server, o->wlr_output);
	} else {
		struct wlr_output *under = wlr_output_layout_output_at(
			server->output_layout, server->cursor->x, server->cursor->y);
		area = under ? output_usable(server, under) : (struct wlr_box){0};
	}
	if (area.width <= 0 || area.height <= 0) {
		return;
	}

	struct theme_box b = frame_border(view->frame);
	struct wlr_box geo;
	view->impl->get_geometry(view, &geo);
	int width = geo.width, height = geo.height;
	if (rp->has_geometry && rp->geometry.has_size) {
		/* The size the rule will give it, as apply_rule_geometry works
		 * it out. */
		width = rule_length(&rp->geometry.width, area.width) -
			(rp->geometry.width.percent ? b.left + b.right : 0);
		height = rule_length(&rp->geometry.height, area.height) -
			(rp->geometry.height.percent ? b.top + b.bottom : 0);
		fit_steps(view, &width, &height);
	} else if (known_size) {
		int min_w, min_h, max_w, max_h;
		view->impl->get_size_limits(view, &min_w, &min_h, &max_w, &max_h);
		width = within(last.width, min_w, max_w);
		height = within(last.height, min_h, max_h);
		fit_steps(view, &width, &height);
	}

	size_t n;
	struct place_box *others = other_frames(view, &n);

	struct place_input in = {
		.area = { area.x, area.y, area.width, area.height },
		.width = width + b.left + b.right,
		.height = height + b.top + b.bottom,
		.others = others, .nothers = n,
		.has_parent = parent != NULL,
		.cursor_x = (int)server->cursor->x,
		.cursor_y = (int)server->cursor->y,
	};
	if (parent) {
		in.parent = frame_place_box(parent);
	}
	const struct place_list *list = rp->placement.len ?
		&rp->placement : &server->settings.placement;
	struct place_box r;
	if (known_place) {
		/* With its monitor gone, at the same place on this one. */
		struct wlr_box from = last_monitor ?
			output_box(server, last_monitor) : area;
		r = place_inside((struct place_box){ from.x + last.x - b.left,
			from.y + last.y - b.top, in.width, in.height }, in.area);
		known_place = !same_app_at(view, r);
	}
	if (!known_place) {
		r = place_window(&in, list);
	}
	free(others);
	frame_set_position(view->frame, r.x, r.y);
	if (known_size || r.width < in.width || r.height < in.height) {
		/* As remembered, or too big for the screen and shrunk to fit. */
		view->impl->set_size(view, inside(r.width, b.left, b.right),
			inside(r.height, b.top, b.bottom));
	}
}

/* Move a window to the monitor a rule names, at the same place relative
 * to it, unless it is there already. */
static void move_to_monitor(struct view *view, const char *spec) {
	struct invisiwm_server *server = view->server;
	struct wlr_output *output = find_monitor(server, spec);
	if (!output) {
		return; /* not plugged in: stay put */
	}
	struct wlr_box from = output_area(view), to = output_usable(server, output);
	if (wlr_box_equal(&from, &to) || to.width <= 0) {
		return;
	}
	struct place_box o = frame_place_box(view);
	struct place_box r = place_keep_visible((struct place_box){
		o.x - from.x + to.x, o.y - from.y + to.y, o.width, o.height},
		(struct place_box){to.x, to.y, to.width, to.height}, true);
	frame_set_position(view->frame, r.x, r.y);
	if (view->frame->maximized || view->frame->fullscreen) {
		apply_geometry(view);
	}
}

/* Apply what rules set for the window itself, whichever frame it is in. */
void apply_window_rules(struct view *view, const struct rule_props *p) {
	if (p->opacity >= 0) {
		view->opacity_focused = p->opacity / 100.0f;
		view->opacity_unfocused = p->opacity_unfocused / 100.0f;
	}
	if (p->variants >= 0) {
		view->rule_variants = (unsigned)p->variants;
	}
	if (p->variants >= 0 || p->opacity >= 0) {
		frame_set_dialog(view);
		frame_update(view->frame);
	}
	if (p->deny >= 0) {
		view->rule_deny = (unsigned)p->deny;
	}
	if (p->allowed >= 0) {
		view->rule_allowed = (unsigned)p->allowed;
	}
	if (p->decor >= 0 && p->decor != view->rule_decor) {
		view->rule_decor = p->decor;
		view->impl->update_decoration(view);
	}
}

/* Apply what the rules set. Returns false if the window was made a tab of
 * another frame by its Group, which then decides its state. */
bool apply_rules(struct view *view, const struct rule_props *p) {
	if (p->group) {
		free(view->group);
		view->group = strdup(p->group);
		struct view *other = group_member(view, p->group);
		if (other) {
			move_to_frame(view, other->frame, NULL);
			apply_window_rules(view, p);
			return false;
		}
	}
	apply_window_rules(view, p);
	if (view->frame->view != view) {
		return true; /* a hidden tab: its frame's state is the shown tab's */
	}
	if (p->layer >= 0) {
		static const enum frame_layer layers[] = {
			[RULE_LAYER_BELOW] = FRAME_LAYER_BELOW,
			[RULE_LAYER_NORMAL] = FRAME_LAYER_NORMAL,
			[RULE_LAYER_ABOVE] = FRAME_LAYER_ABOVE,
		};
		view_set_layer(view, layers[p->layer]);
	}
	if (p->monitor) {
		move_to_monitor(view, p->monitor);
	}
	if (p->has_geometry) {
		apply_rule_geometry(view, &p->geometry);
	}
	if (p->maximized >= 0) {
		view_maximize(view, (unsigned)p->maximized);
	}
	if (p->fullscreen >= 0) {
		view_set_fullscreen(view, p->fullscreen);
	}
	if (p->shaded >= 0) {
		view_set_shaded(view, p->shaded);
	}
	if (p->sticky >= 0) {
		view_set_sticky(view, p->sticky);
	}
	if (p->workspace >= 1 && !view->frame->sticky) {
		/* Past the last workspace: the last. */
		int last = view->server->workspace_count;
		view->frame->workspace = (p->workspace < last ? p->workspace : last) - 1;
		frame_update_shown(view->server, view->frame);
	}
	return true;
}

/* Place a frame by its outside edges. */
static void set_outer_box(struct view *view, struct wlr_box o) {
	struct theme_box b = frame_border(view->frame);
	set_view_box(view, (struct wlr_box){o.x + b.left, o.y + b.top,
		inside(o.width, b.left, b.right),
		inside(o.height, b.top, b.bottom)});
}

/* The frame's outside edges, at the size it is asked to be. */
static struct wlr_box outer_box(struct view *view) {
	struct theme_box b = frame_border(view->frame);
	struct wlr_box box = view_box(view->frame->view);
	view->frame->view->impl->get_target_size(view->frame->view, &box.width,
		&box.height);
	return (struct wlr_box){box.x - b.left, box.y - b.top,
		box.width + b.left + b.right, box.height + b.top + b.bottom};
}

/* Give a tab a frame of its own with these outside edges. */
static void detach_to(struct view *view, struct wlr_box o) {
	struct invisiwm_server *server = view->server;
	struct frame *from = view->frame;
	struct frame *f = new_frame(server, from->layer, NULL, from->base);
	f->layer = from->layer;
	f->workspace = from->workspace;
	f->sticky = from->sticky;
	frame_set_scale(f, from->scale);
	take_tab_out(view);
	frame_add_view(f, view, NULL);
	view->impl->set_maximized(view, false, false);
	view->impl->set_fullscreen(view, false);
	set_outer_box(view, o);
	focus_raise(view);
}

/* Detach, a little below and right; split, sharing the frame's room: the
 * old frame keeps the left or top half. */
void view_detach(struct view *view, int split) {
	struct frame *from = view->frame;
	if (frame_count_views(from) < 2) {
		return;
	}
	if (split) {
		view_set_fullscreen(view, false);
		if (from->maximized) {
			from->maximized = 0;
			from->view->impl->set_maximized(from->view, false, false);
			frame_update_buttons(from);
		}
	}
	struct wlr_box o = outer_box(view), keep = o;
	if (split == ACTION_DETACHSPLITHORZ) {
		keep.width = o.width / 2;
		o.x += keep.width;
		o.width -= keep.width;
	} else if (split == ACTION_DETACHSPLITVERT) {
		keep.height = o.height / 2;
		o.y += keep.height;
		o.height -= keep.height;
	} else {
		o.x += 32;
		o.y += 32;
	}
	detach_to(view, o);
	if (split) {
		set_outer_box(from->view, keep);
	}
}

/* The frame dir places on from in focus order, wrapping round. */
struct frame *frame_rel(struct invisiwm_server *server,
		struct frame *from, int dir) {
	struct frame *frames[256];
	int n = 0, cur = -1;
	struct view *v;
	wl_list_for_each(v, &server->views, link) {
		if (v == v->frame->view && frame_on_screen(server, v->frame) &&
				n < 256) {
			if (v->frame == from) {
				cur = n;
			}
			frames[n++] = v->frame;
		}
	}
	if (n < 2 || cur < 0) {
		return NULL;
	}
	return frames[((cur + dir) % n + n) % n];
}

/* A dragged tab let go: onto another frame it joins it, before the tab
 * under the pointer; onto its own titlebar it moves there; elsewhere it
 * gets a frame of its own. */
void drop_tab(struct invisiwm_server *server) {
	struct view *view = server->grabbed_view;
	if (!view || !view->mapped) {
		return;
	}
	double x = server->cursor->x, y = server->cursor->y, sx, sy;
	struct wlr_surface *surface;
	struct view *under = view_at(server, x, y, NULL, &surface, &sx, &sy);
	struct frame *from = view->frame;
	if (under && under->frame != from) {
		struct frame_hit hit = frame_hit_at(under->frame, x, y);
		struct view *after = hit.part == FRAME_PART_TITLEBAR && hit.tab ?
			hit.tab : NULL;
		move_to_frame(view, under->frame, after);
		focus_raise(view);
	} else if (under) {
		struct frame_hit hit = frame_hit_at(from, x, y);
		if (hit.part == FRAME_PART_TITLEBAR && hit.tab) {
			frame_move_view(from, view, hit.tab);
		}
	} else if (frame_count_views(from) > 1) {
		struct wlr_box o = outer_box(view);
		struct theme_box b = frame_border(from);
		o.x = x - 40;
		o.y = y - b.top / 2;
		detach_to(view, o);
	}
}

/* ---- Shown, hidden and gone, for every kind of window ------------------- */

/* Whether a new window takes focus: its rule, else FocusNewChild for a
 * dialog of the focused window, else FocusNew. */
static bool new_takes_focus(struct view *view, const struct rule_props *rp) {
	if (rp->focus >= 0) {
		return rp->focus;
	}
	struct view *parent = view->impl->get_parent(view);
	if (parent && focused_view(view->server) == parent) {
		return view->server->settings.focus_new_child;
	}
	return view->server->settings.focus_new;
}

/* A window is shown for the first time, or again: rules, its place, its
 * frame and focus. want_fullscreen and want_maximized are the states the
 * app asked for before it was shown. */
void view_map(struct view *view, bool want_fullscreen, bool want_maximized) {
	struct invisiwm_server *server = view->server;
	cycle_end(server);
	/* A new window ends ToggleShowDesktop. */
	show_desktop_end(server);
	foreign_sync(server);

	update_shown_title(view);
	struct rule_props rp;
	rules_match(&server->settings.rules, view->impl->get_app_id(view),
		view->impl->get_title(view), view->impl->get_type(view), RULE_ON_NEW,
		view->impl->is_dialog(view), &rp);
	bool take_focus = new_takes_focus(view, &rp);
	/* A tagged frame takes new windows as tabs, and so does the frame of
	 * a window in the same Group. */
	struct frame *join = server->tagged != view->frame ? server->tagged : NULL;
	if (join) {
		take_focus = rp.focus != 0;
	}
	if (rp.group) {
		free(view->group);
		view->group = strdup(rp.group);
		struct view *other = group_member(view, rp.group);
		if (!join && other) {
			join = other->frame;
		}
	}
	if (join && !frame_here(server, join)) {
		take_focus = false; /* it stays on its own workspace */
	}
	if (join) {
		view->mapped = true;
		move_to_frame(view, join, NULL);
		/* The frame keeps its own place and state. */
		apply_window_rules(view, &rp);
		if (take_focus) {
			focus_raise(view);
		} else {
			wl_list_remove(&view->link);
			wl_list_insert(server->views.prev, &view->link);
		}
		return;
	}

	view->mapped = true;
	view->frame->iconified = false;
	/* On the workspace shown, or with the window it belongs to. */
	struct view *parent = view->impl->get_parent(view);
	view->frame->workspace = parent ? parent->frame->workspace :
		server->workspace;
	view->frame->sticky = parent && parent->frame->sticky;
	wlr_scene_node_set_enabled(&view->frame->tree->node, true);
	frame_set_scale(view->frame, frame_scale(server));
	frame_set_dialog(view);
	frame_update(view->frame);
	place_new_view(view, &rp);
	/* States the app asked for before it was shown. */
	if (want_fullscreen) {
		view_set_fullscreen(view, true);
	}
	if (want_maximized) {
		view_maximize(view, FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL);
	}
	/* Rules win over what the app asked for. */
	apply_rules(view, &rp);
	frame_update_shown(server, view->frame);
	if (!frame_here(server, view->frame)) {
		take_focus = false;
	}
	struct view *focused = focused_view(server);
	if (!take_focus && focused) {
		/* Behind the focused window in the focus order, and just under
		 * it on screen when they share a layer. */
		wl_list_remove(&view->link);
		wl_list_insert(&focused->link, &view->link);
		struct wlr_scene_node *n = &view->frame->tree->node,
			*on = &focused->frame->tree->node;
		if (n->parent == on->parent) {
			wlr_scene_node_place_below(n, on);
		}
	} else {
		/* focus_view puts it at the front of the list, after unfocusing
		 * the window that was there. */
		focus_raise(view);
	}
	if (rp.iconified == 1) {
		view_iconify(view);
	}
}

/* A window is hidden by its app. */
void view_unmap(struct view *view) {
	struct invisiwm_server *server = view->server;

	cycle_end(server);
	/* Reset the cursor mode if the grabbed view was unmapped. */
	if (view == server->grabbed_view) {
		reset_cursor_mode(server);
	}
	remember_view(view);

	view->mapped = false;
	forget_buttons(server, view->frame);
	if (server->press.view == view) {
		server->press.view = NULL;
		server->press.dragged = true; /* no Click on what is gone */
	}
	if (server->last_click.view == view) {
		server->last_click.button = 0;
	}
	if (server->hover_view == view) {
		server->hover_known = false;
		server->hover_view = NULL;
	}
	if (server->enter_pending == view) {
		server->enter_pending = NULL;
		wl_event_source_timer_update(server->enter_timer, 0);
	}
	bool was_focused = focused_view(server) == view;
	wl_list_remove(&view->link);
	wl_list_init(&view->link);
	foreign_view_gone(view);
	foreign_sync(server);
	view->marked = false;
	struct frame *f = view->frame;
	if (frame_count_views(f) > 1) {
		/* Out of the tabs, into a hidden frame of its own until it is
		 * shown again. */
		struct frame *own = new_frame(server, FRAME_LAYER_NORMAL, NULL,
			f->base);
		take_tab_out(view);
		frame_add_view(own, view, NULL);
	} else if (server->tagged == f) {
		server->tagged = NULL;
		f->tagged = false;
	}
	/* Its frame, hidden until it is shown again. */
	wlr_scene_node_set_enabled(&view->frame->tree->node, false);

	if (was_focused) {
		focus_fallback(server);
	}
}

/* A window is gone for good: out of every list, and out of its frame,
 * which goes too if it held nothing else. The caller frees the view. */
void view_destroy(struct view *view) {
	foreign_view_gone(view);
	menu_view_gone(view);
	wl_list_remove(&view->link);
	struct frame *f = view->frame;
	if (frame_count_views(f) > 1) {
		take_tab_out(view);
	} else {
		destroy_frame(view->server, f);
	}
	free(view->group);
	free(view->shown_title);
}
