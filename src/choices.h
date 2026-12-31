// SPDX-License-Identifier: GPL-2.0-or-later
/* Choices made in the menus, such as the theme: kept in
 * ~/.config/visiwm/choices.conf, which VisiWM writes and reads after
 * the user's own visiwm.conf, so a choice made in a menu wins. The
 * user's file is never touched. Deleting a line, or the file, goes back to
 * visiwm.conf. */
#ifndef VISIWM_CHOICES_H
#define VISIWM_CHOICES_H

#include <stdbool.h>
#include <stddef.h>

/* The file's path, from XDG_CONFIG_HOME or HOME. */
void choices_path(char *out, size_t len);

/* Set key in section (a nested one written with dots, such as
 * "Wallpaper.eDP-1") to value, or drop it if value is NULL, keeping the
 * file's other choices, but for those in the section forget and the ones
 * nested in it, unless forget is NULL. The file is replaced whole, through a temporary file and a rename. *old gets what
 * the file held before (NULL if there was none), for choices_restore; free
 * it after. False, with a message in err, if it couldn't be written. */
bool choices_set(const char *path, const char *section, const char *key,
	const char *value, const char *forget, char **old, char *err, size_t err_len);

/* Put back what choices_set found: old, or no file if old is NULL. */
bool choices_restore(const char *path, const char *old);

/* What choices.conf holds for section's key: a malloc'd string, or NULL
 * if it holds nothing (the settings are used). */
char *choice_get(const char *section, const char *key);

#endif
