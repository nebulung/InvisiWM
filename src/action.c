// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE /* FNM_CASEFOLD */
#include "action.h"
#include "dropdown_conf.h"
#include "monitor_conf.h"
#include "options.h"

#include <ctype.h>
#include <fnmatch.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum arg_kind {
	ARG_NONE,
	ARG_COMMAND, /* the rest of the action, required */
	ARG_DIR,     /* optional: both (the default), horizontal or vertical */
	ARG_NUMBER,  /* optional whole number, 1 if left out */
	ARG_LAYER,   /* required: top, normal or bottom */
	ARG_WORKSPACE, /* required: a number from 1, or next, left, last ... */
	ARG_WHERE,   /* optional: last (the default) or current */
	ARG_NAME,    /* required: one word, or quoted */
	ARG_WALLPAPER, /* a monitor, then optionally a picture, each quoted */
	ARG_MONITOR,   /* optional: a monitor's name */
	ARG_SHOT,      /* what to take, then save or copy; all optional */
	ARG_OPTION,    /* an option's name, then optionally one of its values */
	ARG_MONITOR_KEY, /* a monitor, Mode, Scale or Position, then its value */
	ARG_DROPDOWN,    /* required: a drop-down app's name */
	ARG_DROPDOWN_KEY, /* its name, one of its keys, then its value */
	ARG_DROPDOWN_ASK, /* optional: its name, then Command or Key */
};

/* Workspace words: Openbox's, and the compass names it also takes. */
static const struct {
	const char *name;
	int value;
} workspace_words[] = {
	{"next", ACTION_WS_NEXT}, {"previous", ACTION_WS_PREVIOUS},
	{"prev", ACTION_WS_PREVIOUS}, {"left", ACTION_WS_LEFT},
	{"west", ACTION_WS_LEFT}, {"right", ACTION_WS_RIGHT},
	{"east", ACTION_WS_RIGHT}, {"up", ACTION_WS_UP},
	{"north", ACTION_WS_UP}, {"down", ACTION_WS_DOWN},
	{"south", ACTION_WS_DOWN}, {"last", ACTION_WS_LAST},
};

/* What Screenshot takes, by enum action_shot. */
static const char *const shot_words[] = {"area", "window", "screen", "all"};

#define IN_ALL (ACTION_IN_KEY | ACTION_IN_MOUSE | ACTION_IN_MENU | ACTION_IN_CTL)

