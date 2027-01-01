// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for parts: nine-slice through parts must draw exactly what the old
 * nine-slice code drew, and tiling must repeat. Argument: the Smoke
 * folder. */
#include "../src/parts.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* The nine-slice code from before parts, kept as the reference. */
static void ref_piece(cairo_t *cr, cairo_surface_t *image,
		double sx, double sy, double sw, double sh,
		double dx, double dy, double dw, double dh) {
	if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) {
		return;
	}
	/* Drawing from a sub-surface with EXTEND_PAD keeps the stretched pixels
	 * from bleeding in from the neighboring piece. */
	cairo_surface_t *piece = cairo_surface_create_for_rectangle(image,
		sx, sy, sw, sh);
	cairo_save(cr);
	cairo_rectangle(cr, dx, dy, dw, dh);
	cairo_clip(cr);
	cairo_translate(cr, dx, dy);
	cairo_scale(cr, dw / sw, dh / sh);
	cairo_set_source_surface(cr, piece, 0, 0);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_surface_destroy(piece);
}

static void ref_nine_slice(cairo_t *cr, cairo_surface_t *image, double scale,
		struct theme_box slice, double x, double y, double w, double h) {
	double iw = cairo_image_surface_get_width(image);
	double ih = cairo_image_surface_get_height(image);
	/* Logical sizes of the left/right and top/bottom pieces. If the area is
	 * smaller than the corners, shrink them evenly rather than overlap. */
	double l = slice.left, r = slice.right, t = slice.top, b = slice.bottom;
	if (l + r > w && l + r > 0) {
		double k = w / (l + r);
		l *= k;
		r *= k;
	}
	if (t + b > h && t + b > 0) {
		double k = h / (t + b);
		t *= k;
		b *= k;
	}
	double sxs[3] = {0, slice.left * scale, iw - slice.right * scale};
	double sws[3] = {slice.left * scale, iw - (slice.left + slice.right) * scale,
		slice.right * scale};
	double sys[3] = {0, slice.top * scale, ih - slice.bottom * scale};
	double shs[3] = {slice.top * scale, ih - (slice.top + slice.bottom) * scale,
		slice.bottom * scale};
	double dxs[3] = {x, x + l, x + w - r};
	double dws[3] = {l, w - l - r, r};
	double dys[3] = {y, y + t, y + h - b};
	double dhs[3] = {t, h - t - b, b};
	for (int row = 0; row < 3; row++) {
		for (int col = 0; col < 3; col++) {
			ref_piece(cr, image, sxs[col], sys[row], sws[col], shs[row],
				dxs[col], dys[row], dws[col], dhs[row]);
		}
	}
}

static cairo_surface_t *blank(int w, int h) {
	return cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
}

static int same_pixels(cairo_surface_t *a, cairo_surface_t *b) {
	cairo_surface_flush(a);
	cairo_surface_flush(b);
	int h = cairo_image_surface_get_height(a);
	int stride = cairo_image_surface_get_stride(a);
	return memcmp(cairo_image_surface_get_data(a),
		cairo_image_surface_get_data(b), (size_t)h * stride) == 0;
}

/* Draw picture both ways at several sizes and output scales. */
static void compare(cairo_surface_t *image, double image_scale,
		struct theme_box slice) {
	static const int sizes[][2] = {{300, 200}, {641, 97}, {10, 5}, {1, 1}};
	static const double scales[] = {1, 1.5, 2};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		for (size_t j = 0; j < sizeof(scales) / sizeof(scales[0]); j++) {
			int w = sizes[i][0], h = sizes[i][1];
			double s = scales[j];
			cairo_surface_t *a = blank(w * s + 1, h * s + 1);
			cairo_surface_t *b = blank(w * s + 1, h * s + 1);
			cairo_t *cr = cairo_create(a);
			cairo_scale(cr, s, s);
			ref_nine_slice(cr, image, image_scale, slice, 0, 0, w, h);
			cairo_destroy(cr);
			cr = cairo_create(b);
			cairo_scale(cr, s, s);
			struct part parts[9];
			size_t n = parts_nine_slice(parts, image, image_scale, slice, NULL,
				0, 0, w, h);
			parts_draw(cr, parts, n, image_scale);
			cairo_destroy(cr);
			CHECK(n == 9);
			CHECK(same_pixels(a, b));
			cairo_surface_destroy(a);
			cairo_surface_destroy(b);
		}
	}
}

