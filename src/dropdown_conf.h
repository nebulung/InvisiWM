// SPDX-License-Identifier: GPL-2.0-or-later
/* Drop-down apps: an app that one key brings down from the edge of the
 * screen, and hides again.
 *
 * In visiwm.conf, each in a section by a name of your own:
 *
 *   DropDowns {
 *       terminal { Key = "Mod+grave"  Height = "50%" }
 *       music    { Command = "foot ncmpcpp"  Key = "Mod+M"  Edge = "Right" }
 *   }
 *
 * "terminal" is always there: the Terminal setting, on Mod+grave. */
#ifndef VISIWM_DROPDOWN_CONF_H
#define VISIWM_DROPDOWN_CONF_H

#include <stdbool.h>
#include <stddef.h>
#include "conf.h"

#define DROPDOWN_MAX 32
#define DROPDOWN_NAME_MAX 40
#define DROPDOWN_MIN_PERCENT 10
#define DROPDOWN_MIN_PIXELS 80
#define DROPDOWN_MAX_PIXELS 16384
#define DROPDOWN_MAX_GAP 1000
#define DROPDOWN_TERMINAL "terminal"
#define DROPDOWN_TERMINAL_KEY "Mod+grave"

enum dropdown_edge { DROPDOWN_TOP, DROPDOWN_BOTTOM, DROPDOWN_LEFT,
	DROPDOWN_RIGHT };
/* Along the edge: at its left or top end, in the middle, or at its right or
 * bottom end. */
enum dropdown_align { DROPDOWN_START, DROPDOWN_CENTER, DROPDOWN_END };

struct dropdown_length {
	int value;       /* 0: not set */
	bool percent;    /* of the room on the monitor, else pixels */
};

struct dropdown_spec {
	char *name;
	char *command;   /* NULL: the Terminal setting, for "terminal" */
	char *key;       /* as in Keys; NULL: not set; "": none */
	char *app_id;    /* the window to take if the process doesn't tell */
	char *monitor;   /* "Mouse", "Active", a name or a number; NULL: Mouse */
	struct dropdown_length width, height;
	enum dropdown_edge edge;
	enum dropdown_align align;
	int gap;         /* pixels from the edge */
	bool settled;    /* visiwm.conf has it, not only the menus' choices */
	const char *key_file; /* where Key was set: only for comparing */
	int key_line;
};

struct dropdown_config {
	struct dropdown_spec *specs;
	size_t len;
};

/* A drop-down's name: letters, digits, - and _. */
bool dropdown_name_ok(const char *name);
/* Whether value is one that key ("Width", "Edge"...) takes; *key becomes
 * the key's usual spelling. */
bool dropdown_value_ok(const char **key, const char *value);

/* Read the DropDowns sections, warning about mistakes; each is skipped. */
void dropdown_config_load(struct dropdown_config *dc, const struct conf *conf,
	conf_warn_fn warn, void *data);
void dropdown_config_finish(struct dropdown_config *dc);
const struct dropdown_spec *dropdown_find(const struct dropdown_config *dc,
	const char *name);

struct dropdown_box { int x, y, width, height; };

/* The outer size it should have on a monitor whose free room is area. */
void dropdown_size(const struct dropdown_spec *s, struct dropdown_box area,
	int *width, int *height);
/* Where a window of this outer size goes, and with out = 1, how far it has
 * slid past the edge: 0 shown, 1 just out of the room. */
void dropdown_place(const struct dropdown_spec *s, struct dropdown_box area,
	int width, int height, double out, int *x, int *y);

#endif
