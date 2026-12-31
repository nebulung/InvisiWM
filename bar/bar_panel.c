// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <pango/pangocairo.h>
#include "bar_panel.h"
#include "draw.h"

const char *const item_names[ITEM_KINDS] = {
	"Start", "Workspaces", "Tasks", "Clock", "Tray", "Shortcuts", "Spacer",
};

static const char *const labels[ITEM_KINDS] = {
	"Start button", "Workspaces", "Windows", "Clock", "System Tray",
	"Shortcuts", "Empty space",
};

const char *const window_button_names[BUTTONS_KINDS] = {
	"Text", "Icons", "Both",
};

const char *const notice_place_names[PLACE_KINDS] = {
	"TopRight", "Top", "TopLeft", "BottomLeft", "Bottom", "BottomRight",
};

static const char *const place_labels[PLACE_KINDS] = {
	"Top right", "Top", "Top left", "Bottom left", "Bottom", "Bottom right",
};

static const char *const button_labels[BUTTONS_KINDS] = {
	"Text", "Icons", "Icons and text",
};

bool bar_items_parse(struct bar_items *items, const char *text, char *bad,
		size_t bad_len) {
	bool ok = true;
	items->n = 0;
	while (*(text += strspn(text, " \t,"))) {
		size_t len = strcspn(text, " \t,");
		int k = 0;
		while (k < ITEM_KINDS && (strlen(item_names[k]) != len ||
				strncasecmp(text, item_names[k], len) != 0)) {
			k++;
		}
		/* Older names for parts of the tray, and its full name. */
		static const char *const tray_names[] = {
			"SystemTray", "Network", "Volume", "Battery",
		};
		for (size_t a = 0; k == ITEM_KINDS && a < 4; a++) {
			if (strlen(tray_names[a]) == len &&
					strncasecmp(text, tray_names[a], len) == 0) {
				k = ITEM_TRAY;
			}
		}
		bool again = false;
		for (int i = 0; k == ITEM_TRAY && i < items->n; i++) {
			again |= items->kind[i] == ITEM_TRAY;
		}
		if (again) {
			/* Network Volume Battery: one tray. */
		} else if (k < ITEM_KINDS && items->n < BAR_MAX_ITEMS) {
			items->kind[items->n++] = (enum item_kind)k;
		} else if (ok) {
			ok = false;
			snprintf(bad, bad_len, "%.*s", (int)(len < 64 ? len : 64), text);
		}
		text += len;
	}
	return ok;
}

bool bar_items_add_shortcuts(struct bar_items *items) {
	int at = 0;
	for (int i = 0; i < items->n; i++) {
		if (items->kind[i] == ITEM_SHORTCUTS) {
			return false;
		}
		at = items->kind[i] == ITEM_START ? i + 1 : at;
	}
	if (items->n >= BAR_MAX_ITEMS) {
		return false;
	}
	memmove(&items->kind[at + 1], &items->kind[at],
		(size_t)(items->n - at) * sizeof(items->kind[0]));
	items->kind[at] = ITEM_SHORTCUTS;
	items->n++;
	return true;
}

void bar_items_print(const struct bar_items *items, char *out, size_t len) {
	size_t o = 0;
	out[0] = '\0';
	for (int i = 0; i < items->n && o < len; i++) {
		o += (size_t)snprintf(out + o, len - o, "%s%s", i ? " " : "",
			item_names[items->kind[i]]);
	}
}

/* ---- What can be put on --------------------------------------------------- */

static bool can_add(const struct bar_panel *p, int kind) {
	if (p->items.n >= BAR_MAX_ITEMS) {
		return false;
	}
	for (int i = 0; i < p->items.n; i++) {
		if (p->items.kind[i] == (enum item_kind)kind) {
			return kind == ITEM_SPACER;
		}
	}
	return true;
}

