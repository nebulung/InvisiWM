// SPDX-License-Identifier: GPL-2.0-or-later
/* A view is one application window, whatever protocol it speaks.
 *
 * Window management and frames only use these functions, never xdg-shell
 * directly, so XWayland windows can be added later as a second set of them.
 */
#ifndef VISIWM_VIEW_H
#define VISIWM_VIEW_H

#include <stdbool.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <wlr/util/box.h>

struct view;
struct frame;
struct wlr_surface;
struct wlr_scene_tree;
struct foreign_toplevel;
struct dropdown;

struct view_impl {
	/* The surface that gets keyboard focus. */
	struct wlr_surface *(*surface)(struct view *view);
	/* The window itself inside its surface: apps may draw a shadow around
	 * it, which this leaves out. */
	void (*get_geometry)(struct view *view, struct wlr_box *box);
	/* 0 means no limit. */
	void (*get_size_limits)(struct view *view, int *min_width,
		int *min_height, int *max_width, int *max_height);
	/* The size the app was last asked to be, while it hasn't drawn it
	 * yet; otherwise its size now. */
	void (*get_target_size)(struct view *view, int *width, int *height);
	const char *(*get_title)(struct view *view);
	const char *(*get_app_id)(struct view *view);
	void (*set_size)(struct view *view, int width, int height);
	void (*set_activated)(struct view *view, bool activated);
	/* Tell the app it is maximised one or both ways, or fullscreen, so it
	 * can draw itself to suit. */
	void (*set_maximized)(struct view *view, bool horizontal, bool vertical);
	void (*set_fullscreen)(struct view *view, bool fullscreen);
	void (*close)(struct view *view);
	/* Whether the window is a dialog: one with a parent, shown or not. */
	bool (*is_dialog)(struct view *view);
	/* Its window type, as rules' type= sees it: "normal", "dialog", or for
	 * X11 apps one of the _NET_WM_WINDOW_TYPE names in lower case. */
	const char *(*get_type)(struct view *view);
	/* Optional: round a size the user drags to to the app's steps and
	 * aspect ratio (X11 size hints). NULL when the app has none. */
	void (*constrain_size)(struct view *view, int *width, int *height);
	/* Its parent, if that is mapped; otherwise NULL. */
	struct view *(*get_parent)(struct view *view);
	/* Decide again whether it gets VisiWM's frame, as after its rule's
	 * Decor changes. */
	void (*update_decoration)(struct view *view);
	/* Optional: the window moved on screen. X11 windows must be told. */
	void (*moved)(struct view *view);
	/* The app's process, or 0. */
	pid_t (*get_pid)(struct view *view);
	/* Optional: tell the app all its sides are held in place, so it fills
	 * its size exactly. */
	void (*set_tiled)(struct view *view, bool tiled);
};

struct view {
	const struct view_impl *impl;
	struct visiwm_server *server;
	unsigned int id;                   /* for visiwm-ctl; never reused */
	struct wl_list link;               /* server->views, front first */
	struct frame *frame;               /* holds this view */
	struct wl_list tab_link;           /* frame->views, in tab order */
	struct wlr_scene_tree *content;    /* the app's own surfaces */
	bool mapped;
	bool decorated;                    /* the app wants VisiWM's frame */
	bool marked;                       /* for AttachMarked */
	int rule_decor;                    /* -1, or a rule's Decor: 0 or 1 */
	char *group;                       /* a rule's Group, or NULL */
	struct dropdown *dropdown;         /* the drop-down app it is, or NULL */
	unsigned rule_variants;            /* theme variants its rules turn on,
	                                    * as 1 << enum theme_variant */
	unsigned rule_deny;                /* RULE_DENY_*: app requests refused */
	unsigned rule_allowed;             /* RULE_ACT_*: actions allowed */
	float opacity_focused, opacity_unfocused; /* a rule's Opacity, 0-1 */
	char *shown_title;                 /* its title as a Title rule
	                                    * rewrote it, or NULL */
	struct foreign_toplevel *foreign;  /* its taskbar handle, while shown */
};

/* The title to show for a window. */
static inline const char *view_title(struct view *view) {
	const char *t = view->shown_title ? view->shown_title :
		view->impl->get_title(view);
	return t ? t : "";
}

#endif
