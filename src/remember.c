// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "remember.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define APP_MAX 200                 /* bytes in an app's name */
#define FILE_MAX_BYTES (128 * 1024) /* ours stays well below */
#define SIZE_LIMIT 32767
#define PLACE_LIMIT 65535

bool remember_path(char *out, size_t size, bool nested) {
	const char *state = getenv("XDG_STATE_HOME");
	const char *home = getenv("HOME");
	const char *name = nested ? "windows-nested" : "windows";
	int n = -1;
	if (state && state[0] == '/') {
		n = snprintf(out, size, "%s/invisiwm/%s", state, name);
	} else if (home && home[0] == '/') {
		n = snprintf(out, size, "%s/.local/state/invisiwm/%s", home, name);
	}
	return n > 0 && (size_t)n < size;
}

/* The whole file, or NULL. Free it after. */
static char *read_all(const char *path) {
	/* Non-blocking, so opening a FIFO doesn't wait for a writer. */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		return NULL;
	}
	struct stat st;
	FILE *f = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
		st.st_size <= FILE_MAX_BYTES ? fdopen(fd, "r") : NULL;
	if (!f) {
		close(fd);
		return NULL;
	}
	char *buf = malloc(FILE_MAX_BYTES + 1);
	if (buf) {
		buf[fread(buf, 1, FILE_MAX_BYTES, f)] = '\0';
	}
	fclose(f);
	return buf;
}

/* A name that fits in a line's field. */
static bool good_name(const char *s, size_t max) {
	size_t n = 0;
	for (; s && s[n]; n++) {
		if ((unsigned char)s[n] < 0x20 || n >= max) {
			return false;
		}
	}
	return n > 0;
}

static bool good_place(const struct remembered *r) {
	return r->width >= 1 && r->width <= SIZE_LIMIT &&
		r->height >= 1 && r->height <= SIZE_LIMIT &&
		r->x >= -PLACE_LIMIT && r->x <= PLACE_LIMIT &&
		r->y >= -PLACE_LIMIT && r->y <= PLACE_LIMIT &&
		good_name(r->monitor, sizeof(r->monitor) - 1);
}

/* Read a number and the tab after it. */
static bool number(const char **s, int *out) {
	char *end;
	errno = 0;
	long n = strtol(*s, &end, 10);
	if (end == *s || *end != '\t' || errno || n < -PLACE_LIMIT ||
			n > PLACE_LIMIT) {
		return false;
	}
	*out = (int)n;
	*s = end + 1;
	return true;
}

/* Read a line. Returns the app's name inside it, or NULL if the line is no
 * good. */
static const char *parse_line(const char *line, struct remembered *r) {
	if (!number(&line, &r->width) || !number(&line, &r->height) ||
			!number(&line, &r->x) || !number(&line, &r->y)) {
		return NULL;
	}
	size_t n = strcspn(line, "\t");
	if (line[n] != '\t' || n >= sizeof(r->monitor)) {
		return NULL;
	}
	memcpy(r->monitor, line, n);
	r->monitor[n] = '\0';
	const char *app = line + n + 1;
	return good_place(r) && good_name(app, APP_MAX) ? app : NULL;
}

/* The next line of *text, cut off there, or NULL at the end. */
static char *next_line(char **text) {
	char *line = *text;
	if (!line || !*line) {
		return NULL;
	}
	char *end = strchr(line, '\n');
	if (end) {
		*end = '\0';
	}
	*text = end ? end + 1 : NULL;
	return line;
}

bool remember_find(const char *path, const char *app, struct remembered *out) {
	char *text = read_all(path), *rest = text, *line;
	bool found = false;
	while (!found && (line = next_line(&rest))) {
		struct remembered r;
		const char *name = parse_line(line, &r);
		if (name && app && strcmp(name, app) == 0) {
			*out = r;
			found = true;
		}
	}
	free(text);
	return found;
}

static void write_line(FILE *f, const struct remembered *r, const char *app) {
	fprintf(f, "%d\t%d\t%d\t%d\t%s\t%s\n", r->width, r->height, r->x, r->y,
		r->monitor, app);
}

bool remember_put(const char *path, const char *app,
		const struct remembered *r) {
	char tmp[4300];
	if (!good_name(app, APP_MAX) || !good_place(r) ||
			strlen(path) + sizeof(".new") > sizeof(tmp)) {
		return false;
	}
	/* The folders it goes in, private to the user. */
	strcpy(tmp, path);
	for (char *q = tmp + 1; (q = strchr(q, '/')); q++) {
		*q = '\0';
		mkdir(tmp, 0700); /* already there is fine */
		*q = '/';
	}
	strcat(tmp, ".new");
	/* It says which apps are used: for the user's eyes only. */
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!f) {
		if (fd >= 0) {
			close(fd);
		}
		return false;
	}
	write_line(f, r, app);
	char *text = read_all(path), *rest = text, *line;
	for (int n = 1; n < REMEMBER_MAX_APPS && (line = next_line(&rest));) {
		struct remembered old;
		const char *name = parse_line(line, &old);
		if (name && strcmp(name, app) != 0) {
			write_line(f, &old, name);
			n++;
		}
	}
	free(text);
	bool ok = !ferror(f);
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return false;
	}
	return true;
}
