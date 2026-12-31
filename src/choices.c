// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "choices.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "conf.h"

/* The file is ours, so it stays small: anything bigger isn't read. */
#define CHOICES_MAX_BYTES (64 * 1024)

void choices_path(char *out, size_t len) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(out, len, "%s/visiwm/choices.conf", xdg);
	} else {
		snprintf(out, len, "%s/.config/visiwm/choices.conf",
			home ? home : "");
	}
}

static char *read_all(const char *path) {
	/* Non-blocking, so opening a FIFO doesn't wait for a writer. */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	struct stat st;
	FILE *f = fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ?
		fdopen(fd, "r") : NULL;
	if (!f) {
		if (fd >= 0) {
			close(fd);
		}
		return NULL;
	}
	char *buf = malloc(CHOICES_MAX_BYTES + 1);
	size_t n = fread(buf, 1, CHOICES_MAX_BYTES + 1, f);
	fclose(f);
	if (n > CHOICES_MAX_BYTES) {
		n = 0; /* not ours any more: start again */
	}
	buf[n] = '\0';
	return buf;
}

static void write_quoted(FILE *f, const char *s) {
	fputc('"', f);
	for (; *s; s++) {
		if (*s == '"' || *s == '\\' || *s == '$') {
			fputc('\\', f);
		}
		if (*s != '\n' && *s != '\r') {
			fputc(*s, f);
		}
	}
	fputc('"', f);
}

/* One line: Section { Nested { Key = "value" } }. */
static void write_entry(FILE *f, const char *section, const char *key,
		const char *value) {
	int depth = 0;
	const char *p = section;
	while (*p) {
		const char *dot = strchr(p, '.');
		size_t n = dot ? (size_t)(dot - p) : strlen(p);
		fprintf(f, "%.*s { ", (int)n, p);
		depth++;
		p += n + (dot ? 1 : 0);
	}
	fprintf(f, "%s = ", key);
	write_quoted(f, value);
	for (int i = 0; i < depth; i++) {
		fputs(" }", f);
	}
	fputc('\n', f);
}

/* Make the folders path's file goes in, private to the user. */
static void make_folders(const char *path) {
	char dir[4200];
	snprintf(dir, sizeof(dir), "%s", path);
	for (char *q = dir + 1; (q = strchr(q, '/')); q++) {
		*q = '\0';
		mkdir(dir, 0700); /* already there is fine */
		*q = '/';
	}
}

static void ignore_warning(void *data, const char *name, int line,
		const char *msg) {
	(void)data, (void)name, (void)line, (void)msg;
}

/* section is outer, or nested in it. */
static bool section_in(const char *section, const char *outer) {
	size_t n = strlen(outer);
	return strncasecmp(section, outer, n) == 0 &&
		(section[n] == '\0' || section[n] == '.');
}

bool choices_set(const char *path, const char *section, const char *key,
		const char *value, const char *forget, char **old, char *err,
		size_t err_len) {
	*old = read_all(path);
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	if (*old) {
		conf_add_string(&conf, *old, path, ignore_warning, NULL);
	}
	char tmp[4200];
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	make_folders(path);
	FILE *f = fopen(tmp, "w");
	if (!f) {
		snprintf(err, err_len, "can't write %s: %s", tmp, strerror(errno));
		conf_finish(&conf);
		return false;
	}
	fputs("# Choices made in VisiWM's menus. VisiWM writes this file\n"
		"# and reads it after visiwm.conf, so these win. Delete a line,\n"
		"# or the file, to go back to visiwm.conf.\n", f);
	for (size_t i = 0; i < conf.len; i++) {
		const struct conf_entry *e = &conf.entries[i];
		if ((strcasecmp(e->section, section) == 0 &&
				strcasecmp(e->key, key) == 0) ||
				(forget && section_in(e->section, forget))) {
			continue;
		}
		write_entry(f, e->section, e->key, e->value);
	}
	if (value) {
		write_entry(f, section, key, value);
	}
	conf_finish(&conf);
	bool ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) {
		snprintf(err, err_len, "can't write %s: %s", path, strerror(errno));
		unlink(tmp);
		return false;
	}
	return true;
}

bool choices_restore(const char *path, const char *old) {
	if (!old) {
		return unlink(path) == 0 || errno == ENOENT;
	}
	FILE *f = fopen(path, "w");
	if (!f) {
		return false;
	}
	fputs(old, f);
	return fclose(f) == 0;
}

char *choice_get(const char *section, const char *key) {
	char path[4096];
	choices_path(path, sizeof(path));
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	char *found = NULL;
	if (conf_add_file(&conf, path, NULL, NULL)) {
		for (size_t i = 0; i < conf.len; i++) {
			if (strcasecmp(conf.entries[i].section, section) == 0 &&
					strcasecmp(conf.entries[i].key, key) == 0) {
				free(found);
				found = strdup(conf.entries[i].value);
			}
		}
	}
	conf_finish(&conf);
	return found;
}
