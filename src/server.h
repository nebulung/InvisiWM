// SPDX-License-Identifier: GPL-2.0-or-later
/* The compositor's own state, and the functions its files share. */
#ifndef VISIWM_SERVER_H
#define VISIWM_SERVER_H

#include <assert.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <linux/input-event-codes.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <wlr/xcursor.h>
#include <xkbcommon/xkbcommon.h>
#include "conf.h"
#include "ctl.h"
#include "frame.h"
#include "menu.h"
#include "popup.h"
#include "settings.h"
#include "theme.h"
#include "view.h"

/* For brevity's sake, struct members are annotated where they are used. */
enum visiwm_cursor_mode {
	TINYWL_CURSOR_PASSTHROUGH,
	TINYWL_CURSOR_MOVE,
	TINYWL_CURSOR_RESIZE,
	TINYWL_CURSOR_GROUP,  /* GroupingDrag: a tab is being dragged */
};

struct visiwm_server {
	struct wl_display *wl_display;
	const char *config_path; /* -c, or NULL for the usual place */
	bool nested; /* in another desktop's window: Mod is NestedModifier */
	bool reconfigure_pending;
	/* SetTheme and SetWallpaper: a choice for choices.conf, written and
	 * applied by idle_reconfigure. value NULL drops the choice; checked:
	 * put back if the settings then don't load. */
	struct pending_choice {
		char *section, *key, *value;
		bool checked;
		bool trial; /* a monitor's: ask whether to keep it */
		bool forget; /* drop every choice in the section */
		char *also_key, *also_value; /* a second one to set, or NULL */
	} *pending_choice;
	/* A monitor's new resolution or scale, which may leave its screen
	 * unreadable: unless kept, it goes back after a while (output.c). */
	struct monitor_trial {
		char *section, *key;
		char *old; /* what choices.conf had, or NULL */
		int left;  /* seconds */
		struct wl_event_source *timer;
	} *monitor_trial;
	/* The last outputs_configure met a monitor that wouldn't. */
	bool monitors_refused;
	/* Monitors are where outputs_arrange put them; and it is at it. */
	bool monitors_placed, monitors_moving;
	unsigned int last_view_id;
	struct ctl *ctl;
	struct wlr_backend *backend;
	struct wlr_session *session; /* NULL when nested or headless */
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_scene_tree *view_tree;    /* windows, in layers: */
	struct wlr_scene_tree *layers[FRAME_LAYERS];
	struct wlr_scene_tree *overlay_tree; /* popups, above every window */
	/* Menus from menu.conf, and the one open (menu_ui.c), or NULL. */
	struct menu_set menus;
	struct menu_ui *menu;
	/* Menus pinned to the desktop (menu_ui.c): over the windows, under the
	 * top panels. The one in use is also menu. */
	struct wl_list pinned_menus;
	struct wlr_scene_tree *pinned_tree;
	/* The search or command dialog open (dialog.c), or NULL, and the
	 * command dialog's history, newest first. */
	struct dialog *dialog;
	/* The overview open, or a window shown over its button in the systembar
	 * (overview.c); or NULL. */
	struct overview *overview;
	struct preview *preview;
	int64_t preview_hidden;   /* when the last one went, ms */
	char **cmd_history;
	size_t ncmd_history;
	bool cmd_history_loaded;
	/* A click closed a menu: its release goes nowhere either. */
	uint32_t menu_swallow_button;
	/* Layer-shell's layers, by enum zwlr_layer_shell_v1_layer: background
	 * and bottom under the windows, top over them but under a focused
	 * fullscreen window, overlay over everything but VisiWM's popups.
	 * Their popups go above the windows. */
	struct wlr_scene_tree *shell_layers[4];
	/* VisiWM's own wallpapers, under all of those (wallpaper.c), and
	 * the pictures it read: those that failed, until the next reload. */
	struct wlr_scene_tree *wallpaper_tree;
	struct wallpaper_image *wallpaper_images;
	size_t nwallpaper_images;
	struct wallpaper_load **wallpaper_loads; /* being decoded */
	size_t nwallpaper_loads;
	/* Slideshows (a folder as the Image), and the timer for crossfades. */
	struct wallpaper_show **wallpaper_shows;
	size_t nwallpaper_shows;
	struct wl_event_source *wallpaper_fade_timer;
	struct wlr_scene_tree *layer_popup_tree;
	struct wlr_scene_tree *drag_tree;    /* the drag icon, on top of all */
	/* Apps such as VMs and remote desktops may ask for every key. */
	struct wlr_keyboard_shortcuts_inhibit_manager_v1 *inhibit_mgr;
	struct wl_listener new_inhibitor;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_list views; /* mapped views, front (focused) first */
	struct wl_list frames; /* every frame, also those of hidden windows */
	struct wl_list dropdowns; /* the drop-down apps started (dropdown.c) */
	unsigned dropdown_marks;

	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;
	struct wl_list layer_surfaces;
	struct layer_surface *focused_layer; /* it has the keyboard */