static void test_smoke(const char *dir) {
	struct theme *t = theme_load_dir(dir, NULL, NULL);
	CHECK(t);
	compare(t->frame.focused, t->image_scale, t->frame.slice);
	compare(t->frame.unfocused, t->image_scale, t->frame.slice);
	if (t->titlebar.picture.focused) {
		compare(t->titlebar.picture.focused, t->image_scale,
			t->titlebar.picture.slice);
	}
	theme_destroy(t);
}

/* A 2x1 picture, red then blue, tiled across 6 pixels: red blue red... */
static void test_tile(void) {
	cairo_surface_t *img = blank(2, 1);
	cairo_surface_flush(img);
	unsigned int *px = (unsigned int *)cairo_image_surface_get_data(img);
	px[0] = 0xffff0000;
	px[1] = 0xff0000ff;
	cairo_surface_mark_dirty(img);
	cairo_surface_t *out = blank(6, 1);
	cairo_t *cr = cairo_create(out);
	struct part p = {img, 0, 0, 2, 1, 0, 0, 6, 1, PART_TILE, NULL};
	parts_draw(cr, &p, 1, 1);
	cairo_destroy(cr);
	cairo_surface_flush(out);
	unsigned int *o = (unsigned int *)cairo_image_surface_get_data(out);
	for (int x = 0; x < 6; x++) {
		CHECK(o[x] == (x % 2 ? 0xff0000ffu : 0xffff0000u));
	}
	cairo_surface_destroy(out);
	cairo_surface_destroy(img);
}

/* Fill picks which of the nine parts tile: only the four strips. */
static void test_nine_slice_fill(void) {
	cairo_surface_t *img = blank(30, 30);
	struct theme_box slice = {10, 10, 10, 10};
	const enum theme_fill fill[4] = {THEME_FILL_TILE, THEME_FILL_STRETCH,
		THEME_FILL_STRETCH, THEME_FILL_TILE};
	struct part parts[9];
	parts_nine_slice(parts, img, 1, slice, fill, 0, 0, 100, 100);
	/* Row-major: 3 = left strip, 1 = top, 5 = right, 7 = bottom. */
	for (int i = 0; i < 9; i++) {
		bool tile = i == 3 || i == 7;
		CHECK(parts[i].fill == (tile ? PART_TILE : PART_STRETCH));
	}
	parts_nine_slice(parts, img, 1, slice, NULL, 0, 0, 100, 100);
	for (int i = 0; i < 9; i++) {
		CHECK(parts[i].fill == PART_STRETCH);
	}
	cairo_surface_destroy(img);
}

/* A 4x1 picture, red green green blue, centered in 9 pixels: its ends fill
 * the room around it. In 4 or fewer it is stretched to fit. */
