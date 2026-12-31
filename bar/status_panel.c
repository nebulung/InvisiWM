// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "status_panel.h"

#include <stdio.h>
#include <string.h>

#include <pango/pangocairo.h>

#include "draw.h"

#define STEP 5   /* percent, for a key or a notch of the wheel */

struct rect {
	int x, y, w, h;
};

static int max(int a, int b) {
	return a > b ? a : b;
}

static int percent(int v) {
	return v < 0 ? 0 : v > 100 ? 100 : v;
}

/* ---- Rows ----------------------------------------------------------------- */

void status_panel_open(struct status_panel *p) {
	explicit_bzero(p->input, sizeof(p->input));
	p->nrows = 0;
	p->hover = (struct status_hit){0};
	p->dragged = -1;
	p->scrolled = 0;
}

void status_panel_clear(struct status_panel *p) {
	p->nrows = 0;
}

struct status_row *status_panel_add(struct status_panel *p,
		enum status_row_kind kind, int id, const char *label,
		const char *detail) {
	if (p->nrows >= STATUS_ROWS) {
		return NULL;
	}
	struct status_row *r = &p->rows[p->nrows++];
	*r = (struct status_row){.kind = kind, .id = id};
	snprintf(r->label, sizeof(r->label), "%s", label ? label : "");
	snprintf(r->detail, sizeof(r->detail), "%s", detail ? detail : "");
	return r;
}

static int row_of(const struct status_panel *p, enum status_row_kind kind) {
	for (int i = 0; i < p->nrows; i++) {
		if (p->rows[i].kind == kind) {
			return i;
		}
	}
	return -1;
}

/* ---- Where things are ----------------------------------------------------- */

static struct rect inside(struct rect r, const struct theme_box *b) {
	return (struct rect){r.x + b->left, r.y + b->top,
		max(r.w - b->left - b->right, 0), max(r.h - b->top - b->bottom, 0)};
}

static int text_size(cairo_t *cr, const char *font, const char *text, int *h) {
	PangoLayout *l = draw_layout(cr, font, text, -1);
	int w;
	pango_layout_get_pixel_size(l, &w, h);
	g_object_unref(l);
	return w;
}

/* A note's words, on as many lines as they take. */
static PangoLayout *note_layout(cairo_t *cr, const char *font,
		const char *text, int width) {
	PangoLayout *l = draw_layout(cr, font, text, width);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_NONE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_height(l, -1);
	pango_layout_set_width(l, max(width, 1) * PANGO_SCALE);
	return l;
}

static const struct theme_bar_item *plain_look(const struct theme *t,
		enum status_row_kind kind) {
	return kind == STATUS_ROW_TITLE ? &t->status_panel.title :
		kind == STATUS_ROW_HEADING ? &t->status_panel.heading :
		kind == STATUS_ROW_NOTE ? &t->status_panel.note :
		kind == STATUS_ROW_INPUT ? &t->status_panel.input :
		&t->status_panel.item;
}

static struct rect row_rect(const struct status_panel *p, int i) {
	const struct theme_box *pad = &p->theme->status_panel.padding;
	return (struct rect){pad->left, p->rows[i].y,
		max(p->width - pad->left - pad->right, 0), p->rows[i].h};
}

