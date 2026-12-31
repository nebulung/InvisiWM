// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM: a minimal compositor, adapted from tinywl (wlroots 0.17.1).
 *
 * VisiWM is free software under the GNU General Public License, version 2
 * or (at your option) any later version. See LICENSE.
 *
 * tinywl's notice, which applies to the code taken from it:
 *
 * Copyright (c) 2017, 2018 Drew DeVault
 * Copyright (c) 2014 Jari Vetoniemi
 * Copyright (c) 2023 The wlroots contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#define _POSIX_C_SOURCE 200809L
#include <glib.h>
#include "blur.h"
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include "choices.h"
#include "gtk_theme.h"
#include "terminal.h"
#include "decode.h"
#include "app_icons.h"
#include "outline.h"
#include "screenshot.h"
#include "server.h"
#include "shm_allocator.h"

_Static_assert(SETTINGS_MOD_SHIFT == WLR_MODIFIER_SHIFT &&
	SETTINGS_MOD_CTRL == WLR_MODIFIER_CTRL &&
	SETTINGS_MOD_ALT == WLR_MODIFIER_ALT &&
	SETTINGS_MOD_SUPER == WLR_MODIFIER_LOGO,
	"settings.h modifier values must match wlroots");

/* Log a mistake in a settings or theme file. data, if not NULL, is an int
 * that counts them. */
static void log_conf_warning(void *data, const char *name, int line,
		const char *msg) {
	if (data) {
		(*(int *)data)++;
	}
	if (line > 0) {
		wlr_log(WLR_ERROR, "%s:%d: %s", name, line, msg);
	} else {
		wlr_log(WLR_ERROR, "%s: %s", name, msg);
	}
}

/* Load the theme named in the settings: from ~/.config/visiwm/themes/
 * first, then the themes in this source tree, then the installed ones. */
void theme_dirs(char user[4096], const char *dirs[4]) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(user, 4096, "%s/visiwm/themes", xdg);
	} else {
		snprintf(user, 4096, "%s/.config/visiwm/themes",
			home ? home : "");
	}
	dirs[0] = user;
	dirs[1] = VISIWM_SOURCE_THEMES;
	dirs[2] = VISIWM_INSTALLED_THEMES;
	dirs[3] = NULL;
}

/* How long loading a theme waits for its pictures, all together, in ms:
 * longer at the start, when nothing is on screen yet and the disk is slow. */
#define THEME_TIMEOUT 5000
#define THEME_TIMEOUT_START 10000

static int64_t theme_deadline;

/* theme.c's pictures, decoded by the helper program. */
static cairo_surface_t *theme_image(const char *path, int max_side,
		char *err, size_t err_len) {
	return decode_wait(path, DECODE_PNG, max_side, theme_deadline, err,
		err_len);
}

static struct theme *load_theme(const char *name, int timeout,
		int *problems) {
	theme_set_image_loader(theme_image);
	theme_deadline = decode_now() + timeout;
	char user[4096];
	const char *dirs[4];
	theme_dirs(user, dirs);
	struct theme *theme = theme_load(name, dirs, log_conf_warning, problems);
	wlr_log(WLR_INFO, "Theme: %s", theme->name);
	return theme;
}

/* Read the system settings, then the user's on top: path, or
 * ~/.config/visiwm/visiwm.conf, then the quirks file's rules. The user's file holds only what they
 * change. Missing files mean the built-in defaults. */
static void load_settings(struct settings *settings, const char *path,
		bool nested, int *problems) {
	char buf[4096];
	if (!path) {
		const char *xdg = getenv("XDG_CONFIG_HOME");
		const char *home = getenv("HOME");
		if (xdg && xdg[0]) {
			snprintf(buf, sizeof(buf), "%s/visiwm/visiwm.conf", xdg);
		} else {
			snprintf(buf, sizeof(buf), "%s/.config/visiwm/visiwm.conf",
				home ? home : "");
		}
		path = buf;
	}
	struct conf conf;
	conf_init(&conf);
	const char *system[] = {VISIWM_SOURCE_CONFIG,
		VISIWM_INSTALLED_CONFIG};
	for (size_t i = 0; i < 2; i++) {
		if (conf_add_file(&conf, system[i], log_conf_warning, problems)) {
			wlr_log(WLR_INFO, "System settings from %s", system[i]);
			break;
		}
	}
	if (conf_add_file(&conf, path, log_conf_warning, problems)) {
		wlr_log(WLR_INFO, "Settings from %s", path);
	} else {
		wlr_log(WLR_INFO, "No settings at %s", path);
	}
	/* What was chosen in the menus wins over the user's file. */
	char choices[4096];
	choices_path(choices, sizeof(choices));
	if (conf_add_file(&conf, choices, log_conf_warning, problems)) {
		wlr_log(WLR_INFO, "Menu choices from %s", choices);
	}
	/* Rules for apps that misbehave, after the user's own. */
	const char *quirks[] = {VISIWM_SOURCE_QUIRKS,
		VISIWM_INSTALLED_QUIRKS};
	for (size_t i = 0; i < 2; i++) {
		if (conf_add_file(&conf, quirks[i], log_conf_warning, problems)) {
			wlr_log(WLR_INFO, "Quirks from %s", quirks[i]);
			break;
		}
	}
	settings_load(settings, &conf, nested, path, log_conf_warning, problems);
	conf_finish(&conf);

	char mods[32];
	wlr_log(WLR_INFO, "Mod is %s (%s)",
		settings_mods_str(settings->mod, mods, sizeof(mods)),
		nested ? "nested: NestedModifier" : "Modifier");
}