	/* Taskbars: wlr-foreign-toplevel-management. */
	struct wlr_foreign_toplevel_manager_v1 *foreign_mgr;
	struct wl_event_source *foreign_idle;

	/* Decorations: xdg-decoration, and KDE's older protocol that some GTK3
	 * and Qt apps use instead. */
	struct wlr_xdg_decoration_manager_v1 *xdg_decoration_mgr;
	struct wl_listener new_xdg_decoration;
	struct wlr_server_decoration_manager *kde_decoration_mgr;
	struct wl_listener new_kde_decoration;

	/* xdg-activation: apps asking to be focused, e.g. a link opening in a
	 * browser that is already running. */
	struct wlr_xdg_activation_v1 *xdg_activation;
	struct wl_listener request_activate;
	struct wl_listener new_activation_token;

	struct theme *theme;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener request_set_selection;
	struct wl_listener request_set_primary;
	struct wl_listener request_start_drag;
	struct wl_listener start_drag;
	struct wl_listener drag_destroy;
	struct wl_listener pointer_grab_end;
	/* A menu closed, and the window under the pointer may not know yet that
	 * it has the pointer. */
	bool pointer_stale;
	struct wl_event_source *pointer_idle;
	struct wl_list keyboards;
	enum visiwm_cursor_mode cursor_mode;
	struct view *grabbed_view;
	struct frame *tagged;   /* the frame new windows join, or NULL */
	double grab_x, grab_y;
	struct wlr_box grab_geobox;
	uint32_t resize_edges;
	/* The ways a resized window was maximized, on the sides dragged. */
	unsigned grab_max;
	/* A move or resize driven by the arrow keys, not the pointer. */
	bool grab_keys;
	/* The grabbed frame as it was, for Esc to put back. */
	struct {
		int x, y, width, height;
		unsigned maximized;
		struct wlr_box restore;
	} grab_orig;
	/* Holding an arrow during a keyboard grab repeats it. */
	struct wl_event_source *repeat_timer;
	struct visiwm_keyboard *repeat_keyboard;
	uint32_t repeat_keycode;
	/* The button of a Mod+drag grab, which the client never saw pressed;
	 * 0 for a move or resize the client asked for. */
	uint32_t grab_button;
	/* The frame button the pointer is over, and the one pressed and not
	 * yet released. frame is NULL for none. */
	struct button_ref {
		struct frame *frame;
		enum theme_button_kind kind;
	} button_hover, button_pressed;

	struct settings settings;

