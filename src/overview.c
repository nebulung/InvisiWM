// SPDX-License-Identifier: GPL-2.0-or-later
/* The overview: every window as a live thumbnail, workspace by workspace, on
 * the monitor with the pointer. A click goes to a window, a drag takes it to
 * another workspace. And the preview: one thumbnail, over the systembar's
 * button for a window. Both are drawn above everything but the lock screen.
 *
 * Windows that aren't on screen get no frame callbacks from the scene, so
 * they get them here while they are shown, and draw on. */
#define _POSIX_C_SOURCE 200809L
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "server.h"
#include "app_icons.h"
#include "blur.h"
#include "cairo_buffer.h"
#include "draw.h"
#include "overview_layout.h"
#include "screenshot.h"
#include "thumb.h"

#define TICK 33 /* ms between looks at what changed */
#define DRAG_SIZE 160 /* a dragged window's longer side */
#define PREVIEW_DELAY 300 /* ms on a button before its window shows */

struct item {
	struct frame *frame;
	unsigned id;              /* its shown tab's */
	int workspace;
	bool hidden;              /* iconified */
	char *title;
	struct wlr_box item, box; /* in the overview; box is the picture */
	struct thumb thumb;
	struct wlr_scene_buffer *node;
};

struct overview {
	struct visiwm_server *server;
	struct wlr_box area;      /* the room on its monitor, layout */
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *back;
	struct wl_event_source *timer;
	struct item *items;
	int nitems, selected;     /* -1: none */
	struct ov_workspace *panels;
	int npanels, over;        /* the panel under the pointer, or -1 */
	int current;
	uint32_t button;          /* pressed on something, or 0 */
	int pressed, press_panel; /* the item and panel it was on, or -1 */
	double press_x, press_y;
	double seen_x, seen_y;    /* where the pointer was last */
	bool dragging;
};

struct preview {
	struct visiwm_server *server;
	struct frame *frame;
	unsigned id;              /* its shown tab's, and the title drawn */
	char *title;
	int width, height;        /* the window's */
	struct wlr_box button;    /* the systembar's, layout */
	struct wl_event_source *timer;
	/* The rest once it is shown; until then tree is NULL. */
	struct wlr_box box;       /* layout */
	struct wlr_box picture;   /* in box */
	struct wlr_scene_tree *tree;
	struct wlr_scene_buffer *back, *node;
	struct thumb thumb;
};

static int64_t now_ms(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static bool never_accepts_input(struct wlr_scene_buffer *buffer,
		double *sx, double *sy) {
	(void)buffer, (void)sx, (void)sy;
	return false;
}

/* ---- Drawing ---------------------------------------------------------- */

static int line_height(const char *font) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1,
		1);
	cairo_t *cr = cairo_create(s);
	PangoLayout *layout = draw_layout(cr, font, "Ag", -1);
	int h;
	pango_layout_get_pixel_size(layout, NULL, &h);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	return h;
}

