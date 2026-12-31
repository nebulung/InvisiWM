// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. Running action lists, from keys, the mouse, rules and visiwm-ctl.
 *
 * Split from visiwm.c, which was adapted from tinywl (wlroots 0.17.1).
 * See LICENSE.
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
#include "options.h"
#include "screenshot.h"
#include "server.h"

/* Run a shell command, detached: the child forks again and exits, so the
 * command is adopted by init and never left as a zombie. */
void spawn(const char *command) {
	spawn_with(command, NULL, NULL);
}

void spawn_with(const char *command, const char *name, const char *value) {
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log_errno(WLR_ERROR, "fork failed");
		return;
	}
	if (pid == 0) {
		setsid();
		sigset_t set;
		sigemptyset(&set);
		sigprocmask(SIG_SETMASK, &set, NULL);
		if (fork() == 0) {
			if (name) {
				setenv(name, value, 1);
			}
			execl("/bin/sh", "/bin/sh", "-c", command, (void *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	waitpid(pid, NULL, 0);
}

/* Keep a SetTheme or SetWallpaper choice for idle_reconfigure. */
static void choose(struct visiwm_server *server, const struct action *a) {
	struct pending_choice *c = calloc(1, sizeof(*c));
	if (a->type == ACTION_SETTHEME) {
		c->section = strdup("General");
		c->key = strdup("Theme");
		c->value = strdup(a->arg);
		c->checked = true;
	} else if (a->type == ACTION_SETOPTION) {
		const char *tab = strchr(a->arg, '\t');
		char name[80];
		snprintf(name, sizeof(name), "%.*s",
			tab ? (int)(tab - a->arg) : (int)strlen(a->arg), a->arg);
		const struct visi_option *o = option_find(name);
		if (!o) {
			free(c);
			return;
		}
		c->section = strdup(o->section);
		c->key = strdup(o->key);
		c->value = tab ? strdup(tab + 1) : NULL;
	} else if (a->type == ACTION_SETDROPDOWN) {
		const char *key = strchr(a->arg, '\t') + 1;
		const char *value = strchr(key, '\t');
		char section[DROPDOWN_NAME_MAX + 20];
		snprintf(section, sizeof(section), "DropDowns.%.*s",
			(int)(key - 1 - a->arg), a->arg);
		c->section = strdup(section);
		c->key = value ? strndup(key, value - key) : strdup(key);
		c->value = value ? strdup(value + 1) : NULL;
		c->forget = strcmp(c->key, "Remove") == 0;
	} else if (a->type == ACTION_SETMONITOR) {
		const char *key = strchr(a->arg, '\t') + 1;
		const char *value = strchr(key, '\t');
		size_t n = (size_t)(key - a->arg) + 10;
		c->section = malloc(n);
		snprintf(c->section, n, "Monitors.%.*s", (int)(key - 1 - a->arg),
			a->arg);
		c->key = value ? strndup(key, value - key) : strdup(key);
		c->value = value ? strdup(value + 1) : NULL;
		c->trial = strcmp(c->key, "Position") != 0;
	} else {
		const char *tab = strchr(a->arg, '\t');
		size_t n = (tab ? (size_t)(tab - a->arg) : strlen(a->arg)) + 11;
		c->section = malloc(n);
		snprintf(c->section, n, "Wallpaper.%.*s",
			tab ? (int)(tab - a->arg) : (int)strlen(a->arg), a->arg);
		c->key = strdup("Image");
		c->value = tab ? strdup(tab + 1) : NULL;
	}
	choice_later(server, c);
}

static bool test_view(const struct action *a, struct view *view) {
	if (!view) {
		return action_test(a, NULL);
	}
	struct action_window w = {
		.focused = view->frame->focused,
		.decorated = view->frame->decorated,
		.maximized_horizontal = view->frame->maximized & FRAME_MAX_HORIZONTAL,
		.maximized_vertical = view->frame->maximized & FRAME_MAX_VERTICAL,
		.iconified = view->frame->iconified,
		.shaded = view->frame->shaded,
		.marked = view->marked,
		.tagged = view->frame->tagged,
		.tabbed = frame_count_views(view->frame) > 1,
		.omnipresent = view->frame->sticky,
		.fullscreen = view->frame->fullscreen,
		.app_id = view->impl->get_app_id(view),
		.title = view->impl->get_title(view),
	};
	return action_test(a, &w);
}

static bool run_list(struct visiwm_server *server,
	const struct action_list *list, struct view *view, int context);

/* ForEach: the windows are listed first, as running actions may reorder
 * or close them. Returns true on Stop. */
static bool run_foreach(struct visiwm_server *server,
		const struct action *a, int context) {
	size_t n = wl_list_length(&server->views), i = 0;
	unsigned int *ids = calloc(n ? n : 1, sizeof(*ids));
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		if (!view->dropdown) {
			ids[i++] = view->id;
		}
	}
	n = i;
	bool stop = false;
	for (i = 0; i < n && !stop; i++) {
		wl_list_for_each(view, &server->views, link) {
			if (view->id == ids[i]) {
				stop = run_list(server, test_view(a, view) ? a->then :
					a->otherwise, view, context);
				break;
			}
		}
	}
	free(ids);
	return stop;
}

/* Run a list of actions in order. view is the window they act on, or NULL
 * if there is none; actions that need one then do nothing. context is the
 * mouse context clicked, or -1 for keys and visiwm-ctl. */
void run_actions(struct visiwm_server *server,
		const struct action_list *list, struct view *view, int context) {
	run_list(server, list, view, context);
}

/* The kind of action a rule's AllowedActions can forbid, or 0. */
static unsigned rule_action_kind(enum action_type type) {
	switch (type) {
	case ACTION_MOVE:
		return RULE_ACT_MOVE;
	case ACTION_RESIZE:
		return RULE_ACT_RESIZE;
	case ACTION_ICONIFY:
		return RULE_ACT_ICONIFY;
	case ACTION_SHADE: case ACTION_UNSHADE: case ACTION_TOGGLESHADE:
	case ACTION_SHADELOWER: case ACTION_UNSHADERAISE:
		return RULE_ACT_SHADE;
	case ACTION_MAXIMIZE: case ACTION_UNMAXIMIZE: case ACTION_TOGGLEMAXIMIZE:
		return RULE_ACT_MAXIMIZE;
	case ACTION_TOGGLEFULLSCREEN:
		return RULE_ACT_FULLSCREEN;
	case ACTION_CLOSE:
		return RULE_ACT_CLOSE;
	case ACTION_TOGGLEALWAYSONTOP: case ACTION_TOGGLEALWAYSONBOTTOM:
	case ACTION_SENDTOTOPLAYER: case ACTION_SENDTONORMALLAYER:
	case ACTION_SENDTOBOTTOMLAYER: case ACTION_SENDTOLAYER:
		return RULE_ACT_LAYER;
	case ACTION_TOGGLEOMNIPRESENT:
		return RULE_ACT_OMNIPRESENT;
	default:
		return 0;
	}
}

/* run_actions; returns true if a Stop ended the list. */
static bool run_list(struct visiwm_server *server,
		const struct action_list *list, struct view *view, int context) {
	for (size_t i = 0; i < list->len; i++) {
		const struct action *a = &list->v[i];
		unsigned kind = rule_action_kind(a->type);
		if (view && kind && !(view->rule_allowed & kind)) {
			continue; /* its rules forbid this */
		}
		if (view && view->dropdown && dropdown_refuses(a->type)) {
			continue;
		}
		if (a->type != ACTION_NEXTWINDOW && a->type != ACTION_PREVIOUSWINDOW &&
				a->type != ACTION_IF && a->type != ACTION_STOP) {
			cycle_end(server); /* doing something with the window reached */
		}
		switch (a->type) {
		case ACTION_EXECUTE:
			spawn(a->arg);
			break;
		case ACTION_TERMINAL:
			spawn(server->settings.terminal);
			break;
		case ACTION_CLOSE:
			if (view) {
				view->impl->close(view);
			}
			break;
		case ACTION_FOCUS:
			focus_view(view);
			break;
		case ACTION_RAISE:
			raise_view(view);
			break;
		case ACTION_LOWER:
			lower_view(view);
			break;
		case ACTION_RAISELOWER:
			if (view && view_is_covered(view)) {
				raise_view(view);
			} else {
				lower_view(view);
			}
			break;
		case ACTION_UNFOCUS:
			unfocus_all(server);
			break;
		case ACTION_FOCUSTOBOTTOM:
			/* To the end of the focus order; if it had focus, the
			 * window before it takes over. */
			if (view && view->mapped) {
				bool had = focused_view(server) == view;
				if (had) {
					unfocus_all(server);
				}
				wl_list_remove(&view->link);
				wl_list_insert(server->views.prev, &view->link);
				if (had) {
					focus_view(next_focus(server));
				}
			}
			break;
		case ACTION_MOVE:
		case ACTION_RESIZE:
			if (view && server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH &&
					context < 0) {
				/* From a key: move or resize with the arrows. */
				server->grab_keys = true;
				start_grab(view, a->type == ACTION_RESIZE ?
					TINYWL_CURSOR_RESIZE : TINYWL_CURSOR_MOVE, 0);
				if (server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH) {
					server->grab_keys = false;
				}
			} else if (view &&
					server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH) {
				drag_view(server, view, a->type == ACTION_RESIZE, context);
				if (server->press.active &&
						server->cursor_mode != TINYWL_CURSOR_PASSTHROUGH) {
					server->grab_button = server->press.button;
				}
			}
			break;
		case ACTION_BREAKCHROOT:
			reset_chains(server, 1);
			break;
		case ACTION_ICONIFY:
			if (view) {
				view_iconify(view);
			}
			break;
		case ACTION_MAXIMIZE:
		case ACTION_UNMAXIMIZE:
		case ACTION_TOGGLEMAXIMIZE:
			if (view) {
				unsigned ways = view->frame->maximized;
				bool on = a->type == ACTION_MAXIMIZE ||
					(a->type == ACTION_TOGGLEMAXIMIZE &&
					(ways & (unsigned)a->value) != (unsigned)a->value);
				view_maximize(view, on ? ways | a->value : ways & ~a->value);
			}
			break;
		case ACTION_SHADE:
		case ACTION_UNSHADE:
		case ACTION_TOGGLESHADE:
			if (view) {
				view_set_shaded(view, a->type == ACTION_SHADE ||
					(a->type == ACTION_TOGGLESHADE && !view->frame->shaded));
			}
			break;
		case ACTION_SHADELOWER:
			if (view && view->frame->shaded) {
				lower_view(view);
			} else if (view) {
				view_set_shaded(view, true);
			}
			break;
		case ACTION_UNSHADERAISE:
			if (view && view->frame->shaded) {
				view_set_shaded(view, false);
			} else if (view) {
				raise_view(view);
			}
			break;
		case ACTION_TOGGLEFULLSCREEN:
			if (view) {
				view_set_fullscreen(view, !view->frame->fullscreen);
			}
			break;
		case ACTION_TOGGLEOMNIPRESENT:
			if (view) {
				view_set_sticky(view, !view->frame->sticky);
			}
			break;
		case ACTION_GOTODESKTOP:
			workspace_switch(server, workspace_target(server, a->value), true);
			break;
		case ACTION_ADDDESKTOP:
			workspace_add(server, a->value);
			break;
		case ACTION_REMOVEDESKTOP:
			workspace_remove(server, a->value);
			break;
		case ACTION_TOGGLESHOWDESKTOP:
			show_desktop(server, !server->showing_desktop);
			break;
		case ACTION_TOGGLEOVERVIEW:
			ctl_broadcast(server->ctl, "menu\n");
			overview_toggle(server);
			break;
		case ACTION_SENDTODESKTOP:
		case ACTION_TAKETODESKTOP:
			if (view) {
				view_send_to_workspace(view,
					workspace_target(server, a->value),
					a->type == ACTION_TAKETODESKTOP);
			}
			break;
		case ACTION_TOGGLEALWAYSONTOP:
		case ACTION_TOGGLEALWAYSONBOTTOM:
		case ACTION_SENDTOTOPLAYER:
		case ACTION_SENDTONORMALLAYER:
		case ACTION_SENDTOBOTTOMLAYER:
		case ACTION_SENDTOLAYER:
			if (view) {
				enum frame_layer layer = FRAME_LAYER_NORMAL;
				if (a->type == ACTION_SENDTOLAYER) {
					layer = a->value;
				} else if (a->type == ACTION_SENDTOTOPLAYER ||
						(a->type == ACTION_TOGGLEALWAYSONTOP &&
						view->frame->layer != FRAME_LAYER_ABOVE)) {
					layer = FRAME_LAYER_ABOVE;
				} else if (a->type == ACTION_SENDTOBOTTOMLAYER ||
						(a->type == ACTION_TOGGLEALWAYSONBOTTOM &&
						view->frame->layer != FRAME_LAYER_BELOW)) {
					layer = FRAME_LAYER_BELOW;
				}
				view_set_layer(view, layer);
			}
			break;
		case ACTION_ACTIVATECLIENTREL:
			if (view) {
				focus_raise(frame_view_rel(view->frame, view, a->value));
			}
			break;
		case ACTION_ACTIVATECLIENTNUM:
			if (view && a->value >= 1 &&
					a->value <= frame_count_views(view->frame)) {
				struct view *first = wl_container_of(
					view->frame->views.next, first, tab_link);
				focus_raise(frame_view_rel(view->frame, first, a->value - 1));
			}
			break;
		case ACTION_MOVECLIENTREL:
			if (view) {
				/* Along the tabs, stopping at the ends. */
				struct wl_list *head = &view->frame->views;
				struct wl_list *link = &view->tab_link;
				for (int n = a->value; n > 0 && link->next != head; n--) {
					link = link->next;
				}
				for (int n = a->value; n < 0 && link->prev != head; n++) {
					link = link->prev;
				}
				struct view *target = wl_container_of(link, target, tab_link);
				frame_move_view(view->frame, view, target);
			}
			break;
		case ACTION_DETACH:
		case ACTION_DETACHSPLITHORZ:
		case ACTION_DETACHSPLITVERT:
			if (view) {
				view_detach(view, a->type == ACTION_DETACH ? 0 : a->type);
			}
			break;
		case ACTION_TOGGLEMARKED:
			if (view) {
				view->marked = !view->marked;
			}
			break;
		case ACTION_ATTACHMARKED:
			if (view) {
				struct view *v;
				wl_list_for_each(v, &server->views, link) {
					if (v->marked && v != view && v->mapped) {
						move_to_frame(v, view->frame, NULL);
					}
					v->marked = false;
				}
				view->marked = false;
				focus_raise(view);
			}
			break;
		case ACTION_TOGGLETAGGED:
			if (view) {
				struct frame *f = view->frame;
				if (server->tagged) {
					server->tagged->tagged = false;
				}
				server->tagged = server->tagged == f ? NULL : f;
				f->tagged = server->tagged == f;
			}
			break;
		case ACTION_ATTACHCLIENTINNEXTFRAME:
		case ACTION_ATTACHCLIENTINPREVFRAME:
			if (view) {
				struct frame *to = frame_rel(server, view->frame,
					a->type == ACTION_ATTACHCLIENTINNEXTFRAME ? 1 : -1);
				if (to) {
					move_to_frame(view, to, NULL);
					focus_raise(view);
				}
			}
			break;
		case ACTION_GROUPINGDRAG:
			if (view && server->cursor_mode == TINYWL_CURSOR_PASSTHROUGH &&
					server->press.active) {
				start_grab(view, TINYWL_CURSOR_GROUP, 0);
				server->grab_button = server->press.button;
			}
			break;
		case ACTION_NEXTWINDOW:
		case ACTION_PREVIOUSWINDOW: {
			/* Later actions in the list act on the window reached. */
			struct view *to = cycle_step(server,
				a->type == ACTION_NEXTWINDOW ? 1 : -1);
			view = to ? to : view;
			break;
		}
		case ACTION_IF:
			if (run_list(server, test_view(a, view) ? a->then :
					a->otherwise, view, context)) {
				return true;
			}
			break;
		case ACTION_FOREACH:
			if (run_foreach(server, a, context)) {
				return true;
			}
			break;
		case ACTION_STOP:
			return true;
		case ACTION_RECONFIGURE:
			/* Later, as reloading frees this list. */
			if (!server->reconfigure_pending) {
				server->reconfigure_pending = true;
				wl_event_loop_add_idle(
					wl_display_get_event_loop(server->wl_display),
					idle_reconfigure, server);
			}
			break;
		case ACTION_EXIT:
			wl_display_terminate(server->wl_display);
			break;
		case ACTION_SHOWMENU:
			ctl_broadcast(server->ctl, "menu\n");
			menu_show(server, a->arg, view);
			break;
		case ACTION_SESSIONLOGOUT:
			ctl_broadcast(server->ctl, "menu\n");
			menu_show(server, "Power", NULL);
			break;
		case ACTION_SHOWSTARTMENU: {
			/* The bar's; without one, the root menu. */
			char line[256];
			snprintf(line, sizeof(line), "start %s\n",
				active_output_name(server));
			if (!ctl_broadcast(server->ctl, line)) {
				menu_show(server, "Root", view);
			}
			break;
		}
		case ACTION_SCREENSHOT:
			screenshot_take(server, a->value, view);
			break;
		case ACTION_SHOWPIPEMENU:
			ctl_broadcast(server->ctl, "menu\n");
			menu_show_pipe(server, a->arg);
			break;
		case ACTION_SHOWCALENDAR:
		case ACTION_SHOWVOLUME:
		case ACTION_SHOWNETWORK:
		case ACTION_SHOWBATTERY:
		case ACTION_SHOWNOTIFICATIONS:
		case ACTION_SHOWBARPANEL: {
			const char *what = a->type == ACTION_SHOWBARPANEL ? "panel" :
				a->type == ACTION_SHOWCALENDAR ? "calendar" :
				a->type == ACTION_SHOWVOLUME ? "volume" :
				a->type == ACTION_SHOWNETWORK ? "network" :
				a->type == ACTION_SHOWBATTERY ? "battery" : "notifications";
			char line[256];
			snprintf(line, sizeof(line), "%s %s\n", what,
				active_output_name(server));
			if (!ctl_broadcast(server->ctl, line)) {
				wlr_log(WLR_ERROR, "Can't show the %s: no systembar is "
					"running", what);
			}
			break;
		}
		case ACTION_TOGGLEDONOTDISTURB:
		case ACTION_CLEARNOTIFICATIONS:
			if (!ctl_broadcast(server->ctl, a->type ==
					ACTION_CLEARNOTIFICATIONS ? "clear\n" : "quiet\n")) {
				wlr_log(WLR_ERROR, "No systembar is running, so there are no "
					"notifications");
			}
			break;
		case ACTION_SHOWSEARCHDIALOG:
			ctl_broadcast(server->ctl, "menu\n");
			dialog_show(server, DIALOG_SEARCH, NULL);
			break;
		case ACTION_SHOWCMDDIALOG:
			ctl_broadcast(server->ctl, "menu\n");
			dialog_show(server, DIALOG_COMMAND, NULL);
			break;
		case ACTION_SHOWWALLPAPERBROWSER:
			ctl_broadcast(server->ctl, "menu\n");
			dialog_show(server, DIALOG_WALLPAPER, a->arg);
			break;
		case ACTION_TOGGLEDROPDOWN:
			dropdown_toggle(server, a->arg);
			break;
		case ACTION_SHOWDROPDOWNDIALOG:
			ctl_broadcast(server->ctl, "menu\n");
			dialog_show(server, DIALOG_DROPDOWN, a->arg);
			break;
		case ACTION_SETTHEME:
		case ACTION_SETWALLPAPER:
		case ACTION_SETOPTION:
		case ACTION_SETMONITOR:
		case ACTION_SETDROPDOWN:
			/* Later, as reloading frees this list. */
			choose(server, a);
			break;
		}
	}
	return false;
}
