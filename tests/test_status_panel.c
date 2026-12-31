// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <string.h>
#include "../bar/status_panel.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static struct theme *t;

static void fill(struct status_panel *p, bool input) {
	status_panel_clear(p);
	status_panel_add(p, STATUS_ROW_TITLE, 0, "Title", "On");
	status_panel_add(p, STATUS_ROW_SLIDER, 1, "", "")->value = 40;
	status_panel_add(p, STATUS_ROW_GAP, 0, "", "");
	status_panel_add(p, STATUS_ROW_HEADING, 0, "Heading", "");
	status_panel_add(p, STATUS_ROW_ITEM, 7, "One", "")->current = true;
	status_panel_add(p, STATUS_ROW_ITEM, 8, "Two", "Saved");
	if (input) {
		status_panel_add(p, STATUS_ROW_INPUT, 9, "Password", "");
	}
	status_panel_add(p, STATUS_ROW_NOTE, 0, "A note that is far too long for "
		"one line of the panel, so it takes some more of them.", "");
	status_panel_layout(p, t);
}

static double middle(const struct status_panel *p, int row) {
	return p->rows[row].y + p->rows[row].h / 2.0;
}

static void draw(const struct status_panel *p) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		p->width, p->height);
	cairo_t *cr = cairo_create(s);
	status_panel_paint(p, cr, 1);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

static void test_pointer(void) {
	struct status_panel p = {0};
	status_panel_open(&p);
	fill(&p, false);
	for (int i = 1; i < p.nrows; i++) {
		CHECK(p.rows[i].y >= p.rows[i - 1].y + p.rows[i - 1].h);
	}
	CHECK(p.rows[6].h > 2 * p.rows[3].h);   /* the note, wrapped */
	CHECK(p.rows[p.nrows - 1].y + p.rows[p.nrows - 1].h < p.height);
	double x = p.width / 2.0;
	struct status_event e = status_panel_motion(&p, x, middle(&p, 5));
	CHECK(e.what == STATUS_DRAW && p.hover.row == 5);
	draw(&p);
	CHECK(status_panel_motion(&p, x, middle(&p, 5)).what == STATUS_SAME);
	e = status_panel_press(&p, x, middle(&p, 5));
	CHECK(e.what == STATUS_CHOSEN && e.id == 8);
	CHECK(status_panel_press(&p, x, middle(&p, 0)).what == STATUS_SAME);
	CHECK(status_panel_press(&p, x, middle(&p, 3)).what == STATUS_SAME);
	/* The slider: held, it follows past its ends and off its row. */
	e = status_panel_press(&p, x, middle(&p, 1));
	CHECK(e.what == STATUS_SLID && e.id == 1 && e.value > 35 && e.value < 65);
	draw(&p);
	e = status_panel_motion(&p, 5000, middle(&p, 5));
	CHECK(e.what == STATUS_SLID && e.value == 100);
	CHECK(status_panel_motion(&p, 6000, 0).what == STATUS_SAME);
	e = status_panel_motion(&p, -5000, 0);
	CHECK(e.what == STATUS_SLID && e.value == 0);
	draw(&p);
	status_panel_release(&p);
	CHECK(status_panel_motion(&p, 5000, 0).what != STATUS_SLID);
	e = status_panel_press(&p, t->status_panel.padding.left + 3,
		middle(&p, 1));
	CHECK(e.what == STATUS_BUTTON && e.id == 1);
	draw(&p);
	CHECK(status_panel_leave(&p).what == STATUS_DRAW);
	CHECK(status_panel_leave(&p).what == STATUS_SAME);
	/* The wheel: up is more, and small moves add up. */
	fill(&p, false);
	CHECK(status_panel_wheel(&p, -5).what == STATUS_SAME);
	e = status_panel_wheel(&p, -5);
	CHECK(e.what == STATUS_SLID && e.value == 45);
	e = status_panel_wheel(&p, 200);
	CHECK(e.what == STATUS_SLID && e.value == 0);
	/* Fewer rows than when the pointer came. */
	status_panel_motion(&p, x, middle(&p, 5));
	status_panel_clear(&p);
	status_panel_add(&p, STATUS_ROW_TITLE, 0, "T", "");
	status_panel_layout(&p, t);
	CHECK(p.hover.part == STATUS_PART_NONE);
	CHECK(status_panel_wheel(&p, 50).what == STATUS_SAME);
}

