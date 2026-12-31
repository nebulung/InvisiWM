// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the action parser. */
#include "../src/action.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* Parse text and return it written back, or "ERR: message". */
static const char *round_trip(const char *text, enum action_where where) {
	static char out[512];
	struct action_list list;
	char err[200];
	if (!action_list_parse(&list, text, where, err, sizeof(err))) {
		CHECK(list.len == 0);
		snprintf(out, sizeof(out), "ERR: %s", err);
	} else {
		action_list_str(&list, out, sizeof(out));
	}
	action_list_finish(&list);
	return out;
}

#define RT(text, where, want) do { \
	const char *got = round_trip(text, where); \
	if (strcmp(got, want) != 0) { \
		fprintf(stderr, "FAIL %s:%d: \"%s\" gave \"%s\", want \"%s\"\n", \
			__FILE__, __LINE__, text, got, want); \
		failures++; \
	} \
} while (0)

static void test_notifications(void) {
	RT("shownotifications; ToggleDoNotDisturb; ClearNotifications",
		ACTION_IN_KEY,
		"ShowNotifications; ToggleDoNotDisturb; ClearNotifications");
	RT("ShowNotifications", ACTION_IN_MENU, "ShowNotifications");
}

static void test_if(void) {
	enum action_where K = ACTION_IN_KEY;
	RT("ForEach { If app_id=firefox { Focus; Raise; Stop } }; Execute firefox",
		K, "ForEach { If app_id='firefox' { Focus; Raise; Stop } }; "
		"Execute firefox");
	RT("if !focused title='*a b*' {close} else {Lower}", K,
		"If !focused title='*a b*' { Close } Else { Lower }");
	RT("If app_id=f'x { Raise }", K, "If app_id=\"f'x\" { Raise }");
	RT("If title=a'b\"c { Raise }", K,
		"ERR: a pattern can't hold both ' and \"");
	RT("ForEach !decorated { Raise } Else { Lower }; Terminal", K,
		"ForEach !decorated { Raise } Else { Lower }; Terminal");
	RT("If focused { If app_id=x { Close } }", K,
		"If focused { If app_id='x' { Close } }");
	/* Braces in a command are its own, outside and inside a block. */
	RT("If focused { Execute sh -c 'echo }'; Execute echo {a,b} }", K,
		"If focused { Execute sh -c 'echo }'; Execute echo {a,b} }");
	RT("Execute echo }", K, "Execute echo }");
	RT("If focused { }", K, "If focused {  }");
	RT("If { Close }", K, "ERR: If needs a condition before {");
	RT("If focused Close", K,
		"ERR: unknown condition \"Close\"; conditions are such as "
		"focused, maximized, shaded or app_id=");
	RT("If focused { Close", K, "ERR: a { is not closed");
	RT("If urgent { Close }", K,
		"ERR: the condition urgent isn't built yet");
	RT("If app_id { Close }", K,
		"ERR: app_id needs = and a pattern, such as app_id=foot*");
	RT("If focused=yes { Close }", K,
		"ERR: focused takes no =; write !focused for not");
	RT("If focused { Close } Else Lower", K,
		"ERR: Else needs { and actions after it");
	RT("If focused { Close } Lower", K, "ERR: expected ; at \"Lower\"");
	RT("If focused { GroupingDrag }", K, "ERR: GroupingDrag can't be used in a key binding");
	RT("If focused { None }", K, "ERR: None must be alone");
	RT("Maximize", K, "Maximize");
	RT("ToggleMaximize vert", K, "ToggleMaximize vertical");
	RT("Unmaximize Horizontal", K, "Unmaximize horizontal");
	RT("Maximize sideways", K, "ERR: Maximize takes both, horizontal or "
		"vertical, not \"sideways\"");
	RT("Iconify foo", K, "ERR: Iconify takes nothing after it");
	RT("If !shaded maximizedvertical { ToggleShade }", K,
		"If !shaded maximizedvertical { ToggleShade }");
	RT("ActivateClientRel", K, "ActivateClientRel");
	RT("ActivateClientRel -1", K, "ActivateClientRel -1");
	RT("activateclientnum 3", K, "ActivateClientNum 3");
	RT("MoveClientRel x", K, "ERR: MoveClientRel takes a whole number, "
		"not \"x\"");
	RT("MoveClientRel 2x", K, "ERR: MoveClientRel takes a whole number, "
		"not \"2x\"");
	RT("GroupingDrag", K, "ERR: GroupingDrag can't be used in a key binding");
	RT("If tabbed !marked { Detach }", K, "If tabbed !marked { Detach }");
	RT("raiselower", K, "RaiseLower");
	RT("SendToLayer above", K, "SendToLayer top");
	RT("SendToLayer Bottom", K, "SendToLayer bottom");
	RT("SendToLayer middle", K, "SendToLayer normal");
	RT("SendToLayer", K, "ERR: SendToLayer takes top, normal or bottom, "
		"not \"\"");
	RT("GoToDesktop 3", K, "GoToDesktop 3");
	RT("gotoworkspace Prev", K, "GoToDesktop previous");
	RT("SendToDesktop east", K, "SendToDesktop right");
	RT("TakeToDesktop last", K, "TakeToDesktop last");
	RT("AddDesktop", K, "AddDesktop");
	RT("adddesktop Last", K, "AddDesktop");
	RT("AddWorkspace current", K, "AddDesktop current");
	RT("RemoveDesktop current", K, "RemoveDesktop current");
	RT("RemoveDesktop 2", K, "ERR: RemoveDesktop takes last or current, "
		"not \"2\"");
	RT("ToggleShowDesktop", K, "ToggleShowDesktop");
	RT("GoToDesktop", K, "ERR: GoToDesktop takes a workspace number from 1, "
		"or next, previous, left, right, up, down or last, not \"\"");
	RT("GoToDesktop 0", K, "ERR: GoToDesktop takes a workspace number from "
		"1, or next, previous, left, right, up, down or last, not \"0\"");
	RT("SendToLayer sky", K, "ERR: SendToLayer takes top, normal or bottom, "
		"not \"sky\"");

	/* Testing windows. */
	struct action_list list;
	char err[200];
	CHECK(action_list_parse(&list, "If focused app_id=FOO* !title=*x* "
		"{ Close }", K, err, sizeof(err)));
	const struct action *a = &list.v[0];
	struct action_window w = { .focused = true, .decorated = true,
		.app_id = "foot", .title = "top" };
	CHECK(action_test(a, &w));
	w.title = "vix";
	CHECK(!action_test(a, &w));
	w.title = NULL;
	CHECK(action_test(a, &w));
	w.focused = false;
	CHECK(!action_test(a, &w));
	CHECK(!action_test(a, NULL));
	{
		struct action_list l2;
		CHECK(action_list_parse(&l2, "If maximized !iconified { Close }", K,
			err, sizeof(err)));
		struct action_window m = { .maximized_horizontal = true };
		CHECK(!action_test(&l2.v[0], &m));
		m.maximized_vertical = true;
		CHECK(action_test(&l2.v[0], &m));
		m.iconified = true;
		CHECK(!action_test(&l2.v[0], &m));
		action_list_finish(&l2);
	}
	struct action_list copy;
	action_list_copy(&copy, &list);
	action_list_finish(&list);
	w.focused = true;
	CHECK(action_test(&copy.v[0], &w) && copy.v[0].then->len == 1);
	action_list_finish(&copy);

	CHECK(action_list_parse(&list, "If !focused { Close }", K, err,
		sizeof(err)));
	CHECK(action_test(&list.v[0], NULL));
	action_list_finish(&list);
}