void status_panel_layout(struct status_panel *p, const struct theme *t) {
	p->theme = t;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	const struct theme_box *pad = &t->status_panel.padding;
	const struct theme_box *bp = &t->status_panel.button.padding;
	int h, icon = t->status_panel.icon_size;
	p->width = t->status_panel.width;
	p->percent_w = text_size(cr, t->status_panel.font, "100%", &h);
	int content = max(h, icon);
	p->button_w = content + bp->left + bp->right;
	int y = pad->top;
	for (int i = 0; i < p->nrows; i++) {
		struct status_row *r = &p->rows[i];
		if (i > 0) {
			y += t->status_panel.spacing;
		}
		const struct theme_box *b = &plain_look(t, r->kind)->padding;
		switch (r->kind) {
		case STATUS_ROW_GAP: {
			const struct theme_box *g = &t->status_panel.separator_padding;
			r->h = t->status_panel.separator_height > 0 ? g->top +
				t->status_panel.separator_height + g->bottom : 0;
			break;
		}
		case STATUS_ROW_PLAYER:
			r->h = content + bp->top + bp->bottom;
			break;
		case STATUS_ROW_SLIDER:
		case STATUS_ROW_GAUGE:
			r->h = max(content + bp->top + bp->bottom,
				max(t->status_panel.track_height, t->status_panel.knob_height));
			break;
		case STATUS_ROW_NOTE: {
			PangoLayout *l = note_layout(cr, t->status_panel.font, r->label,
				p->width - pad->left - pad->right - b->left - b->right);
			int w;
			pango_layout_get_pixel_size(l, &w, &r->h);
			g_object_unref(l);
			r->h += b->top + b->bottom;
			break;
		}
		case STATUS_ROW_TITLE:
			text_size(cr, t->status_panel.title_font, "Ag", &r->h);
			r->h += b->top + b->bottom;
			break;
		case STATUS_ROW_ITEM:
			r->h = content + b->top + b->bottom;
			break;
		case STATUS_ROW_HEADING:
		case STATUS_ROW_INPUT:
			r->h = h + b->top + b->bottom;
			break;
		}
		r->y = y;
		y += r->h;
	}
	p->height = y + pad->bottom;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	/* The rows may be others than when the pointer came. */
	if (p->hover.row >= p->nrows || (p->hover.part == STATUS_PART_BUTTON &&
			p->rows[p->hover.row].kind != STATUS_ROW_SLIDER &&
			p->rows[p->hover.row].kind != STATUS_ROW_PLAYER)) {
		p->hover = (struct status_hit){0};
	}
	if (p->dragged >= p->nrows ||
			(p->dragged >= 0 && p->rows[p->dragged].kind != STATUS_ROW_SLIDER)) {
		p->dragged = -1;
	}
}

static struct rect button_rect(const struct status_panel *p, int i) {
	struct rect r = row_rect(p, i);
	r.w = p->button_w < r.w ? p->button_w : r.w;
	return r;
}

/* A player's button number b. */
static struct rect player_rect(const struct status_panel *p, int i, int b) {
	struct rect r = button_rect(p, i);
	r.x += b * (r.w + p->theme->status_panel.spacing);
	return r;
}

static bool works(const struct status_row *r, int button) {
	return r->value & (1 << button);
}

/* The groove, whole knob's width shorter at the ends than what answers to
 * the pointer. */
static struct rect track_rect(const struct status_panel *p, int i) {
	const struct theme *t = p->theme;
	const struct theme_box *b = &t->status_panel.button.padding;
	struct rect r = row_rect(p, i);
	int left = p->rows[i].kind == STATUS_ROW_SLIDER ? p->button_w + b->right :
		t->status_panel.item.padding.left;
	int right = p->percent_w + b->left + b->right;
	r.x += left;
	r.w = max(r.w - left - right, 1);
	r.y += (r.h - t->status_panel.track_height) / 2;
	r.h = t->status_panel.track_height;
	return r;
}