/* A line of text in the middle of x to x + w. */
static void draw_line(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *c, int x, int y, int w) {
	if (w < 1) {
		return;
	}
	PangoLayout *layout = draw_layout(cr, font, text, w);
	int tw;
	pango_layout_get_pixel_size(layout, &tw, NULL);
	draw_colour(cr, c);
	cairo_move_to(cr, x + (tw < w ? (w - tw) / 2 : 0), y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

/* Where there can be no thumbnail, the app's icon stands in. */
static void draw_stand_in(cairo_t *cr, struct visiwm_server *server,
		const struct frame *f, struct wlr_box b, double scale) {
	int size = b.width < b.height ? b.width : b.height;
	size = size > 64 ? 64 : size;
	cairo_surface_t *icon = size >= 8 ? app_icon(server,
		f->view->impl->get_app_id(f->view), size, scale) : NULL;
	if (icon) {
		double iw = cairo_image_surface_get_width(icon);
		double ih = cairo_image_surface_get_height(icon);
		cairo_save(cr);
		cairo_translate(cr, b.x + (b.width - size) / 2.0,
			b.y + (b.height - size) / 2.0);
		cairo_scale(cr, size / iw, size / ih);
		cairo_set_source_surface(cr, icon, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
}

static void show_picture(struct wlr_scene_buffer *node, cairo_surface_t *s,
		int width, int height) {
	struct wlr_buffer *buffer = buffer_from_cairo(s);
	cairo_surface_destroy(s);
	node_show_buffer(node, buffer, NULL);
	wlr_scene_buffer_set_dest_size(node, width, height);
	wlr_buffer_drop(buffer);
	blur_glass_drawn(node, NULL);
}

static void draw_back(struct overview *o) {
	struct visiwm_server *server = o->server;
	const struct theme *t = server->theme;
	double scale = frame_scale(server);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		ceil(o->area.width * scale), ceil(o->area.height * scale));
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, &t->overview.look, 0, 0, o->area.width, o->area.height);
	for (int i = 0; i < o->npanels; i++) {
		const struct ov_workspace *p = &o->panels[i];
		bool target = o->over == i && (o->dragging ?
			o->items[o->pressed].workspace != i : o->selected < 0);
		draw_item(cr, t, target ? &t->overview.workspace_hover :
			&t->overview.workspace, p->box.x, p->box.y, p->box.width,
			p->box.height);
		const struct theme_bar_item *title = i == o->current ?
			&t->overview.title_current : &t->overview.title;
		draw_item(cr, t, title, p->title.x, p->title.y, p->title.width,
			p->title.height);
		char buf[64];
		draw_line(cr, t->overview.title_font,
			workspace_name(server, i, buf, sizeof(buf)), &title->text,
			p->title.x + title->padding.left, p->title.y +
			title->padding.top, p->title.width - title->padding.left -
			title->padding.right);
	}
	for (int i = 0; i < o->nitems; i++) {
		const struct item *it = &o->items[i];
		if (o->dragging && i == o->pressed) {
			continue;
		}
		const struct theme_bar_item *look = i == o->selected ?
			&t->overview.window_selected : &t->overview.window;
		draw_item(cr, t, look, it->item.x, it->item.y, it->item.width,
			it->item.height);
		draw_line(cr, t->overview.font, it->title, &look->text, it->item.x +
			look->padding.left, it->box.y + it->box.height +
			t->overview.label_gap, it->item.width - look->padding.left -
			look->padding.right);
		if (!it->thumb.ok) {
			draw_stand_in(cr, server, it->frame, it->box, scale);
		}
	}
	cairo_destroy(cr);
	show_picture(o->back, s, o->area.width, o->area.height);
}

/* The pictures that changed since. True if one that was fine now isn't, or
 * the other way, so the icons that stand in need drawing. */
static bool draw_thumbs(struct overview *o) {
	double scale = frame_scale(o->server);
	bool turned = false;
	for (int i = 0; i < o->nitems; i++) {
		struct item *it = &o->items[i];
		bool was = it->thumb.ok;
		bool ok = thumb_draw(o->server, &it->thumb, it->frame,
			(int)lround(it->box.width * scale),
			(int)lround(it->box.height * scale), it->node);
		it->thumb.ok = ok;
		wlr_scene_node_set_enabled(&it->node->node, ok);
		if (!o->dragging || i != o->pressed) {
			wlr_scene_buffer_set_dest_size(it->node, it->box.width,
				it->box.height);
		}
		float opacity = it->hidden ?
			o->server->theme->overview.iconified / 100.0f : 1;
		if (it->node->opacity != opacity) {
			wlr_scene_buffer_set_opacity(it->node, opacity);
		}
		turned |= was != ok;
	}
	return turned;
}

/* ---- What is on it ---------------------------------------------------- */

static bool belongs(const struct view *v) {
	return v->mapped && v->frame->view == v && !v->dropdown;
}

static int workspace_of(struct visiwm_server *server, const struct frame *f) {
	int ws = f->sticky ? server->workspace : f->workspace;
	return ws < 0 ? 0 : ws >= server->workspace_count ?
		server->workspace_count - 1 : ws;
}

static void clear_items(struct overview *o) {
	for (int i = 0; i < o->nitems; i++) {
		free(o->items[i].title);
		thumb_finish(&o->items[i].thumb);
		wlr_scene_node_destroy(&o->items[i].node->node);
	}
	free(o->items);
	o->items = NULL;
	o->nitems = 0;
	free(o->panels);
	o->panels = NULL;
	o->npanels = 0;
}

static int by_id(const void *a, const void *b) {
	const struct item *x = a, *y = b;
	return x->id < y->id ? -1 : x->id > y->id;
}

static struct wlr_box to_box(struct ov_box b) {
	return (struct wlr_box){b.x, b.y, b.width, b.height};
}

/* A picture being dragged: small, with the same spot of it under the
 * pointer, so the workspace to drop it on stays in sight. */
static void drag_thumb(struct overview *o, struct item *it, double x,
		double y) {
	double s = fmin(1, fmin(DRAG_SIZE / (double)it->box.width,
		DRAG_SIZE / (double)it->box.height));
	wlr_scene_buffer_set_dest_size(it->node,
		(int)fmax(1, it->box.width * s), (int)fmax(1, it->box.height * s));
	wlr_scene_node_set_position(&it->node->node,
		(int)(x - (o->press_x - it->box.x) * s),
		(int)(y - (o->press_y - it->box.y) * s));
}

/* List the windows and lay them out afresh, keeping what is selected. */
static void rebuild(struct overview *o) {
	struct visiwm_server *server = o->server;
	const struct theme *t = server->theme;
	unsigned keep = o->selected >= 0 ? o->items[o->selected].id : 0;
	clear_items(o);
	o->button = 0;
	o->dragging = false;
	o->pressed = o->press_panel = o->selected = -1;
	int cap = wl_list_length(&server->views);
	o->items = calloc(cap ? cap : 1, sizeof(*o->items));
	o->panels = calloc(server->workspace_count, sizeof(*o->panels));
	struct ov_window *w = calloc(cap ? cap : 1, sizeof(*w));
	if (!o->items || !o->panels || !w) {
		free(w);
		return;
	}
	o->npanels = server->workspace_count;
	o->current = server->workspace;
	struct view *v;
	wl_list_for_each(v, &server->views, link) {
		if (!belongs(v)) {
			continue;
		}
		struct item *it = &o->items[o->nitems++];
		it->frame = v->frame;
		it->id = v->id;
		it->workspace = workspace_of(server, v->frame);
		it->hidden = v->frame->iconified;
		it->title = strdup(view_title(v));
		it->node = wlr_scene_buffer_create(o->tree, NULL);
		it->node->point_accepts_input = never_accepts_input;
	}
	/* In the order they were opened: it stays the same as you look. */
	qsort(o->items, o->nitems, sizeof(*o->items), by_id);
	for (int i = 0; i < o->nitems; i++) {
		thumb_size(o->items[i].frame, &w[i].width, &w[i].height);
		w[i].workspace = o->items[i].workspace;
		if (o->items[i].id == keep) {
			o->selected = i;
		}
	}
	const struct theme_box *pad = &t->overview.padding;
	const struct theme_box *wp = &t->overview.workspace.padding;
	const struct theme_box *ip = &t->overview.window.padding;
	const struct theme_box *tp = &t->overview.title.padding;
	struct ov_metrics m = {
		.area = {pad->left, pad->top,
			o->area.width - pad->left - pad->right,
			o->area.height - pad->top - pad->bottom},
		.spacing = t->overview.spacing,
		.left = wp->left, .top = wp->top, .right = wp->right,
		.bottom = wp->bottom,
		.title = line_height(t->overview.title_font) + tp->top + tp->bottom,
		.item_left = ip->left, .item_top = ip->top, .item_right = ip->right,
		.item_bottom = ip->bottom,
		.label = line_height(t->overview.font) + t->overview.label_gap,
	};
	overview_layout(&m, w, o->nitems, o->panels, o->npanels, o->current);
	for (int i = 0; i < o->nitems; i++) {
		o->items[i].item = to_box(w[i].item);
		o->items[i].box = to_box(w[i].thumb);
		wlr_scene_node_set_position(&o->items[i].node->node,
			o->items[i].box.x, o->items[i].box.y);
	}
	free(w);
	draw_thumbs(o);
	draw_back(o);
}

/* Whether the windows, or where they are, aren't what is shown any more. */
static bool outdated(struct overview *o) {
	struct visiwm_server *server = o->server;
	if (o->current != server->workspace ||
			o->npanels != server->workspace_count) {
		return true;
	}
	int n = 0;
	struct view *v;
	wl_list_for_each(v, &server->views, link) {
		if (!belongs(v)) {
			continue;
		}
		n++;
		bool found = false;
		for (int i = 0; i < o->nitems && !found; i++) {
			const struct item *it = &o->items[i];
			int w, h;
			thumb_size(v->frame, &w, &h);
			found = it->id == v->id && it->frame == v->frame &&
				it->workspace == workspace_of(server, v->frame) &&
				it->hidden == v->frame->iconified &&
				strcmp(it->title, view_title(v)) == 0 &&
				/* The same shape, or near it. */
				abs(it->box.width * h - it->box.height * w) <=
				2 * (w > h ? w : h);
		}
		if (!found) {
			return true;
		}
	}
	return n != o->nitems;
}

static int tick(void *data) {
	struct overview *o = data;
	/* What is held stays put until it is let go. */
	if (!o->button && outdated(o)) {
		rebuild(o);
	} else if (draw_thumbs(o)) {
		draw_back(o);
	}
	for (int i = 0; i < o->nitems; i++) {
		thumb_frame_done(o->items[i].frame);
	}
	wl_event_source_timer_update(o->timer, TICK);
	return 0;
}

/* ---- Opening and closing ---------------------------------------------- */

void overview_close(struct visiwm_server *server) {
	preview_hide(server);
	struct overview *o = server->overview;
	if (!o) {
		return;
	}
	server->overview = NULL;
	if (o->timer) {
		wl_event_source_remove(o->timer);
	}
	clear_items(o);
	wlr_scene_node_destroy(&o->tree->node);
	free(o);
	pointer_refresh_later(server);
}

/* The item, or panel, at x, y in the overview; or -1. */
static int item_at(const struct overview *o, double x, double y) {
	for (int i = o->nitems - 1; i >= 0; i--) {
		if (wlr_box_contains_point(&o->items[i].item, x, y)) {
			return i;
		}
	}
	return -1;
}

static int panel_at(const struct overview *o, double x, double y) {
	for (int i = 0; i < o->npanels; i++) {
		struct wlr_box b = to_box(o->panels[i].box);
		if (wlr_box_contains_point(&b, x, y)) {
			return i;
		}
	}
	return -1;
}

void overview_toggle(struct visiwm_server *server) {
	if (server->overview) {
		overview_close(server);
		return;
	}
	if (session_locked(server) || screenshot_picking(server)) {
		return;
	}
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, server->cursor->x, server->cursor->y);
	struct wlr_box area = output ? output_usable(server, output) :
		active_output_box(server);
	if (area.width < 100 || area.height < 100) {
		return;
	}
	menu_close(server);
	dialog_close(server);
	cycle_end(server);
	preview_hide(server);
	reset_cursor_mode(server);
	struct overview *o = calloc(1, sizeof(*o));
	if (!o) {
		return;
	}
	o->server = server;
	o->area = area;
	o->selected = o->over = o->pressed = o->press_panel = -1;
	o->seen_x = server->cursor->x;
	o->seen_y = server->cursor->y;
	o->tree = wlr_scene_tree_create(server->overlay_tree);
	wlr_scene_node_set_position(&o->tree->node, area.x, area.y);
	o->back = wlr_scene_buffer_create(o->tree, NULL);
	o->back->point_accepts_input = never_accepts_input;
	server->overview = o;
	rebuild(o);
	/* From the keyboard, start at the window that has focus. */
	struct view *focused = focused_view(server);
	for (int i = 0; focused && i < o->nitems; i++) {
		if (o->items[i].frame == focused->frame) {
			o->selected = i;
			draw_back(o);
		}
	}
	o->timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), tick, o);
	if (o->timer) {
		wl_event_source_timer_update(o->timer, TICK);
	}
	pointer_refresh_later(server);
}

