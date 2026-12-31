// SPDX-License-Identifier: GPL-2.0-or-later
/* Layer-shell: panels, docks, wallpapers, notifications and lock screens,
 * drawn by other programs in four layers around the windows. A panel's
 * exclusive zone takes its edge of the monitor out of the usable area,
 * which maximized windows and placement keep to. */
#include <wlr/types/wlr_compositor.h>

#include "server.h"
#include "blur.h"
#include "shadow.h"
#include "visiwm-glass-v1-protocol.h"

struct layer_surface {
	struct wl_list link; /* server->layer_surfaces */
	struct visiwm_server *server;
	struct wlr_layer_surface_v1 *wlr;
	struct wlr_scene_layer_surface_v1 *scene;
	/* Its popups, such as a panel's menus: above the windows whatever
	 * layer it is in, kept where the surface is. */
	struct wlr_scene_tree *popups;
	enum zwlr_layer_shell_v1_layer layer;
	/* Where the systembar says the surface is glass, waiting for the
	 * surface's next commit. */
	pixman_region32_t glass;
	bool glass_pending;
	/* Under the systembar's menus, as under VisiWM's own. */
	bool has_shadow;
	struct shadow shadow;
	struct wl_listener map, unmap, commit, destroy, new_popup;
};

static bool has_namespace(const struct layer_surface *ls, const char *name) {
	return ls->wlr->namespace && strcmp(ls->wlr->namespace, name) == 0;
}

/* What the systembar opens over windows: one at a time, but for the
 * notifications that pop up. */
static bool is_bar_popup(const struct layer_surface *ls) {
	return has_namespace(ls, "visiwm-start-menu") ||
		has_namespace(ls, "visiwm-bar-panel") ||
		has_namespace(ls, "visiwm-calendar") ||
		has_namespace(ls, "visiwm-status") ||
		has_namespace(ls, "visiwm-notifications") ||
		has_namespace(ls, "visiwm-notification");
}

static struct visiwm_output *find_output(struct visiwm_server *server,
		struct wlr_output *wlr_output) {
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		if (o->wlr_output == wlr_output) {
			return o;
		}
	}
	return NULL;
}

/* Lay out one monitor's surfaces: those with an exclusive zone first, from
 * the top layer down, each taking its edge, then the rest in what is left.
 * A zone that would leave less than half the monitor is ignored. */
static bool arrange_output(struct visiwm_server *server,
		struct visiwm_output *o) {
	struct wlr_box full = output_box(server, o->wlr_output);
	struct wlr_box usable = full;
	if (full.width <= 0 || full.height <= 0) {
		return false;
	}
	for (int pass = 0; pass < 2; pass++) {
		for (int layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; layer >= 0;
				layer--) {
			struct layer_surface *ls;
			wl_list_for_each(ls, &server->layer_surfaces, link) {
				struct wlr_layer_surface_v1 *w = ls->wlr;
				if (w->output != o->wlr_output || !w->initialized ||
						(int)w->current.layer != layer ||
						(w->current.exclusive_zone > 0) != (pass == 0)) {
					continue;
				}
				/* Only a shown surface's zone counts. */
				struct wlr_box before = usable, scratch = usable;
				struct wlr_box *u = w->surface->mapped ? &usable : &scratch;
				wlr_scene_layer_surface_v1_configure(ls->scene, &full, u);
				if (usable.width < full.width / 2 ||
						usable.height < full.height / 2) {
					usable = before;
				}
				wlr_scene_node_set_position(&ls->popups->node,
					ls->scene->tree->node.x, ls->scene->tree->node.y);
			}
		}
	}
	if (wlr_box_equal(&usable, &o->usable)) {
		return false;
	}
	o->usable = usable;
	return true;
}

void layers_arrange(struct visiwm_server *server) {
	bool changed = false;
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		changed |= arrange_output(server, o);
	}
	if (changed) {
		/* Maximized windows fit the new usable area. */
		views_refit(server);
	}
}

struct wlr_box output_usable(struct visiwm_server *server,
		struct wlr_output *wlr_output) {
	struct visiwm_output *o = find_output(server, wlr_output);
	struct wlr_box full = output_box(server, wlr_output);
	if (!o || o->usable.width <= 0 || o->usable.height <= 0 ||
			!wlr_box_intersection(&(struct wlr_box){0}, &full,
				&o->usable)) {
		return full;
	}
	return o->usable;
}

/* ---- Keyboard ------------------------------------------------------------ */

