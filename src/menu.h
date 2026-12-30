// SPDX-License-Identifier: GPL-2.0-or-later
/* Menus: the model read from menu.conf and from pipe menus' output. Knows
 * nothing about wlroots or drawing, so it can be tested alone.
 *
 * menu.conf holds named menus, one top-level section each. A menu is a list
 * of items in file order. Each item starts with one of the keys below, and
 * the keys after it, up to the next item, belong to it:
 *
 *   Root {
 *       Title     = "InvisiWM"
 *       Entry     = "_Terminal"   Actions = "Terminal"
 *       Entry     = "_Files"      Actions = "Execute nautilus"
 *       Separator = "Apps"
 *       Submenu   = "_Graphics"   Menu = "Graphics"
 *       Pipe      = "_Places"     Command = "invisiwm-places"
 *       Separator = ""
 *       Entry     = "E_xit"       Actions = "Exit"
 *   }
 *
 *   Entry      a line that runs Actions, an action list (action.h)
 *   Separator  a groove across, or its text as a heading if not ""
 *   Submenu    opens the menu named by Menu
 *   Pipe       opens a menu built from what Command prints, run each time
 *              it opens; the output uses the same items, with no section
 *   Icon       a PNG for the item's line, read later by the compositor;
 *              kept as a full path: ~/ is HOME, and a relative path is
 *              beside the file (a pipe menu's must be full or ~/)
 *   Mark       "yes": the item is drawn with the theme's mark, as a
 *              chosen setting is
 *   Title      the menu's heading, anywhere in the menu
 *
 * In a label, _ before a letter makes that letter its key, and __ is a
 * plain _. A menu named again in a later file (the user's after the
 * system's) replaces the earlier one whole. Window, Windows, Iconified,
 * Themes, Wallpapers and Settings are built in and can't be defined.
 */
#ifndef INVISIWM_MENU_H
#define INVISIWM_MENU_H

#include <stdbool.h>
#include <stddef.h>
#include "action.h"
#include "conf.h"

#define MENU_MAX_MENUS 256
#define MENU_MAX_ITEMS 500
#define MENU_MAX_LABEL 256
/* The most a pipe menu's command may print, in bytes. */
#define MENU_MAX_PIPE_OUTPUT (256 * 1024)

enum menu_item_kind {
	MENU_ENTRY,
	MENU_SEPARATOR,
	MENU_SUBMENU,
	MENU_PIPE,
};

struct menu_item {
	enum menu_item_kind kind;
	char *label;      /* underscores taken out; never NULL, may be "" */
	int mnemonic;     /* byte index in label of its key letter, or -1 */
	struct action_list actions; /* Entry */
	char *menu;       /* Submenu: the menu it opens */
	char *command;    /* Pipe: run with /bin/sh -c */
	char *icon;       /* a full path, or NULL */
	bool mark;        /* Mark = "yes": drawn with the theme's mark */
};

struct menu {
	char *name;
	char *title;      /* or NULL */
	struct menu_item *items;
	size_t len;
};

struct menu_set {
	struct menu *menus;
	size_t len;
};

/* Read every menu in conf into out. Mistakes are warned about through warn
 * and skipped. Release out with menu_set_finish. */
void menu_set_load(struct menu_set *out, const struct conf *conf,
	conf_warn_fn warn, void *data);

/* The menu called name, ignoring case, or NULL. */
const struct menu *menu_find(const struct menu_set *set, const char *name);

/* Whether name is one of the built-in menus. */
bool menu_is_builtin(const char *name);

/* Build out from len bytes a pipe menu's command printed. name is used in
 * warnings and as the menu's name. The text is treated as hostile: it can't
 * INCLUDE files or read the environment, and output longer than
 * MENU_MAX_PIPE_OUTPUT is refused whole. Returns false, with out empty, if
 * it was refused. Release out with menu_finish either way. */
bool menu_parse_pipe(struct menu *out, const char *text, size_t len,
	const char *name, conf_warn_fn warn, void *data);

/* text without its underscores, cut to MENU_MAX_LABEL bytes, and in
 * *mnemonic the byte index of its key letter, or -1. NULL if out of
 * memory. */
char *menu_label(const char *text, int *mnemonic);

void menu_finish(struct menu *menu);
void menu_set_finish(struct menu_set *set);

#endif