void overview_frame_gone(struct visiwm_server *server, struct frame *f) {
	struct overview *o = server->overview;
	if (server->preview && server->preview->frame == f) {
		preview_hide(server);
	}
	for (int i = 0; o && i < o->nitems; i++) {
		if (o->items[i].frame != f) {
			continue;
		}
		/* The next tick lays the rest out again. */
		free(o->items[i].title);
		thumb_finish(&o->items[i].thumb);
		wlr_scene_node_destroy(&o->items[i].node->node);
		o->nitems--;
		memmove(o->items + i, o->items + i + 1,
			(o->nitems - i) * sizeof(*o->items));
		o->button = 0;
		o->dragging = false;
		o->pressed = o->selected = -1;
		draw_back(o);
		return;
	}
}

/* ---- Keys and pointer ------------------------------------------------- */

static struct view *view_of(struct overview *o, int i) {
	return i >= 0 && i < o->nitems ? o->items[i].frame->view : NULL;
}

static void go_to(struct overview *o, int i) {
	struct visiwm_server *server = o->server;
	struct view *view = view_of(o, i);
	overview_close(server);
	if (view && view->mapped) {
		focus_raise(view);
	}
}

static void select_item(struct overview *o, int i) {
	if (i != o->selected) {
		o->selected = i;
		draw_back(o);
	}
}

