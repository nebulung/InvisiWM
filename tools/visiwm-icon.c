// SPDX-License-Identifier: GPL-2.0-or-later
/* Finds the icon of a window's app for VisiWM's Alt-Tab, in the installed
 * apps' .desktop files and icon themes. src/decode.h says how it is run.
 * Those files are any package's, so VisiWM never reads them itself, and
 * limits this program's memory and time. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "../bar/icons.h"
#include "../src/apps.h"
#include "decode_reply.h"

/* As on the systembar's window buttons: the app's icon; one called what the
 * window calls itself; or the one for any app. */
static cairo_surface_t *find(const char *app_id, int px) {
	struct icons *icons = icons_create(NULL);
	struct app_list list = {0};
	apps_load(&list);
	const struct app *a = app_of_window(&list, app_id);
	cairo_surface_t *s = a && a->icon ? icons_get(icons, a->icon, px) : NULL;
	/* A window may call itself anything: never a path. */
	if (!s && app_id[0] && !strchr(app_id, '/')) {
		s = icons_get(icons, app_id, px);
		if (!s) {
			char lower[256];
			size_t n = strlen(app_id);
			for (size_t i = 0; i <= n && n < sizeof(lower); i++) {
				char c = app_id[i];
				lower[i] = c >= 'A' && c <= 'Z' ? c + 32 : c;
			}
			s = n < sizeof(lower) ? icons_get(icons, lower, px) : NULL;
		}
	}
	s = s ? s : icons_get(icons, "application-x-executable", px);
	return s ? s : icons_get(icons, "application-default-icon", px);
}

int main(int argc, char *argv[]) {
	int px = argc == 3 ? atoi(argv[1]) : 0;
	if (px < 1 || px > DECODE_MAX_ICON || isatty(1)) {
		fprintf(stderr, "visiwm-icon is run by VisiWM, to find icons\n");
		return 2;
	}
	/* Not to outlive VisiWM, and never to gain rights. */
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	char err[200] = "there is none";
	return decode_answer(find(argv[2], px), err);
}
