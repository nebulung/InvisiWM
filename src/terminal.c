// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "terminal.h"
#include "theme.h"

/* Two files, in $XDG_STATE_HOME/visiwm or ~/.local/state/visiwm:
 *
 *   foot-colors.ini      the font, colors and padding. It is there even when there
 *                        are none: foot complains about a missing include.
 *   foot-colours.ini     the same, under its name before 0.1.0, for a foot.ini of
 *                        the user's that includes it. To go in a later release.
 *   config/foot/foot.ini includes the system's foot.ini and the colors.
 *
 * "config" goes first in XDG_CONFIG_DIRS, so foot finds that one unless the
 * user has a foot.ini, which is never touched. */

/* The state folder; false if there is none, or a path that can't stand in a
 * list of folders or a line of foot.ini. */
static bool state_folder(char *out, size_t size) {
	const char *state = getenv("XDG_STATE_HOME");
	const char *home = getenv("HOME");
	int n = -1;
	if (state && state[0] == '/') {
		n = snprintf(out, size, "%s/visiwm", state);
	} else if (home && home[0] == '/') {
		n = snprintf(out, size, "%s/.local/state/visiwm", home);
	}
	return n > 0 && (size_t)n < size && !strpbrk(out, ":\n\"'#");
}

/* Put text in path, making its folders. A reader sees the old file or the
 * new one, never half of one. */
static bool write_file(const char *path, const char *text) {
	char tmp[4300];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *q = tmp + 1; (q = strchr(q, '/')); q++) {
		*q = '\0';
		mkdir(tmp, 0700); /* already there is fine */
		*q = '/';
	}
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	FILE *f = fopen(tmp, "we");
	bool ok = f && fputs(text, f) >= 0;
	if (f && fclose(f) != 0) {
		ok = false;
	}
	ok = ok && rename(tmp, path) == 0;
	if (!ok) {
		wlr_log_errno(WLR_ERROR, "can't write %s", path);
		unlink(tmp);
	}
	return ok;
}

/* Write foot.ini into the config folder and put that first in
 * XDG_CONFIG_DIRS. */
static void set_up(const char *state) {
	char ours[4200], path[4300];
	snprintf(ours, sizeof(ours), "%s/config", state);
	const char *dirs = getenv("XDG_CONFIG_DIRS");
	if (!dirs || !dirs[0]) {
		dirs = "/etc/xdg";
	}
	char *list = strdup(dirs), *system = NULL, *all = NULL, *text = NULL;
	if (!list || !(all = strdup(ours))) {
		goto out;
	}
	char *save;
	for (char *d = strtok_r(list, ":", &save); d;
			d = strtok_r(NULL, ":", &save)) {
		if (strcmp(d, ours) == 0) {
			continue; /* started from inside another VisiWM */
		}
		char *more;
		if (asprintf(&more, "%s:%s", all, d) < 0) {
			goto out;
		}
		free(all);
		all = more;
		snprintf(path, sizeof(path), "%s/foot/foot.ini", d);
		if (!system && d[0] == '/' && access(path, R_OK) == 0) {
			system = strdup(path);
		}
	}
	if (asprintf(&text, "# Written by VisiWM. Your own goes in "
			"~/.config/foot/foot.ini.\n%s%s%sinclude=%s/foot-colors.ini\n",
			system ? "include=" : "", system ? system : "",
			system ? "\n" : "", state) < 0) {
		text = NULL;
		goto out;
	}
	snprintf(path, sizeof(path), "%s/foot/foot.ini", ours);
	if (write_file(path, text)) {
		setenv("XDG_CONFIG_DIRS", all, true);
	}
out:
	free(list);
	free(system);
	free(all);
	free(text);
}

static unsigned hex(struct theme_color c) {
	return (unsigned)(c.r * 255 + 0.5) << 16 |
		(unsigned)(c.g * 255 + 0.5) << 8 | (unsigned)(c.b * 255 + 0.5);
}

/* The options changed names over time, and foot prints an error into every new
 * window for each it doesn't know, so it gets only those of its version. */
enum {
	FOOT_1_23 = 123, /* the cursor's color in [colors], centered padding */
	FOOT_1_26 = 126, /* [colors-dark] for [colors], which 1.28 drops */
};

static int64_t now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The installed foot's version, 1.16.2 as 116. Asked anew each time, as it can
 * be updated meanwhile. FOOT_1_23 if it doesn't say within a second. */
static int foot_version(void) {
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0) {
		return FOOT_1_23;
	}
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		int null = open("/dev/null", O_RDWR | O_CLOEXEC);
		dup2(null, STDIN_FILENO);
		dup2(null, STDERR_FILENO);
		dup2(fds[1], STDOUT_FILENO);
		execlp("foot", "foot", "--version", (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	char said[128];
	size_t len = 0;
	int64_t end = now_ms() + 1000, left;
	while (pid > 0 && len < sizeof(said) - 1 && (left = end - now_ms()) > 0) {
		struct pollfd p = { .fd = fds[0], .events = POLLIN };
		if (poll(&p, 1, left) <= 0) {
			continue;
		}
		ssize_t n = read(fds[0], said + len, sizeof(said) - 1 - len);
		if (n <= 0) {
			break;
		}
		len += n;
		if (memchr(said + len - n, '\n', n)) {
			break;
		}
	}
	said[len] = '\0';
	close(fds[0]);
	if (pid > 0) {
		kill(pid, SIGKILL);
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
		}
	}
	unsigned major, minor;
	if (sscanf(said, "foot version: %3u.%3u", &major, &minor) != 2 ||
			minor > 99) {
		return FOOT_1_23;
	}
	return major * 100 + minor;
}