/* The nearest item from the selected one in a direction. */
static int neighbour(const struct overview *o, int dx, int dy) {
	if (o->selected < 0) {
		return o->nitems ? 0 : -1;
	}
	const struct wlr_box *a = &o->items[o->selected].item;
	double ax = a->x + a->width / 2.0, ay = a->y + a->height / 2.0;
	int best = o->selected;
	double least = INFINITY;
	for (int i = 0; i < o->nitems; i++) {
		const struct wlr_box *b = &o->items[i].item;
		double x = b->x + b->width / 2.0 - ax, y = b->y + b->height / 2.0 - ay;
		double ahead = x * dx + y * dy, aside = fabs(x * dy) + fabs(y * dx);
		if (i != o->selected && ahead > 1 && ahead + 2 * aside < least) {
			least = ahead + 2 * aside;
			best = i;
		}
	}
	return best;
}

static void close_window(struct overview *o, int i) {
	struct view *view = view_of(o, i);
	if (view && (view->rule_allowed & RULE_ACT_CLOSE)) {
		view->impl->close(view);
	}
}

void overview_key(struct visiwm_server *server, xkb_keysym_t sym,
		uint32_t mods) {
	struct overview *o = server->overview;
	if (!o || o->button) {
		if (o && sym == XKB_KEY_Escape) {
			rebuild(o); /* the drag never happened */
		}
		return;
	}
	int n = o->nitems, at = o->selected;
	switch (sym) {
	case XKB_KEY_Escape:
		overview_close(server);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		go_to(o, at);
		break;
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		select_item(o, neighbour(o, -1, 0));
		break;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		select_item(o, neighbour(o, 1, 0));
		break;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		select_item(o, neighbour(o, 0, -1));
		break;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		select_item(o, neighbour(o, 0, 1));
		break;
	case XKB_KEY_Tab:
	case XKB_KEY_ISO_Left_Tab:
		if (n) {
			bool back = sym == XKB_KEY_ISO_Left_Tab ||
				(mods & WLR_MODIFIER_SHIFT);
			select_item(o, at < 0 ? (back ? n - 1 : 0) :
				(at + (back ? n - 1 : 1)) % n);
		}
		break;
	case XKB_KEY_Delete:
	case XKB_KEY_KP_Delete:
		close_window(o, at);
		break;
	}
}