/* The nth thing that can be put on, or -1. */
static int to_add(const struct bar_panel *p, int n) {
	for (int k = 0; k < ITEM_KINDS; k++) {
		if (can_add(p, k) && n-- == 0) {
			return k;
		}
	}
	return -1;
}

static int count_to_add(const struct bar_panel *p) {
	int n = 0;
	while (to_add(p, n) >= 0) {
		n++;
	}
	return n;
}

static int lines(const struct bar_panel *p) {
	return p->items.n + count_to_add(p);
}

/* The lines after those: the window buttons, the position, the notifications,
 * then back to bar.conf. */
static int buttons_line(const struct bar_panel *p) {
	return lines(p);
}

static int position_line(const struct bar_panel *p) {
	return lines(p) + 1;
}

static int notices_line(const struct bar_panel *p) {
	return lines(p) + 2;
}

static int default_line(const struct bar_panel *p) {
	return lines(p) + 3;
}

void bar_panel_open(struct bar_panel *p, const struct bar_items *items,
		enum window_buttons buttons, bool top, enum notice_place place) {
	*p = (struct bar_panel){.items = *items, .buttons = buttons, .top = top,
		.place = place,
		.dragged = -1};
}

/* ---- Where things are ----------------------------------------------------- */

struct rect {
	int x, y, w, h;
};

static int text_size(cairo_t *cr, const char *font, const char *text, int *h) {
	PangoLayout *l = draw_layout(cr, font, text, -1);
	int w;
	pango_layout_get_pixel_size(l, &w, h);
	g_object_unref(l);
	return w;
}

void bar_panel_layout(struct bar_panel *p, const struct theme *t) {
	p->theme = t;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	int h, th, bw = 0;
	const char *const marks[] = {t->bar_panel.earlier, t->bar_panel.later,
		t->bar_panel.remove, t->bar_panel.add};
	for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
		int w = text_size(cr, t->bar_panel.font, marks[i], &h);
		bw = w > bw ? w : bw;
	}
	text_size(cr, t->bar_panel.font, "Ag", &h);
	text_size(cr, t->bar_panel.title_font, "Ag", &th);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	const struct theme_box *ip = &t->bar_panel.item.padding;
	const struct theme_box *bp = &t->bar_panel.button.padding;
	const struct theme_box *tp = &t->bar_panel.title.padding;
	const struct theme_box *hp = &t->bar_panel.heading.padding;
	int item_h = h + ip->top + ip->bottom, button_h = h + bp->top + bp->bottom;
	p->line_h = item_h > button_h ? item_h : button_h;
	p->button_w = bw + bp->left + bp->right;
	p->title_h = th + tp->top + tp->bottom;
	p->heading_h = h + hp->top + hp->bottom;
	p->width = t->bar_panel.width;
	/* The title, the items, a heading, those to add, the window buttons,
	 * the position, the notifications and Default. */
	p->height = t->bar_panel.padding.top + p->title_h +
		p->items.n * p->line_h + p->heading_h +
		count_to_add(p) * p->line_h + t->bar_panel.spacing + 4 * p->line_h +
		t->bar_panel.padding.bottom;
}

/* Line i: items first, then those to add, the window buttons, the position,
 * the notifications and Default. */
static struct rect line_at(const struct bar_panel *p, int i) {
	const struct theme *t = p->theme;
	const struct theme_box *pad = &t->bar_panel.padding;
	int y = pad->top + p->title_h + i * p->line_h;
	if (i >= p->items.n) {
		y += p->heading_h;
	}
	if (i >= lines(p)) {
		y += t->bar_panel.spacing;
	}
	return (struct rect){pad->left, y, p->width - pad->left - pad->right,
		p->line_h};
}

/* Button n of 3 on an item's line. */
static struct rect button_at(const struct bar_panel *p, int i, int n) {
	struct rect r = line_at(p, i);
	return (struct rect){r.x + r.w - (3 - n) * p->button_w, r.y, p->button_w,
		r.h};
}