/* foot takes these two only as a pair; the half that is missing is the
 * terminal's own text or background, or foot's. */
static void write_pair(FILE *f, const struct theme *t, const char *format,
		enum theme_terminal_color under, enum theme_terminal_color text) {
	const struct theme_color *c = t->terminal.color;
	const bool *set = t->terminal.set;
	if (!set[under] && !set[text]) {
		return;
	}
	unsigned u = set[under] ? hex(c[under]) : set[THEME_TERMINAL_TEXT] ?
		hex(c[THEME_TERMINAL_TEXT]) : 0xffffff;
	unsigned x = set[text] ? hex(c[text]) : set[THEME_TERMINAL_BACKGROUND] ?
		hex(c[THEME_TERMINAL_BACKGROUND]) : 0x242424;
	fprintf(f, format, x, u);
}

static void write_colors(FILE *f, const struct theme *t, int version) {
	const struct theme_color *c = t->terminal.color;
	const bool *set = t->terminal.set;
	if (version < FOOT_1_23) {
		fputs("[cursor]\n", f);
		write_pair(f, t, "color=%06x %06x\n", THEME_TERMINAL_CURSOR,
			THEME_TERMINAL_CURSOR_TEXT);
	}
	fputs(version < FOOT_1_26 ? "[colors]\n" : "[colors-dark]\n", f);
	if (set[THEME_TERMINAL_BACKGROUND]) {
		int a = c[THEME_TERMINAL_BACKGROUND].a * 1000 + 0.5;
		/* Not %f, which would follow the locale. */
		fprintf(f, "background=%06x\nalpha=%d.%03d\n",
			hex(c[THEME_TERMINAL_BACKGROUND]), a / 1000, a % 1000);
	}
	if (set[THEME_TERMINAL_TEXT]) {
		fprintf(f, "foreground=%06x\n", hex(c[THEME_TERMINAL_TEXT]));
	}
	if (version >= FOOT_1_23) {
		write_pair(f, t, "cursor=%06x %06x\n", THEME_TERMINAL_CURSOR,
			THEME_TERMINAL_CURSOR_TEXT);
	}
	write_pair(f, t, "selection-foreground=%06x\nselection-background=%06x\n",
		THEME_TERMINAL_SELECTION, THEME_TERMINAL_SELECTION_TEXT);
	for (int i = 0; i < 16; i++) {
		if (set[THEME_TERMINAL_BLACK + i]) {
			fprintf(f, "%s%d=%06x\n", i < 8 ? "regular" : "bright", i % 8,
				hex(c[THEME_TERMINAL_BLACK + i]));
		}
	}
}

/* The font, with the system's monospace as the second choice of family for the
 * first in the list. Without it a font that isn't installed becomes the
 * default sans, whose letters differ in width. */
static void write_font(FILE *f, const char *font) {
	size_t name = 0;
	while (font[name] && font[name] != ':' && font[name] != ',') {
		name += font[name] == '\\' && font[name + 1] ? 2 : 1;
	}
	fprintf(f, "font=%.*s:family=monospace%s\n", (int)name, font, font + name);
}

void terminal_apply(const struct theme *theme, const char *font) {
	static bool ready;
	char state[4096], path[4200];
	if (!state_folder(state, sizeof(state))) {
		return;
	}
	char *text = NULL;
	size_t len;
	FILE *f = open_memstream(&text, &len);
	if (!f) {
		return;
	}
	fputs("# Written by VisiWM from the theme and visiwm.conf.\n[main]\n", f);
	if (font) {
		write_font(f, font);
	}
	bool pad = theme && theme->terminal.pad_x >= 0, any = false;
	for (int i = 0; theme && i < THEME_TERMINAL_COLORS; i++) {
		any = any || theme->terminal.set[i];
	}
	int version = pad || any ? foot_version() : 0;
	if (pad) {
		/* What is left over beside whole letters is shared out evenly in a
		 * maximized or fullscreen window, as foot does on its own. */
		fprintf(f, "pad=%dx%d%s\n", theme->terminal.pad_x,
			theme->terminal.pad_y, version < FOOT_1_23 ? "" :
			" center-when-maximized-and-fullscreen");
	}
	if (any) {
		write_colors(f, theme, version);
	}
	bool ok = fclose(f) == 0;
	if (ok) {
		snprintf(path, sizeof(path), "%s/foot-colours.ini", state);
		write_file(path, text);
		snprintf(path, sizeof(path), "%s/foot-colors.ini", state);
		ok = write_file(path, text);
	}
	free(text);
	if (ok && !ready) {
		ready = true;
		set_up(state);
	}
}