/* Read the system menus, then the user's ~/.config/visiwm/menu.conf;
 * a menu in the user's file replaces the system one of that name. */
static void load_menus(struct menu_set *menus, int *problems) {
	char user[4096];
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(user, sizeof(user), "%s/visiwm/menu.conf", xdg);
	} else {
		snprintf(user, sizeof(user), "%s/.config/visiwm/menu.conf",
			home ? home : "");
	}
	struct conf conf;
	conf_init(&conf);
	const char *system[] = {VISIWM_SOURCE_MENU, VISIWM_INSTALLED_MENU};
	for (size_t i = 0; i < 2; i++) {
		if (conf_add_file(&conf, system[i], log_conf_warning, problems)) {
			wlr_log(WLR_INFO, "System menus from %s", system[i]);
			break;
		}
	}
	if (conf_add_file(&conf, user, log_conf_warning, problems)) {
		wlr_log(WLR_INFO, "Menus from %s", user);
	}
	menu_set_load(menus, &conf, log_conf_warning, problems);
	conf_finish(&conf);
}

/* Read the settings and theme again. If either file has a mistake, nothing
 * changes: the old settings and theme stay, and the log says why. */
static int reconfigure(struct visiwm_server *server) {
	wlr_log(WLR_INFO, "Reconfigure");
	int problems = 0;
	struct settings settings;
	load_settings(&settings, server->config_path, server->nested, &problems);
	struct theme *theme = load_theme(settings.theme, THEME_TIMEOUT,
		&problems);
	struct menu_set menus;
	load_menus(&menus, &problems);
	if (problems > 0) {
		wlr_log(WLR_ERROR, "Reconfigure: %d mistake%s, see above; keeping "
			"the old settings, theme and menus", problems,
			problems == 1 ? "" : "s");
		settings_finish(&settings);
		theme_destroy(theme);
		menu_set_finish(&menus);
		return problems;
	}
	screenshot_cancel(server);
	menu_close(server);
	dialog_close(server);
	overview_close(server);
	menu_set_finish(&server->menus);
	server->menus = menus;
	cycle_end(server);
	reset_chains(server, -1);
	server->tap_keycode = 0;
	settings_finish(&server->settings);
	server->settings = settings;
	struct theme *old = server->theme;
	server->theme = theme;
	app_icons_clear(server);
	gtk_theme_apply(settings.gtk_themes ? theme : NULL);
	terminal_apply(settings.terminal_colors ? theme : NULL,
		settings.terminal_font);
	workspaces_configure(server);
	outputs_configure(server);
	wallpaper_reload(server);
	struct visiwm_keyboard *keyboard;
	wl_list_for_each(keyboard, &server->keyboards, link) {
		configure_keyboard(server, keyboard->wlr_keyboard);
	}
	/* Every frame, not just those of mapped windows: a window still opening
	 * or hidden by its app must not keep the old theme. */
	struct frame *f;
	wl_list_for_each(f, &server->frames, link) {
		frame_set_theme(f, theme);
	}
	struct view *view, *tmp;
	wl_list_for_each(view, &server->views, link) {
		if (view->frame->maximized) {
			apply_geometry(view); /* the border may have changed */
		}
	}
	theme_destroy(old);
	menu_pinned_reload(server);
	/* Rules with ApplyOn = "Reload". A Group may move a window between
	 * frames, but not change the focus order being walked. */
	wl_list_for_each_safe(view, tmp, &server->views, link) {
		if (!view->mapped) {
			continue;
		}
		update_shown_title(view);
		frame_update(view->frame);
		if (view->dropdown) {
			continue; /* below */
		}
		struct rule_props rp;
		rules_match(&server->settings.rules, view->impl->get_app_id(view),
			view->impl->get_title(view), view->impl->get_type(view),
			RULE_ON_RELOAD,
			view->impl->is_dialog(view), &rp);
		apply_rules(view, &rp);
		if (rp.iconified == 1) {
			view_iconify(view);
		} else if (rp.iconified == 0 && view->frame->iconified &&
				frame_here(server, view->frame)) {
			focus_raise(view);
		}
	}
	dropdowns_configure(server);
	/* A rule may have sent the focused window to another workspace. */
	struct view *focused = focused_view(server);
	if (focused && !frame_on_screen(server, focused->frame)) {
		unfocus_all(server);
		focus_fallback(server);
	}
	foreign_sync(server);
	ctl_broadcast(server->ctl, "reload\n");
	return 0;
}

void pending_choice_free(struct pending_choice *c) {
	if (c) {
		free(c->section);
		free(c->key);
		free(c->value);
		free(c->also_key);
		free(c->also_value);
		free(c);
	}
}

void choice_later(struct visiwm_server *server, struct pending_choice *c) {
	pending_choice_free(server->pending_choice);
	server->pending_choice = c;
	if (!server->reconfigure_pending) {
		server->reconfigure_pending = true;
		wl_event_loop_add_idle(wl_display_get_event_loop(server->wl_display),
			idle_reconfigure, server);
	}
}