	/* Key chains: the chain being typed (an index into settings.keys, or
	 * -1), and the keys whose press was used, so the app doesn't see their
	 * release either. */
	int chain;
	struct wl_event_source *chain_timer;
	struct wl_event_source *chain_popup_timer;
	struct popup *chain_popup;
	bool chain_popup_shown;
	/* The workspace's name and grid for a moment after a switch, and the
	 * windows NextWindow steps through while its modifiers are held. */
	struct popup *workspace_popup;
	struct wl_event_source *workspace_popup_timer;
	/* MonitorHook runs a moment after the monitors stop changing. */
	struct wl_event_source *monitor_hook_timer;
	struct popup *cycle_popup;
	struct outline *cycle_outline;    /* round the one picked */
	struct screenshot *screenshot;    /* screenshot.h */
	struct app_icons *app_icons;      /* app_icons.h; NULL: none yet */
	struct xcb_connection_t *host_x;  /* the X server VisiWM is nested in */
	uint32_t used_keys[16];
	size_t nused_keys;
	/* A modifier key bound on its own, such as Super_L, runs on release
	 * if nothing else was pressed meanwhile: its keycode while it is held
	 * (0: none) and its index in settings.keys. */
	uint32_t tap_keycode;
	int tap_key;

	/* The mouse button held down, for Click, DoubleClick, Drag and Release
	 * bindings. swallowed: the app never saw the press. */
	struct {
		bool active, dragged, swallowed;
		uint32_t button, mods;
		enum mouse_context context;
		struct view *view;
		double x, y;
	} press;
	struct last_click {
		uint32_t button, time;
		enum mouse_context context;
		struct view *view;
	} last_click;
	/* What the pointer is over, for Enter and Leave: a window, or the
	 * desktop when NULL. Unknown until the pointer first moves. */
	bool hover_known;
	struct view *hover_view;
	/* A window's Enter actions, waiting FocusDelay ms; NULL: none. */
	struct view *enter_pending;
	struct wl_event_source *enter_timer;
	int scroll_acc; /* wheel steps in 120ths, for Up and Down */

	/* NextWindow and PreviousWindow, until the modifiers held at the
	 * first press are let go: see cycle.c. */
	struct {
		bool active;
		bool had_focus;        /* a window had it at the start */
		bool cleared;          /* the keyboard was taken from it */
		int paused;            /* cycle_pause's depth */
		uint32_t mods;
		struct frame *picked;  /* NULL: no windows */
		struct frame *shown;   /* picked, while it is shown on top */
		int index;             /* picked's place in the list */
	} cycle;

	/* Workspaces, shared by every monitor. */
	int workspace;         /* the one shown, from 0 */
	int workspace_count;
	int last_workspace;    /* where "last" leads */
	uint32_t workspace_since; /* when the one shown was shown, in ms */
	bool showing_desktop;  /* ToggleShowDesktop: every window hidden */

	struct wlr_output_layout *output_layout;
	struct wl_listener layout_change;
	struct wlr_gamma_control_manager_v1 *gamma_mgr;
	struct wl_listener set_gamma;
	struct wlr_output_manager_v1 *output_mgr;
	struct wl_listener output_mgr_apply;
	struct wl_listener output_mgr_test;
	struct wlr_output_power_manager_v1 *output_power_mgr;
	struct wl_listener output_power_set_mode;
	/* Set while the session is locked (lock.c). */
	struct visiwm_lock *lock;
	struct wlr_compositor *compositor;
	struct wlr_xwayland *xwayland;      /* NULL if off */
	struct wl_listener xwayland_ready, xwayland_new_surface;
	/* X11 menus and tooltips: over the windows, under overlay panels. */
	struct wlr_scene_tree *unmanaged_tree;
	struct wlr_session_lock_manager_v1 *lock_mgr;
	struct wl_listener new_lock;
	struct wlr_scene_tree *lock_tree;   /* over everything */
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
	struct wl_listener new_idle_inhibitor;
	struct wl_list idle_inhibitors;
	bool idle_inhibited;
	struct wl_listener lock_pointer_grab, lock_keyboard_grab, lock_touch_grab;
	struct wl_event_source *lock_grab_idle;
	struct wlr_relative_pointer_manager_v1 *relative_pointer_mgr;
	struct wlr_pointer_constraints_v1 *pointer_constraints;
	struct wlr_pointer_constraint_v1 *active_constraint;
	struct wl_listener new_constraint, constraint_focus_change;
	struct wl_list outputs;
	struct wl_listener new_output;
};