static const struct {
	const char *name;
	enum action_type type;
	enum arg_kind arg;
	unsigned where;
} actions[] = {
	{"Execute",     ACTION_EXECUTE,     ARG_COMMAND, IN_ALL},
	{"Terminal",    ACTION_TERMINAL,    ARG_NONE,    IN_ALL},
	{"Close",       ACTION_CLOSE,       ARG_NONE,    IN_ALL},
	{"Focus",       ACTION_FOCUS,       ARG_NONE,    IN_ALL},
	{"Raise",       ACTION_RAISE,       ARG_NONE,    IN_ALL},
	{"Lower",       ACTION_LOWER,       ARG_NONE,    IN_ALL},
	{"RaiseLower",  ACTION_RAISELOWER,  ARG_NONE,    IN_ALL},
	{"Unfocus",     ACTION_UNFOCUS,     ARG_NONE,    IN_ALL},
	{"FocusToBottom", ACTION_FOCUSTOBOTTOM, ARG_NONE, IN_ALL},
	/* Keyboard move and resize come in milestone 5. */
	{"Move",        ACTION_MOVE,        ARG_NONE,    ACTION_IN_MOUSE | ACTION_IN_KEY},
	{"Resize",      ACTION_RESIZE,      ARG_NONE,    ACTION_IN_MOUSE | ACTION_IN_KEY},
	{"Reconfigure", ACTION_RECONFIGURE, ARG_NONE,    IN_ALL},
	{"Exit",        ACTION_EXIT,        ARG_NONE,    IN_ALL},
	{"BreakChroot", ACTION_BREAKCHROOT, ARG_NONE,    IN_ALL},
	{"If",          ACTION_IF,          ARG_NONE,    IN_ALL},
	{"ForEach",     ACTION_FOREACH,     ARG_NONE,    IN_ALL},
	{"Stop",        ACTION_STOP,        ARG_NONE,    IN_ALL},
	{"Iconify",     ACTION_ICONIFY,     ARG_NONE,    IN_ALL},
	{"Maximize",    ACTION_MAXIMIZE,    ARG_DIR,     IN_ALL},
	{"Unmaximize",  ACTION_UNMAXIMIZE,  ARG_DIR,     IN_ALL},
	{"ToggleMaximize", ACTION_TOGGLEMAXIMIZE, ARG_DIR, IN_ALL},
	{"Shade",       ACTION_SHADE,       ARG_NONE,    IN_ALL},
	{"Unshade",     ACTION_UNSHADE,     ARG_NONE,    IN_ALL},
	{"ToggleShade", ACTION_TOGGLESHADE, ARG_NONE,    IN_ALL},
	{"ShadeLower",  ACTION_SHADELOWER,  ARG_NONE,    IN_ALL},
	{"UnshadeRaise", ACTION_UNSHADERAISE, ARG_NONE,  IN_ALL},
	{"ToggleFullscreen", ACTION_TOGGLEFULLSCREEN, ARG_NONE, IN_ALL},
	{"ToggleOmnipresent", ACTION_TOGGLEOMNIPRESENT, ARG_NONE, IN_ALL},
	{"ToggleAlwaysOnTop", ACTION_TOGGLEALWAYSONTOP, ARG_NONE, IN_ALL},
	{"ToggleAlwaysOnBottom", ACTION_TOGGLEALWAYSONBOTTOM, ARG_NONE, IN_ALL},
	{"SendToTopLayer", ACTION_SENDTOTOPLAYER, ARG_NONE, IN_ALL},
	{"SendToNormalLayer", ACTION_SENDTONORMALLAYER, ARG_NONE, IN_ALL},
	{"SendToBottomLayer", ACTION_SENDTOBOTTOMLAYER, ARG_NONE, IN_ALL},
	{"SendToLayer", ACTION_SENDTOLAYER, ARG_LAYER,   IN_ALL},
	/* Tabs, with PekWM's names. */
	{"ActivateClientRel", ACTION_ACTIVATECLIENTREL, ARG_NUMBER, IN_ALL},
	{"ActivateClientNum", ACTION_ACTIVATECLIENTNUM, ARG_NUMBER, IN_ALL},
	{"MoveClientRel", ACTION_MOVECLIENTREL, ARG_NUMBER, IN_ALL},
	{"Detach",      ACTION_DETACH,      ARG_NONE,    IN_ALL},
	{"DetachSplitHorz", ACTION_DETACHSPLITHORZ, ARG_NONE, IN_ALL},
	{"DetachSplitVert", ACTION_DETACHSPLITVERT, ARG_NONE, IN_ALL},
	{"ToggleMarked", ACTION_TOGGLEMARKED, ARG_NONE,  IN_ALL},
	{"AttachMarked", ACTION_ATTACHMARKED, ARG_NONE,  IN_ALL},
	{"ToggleTagged", ACTION_TOGGLETAGGED, ARG_NONE,  IN_ALL},
	{"AttachClientInNextFrame", ACTION_ATTACHCLIENTINNEXTFRAME, ARG_NONE,
		IN_ALL},
	{"AttachClientInPrevFrame", ACTION_ATTACHCLIENTINPREVFRAME, ARG_NONE,
		IN_ALL},
	{"GroupingDrag", ACTION_GROUPINGDRAG, ARG_NONE,  ACTION_IN_MOUSE},
	{"NextWindow",  ACTION_NEXTWINDOW,  ARG_NONE,    IN_ALL},
	{"PreviousWindow", ACTION_PREVIOUSWINDOW, ARG_NONE, IN_ALL},
	{"GoToDesktop", ACTION_GOTODESKTOP, ARG_WORKSPACE, IN_ALL},
	{"SendToDesktop", ACTION_SENDTODESKTOP, ARG_WORKSPACE, IN_ALL},
	{"TakeToDesktop", ACTION_TAKETODESKTOP, ARG_WORKSPACE, IN_ALL},
	{"AddDesktop",  ACTION_ADDDESKTOP,  ARG_WHERE,   IN_ALL},
	{"RemoveDesktop", ACTION_REMOVEDESKTOP, ARG_WHERE, IN_ALL},
	{"ToggleShowDesktop", ACTION_TOGGLESHOWDESKTOP, ARG_NONE, IN_ALL},
	{"ToggleOverview", ACTION_TOGGLEOVERVIEW, ARG_NONE, IN_ALL},
	{"ShowMenu",    ACTION_SHOWMENU,    ARG_NAME,    IN_ALL},
	{"SessionLogout", ACTION_SESSIONLOGOUT, ARG_NONE, IN_ALL},
	{"ShowStartMenu", ACTION_SHOWSTARTMENU, ARG_NONE, IN_ALL},
	{"ShowBarPanel", ACTION_SHOWBARPANEL, ARG_NONE, IN_ALL},
	{"ShowCalendar", ACTION_SHOWCALENDAR, ARG_NONE, IN_ALL},
	{"ShowVolume",  ACTION_SHOWVOLUME,  ARG_NONE,    IN_ALL},
	{"ShowNetwork", ACTION_SHOWNETWORK, ARG_NONE,    IN_ALL},
	{"ShowBattery", ACTION_SHOWBATTERY, ARG_NONE,    IN_ALL},
	{"ShowNotifications", ACTION_SHOWNOTIFICATIONS, ARG_NONE, IN_ALL},
	{"ToggleDoNotDisturb", ACTION_TOGGLEDONOTDISTURB, ARG_NONE, IN_ALL},
	{"ClearNotifications", ACTION_CLEARNOTIFICATIONS, ARG_NONE, IN_ALL},
	{"Screenshot",  ACTION_SCREENSHOT,  ARG_SHOT,    IN_ALL},
	{"ShowPipeMenu", ACTION_SHOWPIPEMENU, ARG_COMMAND, IN_ALL},
	{"ShowSearchDialog", ACTION_SHOWSEARCHDIALOG, ARG_NONE, IN_ALL},
	{"ShowCmdDialog", ACTION_SHOWCMDDIALOG, ARG_NONE, IN_ALL},
	{"ShowWallpaperBrowser", ACTION_SHOWWALLPAPERBROWSER, ARG_MONITOR, IN_ALL},
	{"SetTheme",    ACTION_SETTHEME,    ARG_NAME,    IN_ALL},
	{"SetWallpaper", ACTION_SETWALLPAPER, ARG_WALLPAPER, IN_ALL},
	{"SetOption", ACTION_SETOPTION, ARG_OPTION, IN_ALL},
	{"SetMonitor", ACTION_SETMONITOR, ARG_MONITOR_KEY, IN_ALL},
	{"ToggleDropDown", ACTION_TOGGLEDROPDOWN, ARG_DROPDOWN, IN_ALL},
	{"SetDropDown", ACTION_SETDROPDOWN, ARG_DROPDOWN_KEY, IN_ALL},
	{"ShowDropDownDialog", ACTION_SHOWDROPDOWNDIALOG, ARG_DROPDOWN_ASK,
		IN_ALL},
};

/* Other spellings: PekWM's, and the names VisiWM used before. */
static const struct {
	const char *alias, *name;
} aliases[] = {
	{"Exec", "Execute"},
	{"Quit", "Exit"},
	{"Reload", "Reconfigure"},
	{"GoToWorkspace", "GoToDesktop"},
	{"SendToWorkspace", "SendToDesktop"},
	{"TakeToWorkspace", "TakeToDesktop"},
	{"AddWorkspace", "AddDesktop"},
	{"RemoveWorkspace", "RemoveDesktop"},
};