void idle_reconfigure(void *data) {
	struct visiwm_server *server = data;
	server->reconfigure_pending = false;
	struct pending_choice *c = server->pending_choice;
	server->pending_choice = NULL;
	if (!c) {
		reconfigure(server);
		return;
	}
	/* A choice made in a menu: kept in choices.conf, and put back as it
	 * was if it is checked and the settings then don't load. */
	char path[4096], err[4300];
	choices_path(path, sizeof(path));
	char *old = NULL;
	char *before = c->trial ? choice_get(c->section, c->key) : NULL;
	/* A new theme brings its own desktop: wallpapers picked in the menus
	 * hold until then. Those written in visiwm.conf still win. */
	bool new_theme = strcmp(c->section, "General") == 0 &&
		strcmp(c->key, "Theme") == 0 && (!c->value ||
		!server->settings.theme ||
		strcmp(c->value, server->settings.theme) != 0);
	if (!choices_set(path, c->section, c->key, c->value,
			new_theme ? "Wallpaper" : c->forget ? c->section : NULL, &old, err, sizeof(err))) {
		wlr_log(WLR_ERROR, "%s %s: %s", c->section, c->key, err);
	} else if (c->also_key) {
		char *first = NULL;
		if (!choices_set(path, c->section, c->also_key, c->also_value, NULL,
				&first, err, sizeof(err))) {
			wlr_log(WLR_ERROR, "%s %s: %s", c->section, c->also_key, err);
		}
		free(first);
		reconfigure(server);
	} else if (reconfigure(server) > 0 && c->checked) {
		choices_restore(path, old);
		wlr_log(WLR_ERROR, "Theme \"%s\" not applied; keeping the old one",
			c->value);
	} else if (c->trial && server->monitors_refused) {
		choices_restore(path, old);
		wlr_log(WLR_ERROR, "%s %s not applied; keeping the old one",
			c->section, c->key);
		reconfigure(server);
	} else if (c->trial) {
		monitor_trial_start(server, c->section, c->key, before);
	}
	free(before);
	free(old);
	pending_choice_free(c);
}

/* Strip control characters, so a title can't break the reply's lines. */
static const char *one_line(const char *text, char *buf, size_t size) {
	size_t n = 0;
	for (; text && *text && n + 1 < size; text++) {
		buf[n++] = (unsigned char)*text < 0x20 ? ' ' : *text;
	}
	buf[n] = '\0';
	return buf;
}

