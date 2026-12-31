// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "app_ids.h"
#include "start_menu.h"

#include <stdlib.h>
#include <string.h>

#include <pango/pangocairo.h>

#include "draw.h"

static int min(int a, int b) {
	return a < b ? a : b;
}

static int max(int a, int b) {
	return a > b ? a : b;
}

static int clamp(int v, int low, int high) {
	return v > high ? max(high, low) : max(v, low);
}

/* ---- What it holds -------------------------------------------------------- */

void start_menu_finish(struct start_menu *m) {
	apps_finish(&m->apps);
	for (int i = 0; i < m->npinned; i++) {
		free(m->pinned[i]);
	}
	for (int i = 0; i < m->nbuttons; i++) {
		free(m->buttons[i].label);
		free(m->buttons[i].actions);
		free(m->buttons[i].icon);
	}
	free(m->shown);
	*m = (struct start_menu){0};
}

const struct app *start_menu_app(const struct start_menu *m, int shown) {
	return shown >= 0 && shown < m->nshown ? &m->apps.apps[m->shown[shown]] :
		NULL;
}

bool start_menu_is_pinned(const struct start_menu *m, const struct app *app) {
	return app_ids_find(m->pinned, m->npinned, app->id) >= 0;
}

/* How well one word of a search, case folded, fits a text: 0 best, or -1. */
static int fits(const char *text, const char *word) {
	if (!text) {
		return -1;
	}
	char *folded = g_utf8_casefold(text, -1);
	int found = -1;
	for (const char *at = folded; (at = strstr(at, word)); at++) {
		if (at == folded) {
			found = 0;
			break;
		}
		if (strchr(" -_.;(", at[-1])) {
			found = 1;
		} else if (found < 0) {
			found = 2;
		}
	}
	g_free(folded);
	return found;
}

/* Every word of the search has to be somewhere in the app: lower is
 * better, -1 is no match. */
static int score(const struct app *app, char **words) {
	int total = 0;
	for (char **w = words; *w; w++) {
		if (!**w) {
			continue;
		}
		const char *const texts[] = {app->name, app->generic, app->keywords,
			app->exec};
		int best = -1;
		for (int i = 0; i < 4 && best < 0; i++) {
			int f = fits(texts[i], *w);
			best = f < 0 ? -1 : i * 3 + f;
		}
		if (best < 0) {
			return -1;
		}
		total += best;
	}
	return total;
}

struct found {
	int app, score;
};

static int by_score(const void *a, const void *b) {
	const struct found *x = a, *y = b;
	return x->score != y->score ? x->score - y->score : x->app - y->app;
}

/* The apps to list, for the search or the category. */
static void refill(struct start_menu *m) {
	int n = (int)m->apps.len;
	free(m->shown);
	m->shown = calloc(n + 1, sizeof(*m->shown));
	m->nshown = 0;
	m->scroll = 0;
	m->selected = 0;
	m->hover = (struct start_hit){0};
	m->asking = false;
	if (!m->shown) {
		return;
	}
	if (m->query[0]) {
		struct found *found = calloc(n + 1, sizeof(*found));
		char *folded = g_utf8_casefold(m->query, -1);
		char **words = g_strsplit(folded, " ", -1);
		int nfound = 0;
		for (int i = 0; found && i < n; i++) {
			int s = score(&m->apps.apps[i], words);
			if (s >= 0) {
				found[nfound++] = (struct found){i, s};
			}
		}
		if (nfound) {
			qsort(found, nfound, sizeof(*found), by_score);
		}
		for (int i = 0; i < nfound; i++) {
			m->shown[m->nshown++] = found[i].app;
		}
		g_strfreev(words);
		g_free(folded);
		free(found);
		return;
	}
	int category = m->ncategories ? m->categories[m->category] : START_ALL;
	if (category == START_PINNED) {
		for (int p = 0; p < m->npinned && m->nshown < n; p++) {
			for (int i = 0; i < n; i++) {
				if (strcmp(m->apps.apps[i].id, m->pinned[p]) == 0) {
					m->shown[m->nshown++] = i;
					break;
				}
			}
		}
		return;
	}
	for (int i = 0; i < n; i++) {
		if (category == START_ALL ||
				(int)m->apps.apps[i].category == category) {
			m->shown[m->nshown++] = i;
		}
	}
}