static bool in_rect(struct rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

struct panel_hit bar_panel_hit(const struct bar_panel *p, double x,
		double y) {
	int last = default_line(p);
	for (int i = 0; i <= last; i++) {
		if (!in_rect(line_at(p, i), x, y)) {
			continue;
		}
		if (i == last) {
			return (struct panel_hit){PANEL_DEFAULT, 0};
		}
		if (i == buttons_line(p)) {
			return (struct panel_hit){PANEL_BUTTONS, 0};
		}
		if (i == position_line(p)) {
			return (struct panel_hit){PANEL_POSITION, 0};
		}
		if (i == notices_line(p)) {
			return (struct panel_hit){PANEL_NOTICES, 0};
		}
		if (i >= p->items.n) {
			return (struct panel_hit){PANEL_ADD, to_add(p, i - p->items.n)};
		}
		for (int b = 0; b < 3; b++) {
			if (in_rect(button_at(p, i, b), x, y)) {
				return (struct panel_hit){PANEL_EARLIER + b, i};
			}
		}
		return (struct panel_hit){PANEL_ITEM, i};
	}
	return (struct panel_hit){0};
}

/* ---- Changes -------------------------------------------------------------- */

/* Put item from where item to is, the others closing up. */
static enum panel_result move(struct bar_panel *p, int from, int to) {
	if (from < 0 || from >= p->items.n || to < 0 || to >= p->items.n ||
			from == to) {
		return PANEL_SAME;
	}
	enum item_kind kind = p->items.kind[from];
	int step = to > from ? 1 : -1;
	for (int i = from; i != to; i += step) {
		p->items.kind[i] = p->items.kind[i + step];
	}
	p->items.kind[to] = kind;
	p->selected = to;
	return PANEL_CHANGED;
}

static enum panel_result take_off(struct bar_panel *p, int i) {
	if (i < 0 || i >= p->items.n) {
		return PANEL_SAME;
	}
	memmove(&p->items.kind[i], &p->items.kind[i + 1],
		(size_t)(p->items.n - i - 1) * sizeof(p->items.kind[0]));
	p->items.n--;
	if (p->selected > i || p->selected >= lines(p)) {
		p->selected--;
	}
	return PANEL_CHANGED;
}

static enum panel_result put_on(struct bar_panel *p, int kind) {
	if (kind < 0 || !can_add(p, kind)) {
		return PANEL_SAME;
	}
	p->items.kind[p->items.n] = (enum item_kind)kind;
	p->selected = p->items.n++;
	return PANEL_CHANGED;
}

static enum panel_result switch_ends(struct bar_panel *p) {
	p->top = !p->top;
	p->selected = position_line(p);
	return PANEL_CHANGED;
}

/* The next of the ways the window buttons can look, or the one before. */
static enum panel_result switch_buttons(struct bar_panel *p, int step) {
	p->buttons = (enum window_buttons)
		(((int)p->buttons + step + BUTTONS_KINDS) % BUTTONS_KINDS);
	p->selected = buttons_line(p);
	return PANEL_CHANGED;
}

/* The next of the places notifications can pop up at, or the one before. */
static enum panel_result switch_place(struct bar_panel *p, int step) {
	p->place = (enum notice_place)
		(((int)p->place + step + PLACE_KINDS) % PLACE_KINDS);
	p->selected = notices_line(p);
	return PANEL_CHANGED;
}

enum panel_result bar_panel_press(struct bar_panel *p, double x, double y) {
	struct panel_hit hit = bar_panel_hit(p, x, y);
	enum panel_result result = PANEL_SAME;
	switch (hit.kind) {
	case PANEL_NONE:
		return PANEL_SAME;
	case PANEL_ITEM:
		p->dragged = p->selected = hit.index;
		return PANEL_DRAW;
	case PANEL_EARLIER:
		result = move(p, hit.index, hit.index - 1);
		break;
	case PANEL_LATER:
		result = move(p, hit.index, hit.index + 1);
		break;
	case PANEL_REMOVE:
		result = take_off(p, hit.index);
		break;
	case PANEL_ADD:
		result = put_on(p, hit.index);
		break;
	case PANEL_BUTTONS:
		result = switch_buttons(p, 1);
		break;
	case PANEL_POSITION:
		result = switch_ends(p);
		break;
	case PANEL_NOTICES:
		result = switch_place(p, 1);
		break;
	case PANEL_DEFAULT:
		return PANEL_RESET;
	}
	p->hover = bar_panel_hit(p, x, y); /* the lines moved under it */
	return result;
}

void bar_panel_release(struct bar_panel *p) {
	p->dragged = -1;
}

enum panel_result bar_panel_motion(struct bar_panel *p, double x, double y) {
	if (p->dragged >= 0 && p->line_h > 0) {
		int to = ((int)y - line_at(p, 0).y) / p->line_h;
		to = to < 0 ? 0 : to >= p->items.n ? p->items.n - 1 : to;
		enum panel_result result = move(p, p->dragged, to);
		p->dragged = to;
		p->hover = (struct panel_hit){PANEL_ITEM, to};
		return result;
	}
	struct panel_hit hit = bar_panel_hit(p, x, y);
	if (hit.kind == p->hover.kind && hit.index == p->hover.index) {
		return PANEL_SAME;
	}
	p->hover = hit;
	return PANEL_DRAW;
}

enum panel_result bar_panel_leave(struct bar_panel *p) {
	bool had = p->hover.kind != PANEL_NONE;
	p->hover = (struct panel_hit){0};
	p->dragged = -1;
	return had ? PANEL_DRAW : PANEL_SAME;
}

enum panel_result bar_panel_key(struct bar_panel *p, enum panel_key key) {
	int n = default_line(p) + 1;
	bool position = p->selected == position_line(p);
	bool buttons = p->selected == buttons_line(p);
	bool notices = p->selected == notices_line(p);
	switch (key) {
	case PANEL_KEY_UP:
		p->selected = (p->selected + n - 1) % n;
		return PANEL_DRAW;
	case PANEL_KEY_DOWN:
		p->selected = (p->selected + 1) % n;
		return PANEL_DRAW;
	case PANEL_KEY_EARLIER:
		return position ? switch_ends(p) : buttons ? switch_buttons(p, -1) :
			notices ? switch_place(p, -1) :
			move(p, p->selected, p->selected - 1);
	case PANEL_KEY_LATER:
		return position ? switch_ends(p) : buttons ? switch_buttons(p, 1) :
			notices ? switch_place(p, 1) :
			move(p, p->selected, p->selected + 1);
	case PANEL_KEY_ENTER:
		return position ? switch_ends(p) : buttons ? switch_buttons(p, 1) :
			notices ? switch_place(p, 1) :
			p->selected == n - 1 ? PANEL_RESET :
			p->selected >= p->items.n ?
			put_on(p, to_add(p, p->selected - p->items.n)) : PANEL_SAME;
	case PANEL_KEY_DELETE:
		return take_off(p, p->selected);
	}
	return PANEL_SAME;
}

/* ---- Drawing -------------------------------------------------------------- */

static void draw_text(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, const struct theme_box *pad,
		struct rect r, bool centre) {
	int room = r.w - pad->left - pad->right;
	if (room <= 0) {
		return;
	}
	PangoLayout *l = draw_layout(cr, font, text, room);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	draw_colour(cr, colour);
	cairo_move_to(cr, r.x + pad->left + (centre ? (room - w) / 2 : 0),
		r.y + pad->top + (r.h - pad->top - pad->bottom - h) / 2);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void draw_part(cairo_t *cr, const struct theme *t, const char *font,
		const char *text, const struct theme_bar_item *item, struct rect r,
		bool centre) {
	draw_item(cr, t, item, r.x, r.y, r.w, r.h);
	draw_text(cr, font, text, &item->text, &item->padding, r, centre);
}

void bar_panel_paint(struct bar_panel *p, cairo_t *cr) {
	const struct theme *t = p->theme;
	const char *font = t->bar_panel.font;
	const struct theme_box *pad = &t->bar_panel.padding;
	draw_look(cr, t, &t->bar_panel.look, 0, 0, p->width, p->height);
	struct rect r = {pad->left, pad->top, p->width - pad->left - pad->right,
		p->title_h};
	draw_part(cr, t, t->bar_panel.title_font, "Systembar",
		&t->bar_panel.title, r, false);
	r.y += p->title_h + p->items.n * p->line_h;
	r.h = p->heading_h;
	draw_part(cr, t, font, "Add", &t->bar_panel.heading, r, false);
	int buttons = buttons_line(p), position = position_line(p);
	int notices = notices_line(p), last = default_line(p);
	for (int i = 0; i <= last; i++) {
		bool item = i < p->items.n;
		int kind = item ? (int)p->items.kind[i] : to_add(p, i - p->items.n);
		bool hover = i == last ? p->hover.kind == PANEL_DEFAULT :
			i == position ? p->hover.kind == PANEL_POSITION :
			i == notices ? p->hover.kind == PANEL_NOTICES :
			i == buttons ? p->hover.kind == PANEL_BUTTONS : item ?
			p->hover.kind >= PANEL_ITEM && p->hover.kind <= PANEL_REMOVE &&
			p->hover.index == i :
			p->hover.kind == PANEL_ADD && p->hover.index == kind;
		const struct theme_bar_item *look = i == p->selected ? hover ?
			&t->bar_panel.item_selected_hover : &t->bar_panel.item_selected :
			hover ? &t->bar_panel.item_hover : &t->bar_panel.item;
		r = line_at(p, i);
		draw_item(cr, t, look, r.x, r.y, r.w, r.h);
		struct rect label = r;
		if (i < last) {
			label.w -= (item ? 3 : 1) * p->button_w;
		}
		draw_text(cr, font, i == last ? "Reset" :
			i == position ? "Position" : i == buttons ? "Window buttons" :
			i == notices ? "Notifications" :
			labels[kind],
			&look->text, &look->padding, label, false);
		if (i == last) {
			break;
		}
		if (i == position || i == buttons || i == notices) {
			/* What it is, and the way a press would send it. */
			const char *now = i == buttons ? button_labels[p->buttons] :
				i == notices ? place_labels[p->place] :
				p->top ? "Top" : "Bottom";
			int h, w = text_size(cr, font, now, &h) +
				look->padding.left + look->padding.right;
			struct rect end = {label.x + label.w - w, r.y, w, r.h};
			if (end.x > r.x) {
				draw_text(cr, font, now, &look->text, &look->padding, end,
					false);
			}
			struct rect mark = {r.x + r.w - p->button_w, r.y, p->button_w, r.h};
			draw_text(cr, font, i != position || p->top ? t->bar_panel.later :
				t->bar_panel.earlier, &look->text,
				&t->bar_panel.button.padding, mark, true);
			continue;
		}
		if (!item) {
			struct rect add = {r.x + r.w - p->button_w, r.y, p->button_w, r.h};
			draw_text(cr, font, t->bar_panel.add, &look->text,
				&t->bar_panel.button.padding, add, true);
			continue;
		}
		const char *const marks[] = {t->bar_panel.earlier,
			t->bar_panel.later, t->bar_panel.remove};
		for (int b = 0; b < 3; b++) {
			bool over = p->hover.index == i &&
				(int)p->hover.kind == PANEL_EARLIER + b;
			struct theme_bar_item button = over ? t->bar_panel.button_hover :
				t->bar_panel.button;
			if (!over) {
				button.text = look->text;
			}
			if ((b == 0 && i == 0) || (b == 1 && i == p->items.n - 1)) {
				button.text.a /= 4; /* nowhere to go */
			}
			draw_part(cr, t, font, marks[b], &button, button_at(p, i, b),
				true);
		}
	}
}
