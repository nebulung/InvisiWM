// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for finding icons: sizes, inheritance, bad files. Argument: a folder
 * to make icon themes in. */
#define _GNU_SOURCE
#include "../bar/icons.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int failures;
static char root[3000];

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static const char *place(const char *file) {
	static char path[4096];
	snprintf(path, sizeof(path), "%s/%s", root, file);
	for (char *s = path + 1; (s = strchr(s, '/')); s++) {
		*s = '\0';
		mkdir(path, 0755);
		*s = '/';
	}
	return path;
}

static void put(const char *file, const char *text) {
	FILE *f = fopen(place(file), "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

/* A square PNG of one colour, 0xrrggbb. */
static void picture(const char *file, int side, unsigned colour) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, side,
		side);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, (colour >> 16) / 255., (colour >> 8 & 255) / 255.,
		(colour & 255) / 255.);
	cairo_paint(cr);
	cairo_destroy(cr);
	CHECK(cairo_surface_write_to_png(s, place(file)) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(s);
}

/* The colour in the middle of an icon, or -1 with none. */
static long colour_of(cairo_surface_t *s, int px) {
	if (!s) {
		return -1;
	}
	CHECK(cairo_image_surface_get_width(s) == px &&
		cairo_image_surface_get_height(s) == px);
	cairo_surface_flush(s);
	const unsigned char *row = cairo_image_surface_get_data(s) +
		px / 2 * cairo_image_surface_get_stride(s);
	return ((const uint32_t *)(const void *)row)[px / 2] & 0xffffff;
}

static void test_index(void) {
	struct icon_index index;
	const char *text = "[Icon Theme]\nInherits=a, b\n[x]\nSize=16\n"
		"Type=Fixed\n[y]\r\nSize=24\r\nScale=2\r\n[z]\nSize=48\nMinSize=8\n"
		"MaxSize=256\nType=Scalable\n[none]\nType=Fixed\n[/abs]\nSize=1\n"
		"[a/../b]\nSize=1\n[big]\nSize=999999999999\n";
	icon_index_parse(&index, text, strlen(text));
	CHECK(index.len == 3 && index.inherits &&
		strcmp(index.inherits, "a, b") == 0);
	if (index.len == 3) {
		CHECK(index.dirs[0].min == 16 && index.dirs[0].max == 16);
		CHECK(index.dirs[1].size == 48 && index.dirs[1].min == 44 &&
			index.dirs[1].max == 52);
		CHECK(index.dirs[2].min == 8 && index.dirs[2].max == 256);
	}
	icon_index_finish(&index);
	icon_index_parse(&index, "", 0);
	CHECK(index.len == 0);
	icon_index_finish(&index);
}

static void test_find(void) {
	put("home/.icons/mine/index.theme", "[Icon Theme]\nInherits=base,loop\n"
		"[16]\nSize=16\nType=Fixed\n[48]\nSize=48\nType=Fixed\n"
		"[gone]\nSize=24\n");
	put("share/icons/base/index.theme", "[Icon Theme]\nInherits=mine\n"
		"[24]\nSize=24\nType=Fixed\n[any]\nSize=64\nMinSize=8\nMaxSize=512\n"
		"Type=Scalable\n");
	put("share/icons/hicolor/index.theme", "[Icon Theme]\n[24]\nSize=24\n");
	picture("home/.icons/mine/16/app.png", 16, 0xff0000);
	picture("home/.icons/mine/48/app.png", 48, 0x00ff00);
	picture("share/icons/base/24/app.png", 24, 0x0000ff);
	picture("share/icons/base/24/other.png", 24, 0x0000ff);
	picture("share/icons/hicolor/24/other.png", 24, 0xffffff);
	picture("share/icons/hicolor/24/last.png", 24, 0xffff00);
	picture("share/icons/base/any/wide.png", 64, 0x808080);
	picture("share/icons/loose.png", 32, 0x00ffff);
	put("home/.icons/mine/16/broken.png", "not a picture");
	picture("home/.icons/mine/48/broken.png", 48, 0xff00ff);
	char full[4096];
	snprintf(full, sizeof(full), "%s", place("home/.icons/mine/48/app.png"));

	struct icons *icons = icons_create("mine");
	CHECK(colour_of(icons_get(icons, "app", 16), 16) == 0xff0000);
	CHECK(colour_of(icons_get(icons, "app", 48), 48) == 0x00ff00);
	/* 24 isn't there: made smaller from 48, not larger from 16; the theme
	 * itself goes before the one it inherits. */
	CHECK(colour_of(icons_get(icons, "app", 24), 24) == 0x00ff00);
	CHECK(colour_of(icons_get(icons, "app.png", 24), 24) == 0x00ff00);
	CHECK(colour_of(icons_get(icons, "other", 24), 24) == 0x0000ff);
	CHECK(colour_of(icons_get(icons, "last", 24), 24) == 0xffff00);
	CHECK(colour_of(icons_get(icons, "loose", 24), 24) == 0x00ffff);
	CHECK(colour_of(icons_get(icons, "broken", 16), 16) == 0xff00ff);
	CHECK(colour_of(icons_get(icons, full, 24), 24) == 0x00ff00);
	CHECK(!icons_get(icons, "none", 24) && !icons_get(icons, NULL, 24) &&
		!icons_get(icons, "", 24) && !icons_get(icons, "../16/app", 24) &&
		!icons_get(icons, "app", 0));
	CHECK(icons_get(icons, "app", 24) == icons_get(icons, "app", 24));
#ifdef HAVE_RSVG
	put("share/icons/base/any/drawn.svg", "<svg xmlns='http://www.w3.org/"
		"2000/svg' width='10' height='10'><rect width='10' height='10' "
		"fill='#ff8000'/></svg>");
	CHECK(colour_of(icons_get(icons, "drawn", 40), 40) == 0xff8000);
	put("share/icons/base/any/bad.svg", "<svg");
	CHECK(!icons_get(icons, "bad", 40));
#endif
	/* One installed since. */
	picture("share/icons/hicolor/24/none.png", 24, 0x123456);
	CHECK(!icons_get(icons, "none", 24));
	icons_retry(icons);
	CHECK(colour_of(icons_get(icons, "none", 24), 24) == 0x123456);
	remove(place("share/icons/hicolor/24/none.png"));
	icons_destroy(icons);

	/* With no theme named, GTK's. */
	put("config/gtk-3.0/settings.ini", "[Settings]\n"
		"gtk-icon-theme-name = base\n");
	icons = icons_create("");
	CHECK(colour_of(icons_get(icons, "app", 24), 24) == 0x0000ff);
	icons_destroy(icons);
	icons_destroy(NULL);
}

int main(int argc, char *argv[]) {
	snprintf(root, sizeof(root), "%s/test-icons", argc > 1 ? argv[1] : "/tmp");
	char v[4096];
	snprintf(v, sizeof(v), "%s/home", root);
	setenv("HOME", v, 1);
	snprintf(v, sizeof(v), "%s/config", root);
	setenv("XDG_CONFIG_HOME", v, 1);
	unsetenv("XDG_DATA_HOME");
	snprintf(v, sizeof(v), "%s/share", root);
	setenv("XDG_DATA_DIRS", v, 1);
	test_index();
	test_find();
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	printf("icons: all passed\n");
	return 0;
}
