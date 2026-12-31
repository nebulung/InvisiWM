// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "notify_view.h"

#include <stdio.h>
#include <string.h>

#include <pango/pangocairo.h>

#include "draw.h"

#define TITLE_LINES 2
#define BODY_LINES 5
#define THUMB_LEAST 24

static int max(int a, int b) {
	return a > b ? a : b;
}

static int min(int a, int b) {
	return a < b ? a : b;
}

static bool within(struct notice_rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static struct notice_rect inside(struct notice_rect r,
		const struct theme_box *b) {
	return (struct notice_rect){r.x + b->left, r.y + b->top,
		max(r.w - b->left - b->right, 0), max(r.h - b->top - b->bottom, 0)};
}

/* ---- Text ----------------------------------------------------------------- */

/* Text on at most so many lines, as wide as width. */
static PangoLayout *text_layout(cairo_t *cr, const char *font,
		const char *text, bool markup, int width, int lines) {
	PangoLayout *l = draw_layout(cr, font, "", max(width, 1));
	pango_layout_set_single_paragraph_mode(l, lines == 1);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	if (markup) {
		pango_layout_set_markup(l, text, -1);
	} else {
		pango_layout_set_text(l, text, -1);
	}
	if (lines > 1) {
		/* Of the whole text if it has line breaks, not of each paragraph:
		 * a height in lines counts by paragraph, so give it in pixels. */
		PangoLayout *one = draw_layout(cr, font, "Ag", -1);
		int w, h;
		pango_layout_get_pixel_size(one, &w, &h);
		g_object_unref(one);
		pango_layout_set_height(l, h * lines * PANGO_SCALE);
	}
	return l;
}

static int text_high(cairo_t *cr, const char *font, const char *text,
		bool markup, int width, int lines) {
	PangoLayout *l = text_layout(cr, font, text, markup, width, lines);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	g_object_unref(l);
	return h;
}

static int text_wide(cairo_t *cr, const char *font, const char *text) {
	PangoLayout *l = draw_layout(cr, font, text, -1);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	g_object_unref(l);
	return w;
}

enum place { LEFT, MIDDLE, RIGHT };

/* A line in r, up and down in its middle. Returns its width. */
static int draw_line(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, struct notice_rect r,
		enum place place) {
	if (!text[0] || r.w <= 0) {
		return 0;
	}
	PangoLayout *l = draw_layout(cr, font, text, r.w);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	draw_colour(cr, colour);
	cairo_move_to(cr, r.x + (place == LEFT ? 0 : place == RIGHT ? r.w - w :
		(r.w - w) / 2), r.y + (r.h - h) / 2);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return w;
}

static void draw_block(cairo_t *cr, const struct theme *t, const char *font,
		const char *text, bool markup, int lines,
		const struct theme_bar_item *look, struct notice_rect r) {
	if (r.h <= 0) {
		return;
	}
	draw_item(cr, t, look, r.x, r.y, r.w, r.h);
	r = inside(r, &look->padding);
	PangoLayout *l = text_layout(cr, font, text, markup, r.w, lines);
	draw_colour(cr, &look->text);
	cairo_move_to(cr, r.x, r.y);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

/* ---- One notification ----------------------------------------------------- */

static cairo_t *measure_begin(void) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	cairo_surface_destroy(s);
	return cr;
}

static const struct theme_bar_item *card_look(const struct theme *t,
		const struct notice *n, bool popup, bool hover) {
	bool critical = n->urgency == NOTIFY_CRITICAL;
	if (!popup) {
		return hover ? &t->notice_panel.item_hover : &t->notice_panel.item;
	}
	return critical ? hover ? &t->notification.critical_hover :
		&t->notification.critical : hover ? &t->notification.card_hover :
		&t->notification.card;
}

/* Its buttons do something only while its app is there. */
static int usable(const struct notice *n) {
	return n->sender_gone ? 0 : n->nactions;
}

/* An item's height around lines of text that high; 0 with no text. */
static int around(const struct theme_bar_item *look, int h) {
	return h > 0 ? h + look->padding.top + look->padding.bottom : 0;
}

void notice_card_layout(struct notice_card *c, const struct notice *n,
		const struct theme *t, bool popup, int x, int y, int width,
		notice_picture_fn picture) {
	cairo_t *cr = measure_begin();
	const struct theme_box *pad = &card_look(t, n, popup, false)->padding;
	const struct theme_bar_item *close = &t->notification.close;
	const struct theme_bar_item *button = &t->notification.button;
	int gap = t->notification.spacing, size = t->notification.icon_size;
	*c = (struct notice_card){.id = n->id, .box = {x, y, width, 0}};
	int left = x + pad->left, top = y + pad->top;
	int room = max(width - pad->left - pad->right, 1);
	bool tint;
	if (size > 0 && room > 3 * size && picture && picture(n, size, &tint)) {
		c->picture = (struct notice_rect){left, top, size, size};
		left += size + gap;
		room -= size + gap;
	}
	/* The app's name, and the button at its right. */
	int mark = text_high(cr, t->notification.font, t->notification.close_label,
		false, 1000, 1);
	c->close.w = max(text_wide(cr, t->notification.font,
		t->notification.close_label), mark / 2) + close->padding.left +
		close->padding.right;
	c->close.h = around(close, mark);
	c->close.x = left + room - c->close.w;
	int high = around(&t->notification.app, text_high(cr,
		t->notification.app_font, "Ag", false, 1000, 1));
	int line = max(high, c->close.h);
	c->close.y = top + (line - c->close.h) / 2;
	c->app = (struct notice_rect){left, top + (line - high) / 2,
		max(room - c->close.w - gap / 2, 0), high};
	int at = top + line;
	struct {
		struct notice_rect *r;
		const struct theme_bar_item *look;
		const char *font, *text;
		bool markup;
		int lines;
	} blocks[] = {
		{&c->title, &t->notification.title, t->notification.title_font,
			n->title, false, TITLE_LINES},
		{&c->body, &t->notification.body, t->notification.font, n->body, true,
			BODY_LINES},
	};
	for (int i = 0; i < 2; i++) {
		int h = !blocks[i].text[0] ? 0 : around(blocks[i].look, text_high(cr,
			blocks[i].font, blocks[i].text, blocks[i].markup, room -
			blocks[i].look->padding.left - blocks[i].look->padding.right,
			blocks[i].lines));
		*blocks[i].r = (struct notice_rect){left, at, room, h};
		at += h;
	}
	at = max(at, c->picture.y + c->picture.h);
	c->nactions = usable(n);
	if (c->nactions) {
		at += gap;
		int h = around(button, text_high(cr, t->notification.font, "Ag", false,
			1000, 1));
		int each = max((room - gap * (c->nactions - 1)) / c->nactions, 1);
		for (int i = 0; i < c->nactions; i++) {
			c->action[i] = (struct notice_rect){left + i * (each + gap), at,
				each, h};
		}
		at += h;
	}
	c->box.h = at + pad->bottom - y;
	cairo_destroy(cr);
}

struct notice_hit notice_card_hit(const struct notice_card *c, double x,
		double y) {
	if (!within(c->box, x, y)) {
		return (struct notice_hit){0};
	}
	if (within(c->close, x, y)) {
		return (struct notice_hit){NOTICE_CLOSE, c->id, 0};
	}
	for (int i = 0; i < c->nactions; i++) {
		if (within(c->action[i], x, y)) {
			return (struct notice_hit){NOTICE_ACTION, c->id, i};
		}
	}
	return (struct notice_hit){NOTICE_CARD, c->id, 0};
}

static void draw_picture(cairo_t *cr, cairo_surface_t *s,
		struct notice_rect r, const struct theme_colour *tint) {
	int w = cairo_image_surface_get_width(s);
	int h = cairo_image_surface_get_height(s);
	if (w <= 0 || h <= 0) {
		return;
	}
	double k = (double)r.w / max(w, h);
	cairo_save(cr);
	cairo_translate(cr, r.x + (int)((r.w - w * k) / 2),
		r.y + (int)((r.h - h * k) / 2));
	cairo_scale(cr, k, k);
	if (tint) {
		draw_colour(cr, tint);
		cairo_mask_surface(cr, s, 0, 0);
	} else {
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
	}
	cairo_restore(cr);
}

/* When it came: the time today, else the day. */
static void when_text(char *out, size_t size, time_t when) {
	time_t now = time(NULL);
	struct tm then, today;
	localtime_r(&when, &then);
	localtime_r(&now, &today);
	bool same = then.tm_year == today.tm_year && then.tm_yday == today.tm_yday;
	if (strftime(out, size, same ? "%H:%M" : "%-d %b", &then) == 0) {
		out[0] = '\0';
	}
}

void notice_card_paint(const struct notice_card *c, const struct notice *n,
		const struct theme *t, bool popup, struct notice_hit hover,
		cairo_t *cr, int scale, notice_picture_fn picture) {
	bool over = hover.part && hover.id == c->id;
	/* The whole card answers to the pointer, but not while it is on one of
	 * the buttons. */
	const struct theme_bar_item *look = card_look(t, n, popup,
		over && hover.part == NOTICE_CARD);
	draw_item(cr, t, look, c->box.x, c->box.y, c->box.w, c->box.h);
	bool tint = false;
	cairo_surface_t *s = c->picture.w > 0 && picture ?
		picture(n, c->picture.w * scale, &tint) : NULL;
	if (s) {
		draw_picture(cr, s, c->picture, tint ? n->urgency == NOTIFY_CRITICAL ?
			&t->notification.critical_title : &t->notification.title.text :
			NULL);
	}
	const struct theme_bar_item *app = &t->notification.app;
	draw_item(cr, t, app, c->app.x, c->app.y, c->app.w, c->app.h);
	struct notice_rect r = inside(c->app, &app->padding);
	if (!popup) {
		char when[64];
		when_text(when, sizeof(when), n->when);
		int w = draw_line(cr, t->notification.app_font, when, &app->text, r,
			RIGHT);
		r.w = max(r.w - w - t->notification.spacing, 0);
	}
	draw_line(cr, t->notification.app_font, n->app, &app->text, r, LEFT);
	struct theme_bar_item title = t->notification.title;
	if (n->urgency == NOTIFY_CRITICAL) {
		title.text = t->notification.critical_title;
	}
	draw_block(cr, t, t->notification.title_font, n->title, false, TITLE_LINES,
		&title, c->title);
	draw_block(cr, t, t->notification.font, n->body, true, BODY_LINES,
		&t->notification.body, c->body);
	look = over && hover.part == NOTICE_CLOSE ? &t->notification.close_hover :
		&t->notification.close;
	draw_item(cr, t, look, c->close.x, c->close.y, c->close.w, c->close.h);
	draw_line(cr, t->notification.font, t->notification.close_label,
		&look->text, inside(c->close, &look->padding), MIDDLE);
	for (int i = 0; i < c->nactions && i < n->nactions; i++) {
		look = over && hover.part == NOTICE_ACTION && hover.index == i ?
			&t->notification.button_hover : &t->notification.button;
		const struct notice_rect *b = &c->action[i];
		draw_item(cr, t, look, b->x, b->y, b->w, b->h);
		draw_line(cr, t->notification.font, n->actions[i].label, &look->text,
			inside(*b, &look->padding), MIDDLE);
	}
}

/* ---- The list ------------------------------------------------------------- */

static const char *const clear_label = "Clear all";
static const char *const quiet_label = "Do not disturb";
static const char *const none_label = "No notifications";

void notice_list_open(struct notice_list *l) {
	l->hover = (struct notice_hit){0};
	l->scroll = 0;
	l->dragging = false;
}

static void keep_scroll(struct notice_list *l) {
	l->scroll = max(min(l->scroll, l->content - l->list.h), 0);
}

/* The cards, one under another from 0. Returns how high they are. */
static int lay_cards(struct notice_list *l, int width) {
	int y = 0, gap = l->theme->notice_panel.spacing;
	l->ncards = min(notify_count(), NOTIFY_MAX);
	for (int i = 0; i < l->ncards; i++) {
		notice_card_layout(&l->cards[i], notify_at(i), l->theme, false,
			l->list.x, y, width, l->picture);
		y += l->cards[i].box.h + gap;
	}
	return l->ncards ? y - gap : 0;
}

void notice_list_layout(struct notice_list *l, const struct theme *t,
		int most) {
	cairo_t *cr = measure_begin();
	l->theme = t;
	const struct theme_box *pad = &t->notice_panel.padding;
	const char *font = t->notice_panel.font;
	int gap = t->notice_panel.spacing;
	l->width = t->notice_panel.width;
	int room = max(l->width - pad->left - pad->right, 1);
	int line = text_high(cr, font, "Ag", false, 1000, 1);
	int title = around(&t->notice_panel.title, text_high(cr,
		t->notice_panel.title_font, "Ag", false, 1000, 1));
	int clear = around(&t->notice_panel.button, line);
	int h = max(title, clear);
	l->title = (struct notice_rect){pad->left, pad->top + (h - title) / 2,
		room, title};
	l->clear = (struct notice_rect){0};
	if (notify_count()) {
		int w = min(text_wide(cr, font, clear_label) +
			t->notice_panel.button.padding.left +
			t->notice_panel.button.padding.right, room);
		l->clear = (struct notice_rect){pad->left + room - w,
			pad->top + (h - clear) / 2, w, clear};
		l->title.w = max(room - w - gap, 0);
	}
	int y = pad->top + h + gap;
	l->quiet = (struct notice_rect){pad->left, y, room,
		around(&t->notice_panel.quiet, line)};
	y += l->quiet.h + gap;
	l->list = (struct notice_rect){pad->left, y, room, 0};
	l->bar = (struct notice_rect){0};
	l->content = lay_cards(l, room);
	if (!l->ncards) {
		l->content = around(&t->notice_panel.note, line);
	}
	int limit = t->notice_panel.height;
	limit = max((most > 0 ? min(limit, most) : limit) - y - pad->bottom, 1);
	int bar = t->notice_panel.scrollbar_width;
	if (l->content > limit && bar > 0 && l->ncards) {
		/* Narrower cards, which may be higher ones. */
		l->content = lay_cards(l, max(room - bar - gap, 1));
		l->bar = (struct notice_rect){pad->left + room - bar, y, bar, limit};
	}
	l->list.h = min(l->content, limit);
	l->height = y + l->list.h + pad->bottom;
	keep_scroll(l);
	cairo_destroy(cr);
	/* What was chosen may have gone. */
	if (l->hover.id && !notify_find(l->hover.id)) {
		l->hover = (struct notice_hit){0};
	}
}

static struct notice_rect thumb_rect(const struct notice_list *l) {
	struct notice_rect r = l->bar;
	int hidden = l->content - l->list.h;
	if (r.w <= 0 || hidden <= 0) {
		return (struct notice_rect){0};
	}
	int h = max((int)((double)r.h * l->list.h / l->content),
		min(THUMB_LEAST, r.h));
	r.y += (int)((double)(r.h - h) * l->scroll / hidden);
	r.h = h;
	return r;
}

struct notice_hit notice_list_hit(const struct notice_list *l, double x,
		double y) {
	if (within(l->quiet, x, y)) {
		return (struct notice_hit){NOTICE_QUIET, 0, 0};
	}
	if (within(l->clear, x, y)) {
		return (struct notice_hit){NOTICE_CLEAR, 0, 0};
	}
	if (within(l->bar, x, y)) {
		return (struct notice_hit){NOTICE_SCROLLBAR, 0, 0};
	}
	if (within(l->list, x, y)) {
		for (int i = 0; i < l->ncards; i++) {
			struct notice_hit hit = notice_card_hit(&l->cards[i], x,
				y - l->list.y + l->scroll);
			if (hit.part) {
				return hit;
			}
		}
	}
	return (struct notice_hit){0};
}

static bool set_hover(struct notice_list *l, struct notice_hit hit) {
	if (hit.part == l->hover.part && hit.id == l->hover.id &&
			hit.index == l->hover.index) {
		return false;
	}
	l->hover = hit;
	return true;
}

bool notice_list_motion(struct notice_list *l, double x, double y) {
	if (l->dragging) {
		/* The thumb's middle goes where the pointer is. */
		struct notice_rect thumb = thumb_rect(l);
		int room = l->bar.h - thumb.h, was = l->scroll;
		if (room > 0) {
			double at = (y - l->bar.y - thumb.h / 2.0) / room;
			l->scroll = (int)((at < 0 ? 0 : at > 1 ? 1 : at) *
				(l->content - l->list.h));
		}
		keep_scroll(l);
		return l->scroll != was;
	}
	return set_hover(l, notice_list_hit(l, x, y));
}

bool notice_list_leave(struct notice_list *l) {
	l->dragging = false;
	return set_hover(l, (struct notice_hit){0});
}

bool notice_list_wheel(struct notice_list *l, int by) {
	int was = l->scroll;
	l->scroll += by;
	keep_scroll(l);
	return l->scroll != was;
}

/* ---- Keys ----------------------------------------------------------------- */

/* The rows the keys go through: the switch, Clear all, then the cards. */
static int row_of(const struct notice_list *l) {
	if (l->hover.part == NOTICE_CLEAR) {
		return 1;
	}
	for (int i = 0; l->hover.id && i < l->ncards; i++) {
		if (l->cards[i].id == l->hover.id) {
			return 2 + i;
		}
	}
	return l->hover.part == NOTICE_QUIET ? 0 : -1;
}

static void go_to(struct notice_list *l, int row) {
	int last = l->ncards ? l->ncards + 1 : 0;
	row = max(min(row, last), 0);
	if (row < 2) {
		l->hover = (struct notice_hit){row ? NOTICE_CLEAR : NOTICE_QUIET, 0,
			0};
		return;
	}
	const struct notice_card *c = &l->cards[row - 2];
	l->hover = (struct notice_hit){NOTICE_CARD, c->id, 0};
	if (c->box.y < l->scroll) {
		l->scroll = c->box.y;
	} else if (c->box.y + c->box.h > l->scroll + l->list.h) {
		l->scroll = c->box.y + c->box.h - l->list.h;
	}
	keep_scroll(l);
}

/* Along a card: itself, its buttons, and the one that dismisses it. */
static void go_along(struct notice_list *l, int by) {
	int row = row_of(l);
	if (row < 2) {
		return;
	}
	int n = l->cards[row - 2].nactions;
	int at = l->hover.part == NOTICE_ACTION ? 1 + l->hover.index :
		l->hover.part == NOTICE_CLOSE ? n + 1 : 0;
	at = max(min(at + by, n + 1), 0);
	l->hover.part = at == 0 ? NOTICE_CARD : at == n + 1 ? NOTICE_CLOSE :
		NOTICE_ACTION;
	l->hover.index = l->hover.part == NOTICE_ACTION ? at - 1 : 0;
}

void notice_list_key(struct notice_list *l, enum notice_key key) {
	int row = row_of(l);
	switch (key) {
	case NOTICE_KEY_UP:
		go_to(l, row < 0 ? l->ncards + 1 : row - 1);
		break;
	case NOTICE_KEY_DOWN:
		/* The first is the newest notification, if there is one. */
		go_to(l, row < 0 && l->ncards ? 2 : row + 1);
		break;
	case NOTICE_KEY_LEFT:
		go_along(l, -1);
		break;
	case NOTICE_KEY_RIGHT:
		go_along(l, 1);
		break;
	case NOTICE_KEY_PAGE_UP:
	case NOTICE_KEY_PAGE_DOWN: {
		int by = key == NOTICE_KEY_PAGE_UP ? -l->list.h : l->list.h;
		int to = max(row, 2);
		if (!l->ncards) {
			break;
		}
		int from = l->cards[to - 2].box.y;
		int step = by < 0 ? -1 : 1;
		while (to + step >= 2 && to + step < l->ncards + 2 &&
				(l->cards[to - 2].box.y - from) * step < l->list.h) {
			to += step;
		}
		go_to(l, to);
		break;
	}
	case NOTICE_KEY_HOME:
		go_to(l, 0);
		break;
	case NOTICE_KEY_END:
		go_to(l, l->ncards + 1);
		break;
	}
}

void notice_list_going(struct notice_list *l, uint32_t id) {
	for (int i = 0; l->hover.id == id && i < l->ncards; i++) {
		if (l->cards[i].id == id) {
			int next = i + 1 < l->ncards ? i + 1 : i - 1;
			l->hover = next < 0 ? (struct notice_hit){0} :
				(struct notice_hit){NOTICE_CARD, l->cards[next].id, 0};
			return;
		}
	}
}

/* ---- Drawing the list ----------------------------------------------------- */

void notice_list_paint(const struct notice_list *l, cairo_t *cr, int scale) {
	const struct theme *t = l->theme;
	const char *font = t->notice_panel.font;
	draw_look(cr, t, &t->notice_panel.look, 0, 0, l->width, l->height);
	const struct theme_bar_item *look = &t->notice_panel.title;
	draw_item(cr, t, look, l->title.x, l->title.y, l->title.w, l->title.h);
	draw_line(cr, t->notice_panel.title_font, "Notifications", &look->text,
		inside(l->title, &look->padding), LEFT);
	if (l->clear.w > 0) {
		look = l->hover.part == NOTICE_CLEAR ? &t->notice_panel.button_hover :
			&t->notice_panel.button;
		draw_item(cr, t, look, l->clear.x, l->clear.y, l->clear.w, l->clear.h);
		draw_line(cr, font, clear_label, &look->text,
			inside(l->clear, &look->padding), MIDDLE);
	}
	bool over = l->hover.part == NOTICE_QUIET, on = notify_quiet();
	look = on ? over ? &t->notice_panel.quiet_on_hover :
		&t->notice_panel.quiet_on : over ? &t->notice_panel.quiet_hover :
		&t->notice_panel.quiet;
	draw_item(cr, t, look, l->quiet.x, l->quiet.y, l->quiet.w, l->quiet.h);
	struct notice_rect r = inside(l->quiet, &look->padding);
	int w = draw_line(cr, font, on ? "On" : "Off", &look->text, r, RIGHT);
	r.w = max(r.w - w - t->notice_panel.spacing, 0);
	draw_line(cr, font, quiet_label, &look->text, r, LEFT);
	if (!l->ncards) {
		look = &t->notice_panel.note;
		draw_item(cr, t, look, l->list.x, l->list.y, l->list.w, l->list.h);
		draw_line(cr, font, none_label, &look->text,
			inside(l->list, &look->padding), LEFT);
		return;
	}
	cairo_save(cr);
	cairo_rectangle(cr, l->list.x, l->list.y, l->list.w, l->list.h);
	cairo_clip(cr);
	cairo_translate(cr, 0, l->list.y - l->scroll);
	for (int i = 0; i < l->ncards; i++) {
		const struct notice_card *c = &l->cards[i];
		const struct notice *n = notify_find(c->id);
		if (n && c->box.y + c->box.h > l->scroll &&
				c->box.y < l->scroll + l->list.h) {
			notice_card_paint(c, n, t, false, l->hover, cr, scale, l->picture);
		}
	}
	cairo_restore(cr);
	struct notice_rect thumb = thumb_rect(l);
	if (thumb.h > 0) {
		draw_look(cr, t, &t->notice_panel.scrollbar, l->bar.x, l->bar.y,
			l->bar.w, l->bar.h);
		draw_item(cr, t, l->dragging || l->hover.part == NOTICE_SCROLLBAR ?
			&t->notice_panel.thumb_hover : &t->notice_panel.thumb, thumb.x,
			thumb.y, thumb.w, thumb.h);
	}
}
