// SPDX-License-Identifier: GPL-2.0-or-later
/* The installed apps, read from their .desktop files, for the systembar's
 * start menu. Any package can install such a file, so its text is treated as
 * hostile: sizes are capped, names must be UTF-8, and a command is split into
 * arguments here and never given to a shell. */
#ifndef VISIWM_APPS_H
#define VISIWM_APPS_H

#include <stdbool.h>
#include <stddef.h>

#define APPS_MAX 4096              /* files looked at, all folders together */
#define APPS_MAX_FILE (256 * 1024) /* bytes in one file */
#define APPS_MAX_VALUE 4096        /* bytes in one value */
#define APPS_MAX_ARGS 256          /* arguments in one command */

enum app_category {
	APP_INTERNET, APP_OFFICE, APP_GRAPHICS, APP_MULTIMEDIA, APP_GAMES,
	APP_DEVELOPMENT, APP_EDUCATION, APP_ACCESSORIES, APP_SETTINGS,
	APP_SYSTEM, APP_OTHER, APP_CATEGORIES
};

struct app {
	char *id;        /* "org.foo.Bar.desktop"; folders become "org-" */
	char *file;      /* the file's full path */
	char *name;      /* in the user's language where the file has it */
	char *generic, *keywords;  /* the same; may be NULL */
	char *exec;      /* as in the file, see app_argv */
	char *icon;      /* a name in the icon theme or a full path, or NULL */
	char *path;      /* the folder to start in, or NULL */
	char *try_exec;  /* a program that must be there, or NULL */
	char *wm_class;  /* what its windows call themselves, or NULL */
	bool terminal;
	enum app_category category;
};

struct app_list {
	struct app *apps;  /* sorted by name */
	size_t len;
};

const char *app_category_name(enum app_category category);

/* One file's text. False, with *app empty, for a file that isn't a usable
 * app or asks not to be shown. locale is as in $LANG and desktop as in
 * $XDG_CURRENT_DESKTOP; either may be NULL. Doesn't look at TryExec. */
bool app_parse(struct app *app, const char *text, size_t size,
	const char *id, const char *file, const char *locale,
	const char *desktop);
void app_finish(struct app *app);

/* The app's command as arguments, NULL at the end; free with app_argv_free.
 * No files are given to it, so %f, %u and the like go away. NULL if the
 * command is malformed. */
char **app_argv(const struct app *app);
void app_argv_free(char **argv);

/* Reads applications/ in $XDG_DATA_HOME and each of $XDG_DATA_DIRS. A file
 * in an earlier folder replaces one of the same id in a later one, also to
 * hide it. */
void apps_load(struct app_list *list);
void apps_finish(struct app_list *list);

/* The app a window belongs to, by the app_id (or X11 class) the window gives
 * itself; NULL if none is known by it. */
const struct app *app_of_window(const struct app_list *list,
	const char *app_id);

/* Starts the app on its own, no child of ours. One that wants a terminal is
 * run as "terminal -e command". False if it couldn't be started. */
bool app_start(const struct app *app, const char *terminal);

#endif
