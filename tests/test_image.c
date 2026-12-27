// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for image.c: PNG and JPEG read, hostile files refused before
 * they are decoded. Takes a folder to write its files in. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/image.h"
#ifdef HAVE_JPEG
#include <jpeglib.h>
#endif

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static char dir[4096];

static const char *in_dir(const char *name) {
	static char path[4200];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return path;
}

static void write_file(const char *name, const void *data, size_t len) {
	FILE *f = fopen(in_dir(name), "wb");
	fwrite(data, 1, len, f);
	fclose(f);
}

/* Load name, expecting failure with want in the reason. */
static void refused(const char *name, const char *want) {
	char err[256] = "";
	cairo_surface_t *s = image_load(in_dir(name), 100, err, sizeof(err));
	CHECK(s == NULL);
	if (s) {
		cairo_surface_destroy(s);
	}
	if (!strstr(err, want)) {
		fprintf(stderr, "%s: wanted \"%s\", got \"%s\"\n", name, want, err);
		failures++;
	}
}

static uint32_t pixel(cairo_surface_t *s, int x, int y) {
	cairo_surface_flush(s);
	unsigned char *d = cairo_image_surface_get_data(s);
	return ((uint32_t *)(d + y * cairo_image_surface_get_stride(s)))[x];
}

static void test_png(void) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 40, 30);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_write_to_png(s, in_dir("red.png"));
	cairo_surface_write_to_png(s, in_dir("red.jpg")); /* the name lies */
	cairo_surface_destroy(s);
	s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 101, 2);
	cairo_surface_write_to_png(s, in_dir("wide.png"));
	cairo_surface_destroy(s);

	char err[256];
	const char *names[] = {"red.png", "red.jpg"};
	for (int i = 0; i < 2; i++) {
		s = image_load(in_dir(names[i]), 100, err, sizeof(err));
		CHECK(s && cairo_image_surface_get_width(s) == 40 &&
			cairo_image_surface_get_height(s) == 30);
		CHECK(s && cairo_image_surface_get_format(s) == CAIRO_FORMAT_ARGB32);
		CHECK(s && pixel(s, 5, 5) == 0xffff0000);
		if (s) {
			cairo_surface_destroy(s);
		}
	}
	refused("wide.png", "at most 100x100");
}

static void test_bad(void) {
	refused("nothing.png", "file not found");
	write_file("text.png", "hello, not a picture", 20);
	refused("text.png", "not a PNG");
	write_file("empty.png", "", 0);
	refused("empty.png", "not a PNG");
	mkfifo(in_dir("fifo.png"), 0600);
	refused("fifo.png", "not a file");
	mkdir(in_dir("folder.png"), 0700);
	refused("folder.png", "not a file");
	/* A JPEG start and nothing after it. */
	write_file("cut.jpg", "\xff\xd8\xff\xe0", 4);
	refused("cut.jpg", image_has_jpeg() ? "not a JPEG" : "without JPEG");
}

#ifdef HAVE_JPEG
/* A w x h JPEG of one colour, in memory. */
static unsigned char *make_jpeg(int w, int h, unsigned long *len) {
	struct jpeg_compress_struct c;
	struct jpeg_error_mgr err;
	unsigned char *out = NULL;
	c.err = jpeg_std_error(&err);
	jpeg_create_compress(&c);
	jpeg_mem_dest(&c, &out, len);
	c.image_width = w;
	c.image_height = h;
	c.input_components = 3;
	c.in_color_space = JCS_RGB;
	jpeg_set_defaults(&c);
	jpeg_set_quality(&c, 95, TRUE);
	jpeg_start_compress(&c, TRUE);
	unsigned char *row = malloc(w * 3);
	for (int x = 0; x < w; x++) {
		row[x * 3] = 0;
		row[x * 3 + 1] = 0;
		row[x * 3 + 2] = 255;
	}
	while (c.next_scanline < c.image_height) {
		jpeg_write_scanlines(&c, &row, 1);
	}
	free(row);
	jpeg_finish_compress(&c);
	jpeg_destroy_compress(&c);
	return out;
}

/* The SOF0 marker's height and width, set to h and w. */
static void patch_size(unsigned char *data, unsigned long len, int w, int h) {
	for (unsigned long i = 0; i + 9 < len; i++) {
		if (data[i] == 0xff && data[i + 1] == 0xc0) {
			data[i + 5] = h >> 8;
			data[i + 6] = h & 0xff;
			data[i + 7] = w >> 8;
			data[i + 8] = w & 0xff;
			return;
		}
	}
}

static void test_jpeg(void) {
	unsigned long len;
	unsigned char *data = make_jpeg(32, 24, &len);
	write_file("blue.jpg", data, len);
	write_file("blue.png", data, len); /* the name lies the other way */
	char err[256];
	const char *names[] = {"blue.jpg", "blue.png"};
	for (int i = 0; i < 2; i++) {
		cairo_surface_t *s = image_load(in_dir(names[i]), 100, err,
			sizeof(err));
		CHECK(s && cairo_image_surface_get_width(s) == 32 &&
			cairo_image_surface_get_height(s) == 24);
		if (s) {
			uint32_t p = pixel(s, 10, 10);
			CHECK((p >> 24) == 0xff && (p & 0xff) > 0xf0 &&
				((p >> 16) & 0xff) < 0x10);
			cairo_surface_destroy(s);
		}
	}
	/* A header claiming a huge picture is refused before decoding. */
	patch_size(data, len, 60000, 60000);
	write_file("huge.jpg", data, len);
	refused("huge.jpg", "60000x60000, and may be at most 100x100");
	patch_size(data, len, 0, 24);
	write_file("zero.jpg", data, len);
	refused("zero.jpg", "JPEG");
	/* Cut off half way: whatever it decodes, it doesn't crash. */
	write_file("half.jpg", data, len / 2);
	free(data);
	data = make_jpeg(32, 24, &len);
	write_file("half.jpg", data, len / 2);
	free(data);
	cairo_surface_t *s = image_load(in_dir("half.jpg"), 100, err,
		sizeof(err));
	if (s) {
		cairo_surface_destroy(s);
	}
}
#endif

int main(int argc, char *argv[]) {
	snprintf(dir, sizeof(dir), "%s/test_image.XXXXXX",
		argc > 1 ? argv[1] : "/tmp");
	if (!mkdtemp(dir)) {
		perror("mkdtemp");
		return 1;
	}
	test_png();
	test_bad();
#ifdef HAVE_JPEG
	test_jpeg();
#endif
	char cmd[4300];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	if (system(cmd) != 0) {
		fprintf(stderr, "couldn't remove %s\n", dir);
	}
	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("image tests passed%s\n", image_has_jpeg() ? "" :
		" (no JPEG in this build)");
	return 0;
}
