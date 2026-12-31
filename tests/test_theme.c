// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the theme loader: the example theme, missing and broken
 * pictures, and broken theme.conf files. Argument: the Smoke folder. */
#define _POSIX_C_SOURCE 200809L
#include "../src/theme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
static int warnings;
static char last_warning[512];

static void count_warn(void *data, const char *name, int line, const char *msg) {
	warnings++;
	snprintf(last_warning, sizeof(last_warning), "%d: %s", line, msg);
	if (getenv("VERBOSE")) {
		fprintf(stderr, "  (warning) %s:%d: %s\n", name, line, msg);
	}
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static const char *smoke;
static char tmp[256];

static void copy_file(const char *from, const char *to) {
	FILE *in = fopen(from, "rb"), *out = fopen(to, "wb");
	char buf[8192];
	size_t n;
	while (in && out && (n = fread(buf, 1, sizeof(buf), in)) > 0) {
		fwrite(buf, 1, n, out);
	}
	if (in) {
		fclose(in);
	}
	if (out) {
		fclose(out);
	}
}

static const char *const files[] = {"theme.conf", "frame-focused.png",
	"frame-unfocused.png", "close-normal.png", "close-unfocused.png",
	"close-hover.png", "close-pressed.png", NULL};

/* A fresh copy of Smoke in tmp. */
static void fresh_copy(void) {
	for (int i = 0; files[i]; i++) {
		char from[512], to[512];
		snprintf(from, sizeof(from), "%s/%s", smoke, files[i]);
		snprintf(to, sizeof(to), "%s/%s", tmp, files[i]);
		copy_file(from, to);
	}
}

static struct theme *load(const char *dir) {
	warnings = 0;
	last_warning[0] = 0;
	return theme_load_dir(dir, count_warn, NULL);
}

static void test_smoke(void) {
	struct theme *t = load(smoke);
	CHECK(warnings == 0);
	CHECK(strcmp(t->name, "Smoke") == 0);
	CHECK(t->image_scale == 2);
	CHECK(t->border.left == 20 && t->border.top == 42 &&
		t->border.right == 20 && t->border.bottom == 24);
	CHECK(t->frame.slice.left == 32 && t->frame.slice.bottom == 36);
	CHECK(t->frame.focused && t->frame.unfocused &&
		t->frame.focused != t->frame.unfocused);
	CHECK(t->min_width == 160 && t->min_height == 60);
	CHECK(t->click_through == 45);
	CHECK(t->titlebar.left == 20 && t->titlebar.right == 20 &&
		t->titlebar.top == 14 && t->titlebar.height == 28);
	CHECK(!t->titlebar.fit_title && !t->titlebar.picture.focused);
	CHECK(t->title.left == 48 && t->title.right == 32 &&
		t->title.middle == 28 && t->title.align == THEME_ALIGN_LEFT);
	CHECK(strstr(t->title.font, "Noto Sans") != NULL);
	CHECK(t->title.focused.r > 0.92 && t->title.focused.r < 0.93);
	CHECK(t->buttons[THEME_BUTTON_CLOSE].shown && !t->buttons[THEME_BUTTON_CLOSE].from_right && t->buttons[THEME_BUTTON_CLOSE].x == 24 &&
		t->buttons[THEME_BUTTON_CLOSE].y == 20 && t->buttons[THEME_BUTTON_CLOSE].width == 16 && t->buttons[THEME_BUTTON_CLOSE].height == 16);
	for (int i = 0; i < THEME_BUTTON_STATES; i++) {
		CHECK(t->buttons[THEME_BUTTON_CLOSE].image[i] != NULL);
	}
	CHECK(t->resize.sides.top == 14 && t->resize.inside.bottom == 4 &&
		t->resize.corner == 16);
	theme_destroy(t);
}

/* Deleting any one picture must never crash, and must fall back. */
static void test_missing_pictures(void) {
	for (int i = 1; files[i]; i++) {
		fresh_copy();
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", tmp, files[i]);
		unlink(path);
		struct theme *t = load(tmp);
		/* One for the missing file, and one more when it was the one
		 * picture something can't do without. */
		CHECK(warnings == (i == 1 || i == 3 ? 2 : 1));
		CHECK(t->frame.focused && t->frame.unfocused);
		for (int s = 0; s < THEME_BUTTON_STATES; s++) {
			CHECK(!t->buttons[THEME_BUTTON_CLOSE].shown || t->buttons[THEME_BUTTON_CLOSE].image[s]);
		}
		if (i == 1) {
			/* No focused frame: the plain built-in frame and layout. */
			CHECK(t->border.top == 26 && t->buttons[THEME_BUTTON_CLOSE].shown);
		} else {
			CHECK(t->border.top == 42);
		}
		theme_destroy(t);
	}
}

/* A file that isn't a PNG is a warning, not a crash. */
static void test_broken_picture(void) {
	fresh_copy();
	char path[512];
	snprintf(path, sizeof(path), "%s/close-hover.png", tmp);
	FILE *f = fopen(path, "w");
	fputs("not a picture", f);
	fclose(f);
	struct theme *t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->buttons[THEME_BUTTON_CLOSE].image[THEME_BUTTON_HOVER] ==
		t->buttons[THEME_BUTTON_CLOSE].image[THEME_BUTTON_NORMAL]);
	theme_destroy(t);
}

/* A header claiming a huge picture is refused before it is decoded. */
static void test_huge_picture(void) {
	fresh_copy();
	char path[512];
	snprintf(path, sizeof(path), "%s/close-hover.png", tmp);
	static const unsigned char head[] = {0x89, 'P', 'N', 'G', '\r', '\n',
		0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R',
		0, 1, 0x86, 0xa0, 0, 0, 0, 10, 8, 6, 0, 0, 0};  /* 100000x10 */
	FILE *f = fopen(path, "wb");
	fwrite(head, 1, sizeof(head), f);
	fclose(f);
	struct theme *t = load(tmp);
	CHECK(warnings == 1);
	CHECK(strstr(last_warning, "100000x10") != NULL);
	CHECK(t->buttons[THEME_BUTTON_CLOSE].image[THEME_BUTTON_HOVER] ==
		t->buttons[THEME_BUTTON_CLOSE].image[THEME_BUTTON_NORMAL]);
	theme_destroy(t);
}

static void write_conf(const char *text) {
	char path[512];
	snprintf(path, sizeof(path), "%s/theme.conf", tmp);
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
}

static void test_broken_conf(void) {
	fresh_copy();
	write_conf(
		"Theme { Name = \"Broken\" }\n"
		"Frame {\n"
		"    Focused = \"frame-focused.png\"\n"
		"    ImageScale = \"2\"\n"
		"    Border = \"1 2 3\"\n"              /* line 5: too few */
		"    Slice = \"999 999 999 999\"\n"     /* line 6: too big */
		"    Wibble = \"1\"\n"                  /* line 7: unknown */
		"}\n"
		"Title { Align = \"Sideways\"\n"        /* line 9 */
		"        Focused = \"red\" }\n"         /* line 10 */
		"Buttons { Close { Size = \"20 20\" Right = \"5\" Top = \"5\" } }\n"
		"Buttons { Maximize { Size = \"20 20\" } }\n"
		"Resize { Inside = \"0 0 0 0\" Corner = \"0\" }\n"
		"Bar { Image = \"bar.png\" }\n");
	struct theme *t = load(tmp);
	/* Border, Slice, Wibble, Align, Focused color, Maximize, Close's
	 * missing Normal picture, and Bar's Image (it's Picture). */
	CHECK(warnings == 8);
	CHECK(strcmp(t->name, "Broken") == 0);
	CHECK(t->title.align == THEME_ALIGN_LEFT);
	CHECK(t->frame.slice.left == 36); /* cut in half: 72 / 2 */
	CHECK(t->buttons[THEME_BUTTON_CLOSE].shown && t->buttons[THEME_BUTTON_CLOSE].from_right && t->buttons[THEME_BUTTON_CLOSE].x == 5);
	CHECK(t->buttons[THEME_BUTTON_CLOSE].image[THEME_BUTTON_HOVER] != NULL);
	CHECK(t->resize.inside.left == THEME_MIN_GRAB);
	CHECK(t->resize.corner == 2 * THEME_MIN_GRAB);
	theme_destroy(t);

	write_conf("this is { not a theme");
	t = load(tmp);
	CHECK(warnings > 0);
	CHECK(t->border.top == 26);
	theme_destroy(t);
}