/* In the feature plan but not built yet. */
static const char *const planned[] = {
	/* Openbox */
	"DirectionalCycleWindows",
	"DirectionalTargetWindow", "Debug",
	"Kill", "Decorate",
	"Undecorate", "ToggleDecorations", "MoveResizeTo", "MoveToCenter", "MoveRelative", "ResizeRelative",
	"MoveToEdge", "GrowToEdge", "GrowToFill", "ShrinkToEdge",
	/* PekWM */
	"FillEdge", "MaxFill", "GrowDirection", "SetGeometry", "FindClient",
	"SetOpacity", "WmSet", "Setenv",
	"SendKey",
};

static const char *where_name(enum action_where where) {
	switch (where) {
	case ACTION_IN_KEY:   return "a key binding";
	case ACTION_IN_MOUSE: return "a mouse binding";
	case ACTION_IN_MENU:  return "a menu";
	case ACTION_IN_CTL:   return "visiwm-ctl";
	}
	return "here";
}

static enum arg_kind arg_kind(enum action_type type) {
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (actions[i].type == type) {
			return actions[i].arg;
		}
	}
	return ARG_NONE;
}

const char *action_name_at(size_t i) {
	return i < sizeof(actions) / sizeof(actions[0]) ? actions[i].name : NULL;
}

bool action_is_name(const char *word, size_t len) {
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (strlen(actions[i].name) == len &&
				strncasecmp(word, actions[i].name, len) == 0) {
			return true;
		}
	}
	for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
		if (strlen(aliases[i].alias) == len &&
				strncasecmp(word, aliases[i].alias, len) == 0) {
			return true;
		}
	}
	for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); i++) {
		if (strlen(planned[i]) == len &&
				strncasecmp(word, planned[i], len) == 0) {
			return true;
		}
	}
	return false;
}

const char *action_name(enum action_type type) {
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (actions[i].type == type) {
			return actions[i].name;
		}
	}
	return "?";
}

static void action_finish(struct action *a) {
	free(a->arg);
	for (size_t i = 0; i < a->nqueries; i++) {
		free(a->queries[i].pattern);
	}
	free(a->queries);
	if (a->then) {
		action_list_finish(a->then);
		free(a->then);
	}
	if (a->otherwise) {
		action_list_finish(a->otherwise);
		free(a->otherwise);
	}
}

void action_list_finish(struct action_list *list) {
	for (size_t i = 0; i < list->len; i++) {
		action_finish(&list->v[i]);
	}
	free(list->v);
	list->v = NULL;
	list->len = 0;
}

static void *xcalloc(size_t n, size_t size) {
	void *p = calloc(n ? n : 1, size);
	if (p == NULL) {
		abort();
	}
	return p;
}

static char *xstrndup(const char *s, size_t len) {
	char *copy = strndup(s, len);
	if (copy == NULL) {
		abort();
	}
	return copy;
}

/* Add a to the list, which then owns what a points to. */
static void push(struct action_list *list, struct action a) {
	struct action *v = realloc(list->v, (list->len + 1) * sizeof(*v));
	if (v == NULL) {
		abort();
	}
	list->v = v;
	v[list->len++] = a;
}

static void copy_action(struct action *dst, const struct action *src) {
	*dst = (struct action){ .type = src->type, .value = src->value };
	if (src->arg) {
		dst->arg = xstrndup(src->arg, strlen(src->arg));
	}
	if (src->then) {
		dst->nqueries = src->nqueries;
		dst->queries = xcalloc(src->nqueries, sizeof(*dst->queries));
		for (size_t i = 0; i < src->nqueries; i++) {
			dst->queries[i] = src->queries[i];
			if (src->queries[i].pattern) {
				dst->queries[i].pattern = xstrndup(src->queries[i].pattern,
					strlen(src->queries[i].pattern));
			}
		}
		dst->then = xcalloc(1, sizeof(*dst->then));
		dst->otherwise = xcalloc(1, sizeof(*dst->otherwise));
		action_list_copy(dst->then, src->then);
		action_list_copy(dst->otherwise, src->otherwise);
	}
}

void action_list_copy(struct action_list *dst, const struct action_list *src) {
	*dst = (struct action_list){0};
	for (size_t i = 0; i < src->len; i++) {
		struct action a;
		copy_action(&a, &src->v[i]);
		push(dst, a);
	}
}

/* ---- Parsing ---------------------------------------------------------- */

struct parse {
	const char *s;       /* where reading has got to */
	enum action_where where;
	char *err;
	size_t err_size;
	int depth;           /* braces open */
};

#define MAX_NESTING 16

__attribute__((format(printf, 2, 3)))
static bool fail(struct parse *p, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(p->err, p->err_size, fmt, ap);
	va_end(ap);
	return false;
}

static void skip_space(struct parse *p) {
	while (isspace((unsigned char)*p->s)) {
		p->s++;
	}
}

/* The end of a plain action: a ; outside quotes, or inside braces the }
 * that closes them. Braces the action opens itself, such as in a shell
 * command, must close again first. NULL if a quote isn't closed, or
 * inside braces one of its own. */
static const char *action_end(const struct parse *p) {
	const char *end = p->s;
	char quote = 0;
	int braces = 0;
	for (; *end; end++) {
		if (quote) {
			if (*end == '\\' && end[1]) {
				end++;
			} else if (*end == quote) {
				quote = 0;
			}
		} else if (*end == '"' || *end == '\'') {
			quote = *end;
		} else if (*end == ';') {
			/* Inside braces its own must close (found by fuzzing): it
			 * prints back followed by the block's }. */
			if (braces > 0 && p->depth > 0) {
				return NULL;
			}
			break;
		} else if (*end == '{') {
			braces++;
		} else if (*end == '}' && p->depth > 0 && braces-- == 0) {
			break;
		}
	}
	return quote ? NULL : end;
}

/* One word, bare or in quotes, from *s; NULL if there is none. The quotes
 * may hold spaces, or nothing. */