int main(void) {
	const enum action_where K = ACTION_IN_KEY, M = ACTION_IN_MOUSE;
	RT("Close", K, "Close");
	RT("close", K, "Close");
	RT("  Raise ;Focus;  Close  ", K, "Raise; Focus; Close");
	RT("Execute foot -e top", K, "Execute foot -e top");
	RT("Exec foot", K, "Execute foot");                 /* PekWM spelling */
	RT("Quit", K, "Exit");                              /* old name */
	RT("Execute sh -c 'a; b'; Raise", K, "Execute sh -c 'a; b'; Raise");
	RT("Execute sh -c \"a; b\"", K, "Execute sh -c \"a; b\"");
	RT("Execute echo \"x\\\"; y\"", K, "Execute echo \"x\\\"; y\"");
	RT("None", K, "None");
	RT("", K, "None");
	RT("Focus; Raise; Move", M, "Focus; Raise; Move");
	RT("Resize", M, "Resize");
	RT("Move; Resize", K, "Move; Resize");

	RT("GroupingDrag", K, "ERR: GroupingDrag can't be used in a key binding");
	RT("Execute", K, "ERR: Execute needs a command after it");
	RT("Close now", K, "ERR: Close takes nothing after it");
	RT("Kill", K, "ERR: Kill isn't built yet");
	RT("ShowMenu Root", K, "ShowMenu Root");
	RT("SessionLogout", M, "SessionLogout");
	RT("Screenshot", K, "Screenshot area");
	RT("screenshot WINDOW  copy", M, "Screenshot window copy");
	RT("Screenshot all copy save", M, "Screenshot all save copy");
	RT("Screenshot save", M, "Screenshot area save");
	RT("SetWallpaper eDP-1", K, "SetWallpaper eDP-1");
	RT("SetWallpaper eDP-1 \"\"", K, "SetWallpaper eDP-1 \"\"");
	RT("SetWallpaper 'HDMI-A-1' '/a b/c.png'; Raise", K,
		"SetWallpaper HDMI-A-1 \"/a b/c.png\"; Raise");
	RT("SetWallpaper X11-1 ~/p.jpg", K, "SetWallpaper X11-1 \"~/p.jpg\"");
	const char *wp_err = "ERR: SetWallpaper needs a monitor's name, then a "
		"picture or folder, \"\" for just the colour, or nothing to go back "
		"to the settings, such as SetWallpaper eDP-1 \"~/Pictures/hull.png\"";
	RT("ShowWallpaperBrowser", K, "ShowWallpaperBrowser");
	RT("ShowWallpaperBrowser \"eDP-1\"; Raise", K,
		"ShowWallpaperBrowser eDP-1; Raise");
	const char *wb_err = "ERR: ShowWallpaperBrowser takes a monitor's name, "
		"such as eDP-1, or nothing";
	RT("ShowWallpaperBrowser a/b", K, wb_err);
	RT("ShowWallpaperBrowser eDP-1 b", K, wb_err);
	RT("SetWallpaper", K, wp_err);
	RT("SetWallpaper 3 a.png", K, wp_err);
	RT("SetWallpaper a/b a.png", K, wp_err);
	RT("SetWallpaper eDP-1 a b", K, wp_err);
	RT("SetWallpaper eDP-1 a\"b\"~", K, wp_err);
	RT("SetWallpaper er \\", K, wp_err);
	RT("SetWallpaper eDP-1 'a\\b'", K, wp_err);
	RT("SetWallpaper eDP-1 'a\"b'", K, wp_err);
	RT("SetWallpaper eDP-1 \"a", K, "ERR: a quote or a { is not closed");
	/* Found by fuzzing: names that need quotes print with them, and
	 * SetTheme takes a folder's name, never a path. */
	RT("SetTheme \"My Theme\"", K, "SetTheme \"My Theme\"");
	RT("ShowMenu \"a;b\"", K, "ShowMenu \"a;b\"");
	const char *th_err = "ERR: SetTheme needs a theme's folder name after "
		"it, in quotes if it has spaces";
	RT("SetTheme \"~/S b.png\"", K, th_err);
	RT("SetTheme ..", K, th_err);
	RT("SetTheme {\\;SetWallpaper e", K, th_err);
	RT("SetTheme a\\b", K, th_err);
	RT("SetTheme .hidden", K, th_err);
	RT("If;", K, "ERR: If needs { and actions after its conditions");
	RT("Raise; foreach;Lower", K,
		"ERR: foreach needs { and actions after its conditions");
	RT("If}", K, "ERR: If needs { and actions after its conditions");
	/* SetMonitor: a monitor, a key and what that key takes. */
	RT("SetMonitor eDP-1 mode \"1920x1080@59.94\"", K,
		"SetMonitor eDP-1 Mode \"1920x1080@59.94\"");
	RT("SetMonitor eDP-1 Scale 1.5; Raise", K,
		"SetMonitor eDP-1 Scale \"1.5\"; Raise");
	RT("SetMonitor DP-2 Position \"LeftOf eDP-1\"", K,
		"SetMonitor DP-2 Position \"LeftOf eDP-1\"");
	RT("SetMonitor eDP-1 Mode", K, "SetMonitor eDP-1 Mode");
	const char *mon_err = "ERR: SetMonitor needs a monitor's name, then "
		"Mode, Scale or Position and its value, or no value to go back to "
		"the settings, such as SetMonitor eDP-1 Scale \"1.5\"";
	RT("SetMonitor", K, mon_err);
	RT("SetMonitor eDP-1", K, mon_err);
	RT("SetMonitor eDP-1 Colour red", K, mon_err);
	RT("SetMonitor eDP-1 Scale 9", K, mon_err);
	RT("SetMonitor eDP-1 Mode big", K, mon_err);
	RT("SetMonitor eDP-1 Mode 1920x1080 60", K, mon_err);
	RT("SetMonitor 3 Scale 1", K, mon_err);
	RT("SetMonitor eDP-1 Position \"Above a\\\"b\"", K, mon_err);
	/* SetOption: only the names and values options.h knows. */
	RT("SetOption Focus", K, "SetOption Focus");
	RT("SetOption Focus \"None\"", K, "SetOption Focus \"None\"");
	RT("SetOption Focus \"Focus; Raise\"; Raise", K,
		"SetOption Focus \"Focus; Raise\"; Raise");
	RT("SetOption Workspaces 3", K, "SetOption Workspaces \"3\"");
	const char *opt_err = "ERR: SetOption needs a name from the Settings "
		"menu, such as Focus, then one of its values in quotes, or nothing "
		"to go back to the settings";
	RT("SetOption", K, opt_err);
	RT("SetOption MonitorHook \"rm -rf\"", K, opt_err);
	RT("SetOption Workspaces 64", K, opt_err);
	RT("SetOption Focus \"Close\"", K, opt_err);
	RT("SetOption Focus None extra", K, opt_err);
	RT("showmenu \"My Apps\"; Raise", ACTION_IN_MENU,
		"ShowMenu \"My Apps\"; Raise");
	RT("ShowMenu 'Window'", M, "ShowMenu Window");
	RT("ShowMenu", K, "ERR: ShowMenu needs a menu's name after it, in quotes "
		"if it has spaces");
	RT("ShowMenu My Apps", K, "ERR: ShowMenu needs a menu's name after it, "
		"in quotes if it has spaces");
	RT("ShowMenu \"a\\\"b\"", K, "ERR: ShowMenu needs a menu's name after it, "
		"in quotes if it has spaces");
	RT("nextwindow; PreviousWindow", K, "NextWindow; PreviousWindow");
	RT("Frobnicate", K, "ERR: unknown action \"Frobnicate\"");
	RT("Raise; Bogus", K, "ERR: unknown action \"Bogus\"");
	RT("None; Close", K, "ERR: None must be alone");
	RT("Close; None", K, "ERR: None must be alone");
	RT("Execute sh -c 'oops", K, "ERR: a quote or a { is not closed");
	RT("If focused { Execute s{; Raise }", K,
		"ERR: a quote or a { is not closed");
	RT("Execute s{; Raise", K, "Execute s{; Raise");

	struct action_list a, b;
	char err[100];
	CHECK(action_list_parse(&a, "Execute x; Close", K, err, sizeof(err)));
	action_list_copy(&b, &a);
	action_list_finish(&a);
	CHECK(b.len == 2 && strcmp(b.v[0].arg, "x") == 0 && b.v[1].arg == NULL);
	action_list_finish(&b);

	test_notifications();
	test_if();
	if (failures == 0) {
		printf("action tests passed\n");
	}
	return failures ? 1 : 0;
}
