// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for listing.c. Takes a folder to make its own in. */
#define _GNU_SOURCE
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/listing.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static char base[4096];

static struct listing *list(const char *path, bool nearest) {
	struct listing_job *job = listing_start(path, nearest);
	struct pollfd p = { .fd = listing_fd(job), .events = POLLIN };
	poll(&p, 1, 10000);
	struct listing *l = listing_finish(job);
	if (!l) {
		fprintf(stderr, "%s: no answer\n", path);
		exit(1);
	}
	return l;
}

static const char *at(const char *name) {
	static char path[4400];
	snprintf(path, sizeof(path), "%s/%s", base, name);
	return path;
}

static void touch(const char *name) {
	FILE *f = fopen(at(name), "w");
	if (!f) {
		perror(name);
		exit(1);
	}
	fclose(f);
}

static void expect(const struct listing *l, const char *want) {
	char got[1000] = "";
	for (size_t i = 0; i < l->len; i++) {
		snprintf(got + strlen(got), sizeof(got) - strlen(got), "%s%s%s",
			i ? " " : "", l->entries[i].name,
			l->entries[i].folder ? "/" : "");
	}
	if (strcmp(got, want) != 0) {
		fprintf(stderr, "wanted \"%s\", got \"%s\"\n", want, got);
		failures++;
	}
}

int main(int argc, char *argv[]) {
	snprintf(base, sizeof(base), "%s/listing.XXXXXX", argv[1]);
	if (!mkdtemp(base)) {
		perror(base);
		return 1;
	}
	mkdir(at("z sub"), 0700);
	mkdir(at("a"), 0700);
	mkdir(at("full"), 0700);
	touch("10.png");
	touch("2.PNG");
	touch(".hidden.png");
	touch("notes.txt");
	touch("odd\"$'name.png");
	touch("line\nbreak.png");
	CHECK(symlink("a", at("link")) == 0);
	CHECK(symlink("nowhere", at("dead.png")) == 0);
	mkfifo(at("pipe.png"), 0600);

	struct listing *l = list(base, false);
	CHECK(strcmp(l->dir, base) == 0 && !l->pick && !l->err[0] && !l->cut);
	CHECK(l->folders == 4);
	expect(l, "a/ full/ link/ z sub/ .hidden.png 2.PNG 10.png "
		"odd\"$'name.png");
	listing_free(l);

	/* A file: its folder, and which one it was. */
	l = list(at("10.png"), false);
	CHECK(strcmp(l->dir, base) == 0 && l->pick &&
		strcmp(l->pick, "10.png") == 0 && l->len == 8);
	listing_free(l);

	/* Slashes and dots tidied; a name that only starts with one kept. */
	l = list(at("a//../z sub///"), false);
	CHECK(strcmp(l->dir, at("z sub")) == 0 && l->len == 0 && !l->err[0]);
	listing_free(l);
	l = list("//", false);
	CHECK(strcmp(l->dir, "/") == 0 && l->len > 0);
	listing_free(l);

	/* None there: why, or the nearest one above. */
	l = list(at("no/such"), false);
	CHECK(strstr(l->err, "no such folder") && l->len == 0);
	listing_free(l);
	l = list(at("no/such.png"), true);
	CHECK(strcmp(l->dir, base) == 0 && !l->err[0] && l->len == 8);
	listing_free(l);

	/* Too many: cut. */
	for (int i = 0; i < LISTING_MAX + 5; i++) {
		char name[40];
		snprintf(name, sizeof(name), "full/%d.png", i);
		touch(name);
	}
	l = list(at("full"), false);
	CHECK(l->cut && l->len == LISTING_MAX);
	listing_free(l);

	/* Given up at once, at any moment; the sanitizer looks for leaks. */
	for (int i = 0; i < 200; i++) {
		struct listing_job *job = listing_start(base, false);
		usleep(i * 2);
		listing_free(listing_finish(job));
	}
	usleep(200000);
	CHECK(!listing_start("relative", false));

	char rm[4300];
	snprintf(rm, sizeof(rm), "rm -r '%s'", base);
	CHECK(system(rm) == 0);
	return failures ? 1 : 0;
}