void start_menu_open(struct start_menu *m) {
	m->query[0] = '\0';
	m->ncategories = 0;
	m->categories[m->ncategories++] = START_PINNED;
	m->categories[m->ncategories++] = START_ALL;
	for (int c = 0; c < APP_CATEGORIES; c++) {
		for (size_t i = 0; i < m->apps.len; i++) {
			if ((int)m->apps.apps[i].category == c) {
				m->categories[m->ncategories++] = c;
				break;
			}
		}
	}
	m->categories_scroll = 0;
	m->focus = START_APP;
	m->button = 0;
	m->category = 0;
	refill(m);
	if (m->nshown == 0) {
		m->category = 1;
		refill(m);
	}
}

bool start_menu_toggle_pin(struct start_menu *m, const struct app *app) {
	if (!app_ids_toggle(m->pinned, &m->npinned, START_MAX_PINNED, app->id)) {
		return false;
	}
	if (!m->query[0] && m->categories[m->category] == START_PINNED) {
		int selected = m->selected, scroll = m->scroll;
		refill(m);
		m->selected = clamp(selected, 0, m->nshown - 1);
		m->scroll = scroll;  /* start_menu_layout keeps it in range */
	}
	return true;
}

/* ---- Where it is ---------------------------------------------------------- */

static int font_height(cairo_t *cr, const char *font) {
	PangoLayout *l = draw_layout(cr, font, "Ag", -1);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	g_object_unref(l);
	return h;
}

static struct start_rect inside(struct start_rect r,
		const struct theme_box *p) {
	return (struct start_rect){r.x + p->left, r.y + p->top,
		max(r.w - p->left - p->right, 0), max(r.h - p->top - p->bottom, 0)};
}

static int columns(const struct start_menu *m) {
	return max(m->theme ? m->theme->start_menu.columns : 1, 1);
}

static int rows(const struct start_menu *m) {
	return (m->nshown + columns(m) - 1) / columns(m);
}

/* The most the apps can be scrolled. */
static int scroll_room(const struct start_menu *m) {
	return max(rows(m) * m->cell_h - m->apps_in.h, 0);
}

static int categories_room(const struct start_menu *m) {
	return max(m->ncategories * m->category_h - m->categories_in.h, 0);
}

static const char *category_name(const struct start_menu *m, int index) {
	int c = m->categories[index];
	return c == START_PINNED ? "Pinned" : c == START_ALL ? "All" :
		app_category_name(c);
}

#define ICON_GAP 8  /* between an icon and its words */

#define BUTTON_MIN_PADDING 6  /* beside a button's label, if room is short */

/* The icon for a category: the plain shapes first, then the coloured ones
 * that older icon themes have. */
static const char *const *category_icon(const struct start_menu *m,
		int index) {
	static const char *const pinned[] = {"view-pin-symbolic",
		"starred-symbolic", "emblem-favorite", NULL};
	static const char *const all[] = {"view-app-grid-symbolic",
		"view-grid-symbolic", "applications-all", "applications-other", NULL};
	static const char *const names[APP_CATEGORIES][5] = {
		[APP_INTERNET] = {"applications-internet-symbolic",
			"web-browser-symbolic", "network-workgroup-symbolic",
			"applications-internet"},
		[APP_OFFICE] = {"applications-office-symbolic",
			"x-office-document-symbolic", "applications-office"},
		[APP_GRAPHICS] = {"applications-graphics-symbolic",
			"applications-graphics"},
		[APP_MULTIMEDIA] = {"applications-multimedia-symbolic",
			"applications-multimedia"},
		[APP_GAMES] = {"applications-games-symbolic", "applications-games"},
		[APP_DEVELOPMENT] = {"applications-development-symbolic",
			"applications-engineering-symbolic", "applications-development"},
		[APP_EDUCATION] = {"applications-education-symbolic",
			"applications-science-symbolic", "applications-education",
			"applications-science"},
		[APP_ACCESSORIES] = {"applications-accessories-symbolic",
			"applications-utilities-symbolic", "applications-accessories",
			"applications-utilities"},
		[APP_SETTINGS] = {"preferences-system-symbolic",
			"preferences-desktop"},
		[APP_SYSTEM] = {"applications-system-symbolic",
			"applications-system"},
		[APP_OTHER] = {"applications-other-symbolic",
			"application-x-addon-symbolic", "applications-other"},
	};
	int c = m->categories[index];
	return c == START_PINNED ? pinned : c == START_ALL ? all : names[c];
}

static cairo_surface_t *named(const struct start_menu *m,
		const char *const *names, int px, bool *tint) {
	*tint = false;
	return px > 0 && m->named_icon ?
		m->named_icon(m->icon_data, names, px, tint) : NULL;
}

static cairo_surface_t *button_icon(const struct start_menu *m, int i, int px,
		bool *tint) {
	const char *const names[] = {m->buttons[i].icon, NULL};
	*tint = false;
	return names[0] && names[0][0] ? named(m, names, px, tint) : NULL;
}

