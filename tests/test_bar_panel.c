// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <string.h>
#include "../bar/bar_panel.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static struct theme *t;

static struct bar_panel open_with(const char *text) {
	struct bar_items items;
	struct bar_panel p;
	char bad[80];
	CHECK(bar_items_parse(&items, text, bad, sizeof(bad)));
	bar_panel_open(&p, &items, BUTTONS_TEXT, false, PLACE_TOP_RIGHT);
	bar_panel_layout(&p, t);
	return p;
}

static bool holds(const struct bar_panel *p, const char *want) {
	char text[256];
	bar_items_print(&p->items, text, sizeof(text));
	if (strcmp(text, want) != 0) {
		printf("got \"%s\", want \"%s\"\n", text, want);
	}
	return strcmp(text, want) == 0;
}

/* The middle of the first place with this kind and index. */
static bool find(const struct bar_panel *p, enum panel_kind kind, int index,
		int *x, int *y) {
	for (*y = 0; *y < p->height; ++*y) {
		for (*x = 0; *x < p->width; ++*x) {
			struct panel_hit h = bar_panel_hit(p, *x, *y);
			if (h.kind == kind && h.index == index) {
				*x += 2;
				*y += 2;
				return true;
			}
		}
	}
	return false;
}

static enum panel_result press(struct bar_panel *p, enum panel_kind kind,
		int index) {
	int x, y;
	if (!find(p, kind, index, &x, &y)) {
		return PANEL_SAME;
	}
	enum panel_result r = bar_panel_press(p, x, y);
	bar_panel_release(p);
	bar_panel_layout(p, t);
	return r;
}

static void test_parse(void) {
	struct bar_items items;
	char bad[80] = "";
	CHECK(bar_items_parse(&items, "", bad, sizeof(bad)) && items.n == 0);
	CHECK(bar_items_parse(&items, " start,CLOCK\tSpacer Spacer ", bad,
		sizeof(bad)) && items.n == 4 && items.kind[1] == ITEM_CLOCK);
	CHECK(!bar_items_parse(&items, "Start Clocks Cloc Tasks", bad,
		sizeof(bad)));
	CHECK(items.n == 2 && strcmp(bad, "Clocks") == 0);
	/* The tray's old parts and full name are the one tray. */
	CHECK(bar_items_parse(&items, "Tray Network Volume Battery Clock", bad,
		sizeof(bad)) && items.n == 2 && items.kind[0] == ITEM_TRAY &&
		items.kind[1] == ITEM_CLOCK);
	CHECK(bar_items_parse(&items, "volume systemtray", bad, sizeof(bad)) &&
		items.n == 1 && items.kind[0] == ITEM_TRAY);
	char many[400] = "";
	for (int i = 0; i < 40; i++) {
		strcat(many, "Spacer ");
	}
	CHECK(!bar_items_parse(&items, many, bad, sizeof(bad)) &&
		items.n == BAR_MAX_ITEMS);
	char text[8];
	bar_items_print(&items, text, sizeof(text)); /* cut, not past the end */
	CHECK(strlen(text) == 7);
	/* A first shortcut puts them on, after the start button. */
	char out[256];
	CHECK(bar_items_parse(&items, "Workspaces Start Clock", bad, sizeof(bad)));
	CHECK(bar_items_add_shortcuts(&items) && !bar_items_add_shortcuts(&items));
	bar_items_print(&items, out, sizeof(out));
	CHECK(strcmp(out, "Workspaces Start Shortcuts Clock") == 0);
	items.n = 0;
	CHECK(bar_items_add_shortcuts(&items) && items.n == 1);
	bar_items_parse(&items, many, bad, sizeof(bad));
	CHECK(items.n == BAR_MAX_ITEMS && !bar_items_add_shortcuts(&items) &&
		items.n == BAR_MAX_ITEMS);
}

