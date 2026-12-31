// SPDX-License-Identifier: GPL-2.0-or-later
/* NextWindow and PreviousWindow: Alt-Tab.
 *
 * While the modifiers are held a window is only picked: shown on top with an
 * outline, drawn as if focused, but not focused, so no app hears of it.
 * Letting go focuses it; cycle_cancel puts all back as it was. Meanwhile
 * windows may come and go: what changes the windows or their order does so
 * between cycle_pause and cycle_resume. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_icons.h"
#include "outline.h"
#include "server.h"

/* Whether NextWindow can reach view: a frame counts once, as its shown
 * tab, and only on the workspace shown unless CycleWorkspaces is on. */
static bool reaches(struct visiwm_server *server, struct view *view) {
	return view->mapped && view == view->frame->view && !view->dropdown &&
		(server->settings.cycle_workspaces ||
		frame_here(server, view->frame));
}

/* The windows it can reach, last used first. The caller frees the list. */
static struct view **list_views(struct visiwm_server *server, int *count) {
	int n = wl_list_length(&server->views);
	struct view **list = calloc(n ? n : 1, sizeof(*list)), *view;
	*count = 0;
	wl_list_for_each(view, &server->views, link) {
		if (reaches(server, view)) {
			list[(*count)++] = view;
		}
	}
	return list;
}

static int index_of(struct view **list, int n, const struct frame *f) {
	for (int i = 0; i < n; i++) {
		if (list[i]->frame == f) {
			return i;
		}
	}
	return -1;
}

/* Note every frame's place in the stacking, to put them back there. */
static void note_stacking(struct visiwm_server *server) {
	int n = 0;
	for (int i = 0; i < FRAME_LAYERS; i++) {
		struct wlr_scene_node *node;
		wl_list_for_each(node, &server->layers[i]->children, link) {
			struct frame *f = node->data;
			f->cycle_z = ++n;
		}
	}
}

static void restack(struct visiwm_server *server) {
	int n = wl_list_length(&server->frames);
	for (int z = 1; z <= n; z++) {
		struct frame *f;
		wl_list_for_each(f, &server->frames, link) {
			if (f->cycle_z == z) {
				wlr_scene_node_raise_to_top(&f->tree->node);
			}
		}
	}
}

/* Undo what show_picked did. */
static void put_back(struct visiwm_server *server) {
	struct frame *shown = server->cycle.shown, *f;
	outline_hide(server->cycle_outline);
	if (!shown) {
		return;
	}
	server->cycle.shown = NULL;
	wl_list_for_each(f, &server->frames, link) {
		frame_set_cycle_look(f, 0);
	}
	frame_update_shown(server, shown);
	restack_fullscreen(server);
	restack(server);
}

static void show_outline(struct visiwm_server *server) {
	if (!server->cycle.shown || !server->settings.cycle_outline) {
		outline_hide(server->cycle_outline);
		return;
	}
	struct place_box b = frame_place_box(server->cycle.shown->view);
	outline_show(server->cycle_outline, server->theme,
		(struct wlr_box){b.x, b.y, b.width, b.height}, frame_scale(server));
}

/* Show the window picked over the others, wherever it is. */
static void show_picked(struct visiwm_server *server) {
	struct frame *f = server->cycle.picked;
	if (!f) {
		return;
	}
	server->cycle.shown = f;
	struct view *focused = focused_view(server);
	if (!focused || focused->frame != f) {
		if (focused) {
			frame_set_cycle_look(focused->frame, -1);
		}
		frame_set_cycle_look(f, 1);
		frame_update_shown(server, f);
		restack_fullscreen(server);
		raise_view(f->view);
	}
	show_outline(server);
}

/* List the windows, picking one out, while the modifiers are held.
 * Iconified windows are in brackets, as in Openbox, and one on another
 * workspace says which. */
static void show_list(struct visiwm_server *server, struct view **list,
		int n) {
	if (n == 0 || !server->settings.cycle_popup) {
		popup_hide(server->cycle_popup);
		return;
	}
	const struct theme *theme = server->theme;
	double scale = frame_scale(server);
	int icon = theme->popup.icon_size;
	char **rows = calloc(n, sizeof(*rows));
	cairo_surface_t **icons = calloc(n, sizeof(*icons));
	for (int i = 0; i < n; i++) {
		struct view *view = list[i];
		const char *title = view_title(view);
		bool hidden = view->frame->iconified;
		char *row = NULL;
		size_t len = 0;
		FILE *f = open_memstream(&row, &len);
		fprintf(f, "%s%s%s", hidden ? "(" : "", title ? title : "",
			hidden ? ")" : "");
		if (!frame_here(server, view->frame)) {
			char buf[32];
			fprintf(f, "  [%s]", workspace_name(server,
				view->frame->workspace, buf, sizeof(buf)));
		}
		fclose(f);
		rows[i] = row;
		icons[i] = icon > 0 ? app_icon(server,
			view->impl->get_app_id(view), icon, scale) : NULL;
	}
	struct popup_content c = { .rows = (const char *const *)rows,
		.icons = icon > 0 ? icons : NULL, .nrows = n,
		.selected = index_of(list, n, server->cycle.picked), .current = -1 };
	popup_show_centered(server->cycle_popup, theme, &c, scale,
		active_output_box(server));
	for (int i = 0; i < n; i++) {
		free(rows[i]);
	}
	free(rows);
	free(icons);
}

