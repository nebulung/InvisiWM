// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for decode.c: whatever the helper program does, the caller gets a
 * picture or a reason, in time. Takes a folder to write in, a helper that
 * misbehaves (decode_helper.c) and the real ones. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../src/decode.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static char png[4200], text[4200];

/* Decode with the bad helper behaving as how; expect want as the reason,
 * within ms. */
static void refused(const char *how, const char *want, int timeout, int ms) {
	char err[256] = "";
	setenv("DECODE_HELPER", how, 1);
	int64_t start = decode_now();
	cairo_surface_t *s = decode_wait(png, DECODE_PNG, 100, start + timeout,
		err, sizeof(err));
	int64_t took = decode_now() - start;
	if (s || !strstr(err, want) || took > ms) {
		fprintf(stderr, "%s: wanted \"%s\" in %d ms, got %s \"%s\" in %d ms\n",
			how, want, ms, s ? "a picture" : "", err, (int)took);
		failures++;
	}
	if (s) {
		cairo_surface_destroy(s);
	}
	/* Each run is collected: no zombies. */
	CHECK(waitpid(-1, NULL, WNOHANG) == -1 && errno == ECHILD);
}

static void test_bad_helper(void) {
	refused("hang", "took too long", 300, 1500);
	refused("spin", "took too long", 300, 1500);
	/* The seconds left before the deadline, rounded up. */
	refused("limits", "cpu 5 core 0", 4900, 4900);
	refused("crash", "it crashed visiwm-decode", 5000, 5000);
#if !defined(__SANITIZE_ADDRESS__)
	refused("eat", "stopped", 5000, 5000);
#endif
	refused("big-file", "stopped", 5000, 5000);
	refused("part", "no answer", 5000, 5000);
	refused("silent", "no answer", 5000, 5000);
	refused("junk", "wrong answer", 5000, 5000);
	refused("no-pixels", "wrong answer", 5000, 5000);
	refused("short", "wrong answer", 5000, 5000);
	refused("too-big", "wrong answer", 5000, 5000);
	refused("negative", "wrong answer", 5000, 5000);
	refused("still-writing", "wrong answer", 5000, 5000);
	refused("rude", "??eeee", 5000, 5000);
	refused("hang", "no time left", 0, 1000);
	setenv("VISIWM_DECODE", "/no/such/helper", 1);
	refused("", "can't run visiwm-decode: No such file", 5000, 5000);
}

/* The picture as decode_start_thumb gives it, or NULL. */
static cairo_surface_t *thumb(int max_side, int px, char *err, size_t len) {
	struct decode_job *job = decode_start_thumb(png, max_side, px, 10, err,
		len);
	if (!job) {
		return NULL;
	}
	int64_t end = decode_now() + 10000;
	while (!decode_read(job) && decode_now() < end) {
		usleep(1000);
	}
	return decode_finish(job, err, len);
}

static void test_thumb(void) {
	char err[256] = "";
	cairo_surface_t *s = thumb(100, 15, err, sizeof(err));
	CHECK(s && cairo_image_surface_get_width(s) == 15 &&
		cairo_image_surface_get_height(s) == 10);
	if (s) {
		CHECK(*(const uint32_t *)cairo_image_surface_get_data(s) ==
			0xffff0000);
		cairo_surface_destroy(s);
	}
	s = thumb(100, 64, err, sizeof(err)); /* never made larger */
	CHECK(s && cairo_image_surface_get_width(s) == 30);
	if (s) {
		cairo_surface_destroy(s);
	}
	/* The limit is on the file's size, not the answer's. */
	CHECK(!thumb(29, 15, err, sizeof(err)) &&
		strstr(err, "it is 30x20, and may be at most 29x29"));
}

static void test_real_helper(const char *program) {
	setenv("VISIWM_DECODE", program, 1);
	char err[256] = "";
	cairo_surface_t *s = decode_wait(png, DECODE_PNG, 100,
		decode_now() + 10000, err, sizeof(err));
	if (!s) {
		fprintf(stderr, "the real helper: %s\n", err);
		failures++;
		return;
	}
	CHECK(cairo_image_surface_get_width(s) == 30);
	CHECK(cairo_image_surface_get_height(s) == 20);
	CHECK(cairo_image_surface_get_format(s) == CAIRO_FORMAT_ARGB32);
	const unsigned char *d = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	CHECK(((const uint32_t *)d)[0] == 0xffff0000);
	CHECK(((const uint32_t *)(d + 19 * stride))[29] == 0xff0000ff);
	/* As any surface: it can be drawn on, and freed. */
	cairo_t *cr = cairo_create(s);
	cairo_paint(cr);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);

	s = decode_wait(png, DECODE_ANY, 100, decode_now() + 10000, err,
		sizeof(err));
	CHECK(s != NULL);
	if (s) {
		cairo_surface_destroy(s);
	}
	CHECK(!decode_wait(png, DECODE_PNG, 29, decode_now() + 10000, err,
		sizeof(err)));
	CHECK(strstr(err, "it is 30x20, and may be at most 29x29"));
	CHECK(!decode_wait(text, DECODE_PNG, 100, decode_now() + 10000, err,
		sizeof(err)));
	CHECK(strstr(err, "not a PNG file"));
	CHECK(!decode_wait("/no/such.png", DECODE_PNG, 100, decode_now() + 10000,
		err, sizeof(err)));
	CHECK(strcmp(err, "file not found") == 0);
}

