// SPDX-License-Identifier: GPL-2.0-or-later
/* A list of apps kept in a file, an id ("org.foo.Bar.desktop") on each line:
 * those pinned in the start menu, and the systembar's shortcuts. The caller
 * has the array, of max ids, and their number. */
#ifndef VISIWM_APP_IDS_H
#define VISIWM_APP_IDS_H

#include <stdbool.h>

/* Reads path in place of what was there; no file is an empty list. An id is
 * taken once, and lines that start with # are left out. */
void app_ids_load(char **ids, int *n, int max, const char *path);
void app_ids_clear(char **ids, int *n);
/* What the file should hold; free it. */
char *app_ids_print(char *const *ids, int n);
/* Where id is, or -1. */
int app_ids_find(char *const *ids, int n, const char *id);
/* Put at the end if it isn't there, else taken out. False if there are too
 * many. */
bool app_ids_toggle(char **ids, int *n, int max, const char *id);
/* From one place to another, those between closing up. */
void app_ids_move(char **ids, int n, int from, int to);

#endif