/* A request from visiwm-ctl. */
static void handle_ctl(void *data, const char *request,
		struct ctl_reply *reply) {
	struct visiwm_server *server = data;
	while (*request == ' ') {
		request++;
	}
	const char *arg = strchr(request, ' ');
	size_t verb_len = arg ? (size_t)(arg - request) : strlen(request);
	arg = arg ? arg + 1 : "";
	if (session_locked(server) &&
			((verb_len == 6 && strncmp(request, "action", 6) == 0) ||
			(verb_len == 4 && strncmp(request, "type", 4) == 0) ||
			(verb_len == 7 && strncmp(request, "menukey", 7) == 0))) {
		/* As with keys: nothing acts on the session behind the lock. */
		ctl_printf(reply, "error: the session is locked\n");
	} else if (verb_len == 6 && strncmp(request, "action", 6) == 0) {
		struct action_list list;
		char err[200];
		if (!action_list_parse(&list, arg, ACTION_IN_CTL, err, sizeof(err))) {
			ctl_printf(reply, "error: %s\n", err);
		} else {
			run_actions(server, &list, cycle_view(server), -1);
			ctl_printf(reply, "ok\n");
		}
		action_list_finish(&list);
	} else if (verb_len == 6 && strncmp(request, "reload", 6) == 0) {
		int problems = reconfigure(server);
		if (problems) {
			ctl_printf(reply, "error: %d mistake%s in the settings or theme; "
				"nothing changed (see VisiWM's log)\n", problems,
				problems == 1 ? "" : "s");
		}
	} else if (verb_len == 7 && strncmp(request, "windows", 7) == 0) {
		ctl_printf(reply, "ok\n");
		struct view *focused = focused_view(server);
		struct view *view;
		wl_list_for_each(view, &server->views, link) {
			char app_id[256], title[512], states[192] = "", where[32] = "";
			const struct frame *f = view->frame;
			if (!frame_here(server, f)) {
				snprintf(where, sizeof(where), "workspace=%d",
					f->workspace + 1);
			}
			const char *names[] = {
				f->maximized == (FRAME_MAX_HORIZONTAL | FRAME_MAX_VERTICAL) ?
					"maximized" : f->maximized == FRAME_MAX_HORIZONTAL ?
					"maximizedhorizontal" : f->maximized ?
					"maximizedvertical" : NULL,
				f->fullscreen ? "fullscreen" : NULL,
				f->shaded ? "shaded" : NULL,
				f->iconified ? "iconified" : NULL,
				f->sticky ? "omnipresent" : NULL,
				f->layer == FRAME_LAYER_ABOVE ? "above" :
					f->layer == FRAME_LAYER_BELOW ? "below" : NULL,
				frame_count_views(f) > 1 ? "tabbed" : NULL,
				f->view != view ? "hiddentab" : NULL,
				view->marked ? "marked" : NULL,
				view->dropdown ? "dropdown" : NULL,
				f->tagged ? "tagged" : NULL,
				where[0] ? where : NULL,
			};
			for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
				if (names[i]) {
					size_t n = strlen(states);
					snprintf(states + n, sizeof(states) - n, "%s%s",
						n ? "," : "", names[i]);
				}
			}
			struct wlr_box box = view_box(view);
			ctl_printf(reply, "%u\t%s\t%dx%d+%d+%d\t%s\t%s\t%s\n", view->id,
				view == focused && frame_on_screen(server, f) ? "focused" : "-",
				box.width, box.height, box.x, box.y,
				states[0] ? states : "-",
				one_line(view->impl->get_app_id(view), app_id, sizeof(app_id)),
				one_line(view->impl->get_title(view), title, sizeof(title)));
		}
	} else if (verb_len == 10 && strncmp(request, "workspaces", 10) == 0) {
		ctl_printf(reply, "ok\n");
		for (int i = 0; i < server->workspace_count; i++) {
			char buf[32], name[256];
			ctl_printf(reply, "%d\t%s\t%s\n", i + 1,
				i == server->workspace ? "shown" : "-",
				one_line(workspace_name(server, i, buf, sizeof(buf)), name,
					sizeof(name)));
		}
	} else if (verb_len == 7 && strncmp(request, "session", 7) == 0) {
		ctl_printf(reply, "ok\n");
		lock_status(server, reply);
		ctl_printf(reply, "pointer\t%s\n", pointer_state(server));
		/* Where something new should show: the bar's notifications do. */
		ctl_printf(reply, "monitor\t%s\n", active_output_name(server));
	} else if (verb_len == 6 && strncmp(request, "layers", 6) == 0) {
		ctl_printf(reply, "ok\n");
		layers_list(server, reply);
	} else if (verb_len == 6 && strncmp(request, "popups", 6) == 0) {
		ctl_printf(reply, "ok\n");
		const struct { const char *name, *text; } popups[] = {
			{"chain", popup_text(server->chain_popup)},
			{"workspace", popup_text(server->workspace_popup)},
			{"cycle", popup_text(server->cycle_popup)},
			{"screenshot", screenshot_text(server)},
		};
		for (size_t i = 0; i < sizeof(popups) / sizeof(popups[0]); i++) {
			const char *text = popups[i].text;
			while (text && *text) {
				const char *end = strchr(text, '\n');
				size_t len = end ? (size_t)(end - text) : strlen(text);
				ctl_printf(reply, "%s\t%.*s\n", popups[i].name, (int)len,
					text);
				text += len + (end != NULL);
			}
		}
		menu_describe(server, reply);
		dialog_describe(server, reply);
		overview_describe(server, reply);
	} else if (verb_len == 4 && strncmp(request, "type", 4) == 0) {
		/* Text typed into the open dialog, a character at a time. */
		if (!server->dialog) {
			ctl_printf(reply, "error: no dialog is open\n");
		} else if (!g_utf8_validate(arg, -1, NULL)) {
			ctl_printf(reply, "error: not UTF-8\n");
		} else {
			for (const char *c = arg; *c && server->dialog;
					c = g_utf8_next_char(c)) {
				dialog_key(server, xkb_utf32_to_keysym(g_utf8_get_char(c)),
					0);
			}
			ctl_printf(reply, "ok\n");
		}
	} else if (verb_len == 7 && strncmp(request, "menukey", 7) == 0) {
		/* A key for the open menu or dialog, by its xkb name, such as
		 * Down; C-, A-, S- and W- before it hold Ctrl, Alt, Shift and
		 * Super. */
		static const struct { char c; uint32_t mod; } held[] = {
			{'C', WLR_MODIFIER_CTRL}, {'A', WLR_MODIFIER_ALT},
			{'S', WLR_MODIFIER_SHIFT}, {'W', WLR_MODIFIER_LOGO}};
		uint32_t mods = 0;
		for (size_t i = 0; i < 4; i++) {
			if (arg[0] == held[i].c && arg[1] == '-' && arg[2]) {
				mods |= held[i].mod;
				arg += 2;
				i = (size_t)-1; /* from the first again */
			}
		}
		bool ctrl = mods & WLR_MODIFIER_CTRL;
		xkb_keysym_t sym = xkb_keysym_from_name(arg, XKB_KEYSYM_NO_FLAGS);
		if (sym == XKB_KEY_NoSymbol) {
			sym = xkb_keysym_from_name(arg, XKB_KEYSYM_CASE_INSENSITIVE);
		}
		if (!server->menu && !server->dialog && !server->overview) {
			ctl_printf(reply, "error: no menu or dialog is open\n");
		} else if (sym == XKB_KEY_NoSymbol) {
			ctl_printf(reply, "error: no key called \"%s\"\n", arg);
		} else if (server->menu) {
			menu_key(server, sym, ctrl);
			ctl_printf(reply, "ok\n");
		} else if (server->overview) {
			overview_key(server, sym, mods);
			ctl_printf(reply, "ok\n");
		} else {
			dialog_key(server, sym, mods);
			ctl_printf(reply, "ok\n");
		}
	} else if (verb_len == 10 && strncmp(request, "wallpapers", 10) == 0) {
		ctl_printf(reply, "ok\n");
		struct visiwm_output *output;
		wl_list_for_each_reverse(output, &server->outputs, link) {
			char line[4600];
			wallpaper_describe(server, output, line, sizeof(line));
			ctl_printf(reply, "%s\n", line);
		}
	} else if (verb_len == 8 && strncmp(request, "monitors", 8) == 0) {
		ctl_printf(reply, "ok\n");
		struct visiwm_output *output;
		wl_list_for_each_reverse(output, &server->outputs, link) {
			char line[400];
			output_describe(output, line, sizeof(line));
			ctl_printf(reply, "%s\n", line);
		}
	} else if (verb_len == 5 && strncmp(request, "glass", 5) == 0) {
		ctl_printf(reply, "ok\n");
		blur_describe(server, reply);
	} else if (verb_len == 5 && strncmp(request, "watch", 5) == 0) {
		/* For the bar: the connection stays open and gets "changed" when
		 * windows or workspaces change, "reload" after a reload, "start
		 * MONITOR" for ShowStartMenu, "panel MONITOR" for ShowBarPanel,
		 * "calendar MONITOR" for ShowCalendar, "volume", "network", "battery"
		 * and "notifications MONITOR" for ShowVolume and the like, "quiet"
		 * for ToggleDoNotDisturb, "clear" for ClearNotifications, and "menu"
		 * when a menu or dialog opens, which closes any of those. */
		ctl_printf(reply, "ok\n");
		reply->watch = true;
	} else if (verb_len == 5 && strncmp(request, "theme", 5) == 0) {
		char name[256];
		ctl_printf(reply, "ok\n%s\n", one_line(server->settings.theme ?
			server->settings.theme : "", name, sizeof(name)));
	} else if (verb_len == 10 && strncmp(request, "lockscreen", 10) == 0) {
		ctl_printf(reply, "ok\n");
		lock_describe(server, reply);
	} else if (verb_len == 8 && strncmp(request, "terminal", 8) == 0) {
		char command[1024];
		ctl_printf(reply, "ok\n%s\n", one_line(server->settings.terminal,
			command, sizeof(command)));
	} else if (verb_len == 4 && strncmp(request, "help", 4) == 0) {
		ctl_printf(reply, "ok\naction LIST\nwindows\nworkspaces\nsession\n"
			"layers\npopups\nmonitors\n"
			"wallpapers\nglass\ntheme\nlockscreen\nterminal\nwatch\n"
			"menukey KEY\ntype TEXT\nreload\nhelp\n");
	} else {
		ctl_printf(reply, "error: unknown request \"%.*s\"; try help\n",
			(int)verb_len, request);
	}
}