void cycle_update(struct visiwm_server *server) {
	if (!server->cycle.active || server->cycle.paused) {
		return;
	}
	int n;
	struct view **list = list_views(server, &n);
	int at = index_of(list, n, server->cycle.picked);
	if (at < 0) {
		/* It's gone: the one now in its place in the list. */
		at = server->cycle.index < n ? server->cycle.index : n - 1;
		server->cycle.picked = n ? list[at]->frame : NULL;
	}
	server->cycle.index = at < 0 ? 0 : at;
	if (server->cycle.shown != server->cycle.picked) {
		put_back(server);
		show_picked(server);
	} else {
		show_outline(server);
	}
	show_list(server, list, n);
	free(list);
}

void cycle_pause(struct visiwm_server *server) {
	if (server->cycle.active && server->cycle.paused++ == 0) {
		put_back(server);
	}
}

void cycle_resume(struct visiwm_server *server) {
	if (server->cycle.active && server->cycle.paused > 0 &&
			--server->cycle.paused == 0) {
		note_stacking(server);
		cycle_update(server);
	}
}

void cycle_frame_gone(struct visiwm_server *server, struct frame *f) {
	if (server->cycle.shown == f) {
		server->cycle.shown = NULL;
		outline_hide(server->cycle_outline);
	}
	if (server->cycle.picked == f) {
		server->cycle.picked = NULL;
	}
}

struct view *cycle_view(struct visiwm_server *server) {
	return server->cycle.active && server->cycle.picked ?
		server->cycle.picked->view : focused_view(server);
}

void cycle_drop(struct visiwm_server *server) {
	if (server->cycle.active) {
		put_back(server);
		server->cycle.active = false;
		server->cycle.paused = 0;
		server->cycle.picked = NULL;
		popup_hide(server->cycle_popup);
	}
}

void cycle_cancel(struct visiwm_server *server) {
	if (!server->cycle.active) {
		return;
	}
	bool cleared = server->cycle.cleared, had = server->cycle.had_focus;
	cycle_drop(server);
	struct view *focused = focused_view(server);
	if (focused && cleared) {
		focus_view(focused); /* it gets the keyboard again */
	} else if (!focused && had) {
		focus_fallback(server); /* it closed meanwhile */
	}
}

void cycle_end(struct visiwm_server *server) {
	if (!server->cycle.active) {
		return;
	}
	struct frame *f = server->cycle.picked;
	struct view *focused = focused_view(server);
	if (!f || !f->view || !reaches(server, f->view) ||
			(focused && focused->frame == f)) {
		cycle_cancel(server);
		return;
	}
	cycle_drop(server);
	focus_raise(f->view);
}

static void start(struct visiwm_server *server) {
	/* Shift only turns the direction round, unless it is all there is. */
	uint32_t mods = keyboard_mods(server);
	struct view *focused = focused_view(server);
	memset(&server->cycle, 0, sizeof(server->cycle));
	server->cycle.mods = mods & ~WLR_MODIFIER_SHIFT ?
		mods & ~WLR_MODIFIER_SHIFT : mods;
	server->cycle.active = true;
	server->cycle.had_focus = focused != NULL;
	server->cycle.picked = focused ? focused->frame : NULL;
	note_stacking(server);
	if (server->cycle.mods && focused && !server->focused_layer &&
			!session_locked(server)) {
		/* So that it doesn't see the modifier let go on its own, which
		 * opens the menu bar of many apps. */
		wlr_seat_keyboard_notify_clear_focus(server->seat);
		server->cycle.cleared = true;
	}
}

/* Pick the next window in the focus order (step 1), or the previous one
 * (-1), iconified ones too. Returns it, or NULL if there is none. */
struct view *cycle_step(struct visiwm_server *server, int step) {
	if (!server->cycle.active) {
		start(server);
	}
	int n;
	struct view **list = list_views(server, &n), *to = NULL;
	if (n > 0) {
		int at = index_of(list, n, server->cycle.picked);
		at = at < 0 ? (step > 0 ? 0 : n - 1) : (at + step + n) % n;
		to = list[at];
		server->cycle.picked = to->frame;
	}
	free(list);
	if (!server->cycle.mods) {
		/* No modifier to wait for, as from visiwm-ctl or a chain. */
		cycle_end(server);
	} else {
		cycle_update(server);
	}
	return to;
}

/* The keys that work while the modifiers are held, besides the bindings. */
bool cycle_key(struct visiwm_server *server, xkb_keysym_t sym) {
	switch (sym) {
	case XKB_KEY_Escape:
		cycle_cancel(server);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		cycle_end(server);
		break;
	case XKB_KEY_Down:
	case XKB_KEY_Right:
		cycle_step(server, 1);
		break;
	case XKB_KEY_Up:
	case XKB_KEY_Left:
		cycle_step(server, -1);
		break;
	default:
		return false;
	}
	return true;
}