static void keyboard_enter(struct visiwm_server *server,
		struct wlr_surface *surface) {
	if (session_locked(server)) {
		return; /* Only lock surfaces get it. */
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(server->seat);
	if (keyboard) {
		wlr_seat_keyboard_notify_enter(server->seat, surface,
			keyboard->keycodes, keyboard->num_keycodes,
			&keyboard->modifiers);
	} else {
		wlr_seat_keyboard_notify_enter(server->seat, surface, NULL, 0, NULL);
	}
}

static void layer_focus(struct layer_surface *ls) {
	struct visiwm_server *server = ls->server;
	server->focused_layer = ls;
	keyboard_enter(server, ls->wlr->surface);
}

/* An exclusive surface in the top or overlay layer, such as a lock
 * screen or a launcher, takes the keyboard when it shows. */
static bool wants_keyboard(struct layer_surface *ls) {
	return ls->wlr->surface->mapped &&
		ls->wlr->current.keyboard_interactive ==
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
		ls->layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP;
}

/* The keyboard goes to the next panel that takes it, the one in the highest
 * layer and then the newest, else back to the focused window. */
static void layer_unfocus(struct visiwm_server *server) {
	server->focused_layer = NULL;
	struct layer_surface *ls, *next = NULL;
	wl_list_for_each(ls, &server->layer_surfaces, link) {
		if (wants_keyboard(ls) && (!next || ls->layer > next->layer)) {
			next = ls;
		}
	}
	if (next) {
		layer_focus(next);
		return;
	}
	struct view *view = focused_view(server);
	if (view && frame_on_screen(server, view->frame)) {
		keyboard_enter(server, view->impl->surface(view));
	} else {
		if (!session_locked(server)) { /* the lock screen keeps it */
			wlr_seat_keyboard_notify_clear_focus(server->seat);
		}
		focus_fallback(server);
	}
}

void keyboard_refocus(struct visiwm_server *server) {
	struct layer_surface *ls = server->focused_layer;
	if (ls && ls->wlr->surface->mapped) {
		keyboard_enter(server, ls->wlr->surface);
	} else {
		layer_unfocus(server);
	}
}

bool layer_holds_keyboard(struct visiwm_server *server) {
	struct layer_surface *ls = server->focused_layer;
	return ls && ls->wlr->current.keyboard_interactive ==
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
}

void layer_focus_lost(struct visiwm_server *server) {
	server->focused_layer = NULL;
}

static struct layer_surface *layer_from_surface(struct wlr_surface *surface) {
	if (!surface) {
		return NULL;
	}
	struct wlr_layer_surface_v1 *w = wlr_layer_surface_v1_try_from_wlr_surface(
		wlr_surface_get_root_surface(surface));
	return w ? w->data : NULL;
}

/* A click on a surface that takes the keyboard gives it the keyboard. */
void layer_clicked(struct visiwm_server *server,
		struct wlr_surface *surface) {
	struct layer_surface *ls = layer_from_surface(surface);
	if (ls && ls != server->focused_layer && ls->wlr->current.keyboard_interactive !=
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
		layer_focus(ls);
	}
}

bool surface_is_background(struct wlr_surface *surface) {
	struct layer_surface *ls = layer_from_surface(surface);
	return ls && ls->layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
}

bool surface_is_layer(struct wlr_surface *surface) {
	return layer_from_surface(surface) != NULL;
}

/* ---- Lifetime ------------------------------------------------------------ */

static void handle_map(struct wl_listener *listener, void *data) {
	struct layer_surface *ls = wl_container_of(listener, ls, map);
	layers_arrange(ls->server);
	if (wants_keyboard(ls)) {
		layer_focus(ls);
	}
	pointer_refresh_later(ls->server);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	struct layer_surface *ls = wl_container_of(listener, ls, unmap);
	struct visiwm_server *server = ls->server;
	if (server->focused_layer == ls) {
		layer_unfocus(server);
	}
	layers_arrange(server);
	pointer_refresh_later(server);
}

struct find_buffer {
	struct wlr_surface *surface;
	struct wlr_scene_buffer *found;
};

static void find_surface_buffer(struct wlr_scene_buffer *b, int sx, int sy,
		void *data) {
	(void)sx, (void)sy;
	struct find_buffer *f = data;
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
	if (s && s->surface == f->surface) {
		f->found = b;
	}
}

/* The scene has taken the commit already: its listener came first. */
static void apply_glass(struct layer_surface *ls) {
	struct wlr_surface *surface = ls->wlr->surface;
	if (!ls->glass_pending || !surface->mapped) {
		return; /* A hidden surface's node isn't walked: wait. */
	}
	ls->glass_pending = false;
	struct find_buffer f = {.surface = surface};
	wlr_scene_node_for_each_buffer(&ls->scene->tree->node,
		find_surface_buffer, &f);
	if (f.found) {
		pixman_region32_intersect_rect(&ls->glass, &ls->glass, 0, 0,
			(unsigned)surface->current.width,
			(unsigned)surface->current.height);
		blur_glass_set(f.found, &ls->glass);
	}
}

static void handle_commit(struct wl_listener *listener, void *data) {
	struct layer_surface *ls = wl_container_of(listener, ls, commit);
	apply_glass(ls);
	if (ls->has_shadow) {
		shadow_show(&ls->shadow, ls->server->theme, frame_scale(ls->server),
			ls->wlr->surface->current.width,
			ls->wlr->surface->current.height);
	}
	struct wlr_layer_surface_v1 *w = ls->wlr;
	if (!w->initialized || !w->output) {
		return;
	}
	struct visiwm_server *server = ls->server;
	if (w->current.layer != ls->layer) {
		ls->layer = w->current.layer;
		wlr_scene_node_reparent(&ls->scene->tree->node,
			server->shell_layers[ls->layer]);
	}
	if (w->initial_commit || w->current.committed) {
		layers_arrange(server);
	}
	if (server->focused_layer == ls && !layer_holds_keyboard(server) &&
			w->current.keyboard_interactive ==
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
		layer_unfocus(server);
	} else if (server->focused_layer != ls && wants_keyboard(ls) &&
			(w->current.committed & WLR_LAYER_SURFACE_V1_STATE_KEYBOARD_INTERACTIVITY)) {
		layer_focus(ls);
	}
}

/* The monitor surface, a panel, is on, in the surface's own coordinates.
 * False if surface is no panel or its monitor has gone. */
bool layer_popup_area(struct wlr_surface *surface, struct wlr_box *area) {
	struct layer_surface *ls = layer_from_surface(surface);
	if (!ls) {
		return false;
	}
	*area = output_box(ls->server, ls->wlr->output);
	area->x -= ls->popups->node.x;
	area->y -= ls->popups->node.y;
	return area->width > 0 && area->height > 0;
}

/* A menu of a panel: over the windows, kept on the panel's monitor. Its
 * own menus come through xdg-shell, as a window's do. */
struct layer_popup {
	struct layer_surface *ls;
	struct wlr_xdg_popup *popup;
	struct wlr_scene_tree *tree;
	struct wl_listener commit, reposition, destroy, tree_destroy;
};

static void layer_popup_unconstrain(struct layer_popup *lp) {
	struct wlr_box area;
	if (layer_popup_area(lp->ls->wlr->surface, &area)) {
		wlr_xdg_popup_unconstrain_from_box(lp->popup, &area);
	}
}

/* Fitted to the monitor on its first commit, when it can take a
 * configure. */
static void layer_popup_commit(struct wl_listener *listener, void *data) {
	struct layer_popup *lp = wl_container_of(listener, lp, commit);
	if (lp->popup->base->initial_commit) {
		layer_popup_unconstrain(lp);
		wlr_xdg_surface_schedule_configure(lp->popup->base);
	}
}

/* Fitted again when the panel moves it. Before the first commit it can't
 * take a configure, and that commit fits it anyway. */
static void layer_popup_reposition(struct wl_listener *listener, void *data) {
	struct layer_popup *lp = wl_container_of(listener, lp, reposition);
	if (lp->popup->base->initialized) {
		layer_popup_unconstrain(lp);
	}
}

static void layer_popup_tree_destroy(struct wl_listener *listener,
		void *data) {
	struct layer_popup *lp = wl_container_of(listener, lp, tree_destroy);
	wl_list_remove(&lp->tree_destroy.link);
	wl_list_init(&lp->tree_destroy.link);
	lp->popup->base->data = NULL;
	lp->tree = NULL;
}

/* Its panel closes its menus before it goes, so ls outlives this. */
static void layer_popup_destroy(struct wl_listener *listener, void *data) {
	struct layer_popup *lp = wl_container_of(listener, lp, destroy);
	if (lp->tree) {
		wlr_scene_node_destroy(&lp->tree->node);
	}
	wl_list_remove(&lp->tree_destroy.link);
	wl_list_remove(&lp->commit.link);
	wl_list_remove(&lp->reposition.link);
	wl_list_remove(&lp->destroy.link);
	free(lp);
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct layer_surface *ls = wl_container_of(listener, ls, new_popup);
	struct wlr_xdg_popup *popup = data;
	struct layer_popup *lp = calloc(1, sizeof(*lp));
	if (!lp) {
		return;
	}
	lp->tree = wlr_scene_xdg_surface_create(ls->popups, popup->base);
	if (!lp->tree) {
		free(lp);
		return;
	}
	popup->base->data = lp->tree;
	lp->tree_destroy.notify = layer_popup_tree_destroy;
	wl_signal_add(&lp->tree->node.events.destroy, &lp->tree_destroy);
	lp->ls = ls;
	lp->popup = popup;
	lp->commit.notify = layer_popup_commit;
	wl_signal_add(&popup->base->surface->events.commit, &lp->commit);
	lp->reposition.notify = layer_popup_reposition;
	wl_signal_add(&popup->events.reposition, &lp->reposition);
	lp->destroy.notify = layer_popup_destroy;
	wl_signal_add(&popup->events.destroy, &lp->destroy);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	struct layer_surface *ls = wl_container_of(listener, ls, destroy);
	struct visiwm_server *server = ls->server;
	wl_list_remove(&ls->new_popup.link);
	wl_list_remove(&ls->map.link);
	wl_list_remove(&ls->unmap.link);
	wl_list_remove(&ls->commit.link);
	wl_list_remove(&ls->destroy.link);
	wl_list_remove(&ls->link);
	wlr_scene_node_destroy(&ls->popups->node);
	if (server->focused_layer == ls) {
		layer_unfocus(server);
	}
	ls->wlr->data = NULL;
	pixman_region32_fini(&ls->glass);
	free(ls);
	layers_arrange(server);
}

void server_new_layer_surface(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, new_layer_surface);
	struct wlr_layer_surface_v1 *w = data;
	if (!w->output) {
		/* The app left it to us: the active monitor. */
		struct wlr_box box = active_output_box(server);
		w->output = wlr_output_layout_output_at(server->output_layout,
			box.x + box.width / 2.0, box.y + box.height / 2.0);
	}
	if (!w->output || !find_output(server, w->output)) {
		wlr_log(WLR_INFO, "layer surface %s: no monitor for it",
			w->namespace);
		wlr_layer_surface_v1_destroy(w);
		return;
	}
	struct layer_surface *ls = calloc(1, sizeof(*ls));
	if (!ls) {
		wlr_layer_surface_v1_destroy(w);
		return;
	}
	ls->server = server;
	ls->wlr = w;
	ls->layer = w->pending.layer;
	pixman_region32_init(&ls->glass);
	ls->scene = wlr_scene_layer_surface_v1_create(
		server->shell_layers[ls->layer], w);
	if (is_bar_popup(ls)) {
		struct wlr_scene_tree *under = wlr_scene_tree_create(ls->scene->tree);
		wlr_scene_node_lower_to_bottom(&under->node);
		shadow_create(&ls->shadow, under);
		ls->has_shadow = true;
	}
	ls->popups = wlr_scene_tree_create(server->layer_popup_tree);
	w->data = ls;
	ls->map.notify = handle_map;
	wl_signal_add(&w->surface->events.map, &ls->map);
	ls->unmap.notify = handle_unmap;
	wl_signal_add(&w->surface->events.unmap, &ls->unmap);
	ls->commit.notify = handle_commit;
	wl_signal_add(&w->surface->events.commit, &ls->commit);
	ls->destroy.notify = handle_destroy;
	wl_signal_add(&w->events.destroy, &ls->destroy);
	ls->new_popup.notify = handle_new_popup;
	wl_signal_add(&w->events.new_popup, &ls->new_popup);
	wl_list_insert(&server->layer_surfaces, &ls->link);
}