/* SIGTERM and SIGINT: leave cleanly, as the Exit action does. */
static int handle_exit_signal(int signal, void *data) {
	struct visiwm_server *server = data;
	wl_display_terminate(server->wl_display);
	return 0;
}

static int handle_sighup(int signal, void *data) {
	reconfigure(data);
	return 0;
}

/* wlroots aborts if anything still listens to what it destroys. */
static void stop_listening(struct visiwm_server *server) {
	struct wl_listener *listeners[] = {
		&server->layout_change, &server->new_output, &server->new_input,
		&server->new_layer_surface, &server->new_xdg_toplevel,
		&server->new_xdg_popup, &server->new_xdg_decoration,
		&server->request_activate, &server->new_activation_token,
		&server->new_kde_decoration,
		&server->cursor_motion, &server->cursor_motion_absolute,
		&server->cursor_button, &server->cursor_axis, &server->cursor_frame,
		&server->request_cursor, &server->request_set_selection,
		&server->request_set_primary, &server->request_start_drag,
		&server->start_drag,
	};
	for (size_t i = 0; i < sizeof(listeners) / sizeof(listeners[0]); i++) {
		wl_list_remove(&listeners[i]->link);
	}
}

/* Everything main() set up goes, whether or not the backend started. */
static void shut_down(struct visiwm_server *server) {
	cycle_drop(server); /* its outline goes before the keyboards do */
	ctl_destroy(server->ctl);
	menu_finish_all(server);
	overview_close(server);
	dialog_finish_all(server);
	dropdowns_finish(server);
	wl_list_remove(&server->new_inhibitor.link);
	wl_list_remove(&server->pointer_grab_end.link);
	if (server->pointer_idle) {
		wl_event_source_remove(server->pointer_idle);
	}

	/* Once wl_display_run returns, we destroy all clients then shut down the
	 * server. */
	xwayland_finish(server);
	wl_display_destroy_clients(server->wl_display);
	pointer_finish(server);
	host_keys_finish(server);
	stop_listening(server);
	lock_finish(server);
	outputs_finish(server);
	popup_destroy(server->chain_popup);
	popup_destroy(server->workspace_popup);
	popup_destroy(server->cycle_popup);
	outline_destroy(server->cycle_outline);
	screenshot_finish(server);
	app_icons_clear(server);
	/* Before the scene takes its nodes. */
	wallpaper_finish(server);
	pending_choice_free(server->pending_choice);
	wlr_scene_node_destroy(&server->scene->tree.node);
	blur_finish();
	wlr_xcursor_manager_destroy(server->cursor_mgr);
	wlr_cursor_destroy(server->cursor);
	/* The backend takes its outputs with it, so it goes before the
	 * allocator and renderer they draw with. */
	wlr_backend_destroy(server->backend);
	wlr_allocator_destroy(server->allocator);
	wlr_renderer_destroy(server->renderer);
	wlr_output_layout_destroy(server->output_layout);
	wl_display_destroy(server->wl_display);
	settings_finish(&server->settings);
	theme_destroy(server->theme);
}