static cairo_surface_t *icon(const char *app_id, int px) {
	char err[256] = "";
	struct decode_job *job = decode_start_icon(app_id, px, 5, err,
		sizeof(err));
	CHECK(job);
	if (!job) {
		return NULL;
	}
	struct pollfd p = { .fd = decode_fd(job), .events = POLLIN };
	while (!decode_read(job) && poll(&p, 1, 10000) > 0) {
	}
	cairo_surface_t *s = decode_finish(job, err, sizeof(err));
	CHECK(!s == !!err[0]);
	return s;
}

/* An installed app's icon, by what its windows call themselves. */
static void test_icon_helper(const char *dir, const char *helper) {
	char data[4200], apps[4300], file[4400];
	snprintf(data, sizeof(data), "%s/test-icon-%d", dir, getpid());
	snprintf(apps, sizeof(apps), "%s/applications", data);
	snprintf(file, sizeof(file), "%s/org.test.App.desktop", apps);
	mkdir(data, 0700);
	mkdir(apps, 0700);
	FILE *f = fopen(file, "w");
	CHECK(f);
	if (!f) {
		return;
	}
	fprintf(f, "[Desktop Entry]\nType=Application\nName=App\nExec=true\n"
		"Icon=%s\n", png);
	fclose(f);
	setenv("VISIWM_ICON", helper, 1);
	setenv("HOME", data, 1);
	setenv("XDG_DATA_HOME", data, 1);
	setenv("XDG_DATA_DIRS", "/nowhere", 1);
	unsetenv("XDG_CONFIG_HOME");
	cairo_surface_t *s = icon("org.test.App", 40);
	CHECK(s && cairo_image_surface_get_width(s) == 40 &&
		cairo_image_surface_get_height(s) == 40);
	if (s) {
		const unsigned char *row = cairo_image_surface_get_data(s) +
			16 * cairo_image_surface_get_stride(s);
		CHECK(((const unsigned *)(const void *)row)[5] == 0xffff0000);
		cairo_surface_destroy(s);
	}
	/* A window can't name a file to read, nor pass an option. */
	const char *const none[] = {"", png, "../org.test.App", "--help"};
	for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {
		CHECK(!(s = icon(none[i], 40)));
	}
	setenv("VISIWM_ICON", "/nowhere/visiwm-icon", 1);
	char err[256] = "";
	CHECK(!decode_start_icon("org.test.App", 40, 5, err, sizeof(err)) &&
		strstr(err, "can't run visiwm-icon"));
	unlink(file);
	rmdir(apps);
	rmdir(data);
}

int main(int argc, char *argv[]) {
	if (argc != 5) {
		fprintf(stderr, "Usage: %s DIR BAD_HELPER HELPER ICON_HELPER\n",
			argv[0]);
		return 2;
	}
	snprintf(png, sizeof(png), "%s/test-decode-%d.png", argv[1], getpid());
	snprintf(text, sizeof(text), "%s/test-decode-%d.txt", argv[1], getpid());
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 30,
		20);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 0, 0);
	cairo_paint(cr);
	cairo_set_source_rgb(cr, 0, 0, 1);
	cairo_rectangle(cr, 15, 10, 15, 10);
	cairo_fill(cr);
	cairo_destroy(cr);
	CHECK(cairo_surface_write_to_png(s, png) == CAIRO_STATUS_SUCCESS);
	cairo_surface_destroy(s);
	FILE *f = fopen(text, "w");
	fputs("this is not a picture, whatever its name", f);
	fclose(f);

	setenv("VISIWM_DECODE", argv[2], 1);
	test_bad_helper();
	test_real_helper(argv[3]);
	test_thumb();
	test_icon_helper(argv[1], argv[4]);
	unlink(png);
	unlink(text);
	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("decode tests passed\n");
	return 0;
}
