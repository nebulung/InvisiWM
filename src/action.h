// SPDX-License-Identifier: GPL-2.0-or-later
/* Actions: one language for keys, mouse, menus, rules and visiwm-ctl.
 *
 * A binding holds a list of actions run in order, separated by ;
 * such as "Raise; Execute foot". A ; inside single or double quotes belongs
 * to the action. Names follow Openbox where Openbox has the action, and
 * ignore case. "None" or "" is an empty list, which switches a binding off.
 *
 * If and ForEach choose actions by what a window is like:
 *   If app_id=firefox { Focus; Raise } Else { Execute firefox }
 *   ForEach !focused { Lower }
 *   ForEach { If app_id=foot { Focus; Stop } }; Terminal
 * Conditions are separated by spaces and must all hold; ! turns one round.
 * focused, decorated, maximized, maximizedhorizontal, maximizedvertical,
 * iconified, shaded, omnipresent, fullscreen, marked, tagged and tabbed
 * are yes or no; app_id= and
 * title= take a pattern
 * with * and ?, capitals ignored, quoted if it holds spaces. ForEach runs
 * its { } on every window that meets its conditions, and Else on the rest.
 * Stop ends the whole list, ForEach included.
 *
 * Each action says where it may be used. The parser refuses an action in the
 * wrong place, or one that is planned but not built yet, with a message
 * that says why. Knows nothing about wlroots, so it can be tested alone.
 */
#ifndef VISIWM_ACTION_H
#define VISIWM_ACTION_H

#include <stdbool.h>
#include <stddef.h>

enum action_type {
	ACTION_EXECUTE,     /* run arg with /bin/sh -c */
	ACTION_TERMINAL,    /* run the Terminal setting */
	ACTION_CLOSE,
	ACTION_FOCUS,
	ACTION_RAISE,
	ACTION_LOWER,
	ACTION_RAISELOWER,      /* raise if covered, else lower */
	ACTION_UNFOCUS,
	ACTION_FOCUSTOBOTTOM,
	ACTION_MOVE,        /* drag the window; from a key, with the arrows */
	ACTION_RESIZE,      /* drag the nearest corner; from a key, arrows */
	ACTION_RECONFIGURE, /* reload settings and theme */
	ACTION_EXIT,
	ACTION_BREAKCHROOT, /* leave the key chain mode you are in */
	ACTION_IF,
	ACTION_FOREACH,
	ACTION_STOP,
	ACTION_ICONIFY,
	ACTION_MAXIMIZE,        /* value: which axes, ACTION_DIR_* */
	ACTION_UNMAXIMIZE,
	ACTION_TOGGLEMAXIMIZE,
	ACTION_SHADE,
	ACTION_UNSHADE,
	ACTION_TOGGLESHADE,
	ACTION_SHADELOWER,      /* shade, or lower if already shaded */
	ACTION_UNSHADERAISE,    /* unshade, or raise if not shaded */
	ACTION_TOGGLEFULLSCREEN,
	ACTION_TOGGLEOMNIPRESENT,
	ACTION_TOGGLEALWAYSONTOP,
	ACTION_TOGGLEALWAYSONBOTTOM,
	ACTION_SENDTOTOPLAYER,
	ACTION_SENDTONORMALLAYER,
	ACTION_SENDTOBOTTOMLAYER,
	ACTION_SENDTOLAYER,     /* value: 0 bottom, 1 normal, 2 top (enum frame_layer) */
	ACTION_ACTIVATECLIENTREL,  /* value: tabs to the right, < 0 left */
	ACTION_ACTIVATECLIENTNUM,  /* value: the tab's place, from 1 */
	ACTION_MOVECLIENTREL,      /* value: places to move the tab right */
	ACTION_DETACH,             /* the tab into a frame of its own */
	ACTION_DETACHSPLITHORZ,    /* ... taking the right half of the frame */
	ACTION_DETACHSPLITVERT,    /* ... taking the bottom half */
	ACTION_TOGGLEMARKED,
	ACTION_ATTACHMARKED,       /* the marked windows join this frame */
	ACTION_TOGGLETAGGED,       /* new windows join this frame */
	ACTION_ATTACHCLIENTINNEXTFRAME,
	ACTION_ATTACHCLIENTINPREVFRAME,
	ACTION_GROUPINGDRAG,       /* drag a tab onto another frame, or off */
	ACTION_NEXTWINDOW,         /* the window focused before, and so on */
	ACTION_PREVIOUSWINDOW,     /* the other way: longest ago first */
	ACTION_GOTODESKTOP,        /* value: a workspace, ACTION_WS_* or from 1 */
	ACTION_SENDTODESKTOP,      /* the window there; you stay */
	ACTION_TAKETODESKTOP,      /* the window there, and you go with it */
	ACTION_ADDDESKTOP,         /* value: 1 where the one shown is, 0 last */
	ACTION_REMOVEDESKTOP,      /* value: 1 the one shown, 0 the last */
	ACTION_TOGGLESHOWDESKTOP,
	ACTION_TOGGLEOVERVIEW,     /* every window as a thumbnail */
	ACTION_SHOWMENU,           /* arg: the menu's name */
	ACTION_SESSIONLOGOUT,      /* the Power menu: lock, log out, shut down... */
	ACTION_SHOWSTARTMENU,      /* the systembar's; again closes it */
	ACTION_SHOWBARPANEL,       /* the systembar's settings; again closes */
	ACTION_SHOWCALENDAR,       /* the systembar's; again closes it */
	ACTION_SHOWVOLUME,         /* the systembar's too, over their icons */
	ACTION_SHOWNETWORK,
	ACTION_SHOWBATTERY,
	ACTION_SHOWNOTIFICATIONS,
	ACTION_TOGGLEDONOTDISTURB, /* the systembar's notifications: pop up or not */
	ACTION_CLEARNOTIFICATIONS,
	ACTION_SCREENSHOT,         /* value: enum action_shot */
	ACTION_SHOWPIPEMENU,       /* the menu a command prints, at the pointer */
	ACTION_SHOWSEARCHDIALOG,   /* type to find a window, Enter goes there */
	ACTION_SHOWCMDDIALOG,      /* type an action list or a command */
	ACTION_SHOWWALLPAPERBROWSER, /* arg: a monitor's name, or NULL for the
	                            * one with the pointer */
	ACTION_SETTHEME,           /* arg: a theme's folder name; kept in
	                            * choices.conf, applied at once */
	ACTION_SETWALLPAPER,       /* arg: a monitor's name, then a tab and a
	                            * picture or folder ("" for the colour
	                            * alone); no tab: back to the settings */
	ACTION_SETOPTION,          /* arg: an option's name (options.h), then a
	                            * tab and one of its values; no tab: back
	                            * to the settings */
	ACTION_SETMONITOR,         /* arg: a monitor's name, a tab, Mode, Scale
	                            * or Position (monitor_conf.h), then a tab
	                            * and its value; no value: back to the
	                            * settings */
	ACTION_TOGGLEDROPDOWN,     /* arg: a drop-down app's name: start it,
	                            * show it or hide it */
	ACTION_SETDROPDOWN,        /* arg: its name, a tab, a key of its section
	                            * (dropdown_conf.h) but not what it runs,
	                            * then a tab and the value; no value: back
	                            * to the settings. The key "Remove" takes
	                            * out all that was picked in the menus */
	ACTION_SHOWDROPDOWNDIALOG, /* arg: its name, a tab and Command or Key:
	                            * type or press it; NULL: add a new one */
};