bool overview_motion(struct visiwm_server *server) {
	struct overview *o = server->overview;
	if (!o) {
		return false;
	}
	double x = server->cursor->x - o->area.x, y = server->cursor->y - o->area.y;
	/* What the keys picked stays until the pointer really moves. */
	if (server->cursor->x == o->seen_x && server->cursor->y == o->seen_y) {
		return true;
	}
	o->seen_x = server->cursor->x;
	o->seen_y = server->cursor->y;
	int panel = panel_at(o, x, y);
	if (o->button == BTN_LEFT && o->pressed >= 0) {
		double dx = x - o->press_x, dy = y - o->press_y;
		double far = server->settings.drag_threshold;
		struct item *it = &o->items[o->pressed];
		if (!o->dragging && dx * dx + dy * dy >= far * far) {
			o->dragging = true;
			o->over = -2;
			wlr_scene_node_raise_to_top(&it->node->node);
		}
		if (o->dragging) {
			drag_thumb(o, it, x, y);
			if (panel != o->over) {
				o->over = panel;
				draw_back(o);
			}
		}
		return true;
	}
	int item = item_at(o, x, y);
	/* Between the windows, the workspace to click on lights up. */
	if (item != o->selected || panel != o->over) {
		o->selected = item;
		o->over = panel;
		draw_back(o);
	}
	return true;
}