static void test_center(void) {
	cairo_surface_t *img = blank(4, 1), *tall = blank(1, 4);
	const unsigned int from[4] = {0xffff0000, 0xff00ff00, 0xff00ff00,
		0xff0000ff};
	cairo_surface_flush(img);
	cairo_surface_flush(tall);
	int down = cairo_image_surface_get_stride(tall) / 4;
	for (int i = 0; i < 4; i++) {
		((unsigned int *)cairo_image_surface_get_data(img))[i] = from[i];
		((unsigned int *)cairo_image_surface_get_data(tall))[i * down] =
			from[i];
	}
	cairo_surface_mark_dirty(img);
	cairo_surface_mark_dirty(tall);
	for (int room = 4; room <= 9; room += 5) {
		cairo_surface_t *out = blank(room, 1), *out2 = blank(1, room);
		cairo_t *cr = cairo_create(out);
		struct part p = {img, 0, 0, 4, 1, 0, 0, room, 1,
			PART_CENTER_ACROSS, NULL};
		parts_draw(cr, &p, 1, 1);
		cairo_destroy(cr);
		cr = cairo_create(out2);
		struct part q = {tall, 0, 0, 1, 4, 0, 0, 1, room,
			PART_CENTER_DOWN, NULL};
		parts_draw(cr, &q, 1, 1);
		CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
		cairo_destroy(cr);
		cairo_surface_flush(out);
		cairo_surface_flush(out2);
		down = cairo_image_surface_get_stride(out2) / 4;
		int before = (room - 4) / 2;
		for (int i = 0; i < room; i++) {
			int at = i < before ? 0 : i > before + 3 ? 3 : i - before;
			CHECK(((unsigned int *)cairo_image_surface_get_data(out))[i]
				== from[at]);
			CHECK(((unsigned int *)cairo_image_surface_get_data(out2))
				[i * down] == from[at]);
		}
		cairo_surface_destroy(out);
		cairo_surface_destroy(out2);
	}
	cairo_surface_destroy(img);
	cairo_surface_destroy(tall);

	/* Growing: 5 spare pixels are 1 on each side and 3 in the middle. */
	img = blank(4, 1);
	tall = blank(1, 4);
	cairo_surface_flush(img);
	cairo_surface_flush(tall);
	down = cairo_image_surface_get_stride(tall) / 4;
	const unsigned int ends[4] = {0xffff0000, 0xff00ff00, 0xffffffff,
		0xff0000ff};
	const int want[9] = {0, 0, 1, 2, 2, 2, 2, 3, 3};
	for (int i = 0; i < 4; i++) {
		((unsigned int *)cairo_image_surface_get_data(img))[i] = ends[i];
		((unsigned int *)cairo_image_surface_get_data(tall))[i * down] =
			ends[i];
	}
	cairo_surface_mark_dirty(img);
	cairo_surface_mark_dirty(tall);
	cairo_surface_t *wide = blank(9, 1), *high = blank(1, 9);
	cairo_t *cr = cairo_create(wide);
	struct part g = {img, 0, 0, 4, 1, 0, 0, 9, 1, PART_GROW_ACROSS, NULL};
	parts_draw(cr, &g, 1, 1);
	cairo_destroy(cr);
	cr = cairo_create(high);
	g = (struct part){tall, 0, 0, 1, 4, 0, 0, 1, 9, PART_GROW_DOWN, NULL};
	parts_draw(cr, &g, 1, 1);
	cairo_destroy(cr);
	cairo_surface_flush(wide);
	cairo_surface_flush(high);
	down = cairo_image_surface_get_stride(high) / 4;
	for (int i = 0; i < 9; i++) {
		CHECK(((unsigned int *)cairo_image_surface_get_data(wide))[i]
			== ends[want[i]]);
		CHECK(((unsigned int *)cairo_image_surface_get_data(high))[i * down]
			== ends[want[i]]);
	}
	cairo_surface_destroy(wide);
	cairo_surface_destroy(high);
	cairo_surface_destroy(img);
	cairo_surface_destroy(tall);

	/* A nine-slice's top strip runs across, its left one down. */
	img = blank(30, 30);
	struct theme_box slice = {10, 10, 10, 10};
	const enum theme_fill fill[4] = {THEME_FILL_CENTER, THEME_FILL_CENTER,
		THEME_FILL_GROW, THEME_FILL_GROW};
	struct part parts[9];
	parts_nine_slice(parts, img, 1, slice, fill, 0, 0, 100, 100);
	CHECK(parts[3].fill == PART_CENTER_DOWN);
	CHECK(parts[1].fill == PART_CENTER_ACROSS);
	CHECK(parts[4].fill == PART_STRETCH);
	CHECK(parts[5].fill == PART_GROW_DOWN);
	CHECK(parts[7].fill == PART_GROW_ACROSS);
	cairo_surface_destroy(img);
}

/* A texture drawn into a fresh w x h surface, read back as pixels. */
static cairo_surface_t *texture(const struct theme_look *look, int w, int h) {
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		w, h);
	cairo_t *cr = cairo_create(out);
	struct part p = parts_texture_part(look, 0, 0, w, h);
	parts_draw(cr, &p, 1, 1);
	cairo_destroy(cr);
	cairo_surface_flush(out);
	return out;
}

/* The red, green or blue byte (shift 16, 8 or 0) of the pixel at x, y. */
static int channel(cairo_surface_t *s, int x, int y, int shift) {
	unsigned char *data = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	unsigned int px = *(unsigned int *)(data + y * stride + x * 4);
	return (px >> shift) & 0xff;
}

static bool near(int got, int want) {
	return got >= want - 12 && got <= want + 12;
}