/* Workspaces named by where they are, rather than by number. */
enum action_workspace {
	ACTION_WS_NEXT = -1,
	ACTION_WS_PREVIOUS = -2,
	ACTION_WS_LEFT = -3,
	ACTION_WS_RIGHT = -4,
	ACTION_WS_UP = -5,
	ACTION_WS_DOWN = -6,
	ACTION_WS_LAST = -7,       /* the one shown before */
};

/* What Screenshot takes, and where it goes: neither SAVE nor COPY leaves that
 * to the settings. */
enum action_shot {
	ACTION_SHOT_AREA = 0,      /* picked with the pointer */
	ACTION_SHOT_WINDOW = 1,
	ACTION_SHOT_SCREEN = 2,    /* the active monitor */
	ACTION_SHOT_ALL = 3,       /* every monitor */
	ACTION_SHOT_TARGET = 3,    /* the bits of these four */
	ACTION_SHOT_SAVE = 4,
	ACTION_SHOT_COPY = 8,
};

/* The axes Maximize and its kin work on. */
enum action_dir {
	ACTION_DIR_HORIZONTAL = 1,
	ACTION_DIR_VERTICAL = 2,
	ACTION_DIR_BOTH = 3,
};

enum action_query_type {
	QUERY_FOCUSED,
	QUERY_DECORATED,
	QUERY_APP_ID,
	QUERY_TITLE,
	QUERY_MAXIMIZED,            /* both ways */
	QUERY_MAXIMIZEDHORIZONTAL,
	QUERY_MAXIMIZEDVERTICAL,
	QUERY_ICONIFIED,
	QUERY_SHADED,
	QUERY_OMNIPRESENT,
	QUERY_FULLSCREEN,
	QUERY_MARKED,
	QUERY_TAGGED,               /* its frame takes new windows */
	QUERY_TABBED,               /* its frame holds more than one */
};

struct action_query {
	enum action_query_type type;
	bool negate;
	char *pattern; /* app_id and title */
};

/* What If and ForEach test a window by. */
struct action_window {
	bool focused, decorated;
	bool maximized_horizontal, maximized_vertical;
	bool iconified, shaded, omnipresent, fullscreen;
	bool marked, tagged, tabbed;
	const char *app_id, *title; /* may be NULL */
};

/* Where an action list is used. */
enum action_where {
	ACTION_IN_KEY   = 1u << 0,
	ACTION_IN_MOUSE = 1u << 1,
	ACTION_IN_MENU  = 1u << 2,
	ACTION_IN_CTL   = 1u << 3,
};

struct action_list;

struct action {
	enum action_type type;
	char *arg; /* NULL when the action takes none */
	int value; /* Maximize and its kin: enum action_dir; tabs: a number;
	            * workspaces: from 1, or enum action_workspace */
	/* If and ForEach: */
	struct action_query *queries;
	size_t nqueries;
	struct action_list *then, *otherwise; /* never NULL for these two */
};

struct action_list {
	struct action *v;
	size_t len;
};

/* Parse text into out, for use in where. On a mistake, returns false with a
 * message in err and out empty. Release out with action_list_finish either
 * way. */
bool action_list_parse(struct action_list *out, const char *text,
	enum action_where where, char *err, size_t err_size);

void action_list_finish(struct action_list *list);

/* A deep copy. */
void action_list_copy(struct action_list *dst, const struct action_list *src);

/* Whether w meets every condition of an If or ForEach. NULL, for no
 * window, meets none, but !condition holds for it. */
bool action_test(const struct action *action, const struct action_window *w);

/* The i-th action's name, for completion, or NULL past the last. */
const char *action_name_at(size_t i);

/* Whether the len bytes at word name an action, an other spelling of one,
 * or one not built yet, capitals ignored. */
bool action_is_name(const char *word, size_t len);

/* The action's name as written in a config file. */
const char *action_name(enum action_type type);

/* list written back as text, for logging. */
const char *action_list_str(const struct action_list *list, char *buf,
	size_t size);

#endif