static char *take_word(const char **s, const char *end, size_t max) {
	const char *a = *s, *b;
	if (a < end && (*a == '"' || *a == '\'')) {
		b = memchr(a + 1, *a, end - a - 1);
		if (!b) {
			return NULL;
		}
		*s = b + 1;
		a++;
	} else {
		for (b = a; b < end && !isspace((unsigned char)*b); b++) {
		}
		if (b == a) {
			return NULL;
		}
		*s = b;
	}
	/* No quotes or backslashes inside (found by fuzzing): it is printed
	 * back in double quotes, where a backslash escapes, and has to read
	 * back the same. */
	for (const char *c = a; c < b; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f || *c == '"' ||
				*c == '\\') {
			return NULL;
		}
	}
	if ((size_t)(b - a) > max) {
		return NULL;
	}
	while (*s < end && isspace((unsigned char)**s)) {
		(*s)++;
	}
	return xstrndup(a, b - a);
}

/* A monitor's name, or NULL. */
static char *take_monitor(const char **s, const char *end) {
	char *monitor = take_word(s, end, 64);
	if (!monitor || !monitor[0] ||
			strspn(monitor, "0123456789") == strlen(monitor) ||
			strspn(monitor, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnop"
			"qrstuvwxyz0123456789-_:") != strlen(monitor)) {
		free(monitor);
		return NULL;
	}
	return monitor;
}

/* SetWallpaper's monitor, and its picture after a tab if one was given. */
static char *wallpaper_arg(const char *s, const char *end) {
	char *monitor = take_monitor(&s, end);
	if (!monitor) {
		return NULL;
	}
	if (s == end) {
		return monitor;
	}
	char *image = take_word(&s, end, 4000);
	if (!image || s != end) {
		free(monitor);
		free(image);
		return NULL;
	}
	size_t n = strlen(monitor) + strlen(image) + 2;
	char *out = malloc(n);
	snprintf(out, n, "%s\t%s", monitor, image);
	free(monitor);
	free(image);
	return out;
}

/* SetOption's name, and its value after a tab if one was given: only
 * those options.h knows. */
static int shot_arg(const char *s, const char *end);

static char *option_arg(const char *s, const char *end) {
	char *name = take_word(&s, end, 64);
	const struct visi_option *o = name ? option_find(name) : NULL;
	if (!o) {
		free(name);
		return NULL;
	}
	if (s == end) {
		return name;
	}
	char *value = take_word(&s, end, 200);
	if (!value || s != end || !option_value_find(o, value)) {
		free(name);
		free(value);
		return NULL;
	}
	size_t n = strlen(name) + strlen(value) + 2;
	char *out = malloc(n);
	snprintf(out, n, "%s\t%s", name, value);
	free(name);
	free(value);
	return out;
}

/* SetMonitor's monitor, key and, if one was given, its value, with tabs
 * between. */
static char *monitor_key_arg(const char *s, const char *end) {
	static const char *const keys[] = {"Mode", "Scale", "Position"};
	char *monitor = take_monitor(&s, end);
	char *key = monitor && s != end ? take_word(&s, end, 64) : NULL;
	int k = 3;
	while (key && --k >= 0 && strcasecmp(key, keys[k]) != 0) {
	}
	bool ok = key && k >= 0;
	char *value = ok && s != end ? take_word(&s, end, 100) : NULL;
	if (ok && value) {
		int x, y;
		double scale;
		enum monitor_place place;
		char *other = NULL;
		ok = !strpbrk(value, "\"\\\t") &&
			(k == 0 ? monitor_parse_mode(value, &x, &y, &x) :
			k == 1 ? monitor_parse_scale(value, &scale) :
			monitor_parse_place(value, &place, &x, &y, &other));
		free(other);
	}
	char *out = NULL;
	if (ok && s == end) {
		size_t n = strlen(monitor) + (value ? strlen(value) : 0) + 20;
		out = malloc(n);
		snprintf(out, n, "%s\t%s%s%s", monitor, keys[k], value ? "\t" : "",
			value ? value : "");
	}
	free(monitor);
	free(key);
	free(value);
	return out;
}

static char *take_dropdown(const char **s, const char *end) {
	char *name = take_word(s, end, DROPDOWN_NAME_MAX);
	if (name && !dropdown_name_ok(name)) {
		free(name);
		return NULL;
	}
	return name;
}

/* SetDropDown's name, key and value, or ShowDropDownDialog's name and what
 * to ask for, with tabs between. What it runs is only ever typed in: no
 * menu, or program piping one, can leave a command on a key. */
static char *dropdown_key_arg(const char *s, const char *end, bool ask) {
	char *name = take_dropdown(&s, end);
	char *key = name && s != end ? take_word(&s, end, 20) : NULL;
	char *value = key && s != end ? take_word(&s, end, 100) : NULL;
	const char *k = key;
	bool ok = key && s == end;
	if (ok && ask) {
		k = strcasecmp(key, "Command") == 0 ? "Command" :
			strcasecmp(key, "Key") == 0 ? "Key" : NULL;
		ok = k && !value;
	} else if (ok && strcasecmp(key, "Remove") == 0) {
		k = "Remove";
		ok = !value;
	} else if (ok) {
		static const char *const samples[][2] = {{"Key", ""},
			{"Monitor", "Mouse"}, {"Width", "50%"}, {"Height", "50%"},
			{"Edge", "Top"}, {"Align", "Left"}, {"Gap", "0"}};
		ok = false;
		for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
			if (strcasecmp(key, samples[i][0]) == 0) {
				ok = dropdown_value_ok(&k, value ? value : samples[i][1]);
			}
		}
	}
	char *out = NULL;
	if (ok) {
		size_t n = strlen(name) + strlen(k) + (value ? strlen(value) : 0) + 3;
		out = malloc(n);
		snprintf(out, n, "%s	%s%s%s", name, k, value ? "	" : "",
			value ? value : "");
	}
	free(name);
	free(key);
	free(value);
	return out;
}