void start_menu_layout(struct start_menu *m, const struct theme *theme,
		int width, int height) {
	m->theme = theme;
	m->width = width;
	m->height = height;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	int text = font_height(cr, theme->start_menu.font);
	m->text_h = text;
	int gap = theme->start_menu.spacing;
	struct start_rect in = inside((struct start_rect){0, 0, width, height},
		&theme->start_menu.padding);
	int top = in.y, bottom = in.y + in.h;

	m->header = (struct start_rect){in.x, top, in.w, 0};
	if (theme->start_menu.header_label[0] ||
			theme->start_menu.header_height > 0) {
		const struct theme_box *p = &theme->start_menu.header.padding;
		m->header.h = theme->start_menu.header_height > 0 ?
			theme->start_menu.header_height :
			font_height(cr, theme->start_menu.header_font) + p->top +
			p->bottom;
		top += m->header.h + gap;
	}
	const struct theme_box *p = &theme->start_menu.search.padding;
	m->search = (struct start_rect){in.x, top, in.w,
		text + p->top + p->bottom};
	top += m->search.h + gap;

	m->footer = (struct start_rect){in.x, bottom, in.w, 0};
	if (m->nbuttons) {
		const struct theme_box *b = &theme->start_menu.button.padding;
		p = &theme->start_menu.footer.padding;
		m->footer.h = theme->start_menu.footer_height > 0 ?
			theme->start_menu.footer_height :
			text + b->top + b->bottom + p->top + p->bottom;
		m->footer.y = bottom - m->footer.h;
		bottom = m->footer.y - gap;
		m->separator = (struct start_rect){0};
		if (theme->start_menu.separator_height > 0) {
			const struct theme_box *s = &theme->start_menu.separator_padding;
			bottom -= s->bottom + theme->start_menu.separator_height;
			m->separator = (struct start_rect){in.x + s->left, bottom,
				max(in.w - s->left - s->right, 0),
				theme->start_menu.separator_height};
			bottom -= s->top;
		}
		/* As wide as their labels. If they don't fit: with less padding, or
		 * else only the icons, or else all narrower. */
		struct start_rect f = inside(m->footer, p);
		int space = theme->start_menu.footer_spacing, total = 0;
		int bare = 0, icon = theme->start_menu.button_icon_size;
		int widths[START_MAX_BUTTONS];
		bool all_icons = true;
		m->button_padding = *b;
		m->button_labels = true;
		for (int i = 0; i < m->nbuttons; i++) {
			PangoLayout *l = draw_layout(cr, theme->start_menu.font,
				m->buttons[i].label, -1);
			int w, h;
			pango_layout_get_pixel_size(l, &w, &h);
			g_object_unref(l);
			bool tint, has = button_icon(m, i, icon, &tint) != NULL;
			all_icons = all_icons && has;
			widths[i] = w + (has ? icon + ICON_GAP : 0);
			bare += widths[i];
		}
		int room = max(f.w - space * (m->nbuttons - 1), 0);
		int sides = (room - bare) / m->nbuttons;
		if (sides < b->left + b->right) {
			int least = BUTTON_MIN_PADDING * 2;
			if (sides >= least) {
				m->button_padding.left = min(b->left, sides / 2);
				m->button_padding.right = min(b->right, sides / 2);
			} else {
				m->button_labels = !all_icons;
			}
		}
		for (int i = 0; i < m->nbuttons; i++) {
			m->button_at[i] = (struct start_rect){0, f.y,
				(m->button_labels ? widths[i] : icon) +
				m->button_padding.left + m->button_padding.right, f.h};
			total += m->button_at[i].w;
		}
		int x = f.x;
		for (int i = 0; i < m->nbuttons; i++) {
			struct start_rect *at = &m->button_at[i];
			at->x = x;
			if (total > room) {
				at->w = (int)((long long)at->w * room / total);
			}
			x += at->w + space;
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(s);

	int left = theme->start_menu.categories_width;
	left = left > in.w / 2 ? in.w / 2 : left;
	int middle = max(bottom - top, 0);
	m->categories_box = (struct start_rect){in.x, top, left, middle};
	m->categories_in = inside(m->categories_box,
		&theme->start_menu.categories.padding);
	p = &theme->start_menu.category.padding;
	m->category_icons = false;
	int size = theme->start_menu.category_icon_size;
	for (int i = 0; left > 0 && i < m->ncategories; i++) {
		bool tint;
		m->category_icons = m->category_icons ||
			named(m, category_icon(m, i), size, &tint);
	}
	m->category_h = max(max(text, m->category_icons ? size : 0) + p->top +
		p->bottom, 1);
	left += left > 0 ? gap : 0;
	m->apps_box = (struct start_rect){in.x + left, top, in.w - left, middle};
	m->apps_in = inside(m->apps_box, &theme->start_menu.apps.padding);

	p = &theme->start_menu.app.padding;
	int icon = theme->start_menu.icon_size;
	m->cell_h = max((columns(m) > 1 ? icon + (icon ? 4 : 0) + text :
		max(icon, text)) + p->top + p->bottom, 1);
	if (m->cell_h * 2 <= m->apps_in.h) {
		/* A little higher, so that the last row in sight isn't cut. */
		m->cell_h = m->apps_in.h / (m->apps_in.h / m->cell_h);
	}
	if (scroll_room(m) > 0 && m->apps_in.h > m->cell_h) {
		m->apps_in.h -= m->apps_in.h % m->cell_h;
	}
	m->bar = (struct start_rect){0};
	int bar = theme->start_menu.scrollbar_width;
	if (bar > 0 && scroll_room(m) > 0 && m->apps_in.w > bar + gap) {
		m->apps_in.w -= bar + gap;
		m->bar = (struct start_rect){m->apps_in.x + m->apps_in.w + gap,
			m->apps_in.y, bar, m->apps_in.h};
	}
	m->cell_w = m->apps_in.w / columns(m);
	m->scroll = clamp(m->scroll, 0, scroll_room(m));
	m->categories_scroll = clamp(m->categories_scroll, 0,
		categories_room(m));
}

static struct start_rect cell(const struct start_menu *m, int i) {
	return (struct start_rect){m->apps_in.x + i % columns(m) * m->cell_w,
		m->apps_in.y + i / columns(m) * m->cell_h - m->scroll, m->cell_w,
		m->cell_h};
}

static struct start_rect thumb(const struct start_menu *m) {
	int all = max(rows(m) * m->cell_h, 1);
	struct start_rect r = m->bar;
	r.h = clamp((int)((long long)m->bar.h * m->bar.h / all), 12, m->bar.h);
	int room = scroll_room(m);
	r.y += room ? (int)((long long)(m->bar.h - r.h) * m->scroll / room) : 0;
	return r;
}

static bool within(const struct start_rect *r, double x, double y) {
	return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

struct start_hit start_menu_hit(const struct start_menu *m, double x,
		double y) {
	struct start_hit none = {0};
	if (m->asking) {
		struct start_rect in = inside(m->ask_box, &m->theme->menu.padding);
		return within(&in, x, y) ? (struct start_hit){START_CHOICE,
			((int)y - in.y) / m->ask_h} : none;
	}
	for (int i = 0; i < m->nbuttons && m->footer.h; i++) {
		if (within(&m->button_at[i], x, y)) {
			return (struct start_hit){START_BUTTON, i};
		}
	}
	if (within(&m->categories_in, x, y)) {
		int i = ((int)y - m->categories_in.y + m->categories_scroll) /
			m->category_h;
		return i < m->ncategories ? (struct start_hit){START_CATEGORY, i} :
			none;
	}
	if (within(&m->bar, x, y)) {
		return (struct start_hit){START_SCROLLBAR, 0};
	}
	if (within(&m->apps_in, x, y) && m->cell_w > 0) {
		int column = ((int)x - m->apps_in.x) / m->cell_w;
		int i = ((int)y - m->apps_in.y + m->scroll) / m->cell_h *
			columns(m) + column;
		return column < columns(m) && i < m->nshown ?
			(struct start_hit){START_APP, i} : none;
	}
	return none;
}

/* ---- Moving in it --------------------------------------------------------- */

bool start_menu_set_hover(struct start_menu *m, struct start_hit hit) {
	if (hit.kind == m->hover.kind && hit.index == m->hover.index) {
		return false;
	}
	m->hover = hit;
	if (hit.kind == START_CHOICE) {
		m->answer = (enum start_choice)hit.index;
	}
	return true;
}

static int choices(const struct start_menu *m) {
	return m->is_shortcut ? START_CHOICES : START_SHORTCUT;
}

static const char *choice_text(const struct start_menu *m, int choice) {
	const struct app *app = start_menu_app(m, m->asked);
	switch (choice) {
	case START_PIN:
		return start_menu_is_pinned(m, app) ? "Unpin from start menu" :
			"Pin to start menu";
	case START_SHORTCUT:
		return m->is_shortcut(m->icon_data, app) ? "Unpin from systembar" :
			"Pin to systembar";
	default:
		return "Open";
	}
}

void start_menu_ask(struct start_menu *m, int shown, int x, int y) {
	const struct theme *t = m->theme;
	if (!t || !start_menu_app(m, shown)) {
		return;
	}
	m->focus = START_APP;
	m->selected = m->asked = shown;
	m->answer = START_OPEN;
	m->hover = (struct start_hit){0};
	if (x < 0) {
		struct start_rect r = cell(m, shown);
		x = r.x + r.w / 4;
		y = r.y + r.h;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	const struct theme_box *p = &t->menu.item_padding, *b = &t->menu.padding;
	int w = 0;
	for (int i = 0; i < choices(m); i++) {
		PangoLayout *l = draw_layout(cr, t->menu.font, choice_text(m, i), -1);
		int tw, th;
		pango_layout_get_pixel_size(l, &tw, &th);
		g_object_unref(l);
		w = max(w, tw);
	}
	m->ask_h = max(font_height(cr, t->menu.font) + p->top + p->bottom, 1);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	w += p->left + p->right + b->left + b->right;
	int h = choices(m) * m->ask_h + b->top + b->bottom;
	m->ask_box = (struct start_rect){max(min(x, m->width - w), 0),
		max(min(y, m->height - h), 0), w, h};
	m->asking = true;
}

void start_menu_wheel(struct start_menu *m, double x, double y, int pixels) {
	m->asking = false;
	if (within(&m->categories_box, x, y)) {
		m->categories_scroll = clamp(m->categories_scroll + pixels, 0,
			categories_room(m));
	} else {
		m->scroll = clamp(m->scroll + pixels, 0, scroll_room(m));
	}
	m->hover = start_menu_hit(m, x, y);
}

void start_menu_drag(struct start_menu *m, double y) {
	struct start_rect t = thumb(m);
	int room = m->bar.h - t.h;
	if (room > 0) {
		int at = clamp((int)y - m->bar.y - t.h / 2, 0, room);
		m->scroll = (int)((long long)scroll_room(m) * at / room);
	}
}

static void show_selected(struct start_menu *m) {
	int top = m->selected / columns(m) * m->cell_h;
	if (top < m->scroll) {
		m->scroll = top;
	} else if (top + m->cell_h > m->scroll + m->apps_in.h) {
		m->scroll = top + m->cell_h - m->apps_in.h;
	}
	m->scroll = clamp(m->scroll, 0, scroll_room(m));
}

void start_menu_choose_category(struct start_menu *m, int index) {
	m->query[0] = '\0';
	m->category = clamp(index, 0, m->ncategories - 1);
	refill(m);
	int top = m->category * m->category_h;
	if (top < m->categories_scroll) {
		m->categories_scroll = top;
	} else if (top + m->category_h > m->categories_scroll +
			m->categories_in.h) {
		m->categories_scroll = top + m->category_h - m->categories_in.h;
	}
	m->categories_scroll = clamp(m->categories_scroll, 0,
		categories_room(m));
}

static void next_focus(struct start_menu *m, int step) {
	static const enum start_kind order[] = {START_APP, START_BUTTON,
		START_CATEGORY};
	int at = m->focus == START_APP ? 0 : m->focus == START_BUTTON ? 1 : 2;
	do {
		at = (at + step + 3) % 3;
	} while ((order[at] == START_BUTTON && !m->nbuttons) ||
		(order[at] == START_CATEGORY && !m->categories_in.w));
	m->focus = order[at];
	if (m->focus == START_CATEGORY && m->query[0]) {
		start_menu_choose_category(m, m->category);
	}
}

static void app_key(struct start_menu *m, enum start_key key) {
	int across = columns(m), last = m->nshown - 1;
	int page = max(m->apps_in.h / max(m->cell_h, 1), 1) * across;
	int to = m->selected;
	switch (key) {
	case START_KEY_UP:
		to -= to >= across ? across : 0;
		break;
	case START_KEY_DOWN:
		if (to + across <= last) {
			to += across;
		} else if (to / across < last / across) {
			to = last;  /* the last row is shorter */
		}
		break;
	case START_KEY_LEFT:
		if (to % across > 0) {
			to--;
		} else if (m->categories_in.w && !m->query[0]) {
			m->focus = START_CATEGORY;
		}
		break;
	case START_KEY_RIGHT:
		to += across > 1 && to < last;
		break;
	case START_KEY_PAGE_UP:
		to -= page;
		break;
	case START_KEY_PAGE_DOWN:
		to += page;
		break;
	case START_KEY_HOME:
		to = 0;
		break;
	case START_KEY_END:
		to = last;
		break;
	default:
		break;
	}
	m->selected = clamp(to, 0, last);
	show_selected(m);
}

void start_menu_key(struct start_menu *m, enum start_key key) {
	if (m->asking) {
		int step = key == START_KEY_UP ? -1 : key == START_KEY_DOWN;
		m->answer = (enum start_choice)(((int)m->answer + step + choices(m)) %
			choices(m));
		m->asking = step != 0;  /* any other key only puts it away */
		return;
	}
	if (key == START_KEY_TAB || key == START_KEY_BACK_TAB) {
		next_focus(m, key == START_KEY_TAB ? 1 : -1);
	} else if (key == START_KEY_CLEAR) {
		m->query[0] = '\0';
		m->focus = START_APP;
		refill(m);
	} else if (key == START_KEY_BACKSPACE) {
		size_t n = strlen(m->query);
		if (n) {
			*g_utf8_find_prev_char(m->query, m->query + n) = '\0';
			m->focus = START_APP;
			refill(m);
		}
	} else if (m->focus == START_BUTTON) {
		int step = key == START_KEY_LEFT ? -1 : key == START_KEY_RIGHT;
		m->button = clamp(m->button + step, 0, m->nbuttons - 1);
		if (key == START_KEY_UP) {
			m->focus = START_APP;
		}
	} else if (m->focus == START_CATEGORY) {
		int to = m->category;
		to += key == START_KEY_DOWN ? 1 : key == START_KEY_UP ? -1 : 0;
		to = key == START_KEY_HOME ? 0 : key == START_KEY_END ?
			m->ncategories - 1 : to;
		if (key == START_KEY_RIGHT) {
			m->focus = START_APP;
		} else if (clamp(to, 0, m->ncategories - 1) != m->category) {
			start_menu_choose_category(m, to);
		}
	} else {
		app_key(m, key);
	}
}

void start_menu_type(struct start_menu *m, const char *text) {
	size_t n = strlen(m->query), more = strlen(text);
	if (!more || n + more >= sizeof(m->query) ||
			!g_utf8_validate(text, -1, NULL) || (n == 0 && text[0] == ' ')) {
		return;
	}
	for (const char *c = text; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			return;
		}
	}
	memcpy(m->query + n, text, more + 1);
	m->focus = START_APP;
	refill(m);
}

struct start_hit start_menu_chosen(const struct start_menu *m) {
	if (m->asking) {
		return (struct start_hit){START_CHOICE, m->answer};
	}
	if (m->focus == START_BUTTON && m->button < m->nbuttons) {
		return (struct start_hit){START_BUTTON, m->button};
	}
	if (m->focus == START_APP && m->selected < m->nshown) {
		return (struct start_hit){START_APP, m->selected};
	}
	return (struct start_hit){0};
}

/* ---- Drawing -------------------------------------------------------------- */

/* Text in r, in the middle of its height. */
static int draw_text(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, struct start_rect r, bool centre) {
	if (!text[0] || r.w <= 0) {
		return 0;
	}
	PangoLayout *l = draw_layout(cr, font, text, r.w);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	draw_colour(cr, colour);
	cairo_move_to(cr, r.x + (centre ? (r.w - w) / 2 : 0),
		r.y + (r.h - h) / 2);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return w;
}

static void draw_box(cairo_t *cr, const struct start_menu *m,
		const struct theme_look *look, struct start_rect r) {
	if (r.w > 0 && r.h > 0) {
		draw_look(cr, m->theme, look, r.x, r.y, r.w, r.h);
	}
}

static void clip(cairo_t *cr, struct start_rect r) {
	cairo_save(cr);
	cairo_rectangle(cr, r.x, r.y, r.w, r.h);
	cairo_clip(cr);
}

static void draw_state(cairo_t *cr, const struct start_menu *m,
		const struct theme_bar_item *item, struct start_rect r) {
	draw_item(cr, m->theme, item, r.x, r.y, r.w, r.h);
}

static bool hovered(const struct start_menu *m, enum start_kind kind, int i) {
	return m->hover.kind == kind && m->hover.index == i;
}

/* s in a square of size at x, y, filled with colour if tint. */
static void draw_icon(cairo_t *cr, cairo_surface_t *s, int x, int y, int size,
		bool tint, const struct theme_colour *colour) {
	int w = cairo_image_surface_get_width(s);
	int h = cairo_image_surface_get_height(s);
	if (w <= 0 || h <= 0) {
		return;
	}
	double k = (double)size / max(w, h);
	cairo_save(cr);
	cairo_translate(cr, x + (size - w * k) / 2, y + (size - h * k) / 2);
	cairo_scale(cr, k, k);
	if (tint) {
		draw_colour(cr, colour);
		cairo_mask_surface(cr, s, 0, 0);
	} else {
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_paint(cr);
	}
	cairo_restore(cr);
}

/* An icon at the left of r, in the middle of its height, and r then the room
 * left beside it. */
static void icon_beside(cairo_t *cr, cairo_surface_t *s, int size, bool tint,
		const struct theme_colour *colour, struct start_rect *r) {
	if (s) {
		draw_icon(cr, s, r->x, r->y + (r->h - size) / 2, size, tint, colour);
	}
	r->x += size + ICON_GAP;
	r->w -= size + ICON_GAP;
}

static void paint_app(struct start_menu *m, cairo_t *cr, int i, int scale) {
	const struct theme *t = m->theme;
	const struct app *app = start_menu_app(m, i);
	bool hover = hovered(m, START_APP, i);
	const struct theme_bar_item *look = m->focus == START_APP &&
		m->selected == i ? hover ? &t->start_menu.app_selected_hover :
		&t->start_menu.app_selected : hover ? &t->start_menu.app_hover :
		&t->start_menu.app;
	struct start_rect r = cell(m, i);
	draw_state(cr, m, look, r);
	struct start_rect in = inside(r, &t->start_menu.app.padding);
	int icon = t->start_menu.icon_size;
	bool grid = columns(m) > 1;
	cairo_surface_t *picture = icon && m->icon ?
		m->icon(m->icon_data, app, icon * scale) : NULL;
	if (picture) {
		cairo_save(cr);
		cairo_translate(cr, grid ? in.x + (in.w - icon) / 2 : in.x,
			grid ? in.y : in.y + (in.h - icon) / 2);
		cairo_scale(cr, 1.0 / scale, 1.0 / scale);
		cairo_set_source_surface(cr, picture, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	}
	if (grid) {
		in.y += in.h - m->text_h;
		in.h = m->text_h;
	} else if (icon) {
		in.x += icon + ICON_GAP;
		in.w -= icon + ICON_GAP;
	}
	if (!grid && t->menu.mark[0] && start_menu_is_pinned(m, app) &&
			(m->query[0] || m->categories[m->category] != START_PINNED)) {
		/* Pinned: the menus' mark, at the right. */
		PangoLayout *l = draw_layout(cr, t->start_menu.font, t->menu.mark, -1);
		int w, h;
		pango_layout_get_pixel_size(l, &w, &h);
		g_object_unref(l);
		struct start_rect at = in;
		at.x += in.w - w;
		at.w = w;
		in.w -= w + 8;
		draw_text(cr, t->start_menu.font, t->menu.mark, &look->text, at,
			false);
	}
	draw_text(cr, t->start_menu.font, app->name, &look->text, in, grid);
}

/* What to do with an app, drawn as a menu. */
static void paint_ask(struct start_menu *m, cairo_t *cr) {
	const struct theme *t = m->theme;
	struct start_rect r = m->ask_box;
	/* The start menu's own ground under it, not the words it covers: a
	 * theme's menus may be seen through. */
	clip(cr, r);
	cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	draw_box(cr, m, &t->start_menu.look,
		(struct start_rect){0, 0, m->width, m->height});
	draw_box(cr, m, &t->menu.look, r);
	r = inside(r, &t->menu.padding);
	r.h = m->ask_h;
	for (int i = 0; i < choices(m); i++) {
		const struct theme_item *look = i == (int)m->answer ?
			&t->menu.selected : &t->menu.item;
		draw_box(cr, m, &look->look, r);
		draw_text(cr, t->menu.font, choice_text(m, i), &look->text,
			inside(r, &t->menu.item_padding), false);
		r.y += r.h;
	}
	cairo_restore(cr);
}

void start_menu_paint(struct start_menu *m, cairo_t *cr, int scale) {
	const struct theme *t = m->theme;
	const char *font = t->start_menu.font;
	draw_box(cr, m, &t->start_menu.look,
		(struct start_rect){0, 0, m->width, m->height});
	draw_box(cr, m, &t->start_menu.header.look, m->header);
	if (m->header.h) {
		draw_text(cr, t->start_menu.header_font, t->start_menu.header_label,
			&t->start_menu.header.text,
			inside(m->header, &t->start_menu.header.padding), false);
	}

	draw_box(cr, m, &t->start_menu.search.look, m->search);
	struct start_rect in = inside(m->search, &t->start_menu.search.padding);
	bool tint;
	static const char *const find[] = {"edit-find-symbolic",
		"system-search-symbolic", "edit-find", NULL};
	int size = t->start_menu.search_icon_size;
	cairo_surface_t *icon = named(m, find, size * scale, &tint);
	if (icon) {
		icon_beside(cr, icon, size, tint, m->query[0] ?
			&t->start_menu.search.text : &t->start_menu.search_hint_text,
			&in);
	}
	clip(cr, in);
	int end = 0;
	if (m->query[0]) {
		/* Its end stays in sight. */
		PangoLayout *l = draw_layout(cr, font, m->query, -1);
		int w, h;
		pango_layout_get_pixel_size(l, &w, &h);
		int x = in.w - 2 - w < 0 ? in.w - 2 - w : 0;
		draw_colour(cr, &t->start_menu.search.text);
		cairo_move_to(cr, in.x + x, in.y + (in.h - h) / 2);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		end = x + w;
	} else {
		struct start_rect hint = in;
		hint.x += 4;
		hint.w -= 4;
		draw_text(cr, font, t->start_menu.search_hint,
			&t->start_menu.search_hint_text, hint, false);
	}
	draw_colour(cr, &t->start_menu.search_cursor);
	cairo_rectangle(cr, in.x + end, in.y, 1, in.h);
	cairo_fill(cr);
	cairo_restore(cr);

	draw_box(cr, m, &t->start_menu.categories.look, m->categories_box);
	clip(cr, m->categories_in);
	for (int i = 0; i < m->ncategories; i++) {
		struct start_rect r = {m->categories_in.x, m->categories_in.y +
			i * m->category_h - m->categories_scroll, m->categories_in.w,
			m->category_h};
		bool hover = hovered(m, START_CATEGORY, i);
		const struct theme_bar_item *look = !m->query[0] &&
			i == m->category ? hover ?
			&t->start_menu.category_selected_hover :
			&t->start_menu.category_selected :
			hover ? &t->start_menu.category_hover : &t->start_menu.category;
		draw_state(cr, m, look, r);
		r = inside(r, &t->start_menu.category.padding);
		if (m->category_icons) {
			size = t->start_menu.category_icon_size;
			icon = named(m, category_icon(m, i), size * scale, &tint);
			icon_beside(cr, icon, size, tint, &look->text, &r);
		}
		draw_text(cr, font, category_name(m, i), &look->text, r, false);
	}
	cairo_restore(cr);

	draw_box(cr, m, &t->start_menu.apps.look, m->apps_box);
	clip(cr, m->apps_in);
	int first = m->scroll / m->cell_h * columns(m);
	int last = ((m->scroll + m->apps_in.h) / m->cell_h + 1) * columns(m);
	for (int i = first; i < last && i < m->nshown; i++) {
		paint_app(m, cr, i, scale);
	}
	if (m->nshown == 0) {
		struct start_rect r = m->apps_in;
		r.h = r.h < m->cell_h ? r.h : m->cell_h;
		draw_text(cr, font, m->query[0] ? "Nothing found" :
			m->categories[m->category] == START_PINNED ?
			"Right-click an app to pin it" : "No apps",
			&t->start_menu.text, inside(r, &t->start_menu.app.padding),
			false);
	}
	cairo_restore(cr);
	if (m->bar.w) {
		draw_box(cr, m, &t->start_menu.scrollbar, m->bar);
		struct start_rect r = thumb(m);
		bool over = m->hover.kind == START_SCROLLBAR;
		if (t->start_menu.thumb_round) {
			struct theme_colour c = t->start_menu.thumb.look.background;
			c.a = over ? c.a * 1.5 : c.a;
			double half = r.w / 2.0;
			cairo_new_sub_path(cr);
			cairo_arc(cr, r.x + half, r.y + half, half, G_PI, 0);
			cairo_arc(cr, r.x + half, r.y + r.h - half, half, 0, G_PI);
			cairo_close_path(cr);
			draw_colour(cr, &c);
			cairo_fill(cr);
		} else {
			draw_state(cr, m, over ? &t->start_menu.thumb_hover :
				&t->start_menu.thumb, r);
		}
	}

	if (m->footer.h) {
		draw_box(cr, m, &t->start_menu.separator, m->separator);
		draw_box(cr, m, &t->start_menu.footer.look, m->footer);
		for (int i = 0; i < m->nbuttons; i++) {
			const struct theme_bar_item *look = hovered(m, START_BUTTON, i) ||
				(m->focus == START_BUTTON && m->button == i) ?
				&t->start_menu.button_hover : &t->start_menu.button;
			draw_state(cr, m, look, m->button_at[i]);
			struct start_rect r = inside(m->button_at[i],
				&m->button_padding);
			size = t->start_menu.button_icon_size;
			icon = button_icon(m, i, size * scale, &tint);
			if (icon && r.w >= size) {
				icon_beside(cr, icon, size, tint, &look->text, &r);
			}
			if (m->button_labels) {
				draw_text(cr, font, m->buttons[i].label, &look->text, r,
					!icon);
			}
		}
	}
	if (m->asking) {
		paint_ask(m, cr);
	}
}