static void test_keys(void) {
	struct status_panel p = {0};
	status_panel_open(&p);
	fill(&p, false);
	CHECK(status_panel_key(&p, STATUS_KEY_ENTER).what == STATUS_SAME);
	status_panel_key(&p, STATUS_KEY_DOWN);
	CHECK(p.hover.row == 1);
	CHECK(status_panel_key(&p, STATUS_KEY_ENTER).what == STATUS_BUTTON);
	status_panel_key(&p, STATUS_KEY_DOWN);
	CHECK(p.hover.row == 4);   /* past the gap and the heading */
	struct status_event e = status_panel_key(&p, STATUS_KEY_ENTER);
	CHECK(e.what == STATUS_CHOSEN && e.id == 7);
	status_panel_key(&p, STATUS_KEY_DOWN);
	CHECK(status_panel_key(&p, STATUS_KEY_DOWN).what == STATUS_SAME);
	e = status_panel_key(&p, STATUS_KEY_RIGHT);
	CHECK(e.what == STATUS_SLID && e.value == 45);
	e = status_panel_key(&p, STATUS_KEY_LEFT);
	CHECK(e.what == STATUS_SLID && e.value == 40);
	CHECK(status_panel_type(&p, "m").what == STATUS_BUTTON);
	CHECK(status_panel_type(&p, "x").what == STATUS_SAME);
	CHECK(status_panel_key(&p, STATUS_KEY_ESCAPE).what == STATUS_SAME);
	/* A password: whole letters come and go. */
	fill(&p, true);
	draw(&p);
	CHECK(status_panel_type(&p, "m").what == STATUS_DRAW);
	CHECK(status_panel_type(&p, "\u00e9").what == STATUS_DRAW);
	CHECK(status_panel_type(&p, "\r").what == STATUS_SAME);
	CHECK(strcmp(p.input, "m\u00e9") == 0);
	draw(&p);
	status_panel_key(&p, STATUS_KEY_BACKSPACE);
	CHECK(strcmp(p.input, "m") == 0);
	e = status_panel_key(&p, STATUS_KEY_ENTER);
	CHECK(e.what == STATUS_TYPED && e.id == 9);
	for (int i = 0; i < 300; i++) {
		status_panel_type(&p, "\u00e9");
	}
	CHECK(strlen(p.input) < STATUS_INPUT);
	draw(&p);
	CHECK(status_panel_key(&p, STATUS_KEY_ESCAPE).what == STATUS_CANCELLED);
	status_panel_open(&p);
	CHECK(p.input[0] == '\0' && p.nrows == 0);
	/* No more rows than fit. */
	int n = 0;
	while (status_panel_add(&p, STATUS_ROW_ITEM, n, "x", "")) {
		n++;
	}
	CHECK(n == STATUS_ROWS);
}

static void test_player(void) {
	struct status_panel p = {0};
	status_panel_open(&p);
	status_panel_add(&p, STATUS_ROW_SLIDER, 1, "", "")->value = 40;
	struct status_row *r = status_panel_add(&p, STATUS_ROW_PLAYER, 5,
		"A song with a name far too long for one line of the panel", "");
	r->value = 6;   /* there is none before it */
	r->playing = true;
	status_panel_layout(&p, t);
	draw(&p);
	double y = middle(&p, 1), left = t->status_panel.padding.left + 3;
	double step = p.button_w + t->status_panel.spacing;
	CHECK(status_panel_press(&p, left, y).what == STATUS_SAME);
	struct status_event e = status_panel_press(&p, left + step, y);
	CHECK(e.what == STATUS_BUTTON && e.id == 5 && e.value == 1);
	draw(&p);
	e = status_panel_motion(&p, left + 2 * step, y);
	CHECK(e.what == STATUS_DRAW && p.hover.button == 2);
	draw(&p);
	CHECK(status_panel_press(&p, p.width / 2.0 + 20, y).what == STATUS_SAME);
	/* The keys: down to play, across, and not to one that doesn't work. */
	status_panel_leave(&p);
	status_panel_key(&p, STATUS_KEY_DOWN);
	status_panel_key(&p, STATUS_KEY_DOWN);
	CHECK(p.hover.row == 1 && p.hover.button == 1);
	CHECK(status_panel_key(&p, STATUS_KEY_LEFT).what == STATUS_SAME);
	CHECK(status_panel_key(&p, STATUS_KEY_RIGHT).what == STATUS_DRAW);
	e = status_panel_key(&p, STATUS_KEY_ENTER);
	CHECK(e.what == STATUS_BUTTON && e.id == 5 && e.value == 2);
	e = status_panel_type(&p, " ");
	CHECK(e.what == STATUS_BUTTON && e.id == 5 && e.value == 1);
	CHECK(status_panel_type(&p, "m").id == 1);
	/* Off the player, left and right are the slider's again. */
	status_panel_key(&p, STATUS_KEY_UP);
	CHECK(status_panel_key(&p, STATUS_KEY_RIGHT).what == STATUS_SLID);
	/* The player went, and a line took its place under the pointer. */
	status_panel_motion(&p, left + step, y);
	status_panel_clear(&p);
	status_panel_add(&p, STATUS_ROW_SLIDER, 1, "", "");
	status_panel_add(&p, STATUS_ROW_ITEM, 7, "One", "");
	status_panel_layout(&p, t);
	CHECK(status_panel_key(&p, STATUS_KEY_ENTER).what == STATUS_SAME);
}

int main(void) {
	t = theme_builtin();
	test_player();
	test_pointer();
	test_keys();
	theme_destroy(t);
	return failures ? 1 : 0;
}