/* One plain action, from p->s to end, both already trimmed. */
static bool parse_plain(struct parse *p, struct action_list *out,
		const char *s, const char *end) {
	const char *name_end = s;
	while (name_end < end && !isspace((unsigned char)*name_end)) {
		name_end++;
	}
	int name_len = name_end - s;
	const char *arg = name_end;
	while (arg < end && isspace((unsigned char)*arg)) {
		arg++;
	}

	const char *name = NULL;
	char given[64];
	snprintf(given, sizeof(given), "%.*s", name_len, s);
	for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
		if (strcasecmp(given, aliases[i].alias) == 0) {
			name = aliases[i].name;
		}
	}
	if (name == NULL) {
		name = given;
	}
	for (size_t i = 0; i < sizeof(actions) / sizeof(actions[0]); i++) {
		if (strcasecmp(name, actions[i].name) != 0) {
			continue;
		}
		if (!(actions[i].where & p->where)) {
			return fail(p, "%s can't be used in %s", actions[i].name,
				where_name(p->where));
		}
		if (actions[i].arg == ARG_NONE) {
			if (arg < end) {
				return fail(p, "%s takes nothing after it", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type });
			return true;
		}
		if (actions[i].arg == ARG_DIR) {
			int value = ACTION_DIR_BOTH;
			char dir[16];
			snprintf(dir, sizeof(dir), "%.*s", (int)(end - arg), arg);
			if (arg == end || strcasecmp(dir, "both") == 0) {
				value = ACTION_DIR_BOTH;
			} else if (strcasecmp(dir, "horizontal") == 0 ||
					strcasecmp(dir, "horz") == 0) {
				value = ACTION_DIR_HORIZONTAL;
			} else if (strcasecmp(dir, "vertical") == 0 ||
					strcasecmp(dir, "vert") == 0) {
				value = ACTION_DIR_VERTICAL;
			} else {
				return fail(p, "%s takes both, horizontal or vertical, "
					"not \"%.*s\"", actions[i].name, (int)(end - arg), arg);
			}
			push(out, (struct action){ .type = actions[i].type,
				.value = value });
			return true;
		}
		if (actions[i].arg == ARG_LAYER) {
			/* Openbox's names, and its aliases. */
			static const char *const names[][2] = {
				{"bottom", "below"}, {"normal", "middle"}, {"top", "above"},
			};
			char word[16];
			snprintf(word, sizeof(word), "%.*s", (int)(end - arg), arg);
			for (int l = 0; l < 3 && end - arg < (long)sizeof(word); l++) {
				if (strcasecmp(word, names[l][0]) == 0 ||
						strcasecmp(word, names[l][1]) == 0) {
					push(out, (struct action){ .type = actions[i].type,
						.value = l });
					return true;
				}
			}
			return fail(p, "%s takes top, normal or bottom, not \"%.*s\"",
				actions[i].name, (int)(end - arg), arg);
		}
		if (actions[i].arg == ARG_WORKSPACE) {
			char word[16], *stop;
			snprintf(word, sizeof(word), "%.*s", (int)(end - arg), arg);
			long value = strtol(word, &stop, 10);
			bool fits = arg < end && end - arg < (long)sizeof(word);
			if (fits && !*stop && value >= 1 && value <= 64) {
				push(out, (struct action){ .type = actions[i].type,
					.value = (int)value });
				return true;
			}
			for (size_t w = 0; fits && w < sizeof(workspace_words) /
					sizeof(workspace_words[0]); w++) {
				if (strcasecmp(word, workspace_words[w].name) == 0) {
					push(out, (struct action){ .type = actions[i].type,
						.value = workspace_words[w].value });
					return true;
				}
			}
			return fail(p, "%s takes a workspace number from 1, or next, "
				"previous, left, right, up, down or last, not \"%.*s\"",
				actions[i].name, (int)(end - arg), arg);
		}
		if (actions[i].arg == ARG_WHERE) {
			char word[16];
			snprintf(word, sizeof(word), "%.*s", (int)(end - arg), arg);
			int value = arg == end || strcasecmp(word, "last") == 0 ? 0 :
				strcasecmp(word, "current") == 0 ? 1 : -1;
			if (value < 0 || end - arg >= (long)sizeof(word)) {
				return fail(p, "%s takes last or current, not \"%.*s\"",
					actions[i].name, (int)(end - arg), arg);
			}
			push(out, (struct action){ .type = actions[i].type,
				.value = value });
			return true;
		}
		if (actions[i].arg == ARG_SHOT) {
			int value = shot_arg(arg, end);
			if (value < 0) {
				return fail(p, "%s takes area, window, screen or all, then "
					"save or copy, not \"%.*s\"",
					actions[i].name, (int)(end - arg), arg);
			}
			push(out, (struct action){ .type = actions[i].type,
				.value = value });
			return true;
		}
		if (actions[i].arg == ARG_NUMBER) {
			char num[16], *stop;
			snprintf(num, sizeof(num), "%.*s", (int)(end - arg), arg);
			long value = arg == end ? 1 : strtol(num, &stop, 10);
			if (arg != end && (*stop || end - arg >= (long)sizeof(num) ||
					value < -1000 || value > 1000)) {
				return fail(p, "%s takes a whole number, not \"%.*s\"",
					actions[i].name, (int)(end - arg), arg);
			}
			push(out, (struct action){ .type = actions[i].type,
				.value = (int)value });
			return true;
		}
		if (actions[i].arg == ARG_NAME) {
			const char *a = arg, *b = end;
			if (b - a >= 2 && (*a == '"' || *a == '\'') && b[-1] == *a) {
				a++;
				b--;
			}
			bool word = a < b;
			for (const char *c = a; c < b && word; c++) {
				/* No backslash (found by fuzzing): a quoted name
				 * prints back in quotes, where it escapes. */
				word = (unsigned char)*c >= 0x20 && *c != '"' &&
					*c != '\'' && *c != '\\' &&
					(a != arg || !isspace((unsigned char)*c));
			}
			if (actions[i].type == ACTION_SETTHEME) {
				/* A folder's name, never a path: a menu (or a program
				 * piping one) can't point it anywhere else. */
				if (!word || b - a > 255 || *a == '.' ||
						memchr(a, '/', b - a)) {
					return fail(p, "%s needs a theme's folder name after "
						"it, in quotes if it has spaces", actions[i].name);
				}
			} else if (!word || b - a > 255) {
				return fail(p, "%s needs a menu's name after it, in quotes "
					"if it has spaces", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = xstrndup(a, b - a) });
			return true;
		}
		if (actions[i].arg == ARG_OPTION) {
			char *value = option_arg(arg, end);
			if (!value) {
				return fail(p, "%s needs a name from the Settings menu, "
					"such as Focus, then one of its values in quotes, or "
					"nothing to go back to the settings", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = value });
			return true;
		}
		if (actions[i].arg == ARG_MONITOR) {
			const char *s = arg;
			char *monitor = arg == end ? NULL : take_monitor(&s, end);
			if (arg != end && (!monitor || s != end)) {
				free(monitor);
				return fail(p, "%s takes a monitor's name, such as eDP-1, "
					"or nothing", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = monitor });
			return true;
		}
		if (actions[i].arg == ARG_MONITOR_KEY) {
			char *value = monitor_key_arg(arg, end);
			if (!value) {
				return fail(p, "%s needs a monitor's name, then Mode, Scale "
					"or Position and its value, or no value to go back to "
					"the settings, such as SetMonitor eDP-1 Scale \"1.5\"",
					actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = value });
			return true;
		}
		if (actions[i].arg == ARG_DROPDOWN) {
			const char *s = arg;
			char *name = take_dropdown(&s, end);
			if (!name || s != end) {
				free(name);
				return fail(p, "%s needs a drop-down app's name, such as "
					"terminal", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = name });
			return true;
		}
		if (actions[i].arg == ARG_DROPDOWN_KEY ||
				(actions[i].arg == ARG_DROPDOWN_ASK && arg != end)) {
			bool ask = actions[i].arg == ARG_DROPDOWN_ASK;
			char *value = dropdown_key_arg(arg, end, ask);
			if (!value) {
				return fail(p, ask ? "%s takes a drop-down app's name, then "
					"Command or Key; or nothing, to add one" :
					"%s needs a drop-down app's name, then Key, Monitor, "
					"Width, Height, Edge, Align or Gap and its value, such as "
					"SetDropDown terminal Height \"50%%\"",
					actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = value });
			return true;
		}
		if (actions[i].arg == ARG_DROPDOWN_ASK) {
			push(out, (struct action){ .type = actions[i].type });
			return true;
		}
		if (actions[i].arg == ARG_WALLPAPER) {
			char *value = wallpaper_arg(arg, end);
			if (!value) {
				return fail(p, "%s needs a monitor's name, then a picture "
					"or folder, \"\" for just the colour, or nothing to go "
					"back to the settings, such as SetWallpaper eDP-1 "
					"\"~/Pictures/hull.png\"", actions[i].name);
			}
			push(out, (struct action){ .type = actions[i].type,
				.arg = value });
			return true;
		}
		if (arg == end) {
			return fail(p, "%s needs a command after it", actions[i].name);
		}
		push(out, (struct action){ .type = actions[i].type,
			.arg = xstrndup(arg, end - arg) });
		return true;
	}
	for (size_t i = 0; i < sizeof(planned) / sizeof(planned[0]); i++) {
		if (strcasecmp(name, planned[i]) == 0) {
			return fail(p, "%s isn't built yet", planned[i]);
		}
	}
	return fail(p, "unknown action \"%s\"", given);
}

