// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the lists of apps kept in files. */
#include "../bar/app_ids.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define MAX 4
static char *ids[MAX];
static int n;

static bool holds(const char *want) {
	char *text = app_ids_print(ids, n);
	bool same = strcmp(text, want) == 0;
	if (!same) {
		fprintf(stderr, "holds:\n%s", text);
	}
	free(text);
	return same;
}

int main(int argc, char *argv[]) {
	char path[4096];
	snprintf(path, sizeof(path), "%s/app-ids-%d", argc > 1 ? argv[1] : ".",
		(int)getpid());
	app_ids_load(ids, &n, MAX, path);
	CHECK(n == 0 && holds(""));
	FILE *f = fopen(path, "w");
	fputs("# a word\nb.desktop\r\n\na b.desktop\nb.desktop\nc\nd\ne\n", f);
	fclose(f);
	app_ids_load(ids, &n, MAX, path);
	CHECK(holds("b.desktop\na b.desktop\nc\nd\n"));  /* once each, and MAX */
	CHECK(!app_ids_toggle(ids, &n, MAX, "e") && n == MAX);
	app_ids_move(ids, n, 0, 3);
	CHECK(holds("a b.desktop\nc\nd\nb.desktop\n"));
	app_ids_move(ids, n, 2, 1);
	app_ids_move(ids, n, 0, -1);
	app_ids_move(ids, n, 3, 4);
	CHECK(holds("a b.desktop\nd\nc\nb.desktop\n"));
	CHECK(app_ids_toggle(ids, &n, MAX, "d") && app_ids_find(ids, n, "d") < 0);
	CHECK(app_ids_toggle(ids, &n, MAX, "e") && app_ids_find(ids, n, "e") == 3);
	unlink(path);
	/* No file, or a folder in its place: an empty list. */
	app_ids_load(ids, &n, MAX, path);
	CHECK(n == 0);
	app_ids_load(ids, &n, MAX, argc > 1 ? argv[1] : ".");
	CHECK(n == 0);
	return failures != 0;
}
