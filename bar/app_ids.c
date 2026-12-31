// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "app_ids.h"

void app_ids_clear(char **ids, int *n) {
	while (*n > 0) {
		free(ids[--*n]);
	}
}

int app_ids_find(char *const *ids, int n, const char *id) {
	for (int i = 0; i < n; i++) {
		if (strcmp(ids[i], id) == 0) {
			return i;
		}
	}
	return -1;
}

void app_ids_load(char **ids, int *n, int max, const char *path) {
	app_ids_clear(ids, n);
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	FILE *f = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ?
		fdopen(fd, "r") : NULL;
	if (!f) {
		if (fd >= 0) {
			close(fd);
		}
		return;
	}
	char line[1024];
	while (*n < max && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] && line[0] != '#' && app_ids_find(ids, *n, line) < 0) {
			char *id = strdup(line);
			if (id) {
				ids[(*n)++] = id;
			}
		}
	}
	fclose(f);
}

char *app_ids_print(char *const *ids, int n) {
	size_t size = 1;
	for (int i = 0; i < n; i++) {
		size += strlen(ids[i]) + 1;
	}
	char *text = calloc(1, size);
	for (int i = 0, o = 0; text && i < n; i++) {
		o += sprintf(text + o, "%s\n", ids[i]);
	}
	return text;
}

bool app_ids_toggle(char **ids, int *n, int max, const char *id) {
	int at = app_ids_find(ids, *n, id);
	if (at >= 0) {
		free(ids[at]);
		--*n;
		memmove(&ids[at], &ids[at + 1], (size_t)(*n - at) * sizeof(ids[0]));
		return true;
	}
	char *copy = *n < max ? strdup(id) : NULL;
	if (copy) {
		ids[(*n)++] = copy;
	}
	return copy != NULL;
}

void app_ids_move(char **ids, int n, int from, int to) {
	if (from < 0 || from >= n || to < 0 || to >= n) {
		return;
	}
	char *id = ids[from];
	int step = to > from ? 1 : -1;
	for (int i = from; i != to; i += step) {
		ids[i] = ids[i + step];
	}
	ids[to] = id;
}