static const struct {
	const char *name;
	enum action_query_type type;
	bool pattern;
} queries[] = {
	{"focused", QUERY_FOCUSED, false},
	{"decorated", QUERY_DECORATED, false},
	{"app_id", QUERY_APP_ID, true},
	{"title", QUERY_TITLE, true},
	{"maximized", QUERY_MAXIMIZED, false},
	{"maximizedhorizontal", QUERY_MAXIMIZEDHORIZONTAL, false},
	{"maximizedvertical", QUERY_MAXIMIZEDVERTICAL, false},
	{"iconified", QUERY_ICONIFIED, false},
	{"shaded", QUERY_SHADED, false},
	{"omnipresent", QUERY_OMNIPRESENT, false},
	{"fullscreen", QUERY_FULLSCREEN, false},
	{"marked", QUERY_MARKED, false},
	{"tagged", QUERY_TAGGED, false},
	{"tabbed", QUERY_TABBED, false},
};

static const char *const planned_queries[] = {
	"urgent", "desktop", "activedesktop",
	"monitor", "type", "role", "class", "name",
};

/* One condition, such as !focused or title='a b*'. */
static bool parse_query(struct parse *p, struct action_query *q) {
	*q = (struct action_query){0};
	if (*p->s == '!') {
		q->negate = true;
		p->s++;
	}
	const char *name = p->s;
	while (isalnum((unsigned char)*p->s) || *p->s == '_') {
		p->s++;
	}
	size_t len = p->s - name;
	for (size_t i = 0; i < sizeof(queries) / sizeof(queries[0]); i++) {
		if (len != strlen(queries[i].name) ||
				strncasecmp(name, queries[i].name, len) != 0) {
			continue;
		}
		q->type = queries[i].type;
		if (!queries[i].pattern) {
			if (*p->s == '=') {
				return fail(p, "%s takes no =; write !%s for not",
					queries[i].name, queries[i].name);
			}
			return true;
		}
		if (*p->s != '=') {
			return fail(p, "%s needs = and a pattern, such as %s=foot*",
				queries[i].name, queries[i].name);
		}
		p->s++;
		const char *start = p->s, *end;
		if (*p->s == '"' || *p->s == '\'') {
			char quote = *p->s++;
			start = p->s;
			while (*p->s && *p->s != quote) {
				p->s++;
			}
			if (!*p->s) {
				return fail(p, "a quote is not closed");
			}
			end = p->s++;
		} else {
			while (*p->s && !isspace((unsigned char)*p->s) && *p->s != '{') {
				p->s++;
			}
			end = p->s;
		}
		/* It prints back in whichever quote it doesn't hold (found by
		 * fuzzing), so it may not hold both. */
		if (memchr(start, '"', end - start) &&
				memchr(start, '\'', end - start)) {
			return fail(p, "a pattern can't hold both ' and \"");
		}
		q->pattern = xstrndup(start, end - start);
		return true;
	}
	char given[64];
	snprintf(given, sizeof(given), "%.*s", (int)len, name);
	for (size_t i = 0; i < sizeof(planned_queries) / sizeof(planned_queries[0]);
			i++) {
		if (strcasecmp(given, planned_queries[i]) == 0) {
			return fail(p, "the condition %s isn't built yet", given);
		}
	}
	if (len == 0) {
		return fail(p, "expected a condition or { at \"%.20s\"", p->s);
	}
	return fail(p, "unknown condition \"%s\"; conditions are such as "
		"focused, maximized, shaded or app_id=", given);
}

