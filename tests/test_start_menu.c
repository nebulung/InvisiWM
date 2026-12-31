// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the start menu's model: categories, search, keys, pins, and
 * that every part drawn can be hit. Needs no display. */
#define _GNU_SOURCE
#include "../bar/start_menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void add_app(struct start_menu *m, const char *name,
		const char *generic, enum app_category category) {
	m->apps.apps = realloc(m->apps.apps,
		(m->apps.len + 1) * sizeof(*m->apps.apps));
	struct app *app = &m->apps.apps[m->apps.len++];
	*app = (struct app){.id = strdup(name), .file = strdup("x"),
		.name = strdup(name), .exec = strdup("run"), .category = category,
		.generic = generic ? strdup(generic) : NULL};
}

static void fill(struct start_menu *m) {
	*m = (struct start_menu){0};
	add_app(m, "Calculator", NULL, APP_ACCESSORIES);
	add_app(m, "Firefox", "Web Browser", APP_INTERNET);
	add_app(m, "Mail Fire", NULL, APP_INTERNET);
	add_app(m, "\xc3\x84rger", NULL, APP_GAMES);
	for (int i = 0; i < 40; i++) {
		char name[32];
		snprintf(name, sizeof(name), "Tool %02d", i);
		add_app(m, name, NULL, APP_SYSTEM);
	}
	m->buttons[0].label = strdup("Lock");
	m->buttons[0].actions = strdup("Exec lock");
	m->buttons[1].label = strdup("Log out");
	m->buttons[1].actions = strdup("Exit");
	m->nbuttons = 2;
}

static bool is(const struct start_menu *m, int shown, const char *name) {
	const struct app *app = start_menu_app(m, shown);
	return app && strcmp(app->name, name) == 0;
}

static void test_lists(struct theme *t) {
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	/* Nothing pinned: it opens on All. */
	CHECK(m.ncategories == 6 && m.categories[m.category] == START_ALL);
	CHECK(m.nshown == 44);
	start_menu_layout(&m, t, 480, 480);
	start_menu_choose_category(&m, 2);
	CHECK(m.categories[2] == APP_INTERNET && m.nshown == 2);
	CHECK(start_menu_toggle_pin(&m, start_menu_app(&m, 1)));
	CHECK(m.npinned == 1 && start_menu_is_pinned(&m, start_menu_app(&m, 1)));
	start_menu_open(&m);
	CHECK(m.category == 0 && m.nshown == 1 && is(&m, 0, "Mail Fire"));
	CHECK(start_menu_toggle_pin(&m, start_menu_app(&m, 0)));
	CHECK(m.npinned == 0 && m.nshown == 0 && m.selected == 0);
	CHECK(start_menu_chosen(&m).kind == START_NONE);
	/* A pin whose app has gone is kept, and not shown. */
	m.pinned[m.npinned++] = strdup("gone.desktop");
	start_menu_open(&m);
	CHECK(m.categories[m.category] == START_ALL && m.npinned == 1);
	start_menu_finish(&m);
	start_menu_open(&m);
	CHECK(m.nshown == 0);
	start_menu_finish(&m);
}

static void test_search(struct theme *t) {
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	start_menu_layout(&m, t, 480, 480);
	start_menu_type(&m, " ");
	CHECK(m.query[0] == '\0');
	start_menu_type(&m, "F");
	start_menu_type(&m, "ire");
	CHECK(m.nshown == 2 && is(&m, 0, "Firefox") && is(&m, 1, "Mail Fire"));
	start_menu_type(&m, " mail");
	CHECK(m.nshown == 1 && is(&m, 0, "Mail Fire"));
	start_menu_key(&m, START_KEY_CLEAR);
	CHECK(m.nshown == 44);
	start_menu_type(&m, "browser");
	CHECK(m.nshown == 1 && is(&m, 0, "Firefox"));
	start_menu_key(&m, START_KEY_CLEAR);
	start_menu_type(&m, "\xc3\xa4");
	CHECK(m.nshown == 1);
	start_menu_key(&m, START_KEY_BACKSPACE);  /* a whole character */
	CHECK(m.query[0] == '\0' && m.nshown == 44);
	start_menu_key(&m, START_KEY_BACKSPACE);
	start_menu_type(&m, "\xff");
	start_menu_type(&m, "\x1b");
	CHECK(m.query[0] == '\0');
	start_menu_type(&m, "zzz");
	CHECK(m.nshown == 0 && start_menu_chosen(&m).kind == START_NONE);
	start_menu_key(&m, START_KEY_DOWN);
	start_menu_key(&m, START_KEY_END);
	CHECK(m.selected == 0);
	for (int i = 0; i < 300; i++) {
		start_menu_type(&m, "z");
	}
	CHECK(strlen(m.query) == sizeof(m.query) - 1);
	start_menu_finish(&m);
}