struct visiwm_output {
	struct wl_list link;
	struct visiwm_server *server;
	struct wlr_output *wlr_output;
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
	/* What the settings asked of it last, 0 where they left it alone; and
	 * the size it came with, if it has no modes to choose from. */
	int asked_width, asked_height, asked_refresh;
	double asked_scale;
	int native_width, native_height;
	/* The monitor less the exclusive zones of layer-shell panels. */
	struct wlr_box usable;
	/* A gamma ramp is waiting to go out with the next frame. */
	bool gamma_changed;
	/* It has drawn a frame since the session began to lock. */
	bool lock_shown;
	struct wallpaper_output *wallpaper; /* NULL until it shows one */
};

struct visiwm_keyboard {
	struct wl_list link;
	struct visiwm_server *server;
	struct wlr_keyboard *wlr_keyboard;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

/* windows.c */
void frame_set_dialog(struct view *view);
void update_shown_title(struct view *view);
struct view *next_focus(struct visiwm_server *server);
void focus_view(struct view *view);
struct view *view_root(struct view *view);
void raise_view(struct view *view);
void lower_view(struct view *view);
void focus_raise(struct view *view);
struct view *focused_view(struct visiwm_server *server);
void unfocus_all(struct visiwm_server *server);
bool view_is_covered(struct view *view);
void drag_view(struct visiwm_server *server, struct view *view,
		bool resize, int context);
struct wlr_box output_area(struct view *view);
struct wlr_box output_full(struct view *view);
void apply_geometry(struct view *view);
void view_set_layer(struct view *view, enum frame_layer layer);
void view_maximize(struct view *view, unsigned ways);
void view_set_fullscreen(struct view *view, bool fullscreen);
void view_set_shaded(struct view *view, bool shaded);
void focus_fallback(struct visiwm_server *server);
void view_iconify(struct view *view);
void restack_fullscreen(struct visiwm_server *server);

/* cycle.c: Alt-Tab. cycle_end keeps the window picked, cycle_cancel goes
 * back to the one before, and cycle_drop does too but leaves the keyboard
 * for the caller to give out. All do nothing if no cycle runs. */
void cycle_end(struct visiwm_server *server);
void cycle_cancel(struct visiwm_server *server);
void cycle_drop(struct visiwm_server *server);
struct view *cycle_step(struct visiwm_server *server, int step);
bool cycle_key(struct visiwm_server *server, xkb_keysym_t sym);
/* Bring the list and the outline up to date. */
void cycle_update(struct visiwm_server *server);
/* Round anything that adds, takes or hides windows. */
void cycle_pause(struct visiwm_server *server);
void cycle_resume(struct visiwm_server *server);
void cycle_frame_gone(struct visiwm_server *server, struct frame *f);
/* The window actions are for: the one picked, else the focused one. */
struct view *cycle_view(struct visiwm_server *server);

struct frame *new_frame(struct visiwm_server *server,
		enum frame_layer layer, struct view *view, const struct theme *theme);
void destroy_frame(struct visiwm_server *server, struct frame *f);
void take_tab_out(struct view *view);
void move_to_frame(struct view *view, struct frame *to,
		struct view *after);
struct view *group_member(struct view *view, const char *group);
struct place_box frame_place_box(struct view *view);
struct place_box *other_frames(struct view *view, size_t *count);
/* The monitor a rule's Monitor names: its name, or a number from 1. */
struct wlr_output *find_monitor(struct visiwm_server *server,
		const char *spec);
struct wlr_box output_box(struct visiwm_server *server,
		struct wlr_output *output);
struct wlr_box active_output_box(struct visiwm_server *server);
const char *active_output_name(struct visiwm_server *server);
void place_new_view(struct view *view, const struct rule_props *rp);
void apply_window_rules(struct view *view, const struct rule_props *p);
bool apply_rules(struct view *view, const struct rule_props *p);
void view_detach(struct view *view, int split);
struct frame *frame_rel(struct visiwm_server *server,
		struct frame *from, int dir);
void drop_tab(struct visiwm_server *server);

/* run.c */
void spawn(const char *command);
/* The same, with name set to value in its environment. */
void spawn_with(const char *command, const char *name, const char *value);
void run_actions(struct visiwm_server *server,
		const struct action_list *list, struct view *view, int context);

/* dropdown.c: drop-down apps, which a key brings to an edge of the screen
 * and hides again. */
void dropdown_toggle(struct visiwm_server *server, const char *name);
/* Whether view is the window a drop-down app started for its key; it then
 * has its frame and size from here on. */
bool dropdown_claim(struct view *view);
/* Show a claimed window for the first time. */
void dropdown_map(struct view *view, const struct rule_props *rp);
/* Its window was just brought back, or just hidden. */
void dropdown_coming(struct view *view);
void dropdown_going(struct view *view);
/* It drew itself, maybe at a new size. */
void dropdown_committed(struct view *view);
/* It closed. */
void dropdown_gone(struct view *view);
/* Whether an action makes no sense for one, as its place is set. */
bool dropdown_refuses(enum action_type type);
/* Fit them to their monitors again; and to new settings. */
void dropdowns_arrange(struct visiwm_server *server);
void dropdowns_configure(struct visiwm_server *server);
void dropdowns_finish(struct visiwm_server *server);

/* keyboard.c */
void host_keys_init(struct visiwm_server *server);
void host_keys_finish(struct visiwm_server *server);
void host_keys_check(struct visiwm_server *server);
bool is_modifier_key(struct visiwm_keyboard *keyboard,
		uint32_t keycode);
int chain_popup_timeout(void *data);
void reset_chains(struct visiwm_server *server, int break_chroots);
int chain_timeout(void *data);
void handle_new_inhibitor(struct wl_listener *listener, void *data);
void configure_keyboard(struct visiwm_server *server,
		struct wlr_keyboard *keyboard);
void server_new_input(struct wl_listener *listener, void *data);

/* input.c */
void seat_request_cursor(struct wl_listener *listener, void *data);
void seat_request_set_selection(struct wl_listener *listener, void *data);
void seat_request_set_primary(struct wl_listener *listener, void *data);
void seat_request_start_drag(struct wl_listener *listener, void *data);
void seat_start_drag(struct wl_listener *listener, void *data);
void seat_drag_destroy(struct wl_listener *listener, void *data);
void pointer_idle(void *data);
void seat_pointer_grab_end(struct wl_listener *listener, void *data);
void pointer_refresh_later(struct visiwm_server *server);
struct view *view_at(struct visiwm_server *server, double lx,
		double ly, struct wlr_scene_node **node_out,
		struct wlr_surface **surface, double *sx, double *sy);
void reset_cursor_mode(struct visiwm_server *server);
struct wlr_box view_box(struct view *view);
void stop_repeat(struct visiwm_server *server);
int repeat_key(void *data);
/* Hold keycode, and after the keyboard's delay it repeats. */
void start_repeat(struct visiwm_keyboard *keyboard, uint32_t keycode);
bool grab_key(struct visiwm_keyboard *keyboard, uint32_t keycode);
void forget_buttons(struct visiwm_server *server,
		struct frame *frame);
uint32_t keyboard_mods(struct visiwm_server *server);
int enter_timeout(void *data);
void server_cursor_motion(struct wl_listener *listener, void *data);
void server_cursor_motion_absolute(
		struct wl_listener *listener, void *data);
void server_cursor_button(struct wl_listener *listener, void *data);
void server_cursor_axis(struct wl_listener *listener, void *data);
void server_cursor_frame(struct wl_listener *listener, void *data);
void begin_interactive(struct view *view,
		enum visiwm_cursor_mode mode, uint32_t edges);
void start_grab(struct view *view, enum visiwm_cursor_mode mode,
		uint32_t edges);

/* wallpaper.c. Each monitor keeps the last WALLPAPER_KEEP pictures drawn. */
#define WALLPAPER_KEEP 4
void wallpaper_arrange(struct visiwm_server *server);
void wallpaper_reload(struct visiwm_server *server);
void wallpaper_finish(struct visiwm_server *server);
void wallpaper_output_gone(struct visiwm_output *output);
/* A small blurred copy of what output shows, radius logical pixels wide,
 * covering the output's whole box; NULL if it shows none. Kept with the
 * picture: don't drop it. */
struct wlr_buffer *wallpaper_blurred(struct visiwm_output *output,
	int radius);
/* What output shows, in full; NULL if none. The same rules. */
struct wlr_buffer *wallpaper_shown(struct visiwm_output *output);
size_t wallpaper_describe(struct visiwm_server *server,
	struct visiwm_output *output, char *out, size_t len);

/* workspace.c */
bool frame_here(struct visiwm_server *server, const struct frame *f);
bool frame_on_screen(struct visiwm_server *server, const struct frame *f);
void frame_update_shown(struct visiwm_server *server, struct frame *f);
const char *workspace_name(struct visiwm_server *server, int ws,
		char *buf, size_t size);
int workspace_target(struct visiwm_server *server, int value);
void workspace_switch(struct visiwm_server *server, int ws, bool refocus);
void view_send_to_workspace(struct view *view, int ws, bool follow);
void view_set_sticky(struct view *view, bool sticky);
void workspaces_configure(struct visiwm_server *server);
int workspace_popup_timeout(void *data);
void workspace_add(struct visiwm_server *server, bool current);
void workspace_remove(struct visiwm_server *server, bool current);
void show_desktop(struct visiwm_server *server, bool on);
void show_desktop_end(struct visiwm_server *server);

/* output.c */
void layout_change(struct wl_listener *listener, void *data);
void outputs_init(struct visiwm_server *server);
/* Set the monitors up as the settings say, where that changed. */
void outputs_configure(struct visiwm_server *server);
/* A line for visiwm-ctl monitors. */
void output_describe(struct visiwm_output *output, char *out, size_t len);
/* Ask whether to keep what choices.conf now has for key in section; it had
 * old, or NULL. */
void monitor_trial_start(struct visiwm_server *server, const char *section,
	const char *key, const char *old);
void monitor_trial_end(struct visiwm_server *server, bool keep);
void view_map(struct view *view, bool want_fullscreen, bool want_maximized);
void xwayland_init(struct visiwm_server *server);
void xwayland_finish(struct visiwm_server *server);
void view_unmap(struct view *view);
void view_destroy(struct view *view);
/* lock.c */
void lock_init(struct visiwm_server *server);
void lock_finish(struct visiwm_server *server);
void lock_watch_seat(struct visiwm_server *server);
void outputs_finish(struct visiwm_server *server);
bool session_locked(struct visiwm_server *server);
void lock_arrange(struct visiwm_server *server);
/* The theme or the wallpaper under the lock changed. */
void lock_draw_covers(struct visiwm_server *server);
void lock_describe(struct visiwm_server *server, struct ctl_reply *reply);
void lock_output_drawn(struct visiwm_output *output);
void lock_output_gone(struct visiwm_server *server);
void lock_cursor_motion(struct visiwm_server *server, uint32_t time);
void lock_cursor_button(struct visiwm_server *server,
	struct wlr_pointer_button_event *event);
void lock_status(struct visiwm_server *server, struct ctl_reply *reply);
void idle_activity(struct visiwm_server *server);

/* pointer.c */
void pointer_init(struct visiwm_server *server);
void pointer_finish(struct visiwm_server *server);
void pointer_constraint_update(struct visiwm_server *server);
void pointer_motion(struct visiwm_server *server,
	struct wlr_input_device *device, uint32_t time_msec,
	double dx, double dy, double dx_raw, double dy_raw);
const char *pointer_state(struct visiwm_server *server);
void idle_update(struct visiwm_server *server);
/* Stop any move, resize, drag, menu grab, key chain or Alt-Tab. */
void input_cancel(struct visiwm_server *server);
void pointer_refresh(struct visiwm_server *server);
/* The keyboard back to the panel or window that should have it. */
void keyboard_refocus(struct visiwm_server *server);
void output_manager_update(struct visiwm_server *server);
void views_refit(struct visiwm_server *server);
int monitor_hook_run(void *data);

/* foreign.c */
void foreign_init(struct visiwm_server *server);
void foreign_sync(struct visiwm_server *server);
void foreign_view_gone(struct view *view);
/* The view that handle, a wlr_foreign_toplevel_handle_v1, stands for. */
struct view *foreign_view(struct visiwm_server *server, const void *handle);
void foreign_output_gone(struct visiwm_server *server,
	struct wlr_output *output);

/* layer.c */
void server_new_layer_surface(struct wl_listener *listener, void *data);
void layers_arrange(struct visiwm_server *server);
struct wlr_box output_usable(struct visiwm_server *server,
	struct wlr_output *wlr_output);
bool layer_holds_keyboard(struct visiwm_server *server);
void layer_focus_lost(struct visiwm_server *server);
void layer_clicked(struct visiwm_server *server,
	struct wlr_surface *surface);
bool surface_is_background(struct wlr_surface *surface);
bool surface_is_layer(struct wlr_surface *surface);
bool layer_popup_area(struct wlr_surface *surface, struct wlr_box *area);
void layers_output_gone(struct visiwm_server *server,
	struct wlr_output *wlr_output);
void layers_list(struct visiwm_server *server, struct ctl_reply *reply);
/* The protocol the systembar says where its glass is through, for blur. */
void glass_protocol_init(struct visiwm_server *server);
/* Whether b is a panel's see-through shield, which hides nothing. */
bool layer_buffer_is_clear(struct wlr_scene_buffer *b);
void server_new_output(struct wl_listener *listener, void *data);
double frame_scale(struct visiwm_server *server);

/* xdg.c */
void server_new_xdg_decoration(struct wl_listener *listener, void *data);
void server_new_activation_token(struct wl_listener *listener, void *data);
void server_request_activate(struct wl_listener *listener,
		void *data);
void server_new_kde_decoration(struct wl_listener *listener, void *data);
void server_new_xdg_toplevel(struct wl_listener *listener, void *data);
void server_new_xdg_popup(struct wl_listener *listener, void *data);

/* menu_ui.c */
/* Open the menu called name at the pointer, for view (may be NULL). False,
 * with a message in the log, if there is no such menu. */
bool menu_show(struct visiwm_server *server, const char *name,
	struct view *view);
/* Open, at the pointer, the menu that command prints, in the format of a
 * pipe menu, once it is done. */
bool menu_show_pipe(struct visiwm_server *server, const char *command);
void menu_close(struct visiwm_server *server);
/* An open menu takes every key but modifiers, and every button. */
/* ctrl: Ctrl is held, so a line chosen leaves the menu open. */
bool menu_key(struct visiwm_server *server, xkb_keysym_t sym, bool ctrl);
void menu_motion(struct visiwm_server *server);
bool menu_button(struct visiwm_server *server,
	struct wlr_pointer_button_event *event);
/* Scroll the open menu, or the pinned one under the pointer. */
void menu_scroll(struct visiwm_server *server, int steps);
bool menu_takes_scroll(struct visiwm_server *server);
/* The pointer is over node (NULL: none), with no menu open. */
void menu_pinned_motion(struct visiwm_server *server,
	struct wlr_scene_node *node);
/* A button pressed: true if a pinned menu under the pointer took it. */
bool menu_pinned_press(struct visiwm_server *server,
	struct wlr_pointer_button_event *event);
/* The windows changed; and the theme, the menus or the monitors did. */
void menu_pinned_refresh(struct visiwm_server *server);
void menu_pinned_reload(struct visiwm_server *server);
void menu_view_gone(struct view *view);
/* path with the home folder written ~, into out. */
const char *short_path(const char *path, char *out, size_t len);
/* The user's own wallpapers' folder, there or not. */
void wallpaper_folder(char *out, size_t len);
void menu_describe(struct visiwm_server *server, struct ctl_reply *reply);
void menu_finish_all(struct visiwm_server *server);
/* dialog.c */
/* DIALOG_CONFIRM asks about server->monitor_trial. */
enum dialog_kind { DIALOG_SEARCH, DIALOG_COMMAND, DIALOG_WALLPAPER,
	DIALOG_CONFIRM, DIALOG_DROPDOWN };
/* Open a dialog centered near the top of the monitor with the pointer.
 * Closes any menu or other dialog. monitor: whose wallpaper DIALOG_WALLPAPER
 * is for, or NULL for the one with the pointer. */
void dialog_show(struct visiwm_server *server, enum dialog_kind kind,
	const char *monitor);
void dialog_close(struct visiwm_server *server);
/* Whether it waits for a key to bind: it is then given the key itself, not
 * what it types. */
bool dialog_wants_combo(struct visiwm_server *server);
/* An open dialog takes every key but modifiers. mods: WLR_MODIFIER_*. */
bool dialog_key(struct visiwm_server *server, xkb_keysym_t sym,
	uint32_t mods);
/* A press on a row picks it; one outside closes the dialog. Both, and
 * their releases, go no further. */
bool dialog_button(struct visiwm_server *server,
	struct wlr_pointer_button_event *event);
/* The seconds left changed, or a menu closed over the question. */
void dialog_confirm_tick(struct visiwm_server *server);
/* Some dialogs follow the pointer, and the browser takes the wheel; false:
 * no such dialog is open. */
bool dialog_motion(struct visiwm_server *server);
bool dialog_scroll(struct visiwm_server *server,
	struct wlr_pointer_axis_event *event);
/* It has read a folder or a picture. */
void dialog_browser_changed(struct visiwm_server *server);
void dialog_describe(struct visiwm_server *server,
	struct ctl_reply *reply);
void dialog_finish_all(struct visiwm_server *server);

/* overview.c: every window as a live thumbnail, by workspace. */
void overview_toggle(struct visiwm_server *server);
/* The systembar's preview goes too. */
void overview_close(struct visiwm_server *server);
/* While it is open, every key but modifiers, and the pointer, are its own;
 * false: it isn't open. */
void overview_key(struct visiwm_server *server, xkb_keysym_t sym,
	uint32_t mods);
bool overview_motion(struct visiwm_server *server);
bool overview_button(struct visiwm_server *server,
	struct wlr_pointer_button_event *event);
void overview_frame_gone(struct visiwm_server *server, struct frame *f);
void overview_describe(struct visiwm_server *server,
	struct ctl_reply *reply);
/* The pointer has come to the systembar's button for view, at button in the
 * layout: show the window over it, shortly, or at once if another is shown. */
void preview_hover(struct visiwm_server *server, struct view *view,
	const struct wlr_box *button);
void preview_hide(struct visiwm_server *server);

/* visiwm.c */
void idle_reconfigure(void *data);
void pending_choice_free(struct pending_choice *c);
/* Write and apply c soon; it is freed then. */
void choice_later(struct visiwm_server *server, struct pending_choice *c);
/* The folders themes are looked for in, in order: the user's, this source
 * tree's, the installed ones. user is filled in; dirs ends with NULL. */
void theme_dirs(char user[4096], const char *dirs[4]);

#endif