int main(int argc, char *argv[]) {
	wlr_log_init(getenv("VISIWM_DEBUG") ? WLR_DEBUG : WLR_INFO, NULL);
	char *startup_cmd = NULL;
	char *config_path = NULL;
	const char *usage = "Usage: %s [-c settings file] [-s startup command]\n";

	int c;
	while ((c = getopt(argc, argv, "c:s:h")) != -1) {
		switch (c) {
		case 'c':
			config_path = optarg;
			break;
		case 's':
			startup_cmd = optarg;
			break;
		default:
			printf(usage, argv[0]);
			return 0;
		}
	}
	if (optind < argc) {
		printf(usage, argv[0]);
		return 0;
	}

	struct visiwm_server server = {0};
	server.chain = -1;
	server.config_path = config_path;
	/* Nested in another desktop if wlroots will open a window in it. Only
	 * asked here: WAYLAND_DISPLAY is VisiWM's own socket later on. */
	server.nested = getenv("WAYLAND_DISPLAY") || getenv("DISPLAY");
	load_settings(&server.settings, config_path, server.nested, NULL);
	if (!server.settings.keymap) {
		wlr_log(WLR_ERROR, "xkb has no keyboard layouts: is xkb-data "
			"installed?");
		return 1;
	}
	server.theme = load_theme(server.settings.theme,
		THEME_TIMEOUT_START, NULL);
	load_menus(&server.menus, NULL);
	/* The Wayland display is managed by libwayland. It handles accepting
	 * clients from the Unix socket, manging Wayland globals, and so on. */
	server.wl_display = wl_display_create();
	/* The backend is a wlroots feature which abstracts the underlying input and
	 * output hardware. The autocreate option will choose the most suitable
	 * backend based on the current environment, such as opening an X11 window
	 * if an X11 server is running. */
	server.backend = wlr_backend_autocreate(
		wl_display_get_event_loop(server.wl_display), &server.session);
	if (server.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_backend");
		return 1;
	}
	host_keys_init(&server);

	/* Autocreates a renderer, either Pixman, GLES2 or Vulkan for us. The user
	 * can also specify a renderer using the WLR_RENDERER env var.
	 * The renderer is responsible for defining the various pixel formats it
	 * supports for shared memory, this configures that for clients. */
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (server.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_renderer");
		return 1;
	}

	wlr_renderer_init_wl_display(server.renderer, server.wl_display);

	/* Autocreates an allocator for us.
	 * The allocator is the bridge between the renderer and the backend. It
	 * handles the buffer creation, allowing wlroots to render onto the
	 * screen */
	server.allocator = allocator_create(server.backend,
		server.renderer);
	if (server.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create wlr_allocator");
		return 1;
	}

	/* This creates some hands-off wlroots interfaces. The compositor is
	 * necessary for clients to allocate surfaces, the subcompositor allows to
	 * assign the role of subsurfaces to surfaces and the data device manager
	 * handles the clipboard. Each of these wlroots interfaces has room for you
	 * to dig your fingers in and play with their behavior if you want. Note that
	 * the clients cannot set the selection directly without compositor approval,
	 * see the handling of the request_set_selection event below.*/
	server.compositor =
		wlr_compositor_create(server.wl_display, 5, server.renderer);
	wlr_subcompositor_create(server.wl_display);
	wlr_data_device_manager_create(server.wl_display);
	wlr_primary_selection_v1_device_manager_create(server.wl_display);
	/* Clipboard managers (wl-clipboard's watchers, cliphist). */
	wlr_data_control_manager_v1_create(server.wl_display);

	/* Creates an output layout, which a wlroots utility for working with an
	 * arrangement of screens in a physical layout. */
	server.output_layout = wlr_output_layout_create(server.wl_display);
	server.layout_change.notify = layout_change;
	wl_signal_add(&server.output_layout->events.change, &server.layout_change);

	/* Configure a listener to be notified when new outputs are available on the
	 * backend. */
	wl_list_init(&server.outputs);
	server.new_output.notify = server_new_output;
	wl_signal_add(&server.backend->events.new_output, &server.new_output);

	/* Create a scene graph. This is a wlroots abstraction that handles all
	 * rendering and damage tracking. All the compositor author needs to do
	 * is add things that should be rendered to the scene graph at the proper
	 * positions and then call wlr_scene_output_commit() to render a frame if
	 * necessary.
	 */
	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);
	outputs_init(&server);
	server.inhibit_mgr =
		wlr_keyboard_shortcuts_inhibit_v1_create(server.wl_display);
	server.new_inhibitor.notify = handle_new_inhibitor;
	wl_signal_add(&server.inhibit_mgr->events.new_inhibitor,
		&server.new_inhibitor);
	server.wallpaper_tree = wlr_scene_tree_create(&server.scene->tree);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND] =
		wlr_scene_tree_create(&server.scene->tree);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM] =
		wlr_scene_tree_create(&server.scene->tree);
	server.view_tree = wlr_scene_tree_create(&server.scene->tree);
	for (int i = 0; i < FRAME_LAYERS; i++) {
		server.layers[i] = wlr_scene_tree_create(server.view_tree);
	}
	/* Panels over windows, but under a focused fullscreen one. */
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_TOP] =
		wlr_scene_tree_create(server.view_tree);
	wlr_scene_node_place_below(
		&server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_TOP]->node,
		&server.layers[FRAME_LAYER_FULLSCREEN]->node);
	wl_list_init(&server.pinned_menus);
	server.pinned_tree = wlr_scene_tree_create(server.view_tree);
	wlr_scene_node_place_below(&server.pinned_tree->node,
		&server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_TOP]->node);
	server.unmanaged_tree = wlr_scene_tree_create(&server.scene->tree);
	server.shell_layers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY] =
		wlr_scene_tree_create(&server.scene->tree);
	server.layer_popup_tree = wlr_scene_tree_create(&server.scene->tree);
	server.overlay_tree = wlr_scene_tree_create(&server.scene->tree);
	blur_init(&server);
	server.chain_popup = popup_create(server.overlay_tree);
	server.workspace_popup = popup_create(server.overlay_tree);
	server.cycle_outline = outline_create(server.overlay_tree);
	server.cycle_popup = popup_create(server.overlay_tree);
	screenshot_init(&server);
	server.drag_tree = wlr_scene_tree_create(&server.scene->tree);
	lock_init(&server);   /* its tree goes over all the others */

	/* Set up xdg-shell version 3. The xdg-shell is a Wayland protocol which is
	 * used for application windows. For more detail on shells, refer to
	 * https://drewdevault.com/2018/07/29/Wayland-shells.html.
	 */
	wl_list_init(&server.views);
	wl_list_init(&server.frames);
	wl_list_init(&server.dropdowns);
	/* So apps are sharp at a scale such as 1.5, not drawn at 2 and shrunk. */
	wlr_viewporter_create(server.wl_display);
	wlr_fractional_scale_manager_v1_create(server.wl_display, 1);
	server.workspace_count = server.settings.workspaces;
	foreign_init(&server);
	wl_list_init(&server.layer_surfaces);
	glass_protocol_init(&server);
	server.layer_shell = wlr_layer_shell_v1_create(server.wl_display, 4);
	server.new_layer_surface.notify = server_new_layer_surface;
	wl_signal_add(&server.layer_shell->events.new_surface,
		&server.new_layer_surface);
	server.xdg_shell = wlr_xdg_shell_create(server.wl_display, 3);
	server.new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server.xdg_shell->events.new_toplevel,
		&server.new_xdg_toplevel);
	server.new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server.xdg_shell->events.new_popup,
		&server.new_xdg_popup);

	/* Offer both decoration protocols. KDE's starts every window as
	 * server-side, which GTK3 apps read as an offer to draw their frame. */
	server.xdg_decoration_mgr =
		wlr_xdg_decoration_manager_v1_create(server.wl_display);
	server.new_xdg_decoration.notify = server_new_xdg_decoration;
	wl_signal_add(&server.xdg_decoration_mgr->events.new_toplevel_decoration,
		&server.new_xdg_decoration);
	server.xdg_activation = wlr_xdg_activation_v1_create(server.wl_display);
	server.request_activate.notify = server_request_activate;
	wl_signal_add(&server.xdg_activation->events.request_activate,
		&server.request_activate);
	server.new_activation_token.notify = server_new_activation_token;
	wl_signal_add(&server.xdg_activation->events.new_token,
		&server.new_activation_token);
	server.kde_decoration_mgr =
		wlr_server_decoration_manager_create(server.wl_display);
	wlr_server_decoration_manager_set_default_mode(server.kde_decoration_mgr,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	server.new_kde_decoration.notify = server_new_kde_decoration;
	wl_signal_add(&server.kde_decoration_mgr->events.new_decoration,
		&server.new_kde_decoration);

	/*
	 * Creates a cursor, which is a wlroots utility for tracking the cursor
	 * image shown on screen.
	 */
	server.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server.cursor, server.output_layout);

	/* Creates an xcursor manager, another wlroots utility which loads up
	 * Xcursor themes to source cursor images from and makes sure that cursor
	 * images are available at all scale factors on the screen (necessary for
	 * HiDPI support). */
	server.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);

	/*
	 * wlr_cursor *only* displays an image on screen. It does not move around
	 * when the pointer moves. However, we can attach input devices to it, and
	 * it will generate aggregate events for all of them. In these events, we
	 * can choose how we want to process them, forwarding them to clients and
	 * moving the cursor around. More detail on this process is described in
	 * https://drewdevault.com/2018/07/17/Input-handling-in-wlroots.html.
	 *
	 * And more comments are sprinkled throughout the notify functions above.
	 */
	server.cursor_mode = TINYWL_CURSOR_PASSTHROUGH;
	server.cursor_motion.notify = server_cursor_motion;
	wl_signal_add(&server.cursor->events.motion, &server.cursor_motion);
	server.cursor_motion_absolute.notify = server_cursor_motion_absolute;
	wl_signal_add(&server.cursor->events.motion_absolute,
			&server.cursor_motion_absolute);
	server.cursor_button.notify = server_cursor_button;
	wl_signal_add(&server.cursor->events.button, &server.cursor_button);
	server.cursor_axis.notify = server_cursor_axis;
	wl_signal_add(&server.cursor->events.axis, &server.cursor_axis);
	server.cursor_frame.notify = server_cursor_frame;
	wl_signal_add(&server.cursor->events.frame, &server.cursor_frame);

	/*
	 * Configures a seat, which is a single "seat" at which a user sits and
	 * operates the computer. This conceptually includes up to one keyboard,
	 * pointer, touch, and drawing tablet device. We also rig up a listener to
	 * let us know when new input devices are available on the backend.
	 */
	wl_list_init(&server.keyboards);
	server.new_input.notify = server_new_input;
	wl_signal_add(&server.backend->events.new_input, &server.new_input);
	server.seat = wlr_seat_create(server.wl_display, "seat0");
	server.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&server.seat->events.request_set_cursor,
			&server.request_cursor);
	server.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&server.seat->events.request_set_selection,
			&server.request_set_selection);
	server.request_set_primary.notify = seat_request_set_primary;
	wl_signal_add(&server.seat->events.request_set_primary_selection,
			&server.request_set_primary);
	server.request_start_drag.notify = seat_request_start_drag;
	wl_signal_add(&server.seat->events.request_start_drag,
			&server.request_start_drag);
	server.start_drag.notify = seat_start_drag;
	wl_signal_add(&server.seat->events.start_drag, &server.start_drag);
	server.drag_destroy.notify = seat_drag_destroy;
	server.pointer_grab_end.notify = seat_pointer_grab_end;
	wl_signal_add(&server.seat->events.pointer_grab_end,
			&server.pointer_grab_end);
	lock_watch_seat(&server);
	pointer_init(&server);
	xwayland_init(&server);

	/* Add a Unix socket to the Wayland display. */
	const char *socket = wl_display_add_socket_auto(server.wl_display);
	if (!socket) {
		wlr_log(WLR_ERROR, "failed to create a Wayland socket");
		shut_down(&server);
		return 1;
	}

	/* Start the backend. This will enumerate outputs and inputs, become the DRM
	 * master, etc */
	if (!wlr_backend_start(server.backend)) {
		wlr_log(WLR_ERROR, "failed to start the backend");
		shut_down(&server);
		return 1;
	}

	/* Set the WAYLAND_DISPLAY environment variable to our socket and run the
	 * startup command if requested. */
	setenv("WAYLAND_DISPLAY", socket, true);
	server.ctl = ctl_create(wl_display_get_event_loop(server.wl_display),
		socket, handle_ctl, &server);
	if (server.ctl) {
		setenv("VISIWM_SOCK", ctl_path(server.ctl), true);
	}
	gtk_theme_apply(server.settings.gtk_themes ? server.theme : NULL);
	/* Before anything is started: it sets the environment. */
	terminal_apply(server.settings.terminal_colors ? server.theme : NULL,
		server.settings.terminal_font);
	if (startup_cmd) {
		spawn(startup_cmd);
	}
	/* Run the Wayland event loop. This does not return until you exit the
	 * compositor. Starting the backend rigged up all of the necessary event
	 * loop configuration to listen to libinput events, DRM events, generate
	 * frame events at the refresh rate, and so on. */
	wlr_log(WLR_INFO, "Running Wayland compositor on WAYLAND_DISPLAY=%s",
			socket);
	struct wl_event_loop *loop = wl_display_get_event_loop(server.wl_display);
	struct wl_event_source *signals[] = {
		wl_event_loop_add_signal(loop, SIGHUP, handle_sighup, &server),
		wl_event_loop_add_signal(loop, SIGTERM, handle_exit_signal, &server),
		wl_event_loop_add_signal(loop, SIGINT, handle_exit_signal, &server),
	};
	server.chain_timer = wl_event_loop_add_timer(loop, chain_timeout, &server);
	server.enter_timer = wl_event_loop_add_timer(loop, enter_timeout, &server);
	server.repeat_timer = wl_event_loop_add_timer(loop, repeat_key, &server);
	server.chain_popup_timer = wl_event_loop_add_timer(loop,
		chain_popup_timeout, &server);
	server.workspace_popup_timer = wl_event_loop_add_timer(loop,
		workspace_popup_timeout, &server);
	/* MonitorHook runs once at the start too, for the first monitors. */
	server.monitor_hook_timer = wl_event_loop_add_timer(loop,
		monitor_hook_run, &server);
	if (server.monitor_hook_timer) {
		wl_event_source_timer_update(server.monitor_hook_timer, 200);
	}
	wl_display_run(server.wl_display);
	reset_chains(&server, -1);
	if (server.repeat_timer) {
		wl_event_source_remove(server.repeat_timer);
	}
	if (server.chain_timer) {
		wl_event_source_remove(server.chain_timer);
	}
	if (server.enter_timer) {
		wl_event_source_remove(server.enter_timer);
	}
	if (server.chain_popup_timer) {
		wl_event_source_remove(server.chain_popup_timer);
	}
	if (server.workspace_popup_timer) {
		wl_event_source_remove(server.workspace_popup_timer);
	}
	if (server.monitor_hook_timer) {
		wl_event_source_remove(server.monitor_hook_timer);
	}
	for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
		if (signals[i]) {
			wl_event_source_remove(signals[i]);
		}
	}
	gtk_theme_restore();
	terminal_apply(NULL, NULL);
	shut_down(&server);
	return 0;
}
