// SPDX-License-Identifier: GPL-2.0-or-later
/* The settings the Settings menu changes (bbLean's way: configured from the
 * menu, no file editing). SetOption NAME "VALUE" writes one of these to
 * choices.conf, which is read after visiwm.conf; SetOption NAME alone
 * takes the choice back out. Only the names and values here are accepted,
 * so no menu, or program piping one, can write anything else there. */
#ifndef VISIWM_OPTIONS_H
#define VISIWM_OPTIONS_H

#include <stddef.h>
#include <string.h>

#define OPTION_MAX_VALUES 10

struct visi_option_value {
	const char *label;  /* the menu line, _ before its key */
	const char *value;  /* what is written */
};

struct visi_option {
	const char *name;   /* SetOption's word */
	const char *label;  /* the Settings menu line */
	const char *section, *key;
	struct visi_option_value values[OPTION_MAX_VALUES];
};

static const struct visi_option options[] = {
	{"Focus", "_Focus", "Mouse.Frame.Enter", "Any", {
		{"_Click to focus", "None"},
		{"Focus _follows the mouse", "Focus"},
		{"Follows the mouse and _raises", "Focus; Raise"}}},
	{"FocusNew", "New windows take f_ocus", "General", "FocusNew", {
		{"_Yes", "yes"}, {"_No", "no"}}},
	{"Placement", "New windows o_pen", "General", "Placement", {
		{"In the _center", "CenteredOnParent Centered"},
		{"Where they cover _least", "CenteredOnParent Smart"},
		{"Under the _mouse", "CenteredOnParent UnderMouse"}}},
	{"PlaceOn", "Open on _monitor", "General", "PlaceOn", {
		{"The _mouse's", "Mouse"}, {"The _focused window's", "Active"},
		{"The _primary", "Primary"}}},
	{"RememberWindows", "_Remember size and place", "General",
		"RememberWindows", {
		{"_Yes, for each app", "yes"}, {"_No", "no"}}},
	{"EdgeAttract", "Snap to _edges", "General", "EdgeAttract", {
		{"_Off", "0"}, {"_Near: 10 pixels", "10"}, {"_Far: 30 pixels", "30"}}},
	{"WindowAttract", "Snap to _windows", "General", "WindowAttract", {
		{"_Off", "0"}, {"_Near: 10 pixels", "10"}, {"_Far: 30 pixels", "30"}}},
	{"Workspaces", "Wor_kspaces", "Workspaces", "Count", {
		{"_1", "1"}, {"_2", "2"}, {"_3", "3"}, {"_4", "4"}, {"_5", "5"},
		{"_6", "6"}, {"_7", "7"}, {"_8", "8"}, {"_9", "9"}}},
	{"WorkspaceWrap", "Workspaces wr_ap round", "Workspaces", "Wrap", {
		{"_Yes", "yes"}, {"_No", "no"}}},
	{"CyclePopup", "_Alt-Tab list", "General", "CyclePopup", {
		{"_Shown", "yes"}, {"_Hidden", "no"}}},
	{"CycleOutline", "Alt-Tab o_utline", "General", "CycleOutline", {
		{"_Shown", "yes"}, {"_Hidden", "no"}}},
	{"CycleWorkspaces", "Alt-_Tab goes through", "General",
		"CycleWorkspaces", {
		{"_This workspace", "no"}, {"_All workspaces", "yes"}}},
	{"Screenshots", "Screens_hots are", "General", "Screenshots", {
		{"_Saved and copied", "SaveAndCopy"}, {"Only sa_ved", "Save"},
		{"Only _copied", "Copy"}}},
	{"Blur", "_Blur behind glass", "General", "Blur", {
		{"_On", "yes"}, {"O_ff", "no"}}},
	{"LiveBlur", "_Live blur", "General", "LiveBlur", {
		{"_On: windows too", "yes"}, {"O_ff: the wallpaper only", "no"}}},
	{"DropDownSlide", "Drop-down apps sli_de", "General", "DropDownSlide", {
		{"_Yes", "yes"}, {"_No", "no"}}},
};

#define OPTIONS (sizeof(options) / sizeof(options[0]))

static inline const struct visi_option *option_find(const char *name) {
	for (size_t i = 0; i < OPTIONS; i++) {
		if (strcmp(options[i].name, name) == 0) {
			return &options[i];
		}
	}
	return NULL;
}

/* value as one of o's, or NULL. */
static inline const struct visi_option_value *option_value_find(
		const struct visi_option *o, const char *value) {
	for (int i = 0; i < OPTION_MAX_VALUES && o->values[i].value; i++) {
		if (strcmp(o->values[i].value, value) == 0) {
			return &o->values[i];
		}
	}
	return NULL;
}

#endif