static void test_pointer(void) {
	struct bar_panel p = open_with("Start Workspaces Tasks Clock");
	CHECK(press(&p, PANEL_LATER, 0) == PANEL_CHANGED &&
		holds(&p, "Workspaces Start Tasks Clock"));
	CHECK(press(&p, PANEL_EARLIER, 0) == PANEL_SAME);
	CHECK(press(&p, PANEL_LATER, 3) == PANEL_SAME);
	CHECK(press(&p, PANEL_REMOVE, 1) == PANEL_CHANGED &&
		holds(&p, "Workspaces Tasks Clock"));
	CHECK(press(&p, PANEL_ADD, ITEM_CLOCK) == PANEL_SAME); /* it is on */
	int before = p.height;
	CHECK(press(&p, PANEL_ADD, ITEM_SPACER) == PANEL_CHANGED);
	CHECK(press(&p, PANEL_ADD, ITEM_SPACER) == PANEL_CHANGED &&
		holds(&p, "Workspaces Tasks Clock Spacer Spacer"));
	CHECK(p.height > before);
	CHECK(press(&p, PANEL_ADD, ITEM_START) == PANEL_CHANGED);
	CHECK(press(&p, PANEL_DEFAULT, 0) == PANEL_RESET);
	CHECK(press(&p, PANEL_POSITION, 0) == PANEL_CHANGED && p.top);
	CHECK(press(&p, PANEL_POSITION, 0) == PANEL_CHANGED && !p.top);
	/* Round through what the window buttons can show. */
	CHECK(press(&p, PANEL_BUTTONS, 0) == PANEL_CHANGED &&
		p.buttons == BUTTONS_ICONS && !p.top);
	CHECK(press(&p, PANEL_BUTTONS, 0) == PANEL_CHANGED &&
		p.buttons == BUTTONS_BOTH);
	CHECK(press(&p, PANEL_BUTTONS, 0) == PANEL_CHANGED &&
		p.buttons == BUTTONS_TEXT);
	/* And through where notifications pop up. */
	for (int i = 1; i <= PLACE_KINDS; i++) {
		CHECK(press(&p, PANEL_NOTICES, 0) == PANEL_CHANGED &&
			p.place == (enum notice_place)(i % PLACE_KINDS));
	}
	/* Dragged past both ends. */
	p = open_with("Start Workspaces Tasks Clock");
	int x = 0, y = 0;
	CHECK(find(&p, PANEL_ITEM, 3, &x, &y));
	CHECK(bar_panel_press(&p, x, y) == PANEL_DRAW);
	CHECK(bar_panel_motion(&p, x, y + 1) == PANEL_SAME);
	CHECK(bar_panel_motion(&p, x, y - p.line_h) == PANEL_CHANGED &&
		holds(&p, "Start Workspaces Clock Tasks"));
	CHECK(bar_panel_motion(&p, x, -500) == PANEL_CHANGED &&
		holds(&p, "Clock Start Workspaces Tasks"));
	CHECK(bar_panel_motion(&p, x, 5000) == PANEL_CHANGED &&
		holds(&p, "Start Workspaces Tasks Clock"));
	bar_panel_release(&p);
	CHECK(bar_panel_motion(&p, x, y) != PANEL_CHANGED);
	CHECK(bar_panel_leave(&p) == PANEL_DRAW);
}

static void test_keys(void) {
	struct bar_panel p = open_with("Start Clock");
	CHECK(bar_panel_key(&p, PANEL_KEY_LATER) == PANEL_CHANGED &&
		holds(&p, "Clock Start") && p.selected == 1);
	CHECK(bar_panel_key(&p, PANEL_KEY_LATER) == PANEL_SAME);
	bar_panel_key(&p, PANEL_KEY_DOWN);
	CHECK(bar_panel_key(&p, PANEL_KEY_ENTER) == PANEL_CHANGED &&
		holds(&p, "Clock Start Workspaces"));
	CHECK(bar_panel_key(&p, PANEL_KEY_DELETE) == PANEL_CHANGED);
	p.selected = 0;
	bar_panel_key(&p, PANEL_KEY_UP); /* round to the last line */
	CHECK(bar_panel_key(&p, PANEL_KEY_ENTER) == PANEL_RESET);
	bar_panel_key(&p, PANEL_KEY_UP); /* where notifications pop up */
	CHECK(bar_panel_key(&p, PANEL_KEY_ENTER) == PANEL_CHANGED &&
		p.place == PLACE_TOP);
	CHECK(bar_panel_key(&p, PANEL_KEY_EARLIER) == PANEL_CHANGED &&
		p.place == PLACE_TOP_RIGHT);
	bar_panel_key(&p, PANEL_KEY_UP); /* the position */
	CHECK(bar_panel_key(&p, PANEL_KEY_ENTER) == PANEL_CHANGED && p.top);
	CHECK(bar_panel_key(&p, PANEL_KEY_LATER) == PANEL_CHANGED && !p.top);
	CHECK(bar_panel_key(&p, PANEL_KEY_DELETE) == PANEL_SAME);
	bar_panel_key(&p, PANEL_KEY_UP); /* the window buttons */
	CHECK(bar_panel_key(&p, PANEL_KEY_EARLIER) == PANEL_CHANGED &&
		p.buttons == BUTTONS_BOTH);
	CHECK(bar_panel_key(&p, PANEL_KEY_LATER) == PANEL_CHANGED &&
		p.buttons == BUTTONS_TEXT);
	CHECK(bar_panel_key(&p, PANEL_KEY_ENTER) == PANEL_CHANGED &&
		p.buttons == BUTTONS_ICONS && !p.top);
	/* Everything off, and more keys than there are lines. */
	p.selected = 0;
	for (int i = 0; i < 5; i++) {
		bar_panel_key(&p, PANEL_KEY_DELETE);
	}
	CHECK(p.items.n == 0 && p.selected >= 0);
	/* Full. */
	for (int i = 0; i < 100; i++) {
		p.selected = p.items.n; /* the first to add, or Default */
		bar_panel_key(&p, PANEL_KEY_ENTER);
	}
	CHECK(p.items.n <= BAR_MAX_ITEMS);
	for (int i = 0; i < 200; i++) {
		bar_panel_key(&p, (enum panel_key)(i % 6));
		bar_panel_layout(&p, t);
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			p.width, p.height);
		cairo_t *cr = cairo_create(s);
		bar_panel_paint(&p, cr);
		cairo_destroy(cr);
		cairo_surface_destroy(s);
	}
}

int main(void) {
	t = theme_builtin();
	test_parse();
	test_pointer();
	test_keys();
	theme_destroy(t);
	printf("%s\n", failures ? "FAILED" : "ok");
	return failures != 0;
}