static void test_keys(struct theme *t, int columns) {
	t->start_menu.columns = columns;
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	start_menu_layout(&m, t, 480, 480);
	start_menu_key(&m, START_KEY_UP);
	CHECK(m.selected == 0 && m.scroll == 0);
	start_menu_key(&m, START_KEY_DOWN);
	CHECK(m.selected == columns);
	start_menu_key(&m, START_KEY_END);
	CHECK(m.selected == 43 && m.scroll > 0);
	start_menu_key(&m, START_KEY_DOWN);
	start_menu_key(&m, START_KEY_PAGE_DOWN);
	CHECK(m.selected == 43);
	start_menu_key(&m, START_KEY_HOME);
	CHECK(m.selected == 0 && m.scroll == 0);
	start_menu_key(&m, START_KEY_RIGHT);
	CHECK(m.selected == (columns > 1));
	start_menu_key(&m, START_KEY_HOME);
	start_menu_key(&m, START_KEY_LEFT);
	CHECK(m.focus == START_CATEGORY);
	CHECK(start_menu_chosen(&m).kind == START_NONE);
	start_menu_key(&m, START_KEY_DOWN);
	CHECK(m.category == 2 && m.nshown == 2);
	start_menu_key(&m, START_KEY_RIGHT);
	CHECK(m.focus == START_APP);
	start_menu_key(&m, START_KEY_TAB);
	CHECK(m.focus == START_BUTTON);
	start_menu_key(&m, START_KEY_RIGHT);
	start_menu_key(&m, START_KEY_RIGHT);
	struct start_hit c = start_menu_chosen(&m);
	CHECK(c.kind == START_BUTTON && c.index == 1);
	start_menu_key(&m, START_KEY_BACK_TAB);
	CHECK(m.focus == START_APP);
	start_menu_finish(&m);
	t->start_menu.columns = 1;
}

/* Every app, category and button can be hit, the scroll bar reaches both
 * ends, and nothing outside is anything. */
static void test_hits(struct theme *t, int columns, int w, int h) {
	t->start_menu.columns = columns;
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	start_menu_layout(&m, t, w, h);
	bool seen[44] = {0}, buttons[2] = {0}, categories[6] = {0};
	for (int pass = 0; pass < 200; pass++) {
		for (int y = -5; y < h + 5; y += 3) {
			for (int x = -5; x < w + 5; x += 7) {
				struct start_hit hit = start_menu_hit(&m, x, y);
				if (hit.kind == START_APP) {
					CHECK(hit.index >= 0 && hit.index < 44);
					seen[hit.index] = true;
				} else if (hit.kind == START_BUTTON) {
					buttons[hit.index] = true;
				} else if (hit.kind == START_CATEGORY) {
					CHECK(hit.index >= 0 && hit.index < 6);
					categories[hit.index] = true;
				}
				CHECK(hit.kind == START_NONE ||
					(x >= 0 && y >= 0 && x < w && y < h));
			}
		}
		int was = m.scroll, cats = m.categories_scroll;
		start_menu_wheel(&m, m.apps_in.x + 1, m.apps_in.y + 1, 40);
		start_menu_wheel(&m, m.categories_in.x + 1, m.categories_in.y + 1,
			20);
		if (was == m.scroll && cats == m.categories_scroll) {
			break;
		}
	}
	for (int i = 0; i < 44; i++) {
		CHECK(seen[i]);
	}
	for (int i = 0; i < 6; i++) {
		CHECK(categories[i]);
	}
	CHECK(buttons[0] && buttons[1]);
	int bottom = m.scroll;
	start_menu_drag(&m, -100);
	CHECK(m.scroll == 0);
	start_menu_drag(&m, 10000);
	CHECK(m.scroll == bottom);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		w * 2, h * 2);
	cairo_t *cr = cairo_create(s);
	cairo_scale(cr, 2, 2);
	start_menu_paint(&m, cr, 2);
	start_menu_type(&m, "none such");
	start_menu_layout(&m, t, w, h);
	start_menu_paint(&m, cr, 2);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	start_menu_finish(&m);
	t->start_menu.columns = 1;
}

/* Too small for its parts: nothing divides by zero or draws backwards. */
static void test_tiny(struct theme *t) {
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 200,
		200);
	cairo_t *cr = cairo_create(s);
	for (int size = 1; size < 160; size += 6) {
		start_menu_layout(&m, t, size, size);
		for (int k = START_KEY_UP; k <= START_KEY_CLEAR; k++) {
			start_menu_key(&m, k);
		}
		start_menu_drag(&m, 5);
		start_menu_hit(&m, size / 2, size / 2);
		start_menu_paint(&m, cr, 1);
	}
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	start_menu_finish(&m);
}

