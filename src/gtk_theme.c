// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "gtk_theme.h"
#include "theme.h"

/* How long exiting waits for the script, in ms. */
#define RESTORE_TIMEOUT 2000

/* Where the script is: INVISIWM_GTK_THEME, for tests; or next to this program,
 * as in the build folder; or where it's installed. */
static const char *program(char *buf, size_t size) {
	const char *env = getenv("INVISIWM_GTK_THEME");
	if (env && env[0]) {
		return env;
	}
	char self[4096];
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n > 0) {
		self[n] = '\0';
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = '\0';
			int len = snprintf(buf, size, "%s/invisiwm-gtk-theme", self);
			if (len > 0 && (size_t)len < size && access(buf, X_OK) == 0) {
				return buf;
			}
		}
	}
	return INVISIWM_INSTALLED_GTK_THEME;
}

/* Run the script. In the background it is adopted by init, so it is never
 * left as a zombie; otherwise returns its pid, for the caller to wait for. */
static pid_t run(const char *name, const char *colours, const char *dir,
		bool background) {
	char buf[4200];
	const char *path = program(buf, sizeof(buf));
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log_errno(WLR_ERROR, "fork failed");
		return -1;
	}
	if (pid == 0) {
		setsid();
		sigset_t set;
		sigemptyset(&set);
		sigprocmask(SIG_SETMASK, &set, NULL);
		if (!background || fork() == 0) {
			execl(path, path, name, colours, dir, (void *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (background) {
		waitpid(pid, NULL, 0);
	}
	return pid;
}

void gtk_theme_apply(const struct theme *theme) {
	static char *last;
	const char *name = theme && theme->gtk.name ? theme->gtk.name : "";
	const char *colours = theme && theme->gtk.colours ?
		theme->gtk.colours : "";
	const char *dir = theme && theme->gtk.dir ? theme->gtk.dir : "";
	char *now;
	if (asprintf(&now, "%s\n%s\n%s", name, colours, dir) < 0) {
		return;
	}
	if (last && strcmp(last, now) == 0) {
		free(now);
		return;
	}
	free(last);
	last = now;
	if (name[0]) {
		wlr_log(WLR_INFO, "GTK theme: %s", name);
	}
	run(name, colours, dir, true);
}

void gtk_theme_restore(void) {
	pid_t pid = run("", "", "", false);
	const struct timespec tick = {.tv_nsec = 10 * 1000000};
	for (int ms = 0; pid > 0 && ms < RESTORE_TIMEOUT; ms += 10) {
		if (waitpid(pid, NULL, WNOHANG) != 0) {
			return;
		}
		nanosleep(&tick, NULL);
	}
}