static void released(struct overview *o, uint32_t button, int item,
		int panel) {
	struct visiwm_server *server = o->server;
	int pressed = o->pressed, press_panel = o->press_panel;
	bool dragged = o->dragging;
	o->button = 0;
	if (dragged) {
		struct view *view = view_of(o, pressed);
		if (panel >= 0 && panel != o->items[pressed].workspace && view) {
			view_send_to_workspace(view, panel, false);
		}
		rebuild(o);
	} else if (button == BTN_MIDDLE) {
		if (item >= 0 && item == pressed) {
			close_window(o, item);
		}
	} else if (button == BTN_LEFT && item >= 0) {
		if (item == pressed) {
			go_to(o, item);
		}
	} else if (button == BTN_LEFT && panel == press_panel && pressed < 0) {
		overview_close(server);
		if (panel >= 0 && panel != server->workspace) {
			workspace_switch(server, panel, true);
		}
	}
}

bool overview_button(struct visiwm_server *server,
		struct wlr_pointer_button_event *event) {
	struct overview *o = server->overview;
	if (!o) {
		return false;
	}
	double x = server->cursor->x - o->area.x, y = server->cursor->y - o->area.y;
	int item = item_at(o, x, y), panel = panel_at(o, x, y);
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (o->button) {
			return true;
		}
		if (x < 0 || y < 0 || x >= o->area.width || y >= o->area.height) {
			server->menu_swallow_button = event->button;
			overview_close(server);
			return true;
		}
		o->button = event->button;
		o->pressed = item;
		o->press_panel = panel;
		o->press_x = x;
		o->press_y = y;
	} else if (event->button == o->button) {
		released(o, event->button, item, panel);
	}
	return true;
}

/* ---- For visiwm-ctl ---------------------------------------------------- */

static void put_box(struct ctl_reply *reply, const struct overview *o,
		struct wlr_box b) {
	ctl_printf(reply, "%dx%d+%d+%d", b.width, b.height, b.x + o->area.x,
		b.y + o->area.y);
}

void overview_describe(struct visiwm_server *server,
		struct ctl_reply *reply) {
	const struct overview *o = server->overview;
	const struct preview *p = server->preview;
	if (p && p->tree) {
		ctl_printf(reply, "preview\t%u\t%dx%d+%d+%d\t%s\n", p->id,
			p->box.width, p->box.height, p->box.x, p->box.y,
			p->thumb.ok ? "live" : "icon");
	}
	for (int i = 0; o && i < o->npanels; i++) {
		char buf[64];
		ctl_printf(reply, "overview\tworkspace\t%s\t%d\t",
			i == o->over ? "*" : "-", i + 1);
		put_box(reply, o, to_box(o->panels[i].box));
		ctl_printf(reply, "\t%s\n", workspace_name(server, i, buf,
			sizeof(buf)));
	}
	for (int i = 0; o && i < o->nitems; i++) {
		const struct item *it = &o->items[i];
		ctl_printf(reply, "overview\twindow\t%s\t%d\t",
			i == o->selected ? "*" : "-", it->workspace + 1);
		put_box(reply, o, it->box);
		ctl_printf(reply, "\t%u\t%s\t", it->id, it->thumb.ok ? "live" :
			"icon");
		for (const char *c = it->title; *c; c++) {
			ctl_printf(reply, "%c", (unsigned char)*c < 0x20 ? ' ' : *c);
		}
		ctl_printf(reply, "\n");
	}
}

/* ---- The preview over a window's button in the systembar --------------- */

void preview_hide(struct visiwm_server *server) {
	struct preview *p = server->preview;
	if (!p) {
		return;
	}
	server->preview = NULL;
	if (p->timer) {
		wl_event_source_remove(p->timer);
	}
	thumb_finish(&p->thumb);
	if (p->tree) {
		server->preview_hidden = now_ms();
		wlr_scene_node_destroy(&p->tree->node);
	}
	free(p->title);
	free(p);
}

static bool preview_draw(struct preview *p) {
	double scale = frame_scale(p->server);
	bool ok = thumb_draw(p->server, &p->thumb, p->frame,
		(int)lround(p->picture.width * scale),
		(int)lround(p->picture.height * scale), p->node);
	p->thumb.ok = ok;
	wlr_scene_node_set_enabled(&p->node->node, ok);
	wlr_scene_buffer_set_dest_size(p->node, p->picture.width,
		p->picture.height);
	return ok;
}