/* Format 2 frame keys: Fill and Attention, with their fallbacks. */
static void test_fill_attention(void) {
	fresh_copy();
	write_conf(
		"Theme { Format = \"2\" }\n"
		"Frame {\n"
		"    Focused = \"frame-focused.png\"\n"
		"    Attention = \"frame-unfocused.png\"\n"
		"    Fill = \"Stretch Tile stretch TILE\"\n"
		"}\n"
		"Title { Focused = \"#ffffff\" Attention = \"#ff0000\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 0);
	CHECK(t->frame.attention && t->frame.attention != t->frame.focused);
	CHECK(t->frame.fill[0] == THEME_FILL_STRETCH);
	CHECK(t->frame.fill[1] == THEME_FILL_TILE);
	CHECK(t->frame.fill[2] == THEME_FILL_STRETCH);
	CHECK(t->frame.fill[3] == THEME_FILL_TILE);
	CHECK(t->title.attention.r == 1 && t->title.attention.g == 0);
	theme_destroy(t);

	/* Without them: Attention falls back to Focused, Fill to Stretch. One
	 * word sets all four. A bad Fill warns and is skipped. */
	write_conf(
		"Frame { Focused = \"frame-focused.png\" Fill = \"Tile\" }\n"
		"Titlebar { Focused = \"frame-focused.png\" Fill = \"Tile Wobble\" }\n"
		"Title { Focused = \"#00ff00\" }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->frame.attention == t->frame.focused);
	CHECK(t->titlebar.picture.attention == t->titlebar.picture.focused);
	for (int i = 0; i < 4; i++) {
		CHECK(t->frame.fill[i] == THEME_FILL_TILE);
		CHECK(t->titlebar.picture.fill[i] == THEME_FILL_STRETCH);
	}
	CHECK(t->title.attention.g == 1);
	theme_destroy(t);
}

/* Format 2 shadows: the frame's and the title's, in a variant too. */
static void test_shadows(void) {
	fresh_copy();
	write_conf(
		"Frame { Focused = \"frame-focused.png\" }\n"
		"Shadow { Radius = \"14\" Color = \"#00000099\" Offset = \"0 -4\" }\n"
		"Title { Shadow = \"#ff000080 1 2\" }\n"
		"Variant Maximized { Shadow { Radius = \"0\" } Title { Shadow = \"none\" } }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 0);
	CHECK(t->shadow.radius == 14 && t->shadow.x == 0 && t->shadow.y == -4);
	CHECK(t->shadow.color.a > 0.59 && t->shadow.color.a < 0.61);
	CHECK(t->title.shadow.r == 1 && t->title.shadow_x == 1 &&
		t->title.shadow_y == 2);
	const struct theme *v = theme_pick(t, 1u << THEME_VARIANT_MAXIMIZED);
	CHECK(v != t && v->shadow.radius == 0 && v->title.shadow.a == 0);
	theme_destroy(t);

	/* None by default; bad values warn and are skipped. */
	write_conf(
		"Frame { Focused = \"frame-focused.png\" }\n"
		"Shadow { Radius = \"wide\" Offset = \"1\" Color = \"black\" }\n"
		"Title { Shadow = \"#000000 1\" }\n");
	t = load(tmp);
	CHECK(warnings == 4);
	CHECK(t->shadow.radius == 0 && t->title.shadow.a == 0);
	theme_destroy(t);
}

static void test_popup(void) {
	fresh_copy();
	/* No frame picture: the built-in frame resets the layout, but the
	 * popup keeps what the theme says. */
	write_conf(
		"Popup {\n"
		"    Font = \"Serif 12\"  Text = \"#ff0000\"\n"
		"    Background = \"#00ff0080\"  BorderColor = \"#0000ff\"\n"
		"    BorderWidth = \"3\"  Padding = \"1 2 3 4\"\n"
		"    Picture = \"frame-focused.png\"  Slice = \"10 10 10 10\"\n"
		"    Fill = \"Tile\"  Wobble = \"1\"  Spacing = \"9\"\n"
		"    Item { Padding = \"5 5 5 5\"  IconSize = \"32\" }\n"
		"    Selected { Text = \"#00ff00\"  Picture = \"frame-focused.png\" }\n"
		"    Cell { Size = \"30 20\"  Gap = \"-1\"  Background = \"#ffffff\" }\n"
		"    CurrentCell { BorderWidth = \"2\" }\n"
		"}\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 3); /* no Frame picture, Wobble, and Gap */
	CHECK(strcmp(t->popup.font, "Serif 12") == 0);
	CHECK(t->popup.text.r == 1 && t->popup.text.g == 0);
	CHECK(t->popup.look.background.g == 1 && t->popup.look.background.a < 0.6);
	CHECK(t->popup.look.border_color.b == 1 &&
		t->popup.look.border_width == 3);
	CHECK(t->popup.padding.left == 1 && t->popup.padding.bottom == 4);
	CHECK(t->popup.look.picture && t->popup.look.slice.left == 10);
	CHECK(t->popup.look.fill[0] == THEME_FILL_TILE);
	CHECK(t->popup.spacing == 9 && t->popup.item_padding.top == 5);
	/* Rows' text follows the popup's unless the theme says otherwise. */
	CHECK(t->popup.item.text.r == 1 && t->popup.selected.text.g == 1);
	CHECK(t->popup.selected.look.picture && !t->popup.item.look.picture);
	CHECK(t->popup.cell_width == 30 && t->popup.cell_height == 20);
	CHECK(t->popup.cell_gap == 4 && t->popup.cell.background.b == 1);
	CHECK(t->popup.current_cell.border_width == 2);
	CHECK(t->popup.icon_size == 32);
	/* No Outline: the chosen row is a picture, so the text's color. */
	CHECK(t->outline.border_width == 3 && t->outline.border_color.r == 1 &&
		t->outline.border_color.g == 0 && t->outline.background.a == 0);
	theme_destroy(t);

	fresh_copy();
	write_conf("Popup { Selected { Background = \"#0000ff\" } }\n"
		"Outline { BorderWidth = \"5\"  Radius = \"8\" }\n");
	t = load(tmp);
	CHECK(t->outline.border_width == 5 && t->outline.radius == 8 &&
		t->outline.border_color.b == 1 && t->outline.border_color.r == 0);
	theme_destroy(t);

	t = theme_builtin();
	CHECK(t->popup.font && !t->popup.look.picture &&
		t->popup.look.border_width == 1 && t->popup.cell_width > 0);
	CHECK(t->popup.icon_size == 24 && t->outline.border_width == 3);
	theme_destroy(t);
}

static void test_menu(void) {
	fresh_copy();
	/* No Menu blocks: drawn as the popup, sharing its pictures. */
	write_conf(
		"Popup {\n"
		"    Font = \"Serif 12\"  Background = \"#00ff00\"\n"
		"    Picture = \"frame-focused.png\"\n"
		"    Item { Text = \"#ff0000\"  Padding = \"7 7 7 7\" }\n"
		"    Selected { Picture = \"frame-focused.png\" }\n"
		"}\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(strcmp(t->menu.font, "Serif 12") == 0);
	CHECK(t->menu.look.picture == t->popup.look.picture &&
		t->menu.look.background.g == 1);
	CHECK(t->menu.item.text.r == 1 && t->menu.item_padding.left == 7);
	CHECK(t->menu.selected.look.picture == t->popup.selected.look.picture);
	CHECK(t->menu.underline && t->menu.arrow[0] && t->menu.overlap == 1);
	theme_destroy(t);

	/* Menu blocks of its own. */
	write_conf(
		"Popup { Picture = \"frame-focused.png\" }\n"
		"Menu {\n"
		"    Font = \"Mono 9\"  Background = \"#0000ff\"  Padding = \"2 2 2 2\"\n"
		"    Arrow = \">\"  Overlap = \"4\"  Underline = \"no\"\n"
		"    Item { Text = \"#00ff00\"  Padding = \"1 2 3 4\" }\n"
		"    Selected { Background = \"#ff0000\" }\n"
		"    Title { Font = \"Mono Bold 9\"  Text = \"#ffffff\"  "
		"Padding = \"5 5 5 5\" }\n"
		"    Separator { Height = \"2\"  Padding = \"0 3 0 3\"  "
		"Background = \"#123456\" }\n"
		"}\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(strcmp(t->menu.font, "Mono 9") == 0 &&
		strcmp(t->menu.title_font, "Mono Bold 9") == 0);
	CHECK(!t->menu.look.picture && t->menu.look.background.b == 1);
	CHECK(t->menu.padding.top == 2 && strcmp(t->menu.arrow, ">") == 0);
	CHECK(t->menu.overlap == 4 && !t->menu.underline);
	CHECK(t->menu.item.text.g == 1 && t->menu.item_padding.bottom == 4);
	CHECK(t->menu.selected.look.background.r == 1);
	CHECK(t->menu.title.text.b == 1 && t->menu.title_padding.left == 5);
	/* Nothing changes under the pointer unless the theme asks. */
	CHECK(!t->menu.title_hover.tint && t->menu.title_hover.text.b == 1 &&
		t->menu.title_hover.look.background.a ==
		t->menu.title.look.background.a);
	CHECK(t->menu.separator_height == 2 &&
		t->menu.separator_padding.top == 3 &&
		t->menu.separator.look.background.a == 1);
	theme_destroy(t);

	write_conf("Menu { Underline = \"maybe\"  Overlap = \"-2\"  "
		"Arrow = \"0123456789012345678901234567890123\" }\n");
	t = load(tmp);
	CHECK(warnings == 4);
	CHECK(t->menu.underline && t->menu.overlap == 1 &&
		strlen(t->menu.arrow) < 8);
	theme_destroy(t);

	t = theme_builtin();
	CHECK(t->menu.font && t->menu.title_font && t->menu.arrow &&
		t->menu.separator_height == 2);
	/* Only a gap, wherever there is one. */
	const struct theme_look *seps[] = {&t->menu.separator.look,
		&t->start_menu.separator, &t->calendar.separator, &t->bar.separator};
	for (size_t i = 0; i < 4; i++) {
		CHECK(seps[i]->background.a == 0 && seps[i]->border_width == 0 &&
			seps[i]->bevel == THEME_BEVEL_NONE && !seps[i]->picture);
	}
	CHECK(t->bar.separator_width == 2);
	/* And a small one: Stitch found 10 px too wide. */
	CHECK(t->menu.separator_padding.top + t->menu.separator_height +
		t->menu.separator_padding.bottom == 4 &&
		t->bar.separator_padding.left + t->bar.separator_padding.right == 0);
	theme_destroy(t);

	/* A block that only moves it leaves it empty; a boxed clock has none
	 * beside it, unless the theme asks. */
	write_conf("Menu { Separator { Background = \"#ff0000\" } }\n"
		"StartMenu { Separator { Height = \"4\" } }\n"
		"Bar { Clock { Background = \"#112233\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->menu.separator.look.background.a == 1 &&
		t->calendar.separator.background.a == 1 &&
		t->start_menu.separator.background.a == 0 &&
		t->start_menu.separator.bevel == THEME_BEVEL_NONE &&
		t->start_menu.separator_height == 4 && t->bar.separator_width == 0);
	theme_destroy(t);
	write_conf("Bar { Clock { Background = \"#112233\" }\n"
		"Separator { Padding = \"1 2 3 4\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->bar.separator_width == 2 && t->bar.separator_padding.top == 2 &&
		t->bar.separator.bevel == THEME_BEVEL_NONE);
	theme_destroy(t);

	/* What the start menu borrows from the menus is roomy and round, with no
	 * strip behind its header; what the theme draws is left alone. */
	t = theme_builtin();
	CHECK(t->start_menu.padding.left == 10 && t->start_menu.look.radius == 10 &&
		t->start_menu.header.look.background.a == 0 &&
		t->start_menu.search.look.radius == 6 &&
		t->start_menu.app_selected.look.radius == 6 &&
		t->start_menu.category_selected.look.radius == 6);
	CHECK(t->menu.look.radius == 0 && t->menu.selected.look.radius == 0);
	theme_destroy(t);
	write_conf("Menu { Selected { Background = \"#112233\"  Radius = \"0\" } }\n"
		"StartMenu { Background = \"#112233\"  Padding = \"1 2 3 4\"\n"
		"  Search { Background = \"#000000\"  Padding = \"1 2 3 4\" }\n"
		"  Header { Background = \"#ff0000\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->start_menu.padding.left == 1 && t->start_menu.look.radius == 0 &&
		t->start_menu.search.padding.left == 1 &&
		t->start_menu.search.look.radius == 0 &&
		t->start_menu.header.look.background.a == 1 &&
		t->start_menu.app_selected.look.radius == 0);
	theme_destroy(t);
}

/* Sizes too big to draw are lowered, each with a warning. */
static void test_limits(void) {
	fresh_copy();
	write_conf(
		"Frame { Focused { Background = \"#ff0000\" }\n"
		"        Border = \"100000 5 100000 99999999999\"\n"
		"        MinimumSize = \"100000 40\" }\n"
		"Popup { Padding = \"257 256 0 1\"  BorderWidth = \"5000\"\n"
		"        Font = \"Sans 99999 @wght=200\"\n"
		"        Cell { Size = \"100000 20\"  Gap = \"100000\" } }\n"
		"Menu { Font = \"Sans Bold 201px\"\n"
		"       Title { Font = \"IBM 3270 12\" } }\n"
		"Dialog { Font = \"IBM 3270 Bold\"  Title { Font = \"Mono 200\" } }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 8);
	CHECK(t->border.left == 256 && t->border.top == 5 &&
		t->border.right == 256 && t->border.bottom == 256);
	CHECK(t->min_width == 1000 && t->min_height == 40);
	CHECK(t->popup.padding.left == 256 && t->popup.padding.top == 256 &&
		t->popup.padding.right == 0 && t->popup.look.border_width == 256);
	CHECK(t->popup.cell_width == 256 && t->popup.cell_height == 20 &&
		t->popup.cell_gap == 256);
	CHECK(strcmp(t->popup.font, "Sans 11") == 0 &&
		strcmp(t->menu.font, "Sans 11") == 0);
	CHECK(strcmp(t->menu.title_font, "IBM 3270 12") == 0 &&
		strcmp(t->dialog.font, "IBM 3270 Bold") == 0 &&
		strcmp(t->dialog.title_font, "Mono 200") == 0);
	theme_destroy(t);
}

static void test_dialog(void) {
	fresh_copy();
	/* No Dialog blocks: drawn as the menu, which is drawn as the popup. */
	write_conf(
		"Popup { Picture = \"frame-focused.png\"  Font = \"Serif 12\"\n"
		"        Item { Text = \"#ff0000\" } }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->dialog.look.picture == t->popup.look.picture);
	CHECK(t->dialog.item.text.r == 1 && t->dialog.item.text.g == 0);
	CHECK(strcmp(t->dialog.font, "Serif 12") == 0 &&
		strcmp(t->dialog.title_font, t->menu.title_font) == 0);
	CHECK(t->dialog.width == 480 && t->dialog.input.look.border_width == 1);
	theme_destroy(t);

	write_conf(
		"Dialog {\n"
		"    Font = \"Mono 9\"  Width = \"600\"  Spacing = \"3\"\n"
		"    Background = \"#0000ff\"\n"
		"    Input { Text = \"#00ff00\"  Cursor = \"#ff0000\"  "
		"Padding = \"1 2 3 4\" }\n"
		"    Selected { Picture = \"frame-focused.png\" }\n"
		"}\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(strcmp(t->dialog.font, "Mono 9") == 0 && t->dialog.width == 600 &&
		t->dialog.spacing == 3 && t->dialog.look.background.b == 1);
	CHECK(t->dialog.input.text.g == 1 && t->dialog.cursor.r == 1 &&
		t->dialog.input_padding.bottom == 4);
	CHECK(t->dialog.selected.look.picture != NULL);
	theme_destroy(t);

	write_conf("Dialog { Width = \"20\" }\n");
	t = load(tmp);
	CHECK(warnings == 2 && t->dialog.width == 480);
	theme_destroy(t);

	t = theme_builtin();
	CHECK(t->dialog.font && t->dialog.title_font);
	theme_destroy(t);
}

/* Code-drawn looks: gradients and bevels on any box, and Frame and
 * Titlebar blocks in place of their pictures. */
static void test_texture(void) {
	fresh_copy();
	write_conf(
		"Frame {\n"
		"    Border = \"3 20 3 3\"\n"
		"    Focused { Background = \"#ff0000\"  BackgroundTo = \"#0000ff\"\n"
		"              Gradient = \"Vertical\"  Bevel = \"Raised\" }\n"
		"    Unfocused { Background = \"#00ff00\"  BevelWidth = \"3\" }\n"
		"}\n"
		"Titlebar { Focused { Gradient = \"MirrorVertical\"\n"
		"                     Background = \"#ffffff\" } }\n"
		"Menu { Background = \"#111111\"  Gradient = \"radial\"\n"
		"       Bevel = \"Sunken\"  BevelLight = \"#ff000080\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 0);
	CHECK(t->frame.textured && !t->frame.focused && t->border.top == 20);
	const struct theme_look *f = &t->frame.texture[0];
	CHECK(f->background.r == 1 && f->background_to.b == 1 &&
		f->gradient == THEME_GRADIENT_VERTICAL &&
		f->bevel == THEME_BEVEL_RAISED && f->bevel_width == 1 &&
		f->bevel_light.a == 0.25 && f->border_width == 1);
	/* Unfocused starts from Focused; its Background alone resets the
	 * blend's end. Attention is Focused. */
	const struct theme_look *u = &t->frame.texture[1];
	CHECK(u->background.g == 1 && u->background_to.g == 1 &&
		u->gradient == THEME_GRADIENT_VERTICAL && u->bevel_width == 3);
	CHECK(t->frame.texture[2].background.r == 1);
	CHECK(t->titlebar.picture.textured &&
		t->titlebar.picture.texture[1].gradient ==
			THEME_GRADIENT_MIRROR_VERTICAL);
	CHECK(t->menu.look.gradient == THEME_GRADIENT_RADIAL &&
		t->menu.look.bevel == THEME_BEVEL_SUNKEN &&
		t->menu.look.bevel_light.r == 1 && t->menu.look.bevel_light.a < 0.6 &&
		t->menu.look.background_to.r == t->menu.look.background.r);
	/* The dialog, with no block, is drawn as the menu. */
	CHECK(t->dialog.look.gradient == THEME_GRADIENT_RADIAL);
	theme_destroy(t);

	/* Bad words and widths, and a picture beside a block. */
	write_conf(
		"Frame { Focused = \"frame-focused.png\"\n"
		"        Focused { Gradient = \"Sideways\" } }\n"
		"Popup { Bevel = \"Up\"  BevelWidth = \"500\"  Wibble = \"1\" }\n");
	t = load(tmp);
	CHECK(warnings == 5);
	CHECK(t->frame.textured && t->frame.texture[0].gradient ==
		THEME_GRADIENT_NONE);
	CHECK(t->popup.look.bevel == THEME_BEVEL_NONE &&
		t->popup.look.bevel_width == 64);
	theme_destroy(t);

	/* A variant can draw its frame in code over a picture theme. */
	write_conf(
		"Frame { Focused = \"frame-focused.png\"  Border = \"4 4 4 4\" }\n"
		"Variant { Maximized { Frame { Focused { Background = \"#123456\" "
		"} } } }\n");
	t = load(tmp);
	CHECK(warnings == 0);
	CHECK(!t->frame.textured && t->frame.focused);
	const struct theme *m = t->variants[THEME_VARIANT_MAXIMIZED];
	CHECK(m && m->frame.textured && !m->frame.focused);
	theme_destroy(t);
}

static void test_search(void) {
	char parent[512];
	snprintf(parent, sizeof(parent), "%s/..", smoke);
	const char *dirs[] = {"/nonexistent", parent, NULL};
	warnings = 0;
	struct theme *t = theme_load("smoke", dirs, count_warn, NULL);
	CHECK(warnings == 0 && strcmp(t->name, "Smoke") == 0);
	theme_destroy(t);
	t = theme_load("no-such-theme", dirs, count_warn, NULL);
	CHECK(warnings == 1 && strcmp(t->name, "built-in") == 0);
	theme_destroy(t);
	t = theme_load("../etc", dirs, count_warn, NULL);
	CHECK(warnings == 2 && strcmp(t->name, "built-in") == 0);
	theme_destroy(t);
}

/* More buttons: strips, the Iconify spelling, and each state's
 * fallback. */
static void test_buttons(void) {
	fresh_copy();
	char path[512];
	snprintf(path, sizeof(path), "%s/strip.png", tmp);
	cairo_surface_t *strip = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		6 * 10, 10);
	cairo_surface_write_to_png(strip, path);
	cairo_surface_destroy(strip);
	write_conf(
		"Frame { Focused = \"frame-focused.png\" }\n"
		"Buttons {\n"
		"  Maximize { Right = \"30\" Strip = \"strip.png\"\n"
		"             Toggled = \"close-hover.png\" }\n"
		"  Shade { Normal = \"close-normal.png\" Hover = \"close-hover.png\" }\n"
		"  Iconify { Normal = \"close-normal.png\" }\n"
		"  Wibble { Normal = \"close-normal.png\" }\n"
		"  Above { Normal = \"close-normal.png\" Color = \"red\" }\n"
		"}\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 2); /* Wibble, Color */
	const struct theme_button *m = &t->buttons[THEME_BUTTON_MAXIMIZE];
	CHECK(m->shown && m->from_right && m->x == 30);
	CHECK(cairo_image_surface_get_width(m->image[THEME_BUTTON_HOVER]) == 10);
	CHECK(m->image[THEME_BUTTON_HOVER] != m->image[THEME_BUTTON_NORMAL]);
	CHECK(m->image[THEME_BUTTON_TOGGLED] != m->image[THEME_BUTTON_NORMAL]);
	/* Toggled hover and unfocused stay toggled. */
	CHECK(m->image[THEME_BUTTON_TOGGLED + THEME_BUTTON_HOVER] ==
		m->image[THEME_BUTTON_TOGGLED]);
	CHECK(m->image[THEME_BUTTON_TOGGLED + THEME_BUTTON_UNFOCUSED] ==
		m->image[THEME_BUTTON_TOGGLED]);
	const struct theme_button *sh = &t->buttons[THEME_BUTTON_SHADE];
	CHECK(sh->image[THEME_BUTTON_UNFOCUSED] == sh->image[THEME_BUTTON_NORMAL]);
	CHECK(sh->image[THEME_BUTTON_UNFOCUSED_HOVER] ==
		sh->image[THEME_BUTTON_HOVER]);
	CHECK(sh->image[THEME_BUTTON_TOGGLED + THEME_BUTTON_HOVER] ==
		sh->image[THEME_BUTTON_HOVER]);
	CHECK(sh->image[THEME_BUTTON_PRESSED] == sh->image[THEME_BUTTON_NORMAL]);
	CHECK(t->buttons[THEME_BUTTON_MINIMIZE].shown);
	CHECK(!t->buttons[THEME_BUTTON_MENU].shown);
	CHECK(t->buttons[THEME_BUTTON_CLOSE].shown == false);
	CHECK(theme_button_state(false, true, false, true) ==
		THEME_BUTTON_TOGGLED + THEME_BUTTON_UNFOCUSED_HOVER);
	theme_destroy(t);
	unlink(path);
}

/* A drop-down app's look: DropDown laid over Borderless laid over the theme,
 * and the window's opacity. */
static void test_dropdown(void) {
	fresh_copy();
	write_conf(
		"Frame { Focused = \"frame-focused.png\" Border = \"4 30 4 4\""
		" Opacity = \"90\" }\n"
		"Title { Focused = \"#ffffff\" }\n"
		"Buttons { Close { Normal = \"close-normal.png\" } }\n"
		"Variant Borderless { Frame { Border = \"6 0 6 8\" }"
		" Buttons { } }\n"
		"Variant DropDown { Frame { Opacity = \"80 60\" } Shadow { } }\n"
		"Variant Urgent { Frame { Opacity = \"5\" } }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* 5 is too little */
	const struct theme *b = t->variants[THEME_VARIANT_BORDERLESS];
	const struct theme *d = t->variants[THEME_VARIANT_DROPDOWN];
	CHECK(t->opacity[0] == 90 && t->opacity[1] == 90);
	CHECK(b && b->opacity[1] == 90);
	CHECK(d && d->opacity[0] == 80 && d->opacity[1] == 60);
	CHECK(d && d->border.top == 0 && d->border.left == 6);
	CHECK(d && !d->buttons[THEME_BUTTON_CLOSE].shown);
	CHECK(d && d->title.focused.g > 0.9);
	theme_destroy(t);
	/* Without Borderless it is laid over the theme. */
	write_conf("Frame { Focused = \"frame-focused.png\""
		" Border = \"4 30 4 4\" }\n"
		"Variant DropDown { Frame { Border = \"1 0 1 1\" } }\n");
	t = load(tmp);
	d = t->variants[THEME_VARIANT_DROPDOWN];
	CHECK(warnings == 0 && d && d->border.left == 1 && d->opacity[0] == 100);
	theme_destroy(t);
}

static void test_variants(void) {
	fresh_copy();
	write_conf(
		"Frame { Focused = \"frame-focused.png\" Border = \"4 30 4 4\" }\n"
		"Title { Focused = \"#ffffff\" }\n"
		"Buttons { Close { Normal = \"close-normal.png\" }\n"
		"          Maximize { Normal = \"close-normal.png\" } }\n"
		"Variant Dialog { Buttons { Maximize { } } }\n"
		"Variant Maximized { Frame { Border = \"0 30 0 0\" } }\n"
		"Variant Urgent { Title { Focused = \"#ff0000\" Wibble = \"1\" } }\n"
		"Variant Sideways { Frame { Border = \"1\" } }\n"
		"Variant Shaded { Nope = \"1\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 3); /* Wibble, Sideways, Nope */
	const struct theme *d = t->variants[THEME_VARIANT_DIALOG];
	const struct theme *m = t->variants[THEME_VARIANT_MAXIMIZED];
	const struct theme *u = t->variants[THEME_VARIANT_URGENT];
	CHECK(d && m && u);
	CHECK(t->variants[THEME_VARIANT_SHADED] != NULL); /* only a bad key */
	CHECK(!t->variants[THEME_VARIANT_BORDERLESS]);
	if (d && m && u) {
		CHECK(t->buttons[THEME_BUTTON_MAXIMIZE].shown);
		CHECK(!d->buttons[THEME_BUTTON_MAXIMIZE].shown);
		CHECK(d->buttons[THEME_BUTTON_CLOSE].shown);
		CHECK(t->border.left == 4 && m->border.left == 0 &&
			m->border.top == 30);
		CHECK(m->buttons[THEME_BUTTON_MAXIMIZE].shown);
		CHECK(u->title.focused.r > 0.9 && u->title.focused.g < 0.1);
		CHECK(t->title.focused.g > 0.9);
		unsigned both = 1u << THEME_VARIANT_URGENT |
			1u << THEME_VARIANT_DIALOG;
		CHECK(theme_pick(t, both) == u);
		CHECK(theme_pick(t, 1u << THEME_VARIANT_DIALOG) == d);
		CHECK(theme_pick(t, 1u << THEME_VARIANT_BORDERLESS) == t);
		CHECK(theme_pick(t, 0) == t);
	}
	theme_destroy(t);
}

/* The British names, all there was at first: older themes have them. */
static void test_old_spelling(void) {
	fresh_copy();
	write_conf("Shadow { Radius = \"4\" Colour = \"#ff0000\" }\n"
		"Menu { BorderColour = \"#00ff00\" BorderWidth = \"1\" }\n"
		"Lock { Colour = \"#0000ff\" }\n"
		"Wallpaper { Colour = \"#ff0000\" }\n"
		"Gtk { Theme = \"Amber\" Colours = \"Dark\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->shadow.color.r == 1 && t->shadow.color.g == 0);
	CHECK(t->menu.look.border_color.g == 1);
	CHECK(t->lock.color.b == 1 && t->wallpaper.color.r == 1);
	CHECK(t->gtk.colors && strcmp(t->gtk.colors, "dark") == 0);
	theme_destroy(t);
}

/* The lock screen takes the popup's and the menu's look, or its own. */
static void test_lock(void) {
	fresh_copy();
	write_conf("Popup { Background = \"#0000ff\" Text = \"#00ff00\" "
		"Font = \"Mono 9\" }\n"
		"Menu { Selected { Background = \"#ff000080\" } }\n"
		"Lock { Color = \"#ffffff00\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->lock.color.a == 1 && t->lock.shade.r == 1 && t->lock.wallpaper);
	CHECK(t->lock.fill.b == 1 && t->lock.fill.a == 0.85);
	CHECK(t->lock.text.g == 1 && strcmp(t->lock.font, "Mono 9") == 0);
	CHECK(t->lock.key.r == 1 && t->lock.key.a == 1);
	theme_destroy(t);
	write_conf("Popup { Picture = \"frame-focused.png\" }\n"
		"Lock { Wallpaper = \"no\" Blur = \"99\" Radius = \"1\" "
		"Thickness = \"3\" Key = \"#0000ff\" Font = \"Mono 8\" }\n");
	t = load(tmp);
	CHECK(warnings == 3); /* no Frame picture, Blur and Radius */
	CHECK(!t->lock.wallpaper && t->lock.blur == 64 && t->lock.radius == 90);
	CHECK(t->lock.thickness == 3 && t->lock.key.b == 1);
	CHECK(strcmp(t->lock.font, "Mono 8") == 0);
	CHECK(t->lock.fill.r <= 1 && t->lock.fill.g <= 1 && t->lock.fill.b <= 1);
	theme_destroy(t);
	t = theme_builtin();
	CHECK(t->lock.color.a == 1 && t->lock.abandoned.r > 0 && t->lock.font);
	theme_destroy(t);
}

/* Without a usable frame picture a theme keeps its title colors. */
static void test_gtk(void) {
	fresh_copy();
	write_conf("Gtk { Theme = \"Amber 2\" Colors = \"Dark\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->gtk.name && strcmp(t->gtk.name, "Amber 2") == 0);
	CHECK(t->gtk.colors && strcmp(t->gtk.colors, "dark") == 0);
	CHECK(t->gtk.dir == NULL); /* the theme has no such folder */
	theme_destroy(t);
	/* Names that would leave the folder, or be read as something else. */
	const char *bad[] = {"", "..", "../x", "a/b", "-x", "a'b", "a;b"};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		char conf[100];
		snprintf(conf, sizeof(conf),
			"Gtk { Theme = \"%s\" Colors = \"Red\" }\n", bad[i]);
		write_conf(conf);
		t = load(tmp);
		CHECK(warnings == 3);
		CHECK(!t->gtk.name && !t->gtk.dir && !t->gtk.colors);
		theme_destroy(t);
	}
}

static bool terminal_is(const struct theme *t, int which, int r, int g, int b) {
	const struct theme_color *c = &t->terminal.color[which];
	return t->terminal.set[which] && (int)(c->r * 255 + 0.5) == r &&
		(int)(c->g * 255 + 0.5) == g && (int)(c->b * 255 + 0.5) == b;
}

static void write_css(const char *css) {
	char path[512];
	snprintf(path, sizeof(path), "%s/gtk", tmp);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/gtk/T", tmp);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/gtk/T/gtk-3.0", tmp);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/gtk/T/gtk-3.0/gtk.css", tmp);
	unlink(path);
	FILE *f = css ? fopen(path, "w") : NULL;
	if (f) {
		fputs(css, f);
		fclose(f);
	} else {
		CHECK(mkfifo(path, 0600) == 0);
	}
}

static void remove_css(void) {
	static const char *const paths[] = {"gtk/T/gtk-3.0/gtk.css",
		"gtk/T/gtk-3.0", "gtk/T", "gtk"};
	for (int i = 0; i < 4; i++) {
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", tmp, paths[i]);
		remove(path);
	}
}

/* A terminal's colors: the theme's, then its GTK theme's, then none. */
static void test_terminal(void) {
	fresh_copy();
	write_css("/* @define-color theme_text_color #ff0000; */\n"
		"@define-color ink #102030;\n@define-color theme_base_color @ink;\n"
		"@define-color theme_text_color #abc;\n"
		"@define-color theme_selected_bg_color @loop;\n"
		"@define-color loop @loop;\n"
		"@define-color theme_selected_fg_color shade(@ink, 1.2);\n");
	write_conf("Gtk { Theme = \"T\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(terminal_is(t, THEME_TERMINAL_BACKGROUND, 0x10, 0x20, 0x30));
	CHECK(terminal_is(t, THEME_TERMINAL_TEXT, 0xaa, 0xbb, 0xcc));
	CHECK(!t->terminal.set[THEME_TERMINAL_SELECTION]);
	CHECK(!t->terminal.set[THEME_TERMINAL_SELECTION_TEXT]);
	CHECK(!t->terminal.set[THEME_TERMINAL_CURSOR]);
	CHECK(t->terminal.pad_x == -1 && t->terminal.pad_y == -1);
	theme_destroy(t);
	write_conf("Terminal { Padding = \"12 8\" }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->terminal.pad_x == 12 && t->terminal.pad_y == 8);
	theme_destroy(t);
	write_conf("Terminal { Padding = \"12 8 12 8\" }\n");
	t = load(tmp);
	CHECK(warnings == 2); /* two numbers, not four */
	CHECK(t->terminal.pad_x == -1 && t->terminal.pad_y == -1);
	theme_destroy(t);
	t = theme_builtin();
	CHECK(t->terminal.pad_x == -1 && t->terminal.pad_y == -1);
	theme_destroy(t);
	write_conf("Gtk { Theme = \"T\" }\n"
		"Terminal { Background = \"#01020380\" Text = \"red\" "
		"BackgroundTo = \"#000000\" Red = \"#c00000\" BrightWhite = \"#fefefe\" }\n");
	t = load(tmp);
	CHECK(warnings == 3); /* and Text and BackgroundTo */
	CHECK(terminal_is(t, THEME_TERMINAL_BACKGROUND, 1, 2, 3));
	CHECK(fabs(t->terminal.color[THEME_TERMINAL_BACKGROUND].a - 0.5) < 0.01);
	CHECK(terminal_is(t, THEME_TERMINAL_TEXT, 0xaa, 0xbb, 0xcc));
	CHECK(terminal_is(t, THEME_TERMINAL_BLACK + 1, 0xc0, 0, 0));
	CHECK(terminal_is(t, THEME_TERMINAL_BLACK + 15, 0xfe, 0xfe, 0xfe));
	CHECK(!t->terminal.set[THEME_TERMINAL_BLACK]);
	theme_destroy(t);
	/* A pipe must not hang the load. */
	write_css(NULL);
	write_conf("Gtk { Theme = \"T\" }\n");
	t = load(tmp);
	CHECK(!t->terminal.set[THEME_TERMINAL_BACKGROUND]);
	theme_destroy(t);
	remove_css();
}

static void test_title_colors(void) {
	fresh_copy();
	write_conf("Title { Focused = \"#ff0000\" }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->title.focused.r == 1 && t->title.focused.g == 0);
	CHECK(t->title.attention.r == 1 && t->title.attention.g == 0);
	CHECK(t->title.unfocused.g == 0.60); /* not given: the built-in one */
	theme_destroy(t);

	write_conf("Title { Unfocused = \"#00ff00\" Attention = \"#0000ff\" }\n");
	t = load(tmp);
	CHECK(t->title.focused.g == 0.93);
	CHECK(t->title.unfocused.g == 1 && t->title.unfocused.r == 0);
	CHECK(t->title.attention.b == 1 && t->title.attention.r == 0);
	theme_destroy(t);

	/* The built-in theme's title can be seen when it wants attention. */
	t = theme_builtin();
	CHECK(t->title.attention.a == 1);
	theme_destroy(t);
}

/* Blocks pasted from a template look as they do written out. */
static void test_template_blocks(void) {
	fresh_copy();
	write_conf(
		"Define Skin {\n"
		"    Menu { Background = \"#ff0000\"\n"
		"           Selected { Background = \"#00ff00\" } }\n"
		"    Dialog { Background = \"#0000ff\" }\n"
		"    Bar { Background = \"#ff00ff\"\n"
		"          Start { Background = \"#ffff00\" } }\n"
		"}\n"
		"Define NoMax { Buttons { Maximize { } } }\n"
		"Define Small { Variant Dialog { @NoMax } }\n"
		"Frame { Focused = \"frame-focused.png\" }\n"
		"Buttons { Maximize { Normal = \"close-normal.png\" } }\n"
		"@Skin\n"
		"@Small\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 0);
	CHECK(t->menu.look.background.r == 1 && t->menu.look.background.g == 0);
	CHECK(t->menu.selected.look.background.g == 1 &&
		t->menu.selected.look.background.r == 0);
	CHECK(t->dialog.look.background.b == 1 &&
		t->dialog.look.background.r == 0);
	CHECK(t->bar.look.background.r == 1 && t->bar.look.background.b == 1);
	CHECK(t->bar.start.look.background.r == 1 &&
		t->bar.start.look.background.g == 1);
	const struct theme *d = t->variants[THEME_VARIANT_DIALOG];
	CHECK(d && t->buttons[THEME_BUTTON_MAXIMIZE].shown &&
		!d->buttons[THEME_BUTTON_MAXIMIZE].shown);
	theme_destroy(t);
}

/* A variant with very many blocks loads in good time: alarm() in main ends a
 * test that hangs. */
static void test_many_blocks(void) {
	fresh_copy();
	enum { MANY = 6000 };
	char *text = malloc(MANY * 32), *s = text;
	s += sprintf(s, "Frame {\n");
	for (int i = 0; i < MANY; i++) {
		s += sprintf(s, "A=\"\"\n");
	}
	s += sprintf(s, "}\nVariant Dialog {\n");
	for (int i = 0; i < MANY; i++) {
		s += sprintf(s, "Frame { }\n");
	}
	sprintf(s, "Frame { Border = \"1\" }\n}\n");
	write_conf(text);
	free(text);
	struct theme *t = load(tmp);
	CHECK(t->variants[THEME_VARIANT_DIALOG] != NULL);
	theme_destroy(t);
}

static void test_bar(void) {
	fresh_copy();
	write_conf(
		"Menu { Item { Padding = \"5 6 7 8\"  Text = \"#ff0000\" }\n"
		"       Selected { Background = \"#00ff00\"  Text = \"#0000ff\" } }\n"
		"Bar { Height = \"30\"  Spacing = \"2\"  Font = \"Mono 9\"\n"
		"      Background = \"#101010\"\n"
		"      Start { Label = \"Go\"  Width = \"40\"  Text = \"#ffffff\" }\n"
		"      Task { Width = \"150\"  IconSize = \"20\"  Padding = \"1 1 1 1\"\n"
		"             Hover { Background = \"#202020\" } }\n"
		"      Tray { IconSize = \"22\"  Padding = \"3 3 3 3\" }\n"
		"      Shortcut { Text = \"#ff0000\"  Padding = \"4 4 4 4\"\n"
		"                 Hover { Background = \"#00ff00\" } } }\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->bar.shortcut_icon_size == 22 && t->bar.shortcut.text.r == 1 &&
		t->bar.shortcut.padding.left == 4);
	CHECK(!t->bar.shortcut_hover.tint &&
		t->bar.shortcut_hover.look.background.g == 1);
	CHECK(t->bar.height == 30 && t->bar.spacing == 2 && t->bar.reserve == -1);
	CHECK(strcmp(t->bar.font, "Mono 9") == 0 &&
		strcmp(t->bar.clock_font, "Mono 9") == 0);
	CHECK(t->bar.look.background.r > 0.06 && t->bar.look.background.r < 0.07);
	CHECK(strcmp(t->bar.start_label, "Go") == 0 && t->bar.start_width == 40);
	/* Start has its own block: its padding is its own, not Menu.Item's. */
	CHECK(t->bar.start.text.r == 1 && t->bar.start.text.b == 1);
	/* A Hover left out is the look it stands for, tinted. */
	CHECK(t->bar.start_hover.text.b == 1 && t->bar.start_hover.tint);
	CHECK(!t->bar.start.tint && !t->bar.task_hover.tint);
	CHECK(t->bar.workspace_current_hover.tint &&
		t->bar.workspace_current_hover.look.background.g == 1);
	CHECK(t->bar.task_focused_hover.tint && t->bar.clock_hover.tint);
	/* An iconified window's is Task's own. */
	CHECK(!t->bar.task_iconified_hover.tint &&
		t->bar.task_iconified_hover.look.background.r > 0.12);
	/* No Bar.Workspace: Menu.Item; no Current: Menu.Selected. */
	CHECK(t->bar.workspace.padding.left == 5 &&
		t->bar.workspace.text.r == 1);
	CHECK(t->bar.workspace_current.look.background.g == 1 &&
		t->bar.workspace_current.text.b == 1 &&
		t->bar.workspace_current.padding.left == 5);
	CHECK(t->bar.task_icon_size == 20);
	CHECK(t->bar.task_width == 150 && t->bar.task.padding.left == 1);
	CHECK(t->bar.task_focused.padding.left == 1 &&
		t->bar.task_focused.look.background.g == 1);
	CHECK(t->bar.task_hover.look.background.r > 0.12 &&
		t->bar.task_hover.padding.left == 1);
	CHECK(t->bar.task_iconified.text.a == 0.5);
	theme_destroy(t);

	struct theme *b = theme_builtin();
	CHECK(b->bar.font && strcmp(b->bar.start_label, "Menu") == 0);
	CHECK(b->bar.shortcut_hover.tint);
	theme_destroy(b);
}

static void test_start_menu(void) {
	fresh_copy();
	write_conf(
		"Menu { Background = \"#0000ff\"\n"
		"       Item { Padding = \"5 6 7 8\"  Text = \"#ff0000\" }\n"
		"       Selected { Background = \"#00ff00\"  Text = \"#0000ff\" } }\n"
		"StartMenu { Width = \"500\"  Height = \"400\"  Gap = \"3\"\n"
		"    Background = \"#101010\"  Text = \"#ffffff\"\n"
		"    Header { Label = \"\" }\n"
		"    Search { Hint = \"Find\"  Cursor = \"#ff0000\"\n"
		"             Text = \"#00ff00\" }\n"
		"    Categories { Width = \"90\" }\n"
		"    Apps { Columns = \"4\" }\n"
		"    App { IconSize = \"48\"  Padding = \"1 1 1 1\"\n"
		"          Selected { Background = \"#ff0000\" } }\n"
		"    Button { Hover { Text = \"#ff0000\" } }\n"
		"    Scrollbar { Width = \"9\"  Thumb { Background = \"#00ff00\" } }\n"
		"}\n");
	struct theme *t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->start_menu.width == 500 && t->start_menu.height == 400 &&
		t->start_menu.gap == 3);
	CHECK(t->start_menu.look.background.b < 0.07);
	CHECK(t->start_menu.header_label[0] == '\0');
	CHECK(strcmp(t->start_menu.search_hint, "Find") == 0);
	CHECK(t->start_menu.search_cursor.r == 1 &&
		t->start_menu.search_hint_text.g == 1 &&
		t->start_menu.search_hint_text.a == 0.5);
	CHECK(t->start_menu.categories_width == 90 && t->start_menu.columns == 4);
	CHECK(t->start_menu.icon_size == 48);
	/* No Category: Menu.Item in StartMenu's Text; its Selected Menu's. */
	CHECK(t->start_menu.category.padding.left == 5 &&
		t->start_menu.category.text.b == 1);
	CHECK(t->start_menu.category_selected.look.background.g == 1 &&
		t->start_menu.category_selected.text.r == 0);
	/* App.Hover left out: App, tinted. */
	CHECK(t->start_menu.app_hover.tint &&
		t->start_menu.app_hover.look.background.r == 0 &&
		t->start_menu.app_hover.padding.left == 1);
	CHECK(t->start_menu.button_hover.text.r == 1);
	CHECK(t->start_menu.scrollbar_width == 9 &&
		t->start_menu.thumb.look.background.g == 1);
	theme_destroy(t);

	/* Panels that name no background keep the menus', under what they do
	 * set; one that asks for a clear background gets it. */
	fresh_copy();
	write_conf("Menu { Background = \"#0000ff\" }\n"
		"StartMenu { Width = \"500\"  BorderWidth = \"3\" }\n"
		"Calendar { Radius = \"7\" }\n"
		"StatusPanel { Background = \"#00000000\" }\n");
	t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	CHECK(t->start_menu.look.background.b == 1 &&
		t->start_menu.look.background.a == 1 &&
		t->start_menu.look.border_width == 3 &&
		t->start_menu.look.radius == 10 && t->menu.look.border_width != 3);
	CHECK(t->calendar.look.background.b == 1 && t->calendar.look.radius == 7);
	CHECK(t->status_panel.look.background.a == 0);
	theme_destroy(t);

	/* The wallpaper browser: the dialogs' and menus' looks, and its own. */
	fresh_copy();
	write_conf("Menu { Background = \"#0000ff\"  Padding = \"54 2 12 2\"\n"
		"    Selected { Background = \"#ff0000\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1); /* no Frame picture */
	/* The room the menu's look needs at its edges. */
	CHECK(t->dialog.padding.left == 54 && t->dialog.padding.top == 6 &&
		t->dialog.padding.right == 12 && t->browser.padding.left == 54);
	CHECK(t->browser.look.background.b == 1 && !t->browser.has_folder &&
		t->browser.width == 860 && t->browser.item_hover.tint &&
		t->browser.item_selected.look.background.r == 1 &&
		t->browser.place_selected.look.background.r == 1 &&
		t->browser.thumb_round);
	theme_destroy(t);
	fresh_copy();
	write_conf("Browser { Width = \"700\"  Height = \"400\"  Font = \"Mono 9\"\n"
		"    Place { Width = \"0\"  Selected { Hover { Text = \"#00ff00\" } } }\n"
		"    Item { Width = \"100\"  Height = \"60\"  Spacing = \"9\"\n"
		"        Hover { Background = \"#00ff00\" } }\n"
		"    Folder { Background = \"#ff0000\" }\n"
		"    Note { Text = \"#0000ff\" }\n"
		"    Button { Hover { Gradient = \"Vertical\" } }\n"
		"    Scrollbar { Width = \"3\"  Thumb { Background = \"#ff0000\" } } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->browser.width == 700 && t->browser.height == 400 &&
		strcmp(t->browser.font, "Mono 9") == 0 &&
		t->browser.places_width == 0 && t->browser.picture_width == 100 &&
		t->browser.picture_height == 60 && t->browser.item_spacing == 9);
	CHECK(!t->browser.item_hover.tint &&
		t->browser.item_hover.look.background.g == 1 &&
		t->browser.place_selected_hover.text.g == 1 &&
		t->browser.has_folder && t->browser.note.text.b == 1);
	CHECK(t->browser.scrollbar_width == 3 && !t->browser.thumb_round &&
		t->browser.thumb.look.background.r == 1 &&
		t->browser.thumb_hover.tint &&
		t->start_menu.scrollbar_width != 3);
	theme_destroy(t);

	/* The overview and the preview: borrowed looks, then their own. */
	fresh_copy();
	write_conf("Menu { Background = \"#0000ff\"\n"
		"    Selected { Background = \"#ff0000\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->overview.look.background.a > 0.5 &&
		t->overview.workspace.look.background.b == 1 &&
		t->overview.workspace_hover.tint &&
		t->overview.title_current.look.background.r == 1 &&
		t->overview.window.look.background.a == 0 &&
		t->overview.window_selected.look.background.r == 1 &&
		t->overview.iconified == 50 && t->preview.width == 240);
	theme_destroy(t);
	fresh_copy();
	write_conf("Overview { Background = \"#00ff0080\"  Spacing = \"5\"\n"
		"    Font = \"Mono 9\"  Iconified = \"30\"  Padding = \"1 2 3 4\"\n"
		"    Workspace { Padding = \"3 3 3 3\"  Hover { Background = \"#ff0000\" } }\n"
		"    Title { Font = \"Mono 12\"  Current { Text = \"#0000ff\" } }\n"
		"    Window { Spacing = \"9\"  Selected { Text = \"#00ff00\" } } }\n"
		"Preview { Width = \"0\"  Height = \"99\"  Gap = \"2\"  Text = \"#ff0000\"\n"
		"    Background = \"#0000ff\" }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->overview.look.background.g == 1 && t->overview.spacing == 5 &&
		strcmp(t->overview.font, "Mono 9") == 0 &&
		strcmp(t->overview.title_font, "Mono 12") == 0 &&
		t->overview.iconified == 30 && t->overview.padding.bottom == 4 &&
		t->overview.workspace.padding.left == 3 &&
		!t->overview.workspace_hover.tint &&
		t->overview.title_current.text.b == 1 &&
		t->overview.label_gap == 9 &&
		t->overview.window_selected.text.g == 1);
	CHECK(t->preview.width == 0 && t->preview.height == 99 &&
		t->preview.gap == 2 && t->preview.text.r == 1 &&
		t->preview.look.background.b == 1);
	theme_destroy(t);

	/* The calendar's blocks, a radius, and one where there is none. */
	fresh_copy();
	write_conf("Menu { Selected { Background = \"#ff0000\"  Radius = \"5\" }\n"
		"    Heading { Text = \"#00ff00\" } }\n"
		"Calendar { Width = \"400\"  Time { Font = \"Sans 30\" }\n"
		"    Day { Height = \"33\"  Weekend { Text = \"#0000ff\" } } }\n"
		"Shadow { Color = \"#000000\" }\n"
		"Frame { Focused { Radius = \"3\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1); /* a frame has no Radius */
	CHECK(t->calendar.width == 400 && !t->calendar.time_large &&
		t->calendar.day_height == 33 && t->calendar.weekend.text.b == 1);
	CHECK(t->calendar.today.look.radius == 5 &&
		t->calendar.today.look.background.r == 1);
	CHECK(t->menu.heading.text.g == 1);
	theme_destroy(t);

	/* None of it: the menu's look. */
	fresh_copy();
	write_conf("Menu { Background = \"#0000ff\" }\n");
	t = load(tmp);
	CHECK(t->start_menu.look.background.b == 1 &&
		t->start_menu.columns == 1);
	theme_destroy(t);

	/* The status panels: blocks of their own, then the menu's look. */
	write_conf("StatusPanel { Width = \"400\"  Background = \"#ff0000\"\n"
		"  Item { Current { Background = \"#00ff00\" Hover { Text = "
		"\"#0000ff\" } } }\n"
		"  Track { Height = \"10\" }  Fill { Background = \"#0000ff\" }\n"
		"  Knob { Width = \"0\" }  Input { Cursor = \"#00ff00\" }\n"
		"  Separator { Height = \"9\"  Padding = \"1 2 3 4\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->status_panel.width == 400 &&
		t->status_panel.look.background.r == 1 &&
		t->status_panel.current.look.background.g == 1 &&
		!t->status_panel.current_hover.tint &&
		t->status_panel.current_hover.text.b == 1 &&
		t->status_panel.item_hover.tint);
	CHECK(t->status_panel.track_height == 10 &&
		t->status_panel.fill.look.background.b == 1 &&
		t->status_panel.knob_width == 0 && t->status_panel.cursor.g == 1);
	CHECK(t->status_panel.separator_height == 9 &&
		t->status_panel.separator_padding.bottom == 4 &&
		t->start_menu.separator_height == 2);
	theme_destroy(t);
	write_conf("Menu { Background = \"#0000ff\"\n"
		"  Selected { Background = \"#00ff00\" }\n"
		"  Separator { Height = \"7\" } }\n");
	t = load(tmp);
	CHECK(t->status_panel.look.background.b == 1 &&
		t->status_panel.current.look.background.g == 1 &&
		t->status_panel.fill.look.background.g == 1 &&
		t->status_panel.separator_height == 7);
	theme_destroy(t);

	/* The notifications: blocks of their own, then the menus' look. */
	write_conf("Notification { Width = \"300\"  Gap = \"3\"  Text = "
		"\"#ff0000\"\n"
		"  Critical { BorderColor = \"#00ff00\"  Text = \"#0000ff\" }\n"
		"  Close { Label = \"x\"  Hover { Background = \"#00ff00\" } } }\n"
		"NotificationPanel { Height = \"300\"  Background = \"#0000ff\"\n"
		"  Item { Padding = \"1 2 3 4\" }\n"
		"  Switch { On { Text = \"#00ff00\" } }\n"
		"  Scrollbar { Width = \"9\" } }\n");
	t = load(tmp);
	CHECK(warnings == 1);
	CHECK(t->notification.width == 300 && t->notification.gap == 3 &&
		t->notification.app.text.r == 1 && t->notification.body.text.r == 1);
	CHECK(t->notification.critical.look.border_color.g == 1 &&
		t->notification.critical_title.b == 1 &&
		t->notification.critical_hover.tint);
	CHECK(strcmp(t->notification.close_label, "x") == 0 &&
		t->notification.close_hover.look.background.g == 1 &&
		!t->notification.close_hover.tint);
	CHECK(t->notice_panel.height == 300 &&
		t->notice_panel.look.background.b == 1 &&
		t->notice_panel.item.padding.bottom == 4 &&
		t->notice_panel.quiet_on.text.g == 1 &&
		t->notice_panel.scrollbar_width == 9);
	theme_destroy(t);
	write_conf("Menu { Background = \"#0000ff\" }\n");
	t = load(tmp);
	CHECK(t->notification.card.look.background.b == 1 &&
		t->notification.critical.look.border_width == 2 &&
		t->notice_panel.look.background.b == 1);
	theme_destroy(t);

	struct theme *b = theme_builtin();
	CHECK(b->calendar.time_large && b->calendar.day_hover.tint &&
		b->menu.heading_font && b->menu.note.text.a < b->menu.item.text.a);
	CHECK(b->start_menu.font &&
		strcmp(b->start_menu.header_label, "VisiWM") == 0);
	theme_destroy(b);
}

int main(int argc, char *argv[]) {
	if (argc < 2) {
		fprintf(stderr, "usage: test_theme SMOKE_DIR\n");
		return 2;
	}
	alarm(60);
	smoke = argv[1];
	snprintf(tmp, sizeof(tmp), "%s/visiwm-theme-XXXXXX",
		getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(tmp)) {
		perror("mkdtemp");
		return 2;
	}
	test_smoke();
	test_missing_pictures();
	test_broken_picture();
	test_huge_picture();
	test_broken_conf();
	test_fill_attention();
	test_shadows();
	test_popup();
	test_menu();
	test_limits();
	test_dialog();
	test_texture();
	test_search();
	test_buttons();
	test_variants();
	test_dropdown();
	test_title_colors();
	test_old_spelling();
	test_lock();
	test_gtk();
	test_terminal();
	test_template_blocks();
	test_many_blocks();
	test_bar();
	test_start_menu();
	for (int i = 0; files[i]; i++) {
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", tmp, files[i]);
		unlink(path);
	}
	rmdir(tmp);
	if (failures == 0) {
		printf("theme: all tests passed\n");
	}
	return failures == 0 ? 0 : 1;
}