static bool parse_list(struct parse *p, struct action_list *out);

/* A { ... } block, with p->s on the {. */
static bool parse_block(struct parse *p, struct action_list *out) {
	if (p->depth >= MAX_NESTING) {
		return fail(p, "braces nested too deeply");
	}
	p->s++;
	p->depth++;
	if (!parse_list(p, out)) {
		return false;
	}
	p->depth--;
	return true;
}

/* If or ForEach, with p->s just after the word. */
static bool parse_if(struct parse *p, struct action_list *out,
		enum action_type type) {
	struct action a = {
		.type = type,
		.then = xcalloc(1, sizeof(struct action_list)),
		.otherwise = xcalloc(1, sizeof(struct action_list)),
	};
	push(out, a);
	struct action *at = &out->v[out->len - 1];
	const char *word = type == ACTION_IF ? "If" : "ForEach";
	for (;;) {
		skip_space(p);
		if (*p->s == '{') {
			break;
		}
		if (!*p->s || *p->s == ';' || *p->s == '}') {
			return fail(p, "%s needs { and actions after its conditions",
				word);
		}
		at->queries = realloc(at->queries,
			(at->nqueries + 1) * sizeof(*at->queries));
		if (!at->queries) {
			abort();
		}
		if (!parse_query(p, &at->queries[at->nqueries])) {
			return false;
		}
		at->nqueries++;
	}
	if (type == ACTION_IF && at->nqueries == 0) {
		return fail(p, "If needs a condition before {");
	}
	if (!parse_block(p, at->then)) {
		return false;
	}
	const char *before = p->s;
	skip_space(p);
	if (strncasecmp(p->s, "Else", 4) == 0 &&
			!isalnum((unsigned char)p->s[4])) {
		p->s += 4;
		skip_space(p);
		if (*p->s != '{') {
			return fail(p, "Else needs { and actions after it");
		}
		return parse_block(p, at->otherwise);
	}
	p->s = before;
	return true;
}

/* Actions up to the end, or inside braces up to the }. */
static bool parse_list(struct parse *p, struct action_list *out) {
	for (;;) {
		skip_space(p);
		if (!*p->s) {
			return p->depth == 0 || fail(p, "a { is not closed");
		}
		if (*p->s == '}' && p->depth > 0) {
			p->s++;
			return true;
		}
		const char *word = p->s;
		while (isalnum((unsigned char)*p->s)) {
			p->s++;
		}
		size_t len = p->s - word;
		bool sep = !*p->s || isspace((unsigned char)*p->s) || *p->s == '{';
		if (sep && len == 2 && strncasecmp(word, "If", 2) == 0) {
			if (!parse_if(p, out, ACTION_IF)) {
				return false;
			}
		} else if (sep && len == 7 && strncasecmp(word, "ForEach", 7) == 0) {
			if (!parse_if(p, out, ACTION_FOREACH)) {
				return false;
			}
		} else if ((len == 2 && strncasecmp(word, "If", 2) == 0) ||
				(len == 7 && strncasecmp(word, "ForEach", 7) == 0)) {
			/* Found by fuzzing: "If;" got through as a plain action with
			 * no lists, and running it crashed. */
			return fail(p, "%.*s needs { and actions after its conditions",
				(int)len, word);
		} else {
			p->s = word;
			const char *end = action_end(p);
			if (!end) {
				return fail(p, "a quote or a { is not closed");
			}
			const char *trim = end;
			while (trim > word && isspace((unsigned char)trim[-1])) {
				trim--;
			}
			if (trim - word == 4 && strncasecmp(word, "None", 4) == 0) {
				return fail(p, "None must be alone");
			}
			if (trim > word && !parse_plain(p, out, word, trim)) {
				return false;
			}
			p->s = end;
		}
		skip_space(p);
		if (*p->s == ';') {
			p->s++;
		} else if (*p->s && !(*p->s == '}' && p->depth > 0)) {
			return fail(p, "expected ; at \"%.20s\"", p->s);
		}
	}
}

bool action_list_parse(struct action_list *out, const char *text,
		enum action_where where, char *err, size_t err_size) {
	*out = (struct action_list){0};
	const char *t = text;
	while (isspace((unsigned char)*t)) {
		t++;
	}
	size_t len = strlen(t);
	while (len > 0 && isspace((unsigned char)t[len - 1])) {
		len--;
	}
	if (len == 0 || (len == 4 && strncasecmp(t, "None", 4) == 0)) {
		return true;
	}
	struct parse p = { text, where, err, err_size, 0 };
	if (!parse_list(&p, out)) {
		action_list_finish(out);
		return false;
	}
	return true;
}

/* ---- Running ---------------------------------------------------------- */