/* Put it on screen: it is on a monitor, and nothing is in its way. */
static bool preview_open(struct preview *p) {
	struct visiwm_server *server = p->server;
	const struct theme *t = server->theme;
	struct frame *f = p->frame;
	struct wlr_box at = p->button;
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, at.x + at.width / 2.0, at.y + at.height / 2.0);
	if (!output || session_locked(server) || server->overview ||
			server->menu || server->dialog || screenshot_picking(server) ||
			t->preview.width == 0) {
		return false;
	}
	p->id = f->view->id;
	free(p->title);
	p->title = strdup(view_title(f->view));
	thumb_size(f, &p->width, &p->height);
	double s = fmin(1, fmin((double)t->preview.width / p->width,
		(double)t->preview.height / p->height));
	int tw = (int)fmax(1, p->width * s), th = (int)fmax(1, p->height * s);
	int line = line_height(t->preview.font);
	const struct theme_box *pad = &t->preview.padding;
	/* Never so narrow that the title says nothing. */
	int inner = tw < t->preview.width * 2 / 3 ? t->preview.width * 2 / 3 : tw;
	struct wlr_box full = output_box(server, output);
	p->box.width = inner + pad->left + pad->right;
	p->box.height = th + line + t->preview.spacing + pad->top + pad->bottom;
	p->box.x = at.x + (at.width - p->box.width) / 2;
	if (p->box.x + p->box.width > full.x + full.width) {
		p->box.x = full.x + full.width - p->box.width;
	}
	p->box.x = p->box.x < full.x ? full.x : p->box.x;
	/* Over the button, or under it where the bar is at the top. */
	p->box.y = at.y - t->preview.gap - p->box.height;
	if (p->box.y < full.y) {
		p->box.y = at.y + at.height + t->preview.gap;
	}
	p->picture = (struct wlr_box){pad->left + (inner - tw) / 2,
		pad->top + line + t->preview.spacing, tw, th};
	p->tree = wlr_scene_tree_create(server->overlay_tree);
	wlr_scene_node_set_position(&p->tree->node, p->box.x, p->box.y);
	p->back = wlr_scene_buffer_create(p->tree, NULL);
	p->back->point_accepts_input = never_accepts_input;
	p->node = wlr_scene_buffer_create(p->tree, NULL);
	p->node->point_accepts_input = never_accepts_input;
	wlr_scene_node_set_position(&p->node->node, p->picture.x, p->picture.y);
	bool ok = preview_draw(p);
	double scale = frame_scale(server);
	cairo_surface_t *surface = cairo_image_surface_create(
		CAIRO_FORMAT_ARGB32, ceil(p->box.width * scale),
		ceil(p->box.height * scale));
	cairo_t *cr = cairo_create(surface);
	cairo_scale(cr, scale, scale);
	draw_look(cr, t, &t->preview.look, 0, 0, p->box.width, p->box.height);
	draw_line(cr, t->preview.font, p->title, &t->preview.text, pad->left,
		pad->top, inner);
	if (!ok) {
		draw_stand_in(cr, server, f, p->picture, scale);
	}
	cairo_destroy(cr);
	show_picture(p->back, surface, p->box.width, p->box.height);
	return true;
}

static int preview_tick(void *data) {
	struct preview *p = data;
	int w, h;
	if (!p->frame->view->mapped) { /* its app took it away */
		preview_hide(p->server);
		return 0;
	}
	thumb_size(p->frame, &w, &h);
	if (p->tree && (w != p->width || h != p->height ||
			p->id != p->frame->view->id ||
			strcmp(p->title, view_title(p->frame->view)) != 0)) {
		thumb_finish(&p->thumb);
		wlr_scene_node_destroy(&p->tree->node);
		p->tree = NULL;
	}
	if (!p->tree && !preview_open(p)) {
		preview_hide(p->server);
		return 0;
	}
	preview_draw(p);
	thumb_frame_done(p->frame);
	wl_event_source_timer_update(p->timer, TICK);
	return 0;
}

void preview_hover(struct visiwm_server *server, struct view *view,
		const struct wlr_box *button) {
	preview_hide(server);
	if (!view->mapped || !view->frame) {
		return;
	}
	struct preview *p = calloc(1, sizeof(*p));
	if (!p) {
		return;
	}
	p->server = server;
	p->frame = view->frame;
	p->button = *button;
	p->timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), preview_tick, p);
	if (!p->timer) {
		free(p);
		return;
	}
	server->preview = p;
	/* From one button to the next, at once. */
	bool soon = server->preview_hidden &&
		now_ms() - server->preview_hidden < PREVIEW_DELAY;
	wl_event_source_timer_update(p->timer, soon ? 1 : PREVIEW_DELAY);
}