/* ---- The systembar's glass ----------------------------------------------- */

bool layer_buffer_is_clear(struct wlr_scene_buffer *b) {
	struct wlr_scene_surface *s = wlr_scene_surface_try_from_buffer(b);
	struct layer_surface *ls = s ? layer_from_surface(s->surface) : NULL;
	return ls && has_namespace(ls, "visiwm-start-shield");
}

static void glass_destroy(struct wl_client *client,
		struct wl_resource *resource) {
	(void)client;
	wl_resource_destroy(resource);
}

static void glass_set(struct wl_client *client, struct wl_resource *resource,
		struct wl_resource *surface, struct wl_resource *region) {
	(void)client, (void)resource;
	struct wlr_surface *s = wlr_surface_from_resource(surface);
	struct layer_surface *ls = layer_from_surface(s);
	/* Blur touches only what VisiWM draws. */
	if (!ls || ls->wlr->surface != s || (!has_namespace(ls, "visiwm-bar") &&
			!is_bar_popup(ls))) {
		return;
	}
	if (region) {
		pixman_region32_copy(&ls->glass, wlr_region_from_resource(region));
	} else {
		pixman_region32_clear(&ls->glass);
	}
	ls->glass_pending = true;
}

static const struct visiwm_glass_manager_v1_interface glass_impl = {
	.destroy = glass_destroy,
	.set_glass = glass_set,
};