static bool test_one(const struct action_query *q,
		const struct action_window *w) {
	switch (q->type) {
	case QUERY_FOCUSED:
		return w->focused;
	case QUERY_DECORATED:
		return w->decorated;
	case QUERY_APP_ID:
		return fnmatch(q->pattern, w->app_id ? w->app_id : "",
			FNM_CASEFOLD) == 0;
	case QUERY_TITLE:
		return fnmatch(q->pattern, w->title ? w->title : "",
			FNM_CASEFOLD) == 0;
	case QUERY_MAXIMIZED:
		return w->maximized_horizontal && w->maximized_vertical;
	case QUERY_MAXIMIZEDHORIZONTAL:
		return w->maximized_horizontal;
	case QUERY_MAXIMIZEDVERTICAL:
		return w->maximized_vertical;
	case QUERY_ICONIFIED:
		return w->iconified;
	case QUERY_SHADED:
		return w->shaded;
	case QUERY_OMNIPRESENT:
		return w->omnipresent;
	case QUERY_FULLSCREEN:
		return w->fullscreen;
	case QUERY_MARKED:
		return w->marked;
	case QUERY_TAGGED:
		return w->tagged;
	case QUERY_TABBED:
		return w->tabbed;
	}
	return false;
}

bool action_test(const struct action *action, const struct action_window *w) {
	for (size_t i = 0; i < action->nqueries; i++) {
		const struct action_query *q = &action->queries[i];
		bool yes = w ? test_one(q, w) : false;
		if (yes == q->negate) {
			return false;
		}
	}
	return true;
}

/* What Screenshot is given, as enum action_shot, or -1. */
static int shot_arg(const char *s, const char *end) {
	int value = 0;
	for (bool first = true; s < end; first = false) {
		const char *word = s;
		while (s < end && !isspace((unsigned char)*s)) {
			s++;
		}
		size_t len = (size_t)(s - word);
		int bit = -1;
		for (int i = 0; i < 4 && first; i++) {
			if (strlen(shot_words[i]) == len &&
					strncasecmp(word, shot_words[i], len) == 0) {
				bit = i;
			}
		}
		if (len == 4 && strncasecmp(word, "save", 4) == 0) {
			bit = ACTION_SHOT_SAVE;
		} else if (len == 4 && strncasecmp(word, "copy", 4) == 0) {
			bit = ACTION_SHOT_COPY;
		}
		if (bit < 0) {
			return -1;
		}
		value |= bit;
		while (s < end && isspace((unsigned char)*s)) {
			s++;
		}
	}
	return value;
}

/* ---- Writing back --------------------------------------------------- */

struct out {
	char *buf;
	size_t size, n;
};

__attribute__((format(printf, 2, 3)))
static void put(struct out *o, const char *fmt, ...) {
	if (o->n >= o->size) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	int k = vsnprintf(o->buf + o->n, o->size - o->n, fmt, ap);
	va_end(ap);
	o->n += k > 0 ? (size_t)k : 0;
}

static void put_list(struct out *o, const struct action_list *list) {
	for (size_t i = 0; i < list->len; i++) {
		const struct action *a = &list->v[i];
		put(o, "%s%s", i ? "; " : "", action_name(a->type));
		const char *tab = a->arg ? strchr(a->arg, '\t') : NULL;
		if (tab && (a->type == ACTION_SETMONITOR ||
				a->type == ACTION_SETDROPDOWN ||
				a->type == ACTION_SHOWDROPDOWNDIALOG)) {
			const char *value = strchr(tab + 1, '\t');
			put(o, " %.*s ", (int)(tab - a->arg), a->arg);
			if (value) {
				put(o, "%.*s \"%s\"", (int)(value - tab - 1), tab + 1,
					value + 1);
			} else {
				put(o, "%s", tab + 1);
			}
		} else if ((a->type == ACTION_SETWALLPAPER || a->type == ACTION_SETOPTION) &&
				tab) {
			put(o, " %.*s \"%s\"", (int)(tab - a->arg), a->arg, tab + 1);
		} else if (a->arg && arg_kind(a->type) == ARG_NAME &&
				strpbrk(a->arg, " \t;{}")) {
			/* Quoted, or it wouldn't read back as one name. */
			put(o, " \"%s\"", a->arg);
		} else if (a->arg) {
			put(o, " %s", a->arg);
		}
		enum arg_kind kind = arg_kind(a->type);
		if (kind == ARG_NUMBER && a->value != 1) {
			put(o, " %d", a->value);
		} else if (kind == ARG_DIR && a->value == ACTION_DIR_HORIZONTAL) {
			put(o, " horizontal");
		} else if (kind == ARG_DIR && a->value == ACTION_DIR_VERTICAL) {
			put(o, " vertical");
		} else if (kind == ARG_WORKSPACE && a->value > 0) {
			put(o, " %d", a->value);
		} else if (kind == ARG_WORKSPACE) {
			for (size_t w = 0; w < sizeof(workspace_words) /
					sizeof(workspace_words[0]); w++) {
				if (workspace_words[w].value == a->value) {
					put(o, " %s", workspace_words[w].name);
					break;
				}
			}
		} else if (kind == ARG_WHERE && a->value) {
			put(o, " current");
		} else if (kind == ARG_SHOT) {
			put(o, " %s%s%s", shot_words[a->value & ACTION_SHOT_TARGET],
				a->value & ACTION_SHOT_SAVE ? " save" : "",
				a->value & ACTION_SHOT_COPY ? " copy" : "");
		} else if (kind == ARG_LAYER) {
			put(o, " %s", a->value == 0 ? "bottom" :
				a->value == 2 ? "top" : "normal");
		}
		if (!a->then) {
			continue;
		}
		for (size_t j = 0; j < a->nqueries; j++) {
			const struct action_query *q = &a->queries[j];
			put(o, " %s%s", q->negate ? "!" : "", queries[q->type].name);
			if (q->pattern) {
				char quote = strchr(q->pattern, '\'') ? '"' : '\'';
				put(o, "=%c%s%c", quote, q->pattern, quote);
			}
		}
		put(o, " { ");
		put_list(o, a->then);
		put(o, " }");
		if (a->otherwise->len) {
			put(o, " Else { ");
			put_list(o, a->otherwise);
			put(o, " }");
		}
	}
}

const char *action_list_str(const struct action_list *list, char *buf,
		size_t size) {
	buf[0] = '\0';
	if (list->len == 0) {
		snprintf(buf, size, "None");
		return buf;
	}
	struct out o = { buf, size, 0 };
	put_list(&o, list);
	return buf;
}