static cairo_surface_t *any_icon(void *data, const char *const *names,
		int px, bool *tint) {
	(void)names;
	(void)px;
	*tint = true;
	return data;
}

/* The buttons, as room gets short: less padding, then only icons; never past
 * the menu's edge. And no row of apps is cut in two. */
static void test_buttons(struct theme *t) {
	struct start_menu m;
	fill(&m);
	start_menu_open(&m);
	CHECK(m.nbuttons > 0);
	for (int i = 0; i < m.nbuttons; i++) {
		free(m.buttons[i].icon);
		m.buttons[i].icon = strdup("x");
	}
	m.icon_data = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 16);
	m.named_icon = any_icon;
	int pad = t->start_menu.button.padding.left, before = pad;
	bool labels = true, less = false;
	for (int w = 900; w >= 200; w--) {
		start_menu_layout(&m, t, w, 300);
		const struct start_rect *last = &m.button_at[m.nbuttons - 1];
		CHECK(last->x + last->w <= m.footer.x + m.footer.w);
		CHECK(labels || !m.button_labels);
		labels = m.button_labels;
		if (labels) {
			CHECK(m.button_padding.left <= before);
			before = m.button_padding.left;
			less = less || before < pad;
		}
		CHECK(m.apps_in.h % m.cell_h == 0 || m.bar.h == 0);
	}
	CHECK(less && before >= 6);
	cairo_surface_destroy(m.icon_data);
	start_menu_finish(&m);
}

static bool shortcut;
static bool is_shortcut(void *data, const struct app *app) {
	return shortcut;
}

/* A right click on an app, or the Menu key, asks what to do with it. */
static void test_ask(struct theme *t, int w, int h) {
	struct start_menu m;
	fill(&m);
	m.is_shortcut = is_shortcut;
	start_menu_open(&m);
	start_menu_ask(&m, 0, 5, 5);
	CHECK(!m.asking);  /* not laid out yet */
	start_menu_layout(&m, t, w, h);
	start_menu_ask(&m, 44, 5, 5);
	CHECK(!m.asking);  /* no such app */
	start_menu_ask(&m, 1, w - 3, h - 3);
	struct start_rect b = m.ask_box;
	CHECK(m.asking && m.selected == 1 && b.x + b.w <= w && b.y + b.h <= h);
	/* Only its lines can be hit, each of them. */
	int seen = 0;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x += 5) {
			struct start_hit hit = start_menu_hit(&m, x, y);
			CHECK(hit.kind == START_NONE || (hit.kind == START_CHOICE &&
				hit.index >= 0 && hit.index < START_CHOICES));
			seen |= hit.kind == START_CHOICE ? 1 << hit.index : 0;
		}
	}
	CHECK(seen == 7);
	CHECK(start_menu_set_hover(&m, (struct start_hit){START_CHOICE, 2}));
	CHECK(start_menu_chosen(&m).kind == START_CHOICE &&
		start_menu_chosen(&m).index == START_SHORTCUT);
	start_menu_key(&m, START_KEY_DOWN);
	CHECK(m.asking && m.answer == START_OPEN);
	start_menu_key(&m, START_KEY_UP);
	CHECK(m.asking && m.answer == START_SHORTCUT);
	shortcut = true;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *cr = cairo_create(s);
	start_menu_paint(&m, cr, 1);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	/* Esc puts it away and leaves the search; typing does too. */
	start_menu_key(&m, START_KEY_CLEAR);
	CHECK(!m.asking && start_menu_chosen(&m).kind == START_APP);
	start_menu_type(&m, "fire");
	start_menu_ask(&m, 1, -1, 0);
	CHECK(m.asking);
	start_menu_key(&m, START_KEY_CLEAR);
	CHECK(!m.asking && strcmp(m.query, "fire") == 0);
	start_menu_ask(&m, 1, -1, 0);
	start_menu_type(&m, "f");
	CHECK(!m.asking);
	/* With no bar to put it on, that isn't offered. */
	m.is_shortcut = NULL;
	start_menu_key(&m, START_KEY_CLEAR);
	start_menu_ask(&m, 0, 5, 5);
	start_menu_key(&m, START_KEY_UP);
	CHECK(m.answer == START_PIN);
	start_menu_finish(&m);
}

int main(void) {
	struct theme *t = theme_builtin();
	test_lists(t);
	test_search(t);
	test_keys(t, 1);
	test_keys(t, 4);
	test_hits(t, 1, 480, 480);
	test_hits(t, 3, 400, 300);
	test_ask(t, 480, 480);
	test_ask(t, 300, 200);
	test_buttons(t);
	test_tiny(t);
	theme_destroy(t);
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	printf("start menu: all passed\n");
	return 0;
}
