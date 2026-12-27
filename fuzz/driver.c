// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
/* Runs a fuzz target without libFuzzer, for compilers that lack it.
 *
 *   fuzz_x FILE|DIR...            run each file once (the seed corpus, as
 *                                 a test; a crash or abort fails it)
 *   fuzz_x -mutate SECONDS DIR... mutate the files at random for that
 *                                 long; the input being run is written to
 *                                 ./fuzz-crash first, so a crash leaves it
 *
 * The mutator is crude (flips, inserts, deletes, repeats and splices of
 * the seeds) but with ASan and UBSan it finds shallow bugs; libFuzzer
 * (-Dfuzz=libfuzzer, with clang) is the real thing. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "fuzz.h"

#define MAX_INPUT (1 << 20)

struct blob {
	uint8_t *data;
	size_t size;
};

static struct blob *seeds;
static size_t nseeds;

static void add_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) {
		return;
	}
	uint8_t *data = malloc(MAX_INPUT);
	size_t n = fread(data, 1, MAX_INPUT, f);
	fclose(f);
	seeds = realloc(seeds, (nseeds + 1) * sizeof(*seeds));
	seeds[nseeds++] = (struct blob){data, n};
}

static void add_path(const char *path) {
	struct stat st;
	if (stat(path, &st) != 0) {
		fprintf(stderr, "%s: not found\n", path);
		exit(2);
	}
	if (!S_ISDIR(st.st_mode)) {
		add_file(path);
		return;
	}
	DIR *d = opendir(path);
	struct dirent *de;
	while (d && (de = readdir(d))) {
		if (de->d_name[0] == '.') {
			continue;
		}
		char p[4096];
		snprintf(p, sizeof(p), "%s/%s", path, de->d_name);
		add_path(p);
	}
	if (d) {
		closedir(d);
	}
}

static uint64_t rng = 88172645463325252ull;

static uint64_t next(void) {
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng;
}

/* A few random changes to b, at most MAX_INPUT long. */
static void mutate(struct blob *b) {
	static const char *const words[] = {"{", "}", "\"", "=", "\n", "INCLUDE",
		"$", "%", "#", "\\", ";", "-1", "99999999999", "\xff", "\0",
		"Mod+", "ShowMenu", "If", "ForEach", "Variant", "Picture", " "};
	int changes = 1 + (int)(next() % 8);
	for (int c = 0; c < changes; c++) {
		size_t at = b->size ? next() % (b->size + 1) : 0;
		switch (next() % 6) {
		case 0:  /* flip a byte */
			if (b->size) {
				b->data[at % b->size] ^= (uint8_t)(1u << (next() % 8));
			}
			break;
		case 1:  /* a random byte */
			if (b->size) {
				b->data[at % b->size] = (uint8_t)next();
			}
			break;
		case 2: {  /* delete a run */
			size_t n = 1 + next() % 16;
			if (at + n <= b->size) {
				memmove(b->data + at, b->data + at + n, b->size - at - n);
				b->size -= n;
			}
			break;
		}
		case 3: {  /* insert a word that means something to a parser */
			const char *w = words[next() % (sizeof(words) / sizeof(words[0]))];
			size_t n = strlen(w) ? strlen(w) : 1;
			if (b->size + n < MAX_INPUT) {
				memmove(b->data + at + n, b->data + at, b->size - at);
				memcpy(b->data + at, w, n);
				b->size += n;
			}
			break;
		}
		case 4: {  /* repeat a run */
			size_t n = 1 + next() % 64;
			if (at + n <= b->size && b->size + n < MAX_INPUT) {
				memmove(b->data + at + n, b->data + at, b->size - at);
				b->size += n;
			}
			break;
		}
		default: {  /* splice in part of another seed */
			const struct blob *o = &seeds[next() % nseeds];
			if (o->size) {
				size_t from = next() % o->size;
				size_t n = 1 + next() % (o->size - from);
				if (b->size + n < MAX_INPUT) {
					memmove(b->data + at + n, b->data + at, b->size - at);
					memcpy(b->data + at, o->data + from, n);
					b->size += n;
				}
			}
			break;
		}
		}
	}
}

int main(int argc, char **argv) {
	int first = 1;
	double seconds = 0;
	if (argc > 2 && strcmp(argv[1], "-mutate") == 0) {
		seconds = atof(argv[2]);
		first = 3;
	}
	for (int i = first; i < argc; i++) {
		add_path(argv[i]);
	}
	if (!nseeds) {
		fprintf(stderr, "no inputs\n");
		return 2;
	}
	for (size_t i = 0; i < nseeds; i++) {
		LLVMFuzzerTestOneInput(seeds[i].data, seeds[i].size);
	}
	if (seconds <= 0) {
		printf("ran %zu inputs\n", nseeds);
		for (size_t i = 0; i < nseeds; i++) {
			free(seeds[i].data);
		}
		free(seeds);
		return 0;
	}
	rng ^= (uint64_t)time(NULL);
	struct blob b = {malloc(MAX_INPUT), 0};
	time_t end = time(NULL) + (time_t)seconds;
	unsigned long runs = 0;
	while (time(NULL) < end) {
		const struct blob *s = &seeds[next() % nseeds];
		memcpy(b.data, s->data, s->size);
		b.size = s->size;
		mutate(&b);
		FILE *f = fopen("fuzz-crash", "wb");
		if (f) {
			fwrite(b.data, 1, b.size, f);
			fclose(f);
		}
		LLVMFuzzerTestOneInput(b.data, b.size);
		runs++;
	}
	remove("fuzz-crash");
	free(b.data);
	for (size_t i = 0; i < nseeds; i++) {
		free(seeds[i].data);
	}
	free(seeds);
	printf("%lu runs, no crash\n", runs);
	return 0;
}