/* Code-drawn looks: each gradient's ends, the border, the bevel. */
static void test_texture(void) {
	struct theme_look look = {
		.background = {1, 0, 0, 1},      /* red */
		.background_to = {0, 0, 1, 1},   /* blue */
	};
	look.gradient = THEME_GRADIENT_VERTICAL;
	cairo_surface_t *s = texture(&look, 40, 40);
	CHECK(near(channel(s, 20, 0, 16), 255) && near(channel(s, 20, 0, 0), 0));
	CHECK(near(channel(s, 20, 39, 16), 0) && near(channel(s, 20, 39, 0), 255));
	CHECK(channel(s, 0, 5, 16) == channel(s, 39, 5, 16));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_HORIZONTAL;
	s = texture(&look, 40, 40);
	CHECK(near(channel(s, 0, 20, 16), 255) && near(channel(s, 39, 20, 0), 255));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_DIAGONAL;
	s = texture(&look, 60, 20);
	CHECK(near(channel(s, 0, 0, 16), 255) && near(channel(s, 59, 19, 0), 255));
	/* The other two corners are halfway. */
	CHECK(near(channel(s, 59, 0, 16), 128) && near(channel(s, 0, 19, 16), 128));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_CROSS_DIAGONAL;
	s = texture(&look, 60, 20);
	CHECK(near(channel(s, 59, 0, 16), 255) && near(channel(s, 0, 19, 0), 255));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_MIRROR_VERTICAL;
	s = texture(&look, 40, 41);
	CHECK(near(channel(s, 5, 0, 16), 255) && near(channel(s, 5, 40, 16), 255));
	CHECK(near(channel(s, 5, 20, 0), 255));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_MIRROR_HORIZONTAL;
	s = texture(&look, 41, 40);
	CHECK(near(channel(s, 0, 5, 16), 255) && near(channel(s, 40, 5, 16), 255));
	CHECK(near(channel(s, 20, 5, 0), 255));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_RECTANGLE;
	s = texture(&look, 61, 21);
	CHECK(near(channel(s, 30, 0, 16), 255) && near(channel(s, 0, 10, 16), 255));
	CHECK(near(channel(s, 30, 10, 0), 255));
	/* Halfway to the middle from the top and from the left alike. */
	CHECK(near(channel(s, 30, 5, 0), 128) && near(channel(s, 15, 10, 0), 128));
	cairo_surface_destroy(s);

	look.gradient = THEME_GRADIENT_RADIAL;
	s = texture(&look, 61, 21);
	CHECK(near(channel(s, 30, 10, 0), 255));
	CHECK(near(channel(s, 0, 0, 16), 255) && near(channel(s, 60, 20, 16), 255));
	cairo_surface_destroy(s);

	/* A border, then a raised bevel inside it, on plain red. */
	look = (struct theme_look){
		.background = {1, 0, 0, 1},
		.border_color = {0, 1, 0, 1},
		.border_width = 2,
		.bevel = THEME_BEVEL_RAISED,
		.bevel_width = 2,
		.bevel_light = {1, 1, 1, 1},
		.bevel_dark = {0, 0, 0, 1},
	};
	s = texture(&look, 20, 20);
	CHECK(channel(s, 0, 10, 8) == 255 && channel(s, 1, 10, 16) == 0);
	CHECK(channel(s, 2, 10, 0) == 255 && channel(s, 10, 3, 0) == 255);
	CHECK(channel(s, 17, 10, 16) == 0 && channel(s, 10, 16, 8) == 0);
	CHECK(channel(s, 10, 10, 16) == 255 && channel(s, 10, 10, 8) == 0);
	cairo_surface_destroy(s);
	look.bevel = THEME_BEVEL_SUNKEN;
	s = texture(&look, 20, 20);
	CHECK(channel(s, 2, 10, 16) == 0 && channel(s, 17, 10, 0) == 255);
	cairo_surface_destroy(s);
	/* Too small for the border: all border. */
	s = texture(&look, 3, 3);
	CHECK(channel(s, 1, 1, 8) == 255 && channel(s, 1, 1, 16) == 0);
	cairo_surface_destroy(s);
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fprintf(stderr, "usage: %s SMOKE_DIR\n", argv[0]);
		return 2;
	}
	test_smoke(argv[1]);
	test_tile();
	test_nine_slice_fill();
	test_center();
	test_texture();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("parts: all passed\n");
	return 0;
}