static void glass_bind(struct wl_client *client, void *data,
		uint32_t version, uint32_t id) {
	struct wl_resource *r = wl_resource_create(client,
		&visiwm_glass_manager_v1_interface, (int)version, id);
	if (!r) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(r, &glass_impl, data, NULL);
}

/* ---- Previews over the systembar's buttons ------------------------------- */

static int within(int v, int most) {
	return v < 0 ? 0 : v > most ? most : v;
}

static void preview_request_hover(struct wl_client *client,
		struct wl_resource *resource, uint32_t toplevel,
		struct wl_resource *surface, int32_t x, int32_t y, int32_t width,
		int32_t height) {
	struct visiwm_server *server = wl_resource_get_user_data(resource);
	struct wlr_surface *s = wlr_surface_from_resource(surface);
	struct layer_surface *ls = layer_from_surface(s);
	struct wl_resource *handle = wl_client_get_object(client, toplevel);
	if (!ls || ls->wlr->surface != s || !has_namespace(ls, "visiwm-bar") ||
			!handle || strcmp(wl_resource_get_class(handle),
			"zwlr_foreign_toplevel_handle_v1") != 0) {
		return;
	}
	struct view *view = foreign_view(server,
		wl_resource_get_user_data(handle));
	struct wlr_box box;
	if (!view || !wlr_scene_node_coords(&ls->scene->tree->node, &box.x,
			&box.y)) {
		return;
	}
	x = within(x, s->current.width);
	y = within(y, s->current.height);
	box.x += x;
	box.y += y;
	box.width = within(width, s->current.width - x);
	box.height = within(height, s->current.height - y);
	preview_hover(server, view, &box);
}

