// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the remembered windows' file. The argument is a folder to
 * write in. */
#define _POSIX_C_SOURCE 200809L
#include "../src/remember.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static char dir[4096], path[4200];

static void write_file(const char *text) {
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void test_path(void) {
	char p[256], small[8];
	setenv("XDG_STATE_HOME", "/s", 1);
	setenv("HOME", "/h", 1);
	CHECK(remember_path(p, sizeof(p), false) &&
		strcmp(p, "/s/invisiwm/windows") == 0);
	CHECK(remember_path(p, sizeof(p), true) &&
		strcmp(p, "/s/invisiwm/windows-nested") == 0);
	CHECK(!remember_path(small, sizeof(small), false));
	unsetenv("XDG_STATE_HOME");
	CHECK(remember_path(p, sizeof(p), false) &&
		strcmp(p, "/h/.local/state/invisiwm/windows") == 0);
	unsetenv("HOME");
	CHECK(!remember_path(p, sizeof(p), false));
}

static void test_keep(void) {
	struct remembered a = {640, 480, -5, 30, "DP-1"},
		b = {300, 200, 10, 20, "HDMI-A-1"}, r;
	CHECK(!remember_find(path, "foot", &r)); /* no file yet */
	CHECK(remember_put(path, "foot", &a)); /* makes the folder */
	CHECK(remember_put(path, "an app", &b));
	CHECK(remember_find(path, "foot", &r) && r.width == 640 &&
		r.height == 480 && r.x == -5 && r.y == 30 &&
		strcmp(r.monitor, "DP-1") == 0);
	CHECK(remember_find(path, "an app", &r) && r.width == 300);
	CHECK(!remember_find(path, "Foot", &r) && !remember_find(path, "", &r) &&
		!remember_find(path, NULL, &r));
	a.width = 700;
	CHECK(remember_put(path, "foot", &a));
	CHECK(remember_find(path, "foot", &r) && r.width == 700);
	CHECK(remember_find(path, "an app", &r) && r.x == 10);
	struct stat st;
	CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
}

static void test_refused(void) {
	struct remembered ok = {300, 200, 0, 0, "DP-1"}, bad = ok, r;
	char longer[400];
	memset(longer, 'a', sizeof(longer) - 1);
	longer[sizeof(longer) - 1] = '\0';
	CHECK(!remember_put(path, NULL, &ok) && !remember_put(path, "", &ok));
	CHECK(!remember_put(path, longer, &ok));
	CHECK(!remember_put(path, "two\nlines", &ok));
	CHECK(!remember_put(path, "a\ttab", &ok));
	bad.width = 0;
	CHECK(!remember_put(path, "x", &bad));
	bad = ok;
	bad.monitor[0] = '\0';
	CHECK(!remember_put(path, "x", &bad));
	CHECK(remember_find(path, "foot", &r)); /* the file is untouched */
	CHECK(!remember_put("/proc/nowhere/windows", "x", &ok));
}

static void test_bad_file(void) {
	struct remembered r;
	write_file("rubbish\n\n1\t2\n300\t200\t1\t2\tDP-1\n"
		"0\t200\t1\t2\tDP-1\tzero\n300\t200\t1\t2\t\tnowhere\n"
		"99999999999999999999\t200\t1\t2\tDP-1\thuge\n"
		"300\t-9\t1\t2\tDP-1\tnegative\n300\t200\t1\t2\tDP-1\tgood");
	CHECK(!remember_find(path, "zero", &r));
	CHECK(!remember_find(path, "nowhere", &r));
	CHECK(!remember_find(path, "huge", &r));
	CHECK(!remember_find(path, "negative", &r));
	CHECK(remember_find(path, "good", &r) && r.y == 2);
	/* Not a file at all. */
	unlink(path);
	CHECK(mkfifo(path, 0600) == 0);
	CHECK(!remember_find(path, "good", &r)); /* and doesn't hang */
	unlink(path);
}

static void test_many(void) {
	struct remembered p = {300, 200, 0, 0, "DP-1"}, r;
	char app[32];
	for (int i = 0; i < REMEMBER_MAX_APPS + 5; i++) {
		snprintf(app, sizeof(app), "app%d", i);
		CHECK(remember_put(path, app, &p));
	}
	CHECK(!remember_find(path, "app4", &r)); /* the oldest went */
	CHECK(remember_find(path, "app5", &r));
	CHECK(remember_find(path, app, &r));
}

int main(int argc, char **argv) {
	snprintf(dir, sizeof(dir), "%s/remember.XXXXXX", argc > 1 ? argv[1] : ".");
	if (!mkdtemp(dir)) {
		perror(dir);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/state/windows", dir);
	test_path();
	test_keep();
	test_refused();
	test_bad_file();
	test_many();
	unlink(path);
	char sub[4200];
	snprintf(sub, sizeof(sub), "%s/state", dir);
	rmdir(sub);
	CHECK(rmdir(dir) == 0); /* nothing else was left behind */
	if (failures) {
		return 1;
	}
	printf("remember: all passed\n");
	return 0;
}