static bool within(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

struct status_hit status_panel_hit(const struct status_panel *p, double x,
		double y) {
	for (int i = 0; i < p->nrows; i++) {
		if (!within(row_rect(p, i), x, y)) {
			continue;
		}
		if (p->rows[i].kind == STATUS_ROW_ITEM) {
			return (struct status_hit){STATUS_PART_ROW, i, 0};
		}
		for (int b = 0; p->rows[i].kind == STATUS_ROW_PLAYER &&
				b < STATUS_PLAYER_BUTTONS; b++) {
			if (works(&p->rows[i], b) && within(player_rect(p, i, b), x, y)) {
				return (struct status_hit){STATUS_PART_BUTTON, i, b};
			}
		}
		if (p->rows[i].kind == STATUS_ROW_SLIDER) {
			return (struct status_hit){within(button_rect(p, i), x, y) ?
				STATUS_PART_BUTTON : STATUS_PART_SLIDER, i, 0};
		}
	}
	return (struct status_hit){0};
}

/* ---- What is done to it --------------------------------------------------- */

static struct status_event event(enum status_what what, int id, int value) {
	return (struct status_event){what, id, value};
}

static struct status_event slide(struct status_panel *p, int i, int value) {
	struct status_row *r = &p->rows[i];
	value = percent(value);
	if (value == r->value) {
		return event(STATUS_SAME, 0, 0);
	}
	r->value = value;
	return event(STATUS_SLID, r->id, value);
}

static struct status_event slide_to(struct status_panel *p, int i, double x) {
	/* The knob's middle goes from half its width in to half from the end. */
	struct rect t = track_rect(p, i);
	int knob = p->theme->status_panel.knob_width;
	double room = max(t.w - knob, 1);
	double v = (x - t.x - knob / 2.0) / room * 100;
	return slide(p, i, v < 0 ? 0 : v > 100 ? 100 : (int)(v + 0.5));
}

struct status_event status_panel_motion(struct status_panel *p, double x,
		double y) {
	if (p->dragged >= 0) {
		return slide_to(p, p->dragged, x);
	}
	struct status_hit hit = status_panel_hit(p, x, y);
	if (hit.part == p->hover.part && hit.row == p->hover.row &&
			hit.button == p->hover.button) {
		return event(STATUS_SAME, 0, 0);
	}
	p->hover = hit;
	return event(STATUS_DRAW, 0, 0);
}

struct status_event status_panel_press(struct status_panel *p, double x,
		double y) {
	struct status_hit hit = status_panel_hit(p, x, y);
	p->hover = hit;
	if (hit.part == STATUS_PART_ROW) {
		return event(STATUS_CHOSEN, p->rows[hit.row].id, 0);
	}
	if (hit.part == STATUS_PART_BUTTON) {
		return event(STATUS_BUTTON, p->rows[hit.row].id, hit.button);
	}
	if (hit.part == STATUS_PART_SLIDER) {
		p->dragged = hit.row;
		return slide_to(p, hit.row, x);
	}
	return event(STATUS_SAME, 0, 0);
}

void status_panel_release(struct status_panel *p) {
	p->dragged = -1;
}

struct status_event status_panel_leave(struct status_panel *p) {
	/* A slider held stays held: the pointer is still the panel's. */
	bool had = p->hover.part != STATUS_PART_NONE;
	p->hover = (struct status_hit){0};
	p->dragged = -1;
	return event(had ? STATUS_DRAW : STATUS_SAME, 0, 0);
}

struct status_event status_panel_wheel(struct status_panel *p, double amount) {
	int i = row_of(p, STATUS_ROW_SLIDER);
	p->scrolled += amount;
	int steps = (int)(p->scrolled / 10);
	p->scrolled -= steps * 10;
	return i < 0 || steps == 0 ? event(STATUS_SAME, 0, 0) :
		slide(p, i, p->rows[i].value - steps * STEP);
}

static struct status_event step_to(struct status_panel *p, int by) {
	int from = p->hover.part ? p->hover.row : by > 0 ? -1 : p->nrows;
	for (int i = from + by; i >= 0 && i < p->nrows; i += by) {
		if (p->rows[i].kind == STATUS_ROW_PLAYER && p->rows[i].value) {
			/* On play, if that works, else the first that does. */
			int b = works(&p->rows[i], 1) ? 1 : works(&p->rows[i], 0) ? 0 : 2;
			p->hover = (struct status_hit){STATUS_PART_BUTTON, i, b};
			return event(STATUS_DRAW, 0, 0);
		}
		if (p->rows[i].kind == STATUS_ROW_ITEM ||
				p->rows[i].kind == STATUS_ROW_SLIDER) {
			p->hover = (struct status_hit){p->rows[i].kind ==
				STATUS_ROW_ITEM ? STATUS_PART_ROW : STATUS_PART_SLIDER, i, 0};
			return event(STATUS_DRAW, 0, 0);
		}
	}
	return event(STATUS_SAME, 0, 0);
}

struct status_event status_panel_key(struct status_panel *p,
		enum status_key key) {
	int input = row_of(p, STATUS_ROW_INPUT);
	int slider = row_of(p, STATUS_ROW_SLIDER);
	switch (key) {
	case STATUS_KEY_UP:
		return step_to(p, -1);
	case STATUS_KEY_DOWN:
		return step_to(p, 1);
	case STATUS_KEY_LEFT:
	case STATUS_KEY_RIGHT:
		if (p->hover.part == STATUS_PART_BUTTON &&
				p->rows[p->hover.row].kind == STATUS_ROW_PLAYER) {
			int by = key == STATUS_KEY_LEFT ? -1 : 1, b = p->hover.button + by;
			while (b >= 0 && b < STATUS_PLAYER_BUTTONS &&
					!works(&p->rows[p->hover.row], b)) {
				b += by;
			}
			if (b < 0 || b >= STATUS_PLAYER_BUTTONS) {
				return event(STATUS_SAME, 0, 0);
			}
			p->hover.button = b;
			return event(STATUS_DRAW, 0, 0);
		}
		return slider < 0 ? event(STATUS_SAME, 0, 0) : slide(p, slider,
			p->rows[slider].value + (key == STATUS_KEY_LEFT ? -STEP : STEP));
	case STATUS_KEY_ENTER:
		if (input >= 0) {
			return event(STATUS_TYPED, p->rows[input].id, 0);
		}
		if (p->hover.part == STATUS_PART_ROW) {
			return event(STATUS_CHOSEN, p->rows[p->hover.row].id, 0);
		}
		return p->hover.part ? event(STATUS_BUTTON,
			p->rows[p->hover.row].id, p->hover.button) : event(STATUS_SAME, 0, 0);
	case STATUS_KEY_BACKSPACE: {
		size_t n = strlen(p->input);
		if (input < 0 || n == 0) {
			return event(STATUS_SAME, 0, 0);
		}
		do {
			n--;
		} while (n > 0 && ((unsigned char)p->input[n] & 0xc0) == 0x80);
		explicit_bzero(p->input + n, sizeof(p->input) - n);
		return event(STATUS_DRAW, 0, 0);
	}
	case STATUS_KEY_ESCAPE:
		return input < 0 ? event(STATUS_SAME, 0, 0) :
			event(STATUS_CANCELLED, p->rows[input].id, 0);
	}
	return event(STATUS_SAME, 0, 0);
}

struct status_event status_panel_type(struct status_panel *p,
		const char *text) {
	int slider = row_of(p, STATUS_ROW_SLIDER);
	if (row_of(p, STATUS_ROW_INPUT) >= 0) {
		size_t n = strlen(p->input), more = strlen(text);
		if ((unsigned char)text[0] < 0x20 || text[0] == 0x7f ||
				n + more >= sizeof(p->input)) {
			return event(STATUS_SAME, 0, 0);
		}
		memcpy(p->input + n, text, more + 1);
		return event(STATUS_DRAW, 0, 0);
	}
	int player = row_of(p, STATUS_ROW_PLAYER);
	if (player >= 0 && strcmp(text, " ") == 0 && works(&p->rows[player], 1)) {
		return event(STATUS_BUTTON, p->rows[player].id, 1);
	}
	if (slider >= 0 && strcasecmp(text, "m") == 0) {
		return event(STATUS_BUTTON, p->rows[slider].id, 0);
	}
	return event(STATUS_SAME, 0, 0);
}

/* ---- Drawing -------------------------------------------------------------- */

/* text in r, up and down in its middle: at its left, or its right. Returns
 * its width. */
static int draw_text(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, struct rect r, bool right) {
	if (!text[0] || r.w <= 0) {
		return 0;
	}
	PangoLayout *l = draw_layout(cr, font, text, r.w);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	draw_colour(cr, colour);
	cairo_move_to(cr, right ? r.x + r.w - w : r.x, r.y + (r.h - h) / 2);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return w;
}

/* The first there is of the icons called names, at the left of r. Returns
 * whether there was one. */
static bool draw_named(const struct status_panel *p, cairo_t *cr,
		const char *const *names, const struct theme_colour *colour,
		struct rect r, int scale) {
	int size = p->theme->status_panel.icon_size;
	bool tint = false;
	cairo_surface_t *s = names[0] && size > 0 && p->named_icon ?
		p->named_icon(p->icon_data, names, size * scale, &tint) : NULL;
	int w = s ? cairo_image_surface_get_width(s) : 0;
	int h = s ? cairo_image_surface_get_height(s) : 0;
	if (w <= 0 || h <= 0) {
		return false;
	}
	double k = (double)size / max(w, h);
	cairo_save(cr);
	cairo_translate(cr, r.x + (int)((size - w * k) / 2),
		r.y + (int)((r.h - h * k) / 2));
	cairo_scale(cr, k, k);
	if (tint) {
		draw_colour(cr, colour);
		cairo_mask_surface(cr, s, 0, 0);
	} else {
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	return true;
}

/* A row's icon at the left of r. */
static bool draw_icon(const struct status_panel *p, cairo_t *cr,
		const struct status_row *row, const struct theme_colour *colour,
		struct rect r, int scale) {
	const char *names[STATUS_ROW_ICONS + 1] = {0};
	for (int i = 0, n = 0; i < STATUS_ROW_ICONS; i++) {
		if (row->icon[i][0]) {
			names[n++] = row->icon[i];
		}
	}
	return draw_named(p, cr, names, colour, r, scale);
}

/* A triangle to x pointing right, w wide (left if w < 0), h high. */
static void triangle(cairo_t *cr, double x, double y, double w, double h) {
	cairo_move_to(cr, x, y);
	cairo_line_to(cr, x + w, y + h / 2);
	cairo_line_to(cr, x, y + h);
	cairo_close_path(cr);
}

/* A player's button drawn by hand, where there is no icon for it. */
static void draw_player_shape(cairo_t *cr, int button, bool playing,
		const struct theme_colour *colour, struct rect r, int size) {
	double u = size / 16.0, x = r.x + 3 * u;
	double y = r.y + (r.h - 10 * u) / 2, bar = 2 * u;
	draw_colour(cr, colour);
	if (button == 0) {
		cairo_rectangle(cr, x, y, bar, 10 * u);
		triangle(cr, x + 10 * u, y, -8 * u, 10 * u);
	} else if (button == 2) {
		triangle(cr, x, y, 8 * u, 10 * u);
		cairo_rectangle(cr, x + 8 * u, y, bar, 10 * u);
	} else if (playing) {
		cairo_rectangle(cr, x + u, y, 3 * u, 10 * u);
		cairo_rectangle(cr, x + 6 * u, y, 3 * u, 10 * u);
	} else {
		triangle(cr, x + u, y, 9 * u, 10 * u);
	}
	cairo_fill(cr);
}

static void paint_player(const struct status_panel *p, cairo_t *cr, int i,
		int scale) {
	const struct theme *t = p->theme;
	const struct status_row *row = &p->rows[i];
	const char *const icons[STATUS_PLAYER_BUTTONS][3] = {
		{"media-skip-backward-symbolic", "media-skip-backward"},
		{row->playing ? "media-playback-pause-symbolic" :
			"media-playback-start-symbolic", row->playing ?
			"media-playback-pause" : "media-playback-start"},
		{"media-skip-forward-symbolic", "media-skip-forward"},
	};
	for (int b = 0; b < STATUS_PLAYER_BUTTONS; b++) {
		bool over = p->hover.row == i && p->hover.button == b &&
			p->hover.part == STATUS_PART_BUTTON && works(row, b);
		const struct theme_bar_item *look = over ?
			&t->status_panel.button_hover : &t->status_panel.button;
		struct theme_colour colour = look->text;
		struct rect r = player_rect(p, i, b);
		draw_item(cr, t, look, r.x, r.y, r.w, r.h);
		r = inside(r, &look->padding);
		r.x += (r.w - t->status_panel.icon_size) / 2;
		cairo_push_group(cr);
		if (!draw_named(p, cr, icons[b], &colour, r, scale)) {
			draw_player_shape(cr, b, row->playing, &colour, r,
				t->status_panel.icon_size);
		}
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, works(row, b) ? 1 : 0.35);
	}
	/* What is playing, where the slider's groove starts or after them. */
	const struct theme_bar_item *look = &t->status_panel.item;
	struct rect all = row_rect(p, i);
	struct rect last = player_rect(p, i, STATUS_PLAYER_BUTTONS - 1);
	int x = last.x + last.w + look->padding.left;
	all.w -= x - all.x + look->padding.right;
	all.x = x;
	draw_text(cr, t->status_panel.font, row->label, &look->text, all, false);
}

static void paint_slider(const struct status_panel *p, cairo_t *cr, int i,
		int scale) {
	const struct theme *t = p->theme;
	const struct status_row *row = &p->rows[i];
	bool slider = row->kind == STATUS_ROW_SLIDER;
	bool over = p->dragged == i || (p->hover.row == i &&
		p->hover.part == STATUS_PART_SLIDER);
	struct rect r = track_rect(p, i);
	int knob = slider ? t->status_panel.knob_width : 0;
	int at = max(r.w - knob, 0) * percent(row->value) / 100;
	draw_item(cr, t, over ? &t->status_panel.track_hover :
		&t->status_panel.track, r.x, r.y, r.w, r.h);
	int filled = at + knob / 2;
	if (row->value > 0 && filled > 0) {
		/* Cut from the whole length, so its left end keeps its shape. */
		cairo_save(cr);
		cairo_rectangle(cr, r.x, r.y, filled, r.h);
		cairo_clip(cr);
		draw_item(cr, t, row->muted ? &t->status_panel.fill_muted :
			over ? &t->status_panel.fill_hover : &t->status_panel.fill,
			r.x, r.y, r.w, r.h);
		cairo_restore(cr);
	}
	if (knob > 0 && t->status_panel.knob_height > 0) {
		draw_item(cr, t, over ? &t->status_panel.knob_hover :
			&t->status_panel.knob, r.x + at,
			r.y + (r.h - t->status_panel.knob_height) / 2, knob,
			t->status_panel.knob_height);
	}
	const struct theme_box *b = &t->status_panel.button.padding;
	struct rect all = row_rect(p, i);
	char text[8];
	snprintf(text, sizeof(text), "%d%%", row->value);
	all.w -= b->right;
	draw_text(cr, t->status_panel.font, text, &t->status_panel.item.text, all,
		true);
	if (!slider) {
		return;
	}
	const struct theme_bar_item *look = p->hover.row == i &&
		p->hover.part == STATUS_PART_BUTTON ? &t->status_panel.button_hover :
		&t->status_panel.button;
	struct rect button = button_rect(p, i);
	draw_item(cr, t, look, button.x, button.y, button.w, button.h);
	button = inside(button, &look->padding);
	button.x += (button.w - t->status_panel.icon_size) / 2;
	if (!draw_icon(p, cr, row, &look->text, button, scale)) {
		draw_text(cr, t->status_panel.font, row->muted ? "\u00d7" : "\u266a",
			&look->text, button, false);
	}
}

static void paint_item(const struct status_panel *p, cairo_t *cr, int i,
		int scale) {
	const struct theme *t = p->theme;
	const struct status_row *row = &p->rows[i];
	bool over = p->hover.part == STATUS_PART_ROW && p->hover.row == i;
	const struct theme_bar_item *look = row->current ? over ?
		&t->status_panel.current_hover : &t->status_panel.current :
		over ? &t->status_panel.item_hover : &t->status_panel.item;
	struct rect r = row_rect(p, i);
	draw_item(cr, t, look, r.x, r.y, r.w, r.h);
	r = inside(r, &look->padding);
	if (draw_icon(p, cr, row, &look->text, r, scale)) {
		int side = t->status_panel.icon_size + look->padding.left;
		r.x += side;
		r.w -= side;
	}
	int w = draw_text(cr, t->status_panel.font, row->detail, &look->text, r,
		true);
	r.w -= w ? w + look->padding.left : 0;
	draw_text(cr, t->status_panel.font, row->label, &look->text, r, false);
}

static void paint_input(const struct status_panel *p, cairo_t *cr, int i) {
	const struct theme *t = p->theme;
	const struct theme_bar_item *look = &t->status_panel.input;
	struct rect r = row_rect(p, i);
	draw_item(cr, t, look, r.x, r.y, r.w, r.h);
	r = inside(r, &look->padding);
	char dots[STATUS_INPUT * 3 + 1] = "";
	size_t n = 0;
	for (const char *c = p->input; *c; c++) {
		if (((unsigned char)*c & 0xc0) != 0x80) {
			memcpy(dots + n, "\u2022", 4);
			n += 3;
		}
	}
	int w = 0, h;
	if (n) {
		w = text_size(cr, t->status_panel.font, dots, &h);
		cairo_save(cr);
		cairo_rectangle(cr, r.x, r.y, r.w, r.h);
		cairo_clip(cr);
		/* Its end in sight. */
		struct rect all = r;
		all.x -= max(w + 2 - r.w, 0);
		all.w = w + 2;
		draw_text(cr, t->status_panel.font, dots, &look->text, all, false);
		cairo_restore(cr);
	} else {
		struct theme_colour hint = look->text;
		hint.a /= 2;
		struct rect after = {r.x + 4, r.y, r.w - 4, r.h};
		draw_text(cr, t->status_panel.font, p->rows[i].label, &hint, after,
			false);
	}
	draw_colour(cr, &t->status_panel.cursor);
	cairo_rectangle(cr, r.x + (w + 1 < r.w ? w + 1 : max(r.w - 1, 0)), r.y, 1,
		r.h);
	cairo_fill(cr);
}

void status_panel_paint(const struct status_panel *p, cairo_t *cr,
		int scale) {
	const struct theme *t = p->theme;
	draw_look(cr, t, &t->status_panel.look, 0, 0, p->width, p->height);
	for (int i = 0; i < p->nrows; i++) {
		const struct status_row *row = &p->rows[i];
		struct rect r = row_rect(p, i);
		const struct theme_bar_item *look = plain_look(t, row->kind);
		switch (row->kind) {
		case STATUS_ROW_TITLE:
		case STATUS_ROW_HEADING: {
			const char *font = row->kind == STATUS_ROW_TITLE ?
				t->status_panel.title_font : t->status_panel.font;
			draw_item(cr, t, look, r.x, r.y, r.w, r.h);
			r = inside(r, &look->padding);
			int w = draw_text(cr, t->status_panel.font, row->detail,
				&look->text, r, true);
			r.w -= w ? w + look->padding.left : 0;
			draw_text(cr, font, row->label, &look->text, r, false);
			break;
		}
		case STATUS_ROW_NOTE: {
			draw_item(cr, t, look, r.x, r.y, r.w, r.h);
			r = inside(r, &look->padding);
			PangoLayout *l = note_layout(cr, t->status_panel.font, row->label,
				r.w);
			draw_colour(cr, &look->text);
			cairo_move_to(cr, r.x, r.y);
			pango_cairo_show_layout(cr, l);
			g_object_unref(l);
			break;
		}
		case STATUS_ROW_SLIDER:
		case STATUS_ROW_GAUGE:
			paint_slider(p, cr, i, scale);
			break;
		case STATUS_ROW_ITEM:
			paint_item(p, cr, i, scale);
			break;
		case STATUS_ROW_PLAYER:
			paint_player(p, cr, i, scale);
			break;
		case STATUS_ROW_INPUT:
			paint_input(p, cr, i);
			break;
		case STATUS_ROW_GAP: {
			const struct theme_box *g = &t->status_panel.separator_padding;
			if (t->status_panel.separator_height > 0) {
				draw_look(cr, t, &t->status_panel.separator, r.x + g->left,
					r.y + g->top, max(r.w - g->left - g->right, 0),
					t->status_panel.separator_height);
			}
			break;
		}
		}
	}
}