static void preview_request_hide(struct wl_client *client,
		struct wl_resource *resource) {
	(void)client;
	preview_hide(wl_resource_get_user_data(resource));
}

static const struct visiwm_preview_manager_v1_interface preview_impl = {
	.destroy = glass_destroy,
	.hover = preview_request_hover,
	.hide = preview_request_hide,
};

static void preview_bind(struct wl_client *client, void *data,
		uint32_t version, uint32_t id) {
	struct wl_resource *r = wl_resource_create(client,
		&visiwm_preview_manager_v1_interface, (int)version, id);
	if (!r) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(r, &preview_impl, data, NULL);
}

/* The globals go with the display. */
void glass_protocol_init(struct visiwm_server *server) {
	if (!wl_global_create(server->wl_display,
			&visiwm_glass_manager_v1_interface, 1, server, glass_bind)) {
		wlr_log(WLR_ERROR, "Can't offer the glass protocol; the systembar's "
			"glass won't be blurred");
	}
	if (!wl_global_create(server->wl_display,
			&visiwm_preview_manager_v1_interface, 1, server, preview_bind)) {
		wlr_log(WLR_ERROR, "Can't offer the systembar window previews");
	}
}

/* A monitor is going: close what is on it. */
void layers_output_gone(struct visiwm_server *server,
		struct wlr_output *wlr_output) {
	struct layer_surface *ls, *tmp;
	wl_list_for_each_safe(ls, tmp, &server->layer_surfaces, link) {
		if (ls->wlr->output == wlr_output) {
			ls->wlr->output = NULL;
			wlr_layer_surface_v1_destroy(ls->wlr);
		}
	}
}

/* For visiwm-ctl: one line each. */
void layers_list(struct visiwm_server *server, struct ctl_reply *reply) {
	static const char *const names[] = {
		"background", "bottom", "top", "overlay",
	};
	struct layer_surface *ls;
	wl_list_for_each_reverse(ls, &server->layer_surfaces, link) {
		struct wlr_scene_node *n = &ls->scene->tree->node;
		char ns[128];
		size_t i = 0;
		for (const char *p = ls->wlr->namespace; p && *p &&
				i + 1 < sizeof(ns); p++) {
			ns[i++] = (unsigned char)*p < 0x20 ? ' ' : *p;
		}
		ns[i] = '\0';
		ctl_printf(reply, "%s\t%s\t%ux%u+%d+%d\t%s\t%s\n", ns,
			names[ls->layer], ls->wlr->current.actual_width,
			ls->wlr->current.actual_height, n->x, n->y,
			ls->wlr->surface->mapped ? "mapped" : "unmapped",
			server->focused_layer == ls ? "keyboard" : "-");
	}
}
