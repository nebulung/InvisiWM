// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. Monitors: drawing frames, and windows when the layout changes.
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
#include <math.h>
#include "blur.h"
#include "screenshot.h"
#include "server.h"

static void update_frame_scales(struct visiwm_server *server);
static void output_place(struct visiwm_output *output, bool at,
	int x, int y);
static void outputs_arrange(struct visiwm_server *server);

static void output_frame(struct wl_listener *listener, void *data) {
	/* This function is called every time an output is ready to display a frame,
	 * generally at the output's refresh rate (e.g. 60Hz). */
	struct visiwm_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;

	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		scene, output->wlr_output);
	if (!scene_output) {
		return; /* Switched off through output management. */
	}
	blur_update(output->server, output);

	if (!output->gamma_changed) {
		if (wlr_scene_output_commit(scene_output, NULL)) {
			lock_output_drawn(output);
		}
	} else {
		/* A night-light client changed the gamma ramp: send it with
		 * this frame, or drop it if the monitor refuses it. */
		output->gamma_changed = false;
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		if (wlr_scene_output_build_state(scene_output, &state, NULL)) {
			struct wlr_gamma_control_v1 *gc =
				wlr_gamma_control_manager_v1_get_control(
					output->server->gamma_mgr, output->wlr_output);
			if (!wlr_gamma_control_v1_apply(gc, &state) ||
					!wlr_output_test_state(output->wlr_output, &state)) {
				if (gc) {
					wlr_gamma_control_v1_send_failed_and_destroy(gc);
				}
				wlr_output_state_set_gamma_lut(&state, 0, NULL, NULL, NULL);
			}
			if (wlr_output_commit_state(output->wlr_output, &state)) {
				lock_output_drawn(output);
			}
		}
		wlr_output_state_finish(&state);
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	/* This function is called when the backend requests a new state for
	 * the output. For example, Wayland and X11 backends request a new mode
	 * when the output window is resized. */
	struct visiwm_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	if (wlr_output_commit_state(output->wlr_output, event->state) &&
			output->server->monitors_placed) {
		outputs_arrange(output->server);
	}
}

/* Whether the middle of this frame's top edge, and its own middle, are on
 * some screen. */
static bool on_a_screen(struct wlr_output_layout *layout, struct place_box b) {
	double x = b.x + b.width / 2.0;
	return wlr_output_layout_output_at(layout, x, b.y + b.height / 2.0) &&
		wlr_output_layout_output_at(layout, x, b.y + 1);
}

/* After a monitor goes away, moves or changes size, bring back windows left
 * off every screen, or with their titlebar off it, and refit maximised and
 * fullscreen ones. Iconified windows too, so they come back in reach. */
void views_refit(struct visiwm_server *server) {
	struct wlr_output_layout *layout = server->output_layout;
	if (wl_list_empty(&layout->outputs)) {
		return;
	}
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		struct frame *f = view->frame;
		if (!view->mapped || f->view != view || view->dropdown) {
			continue;
		}
		struct wlr_box a = output_area(view);
		struct place_box area = { a.x, a.y, a.width, a.height };
		if (!f->maximized && !f->fullscreen) {
			struct place_box fb = frame_place_box(view);
			if (!on_a_screen(layout, fb)) {
				fb = place_keep_visible(fb, area, true);
				frame_set_position(f, fb.x, fb.y);
			}
			continue;
		}
		/* The box it goes back to, with the frame it will have then. */
		struct wlr_box *r = &f->restore;
		struct theme_box b = f->decorated ? f->theme->border :
			(struct theme_box){0};
		struct place_box rb = { r->x - b.left, r->y - b.top,
			r->width + b.left + b.right, r->height + b.top + b.bottom };
		if (!on_a_screen(layout, rb)) {
			rb = place_keep_visible(rb, area, true);
			r->x = rb.x + b.left;
			r->y = rb.y + b.top;
		}
		apply_geometry(view);
	}
	dropdowns_arrange(server);
	overview_close(server);
}

/* Run MonitorHook in the background, with the monitors in
 * VISIWM_MONITORS: "NAME WxH+X+Y" for each, a line each. */
int monitor_hook_run(void *data) {
	struct visiwm_server *server = data;
	const char *hook = server->settings.monitor_hook;
	if (!hook) {
		return 0;
	}
	char list[2048] = "";
	size_t n = 0;
	struct visiwm_output *o;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (!wlr_output_layout_get(server->output_layout, o->wlr_output)) {
			continue; /* Switched off. */
		}
		struct wlr_box b = output_box(server, o->wlr_output);
		int k = snprintf(list + n, sizeof(list) - n, "%s%s %dx%d+%d+%d",
			n ? "\n" : "", o->wlr_output->name, b.width, b.height, b.x, b.y);
		if (k < 0 || (size_t)k >= sizeof(list) - n) {
			break;
		}
		n += (size_t)k;
	}
	setenv("VISIWM_MONITORS", list, 1);
	spawn(hook);
	unsetenv("VISIWM_MONITORS");
	return 0;
}

void layout_change(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, layout_change);
	if (server->monitors_moving) {
		return; /* outputs_arrange calls this once they are all in place */
	}
	output_manager_update(server);
	screenshot_cancel(server);
	lock_arrange(server);
	layers_arrange(server);
	wallpaper_arrange(server);
	views_refit(server);
	menu_pinned_reload(server);
	if (server->monitor_hook_timer) {
		wl_event_source_timer_update(server->monitor_hook_timer, 200);
	}
}

static void output_destroy(struct wl_listener *listener, void *data) {
	struct visiwm_output *output = wl_container_of(listener, output, destroy);
	output->wlr_output->data = NULL;
	layers_output_gone(output->server, output->wlr_output);
	wallpaper_output_gone(output);
	foreign_output_gone(output->server, output->wlr_output);

	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	struct visiwm_server *server = output->server;
	free(output);
	outputs_arrange(server);
	update_frame_scales(server);
	output_manager_update(server);
	lock_output_gone(server);
}

/* The mode spec asks for, or NULL: the one nearest its refresh rate, or if it
 * gives none, the preferred or else the fastest. */
static struct wlr_output_mode *find_mode(struct wlr_output *o,
		const struct monitor_spec *spec) {
	struct wlr_output_mode *m, *best = NULL;
	wl_list_for_each(m, &o->modes, link) {
		if (m->width != spec->width || m->height != spec->height) {
			continue;
		}
		if (!best || (spec->refresh ? abs(m->refresh - spec->refresh) <
				abs(best->refresh - spec->refresh) : !best->preferred &&
				(m->preferred || m->refresh > best->refresh))) {
			best = m;
		}
	}
	return best;
}

/* Put what spec asks for in state. False, with the reason logged, if the
 * monitor has no such resolution. */
static bool ask(struct visiwm_output *output, struct wlr_output_state *state,
		const struct monitor_spec *spec) {
	struct wlr_output *o = output->wlr_output;
	if (wl_list_empty(&o->modes)) {
		/* A window in another desktop, or no screen at all: any size. */
		int w = spec->width ? spec->width : output->native_width;
		int h = spec->width ? spec->height : output->native_height;
		if (w > 0 && h > 0 && (spec->width || output->asked_width)) {
			wlr_output_state_set_custom_mode(state, w, h, spec->refresh);
		}
	} else {
		struct wlr_output_mode *m = spec->width ? find_mode(o, spec) :
			wlr_output_preferred_mode(o);
		if (!m) {
			wlr_log(WLR_ERROR, "Monitor %s has no resolution %dx%d",
				o->name, spec->width, spec->height);
			return false;
		}
		wlr_output_state_set_mode(state, m);
	}
	wlr_output_state_set_scale(state, spec->scale ? spec->scale : 1);
	return true;
}

static void note_asked(struct visiwm_output *output,
		const struct monitor_spec *spec) {
	output->asked_width = spec->width;
	output->asked_height = spec->height;
	output->asked_refresh = spec->refresh;
	output->asked_scale = spec->scale;
}

/* Put the monitors where the settings say, if they say anything, and take
 * each one's windows along. Left alone otherwise, so what wlr-randr or kanshi
 * did stays. */
static void outputs_arrange(struct visiwm_server *server) {
	const struct monitor_config *mc = &server->settings.monitors;
	struct wlr_output_layout *layout = server->output_layout;
	size_t n = 0, max = wl_list_length(&server->outputs);
	struct monitor_box *b = calloc(max ? max : 1, sizeof(*b));
	struct visiwm_output **at = calloc(max ? max : 1, sizeof(struct visiwm_output *));
	bool any = false;
	struct visiwm_output *o;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		if (!wlr_output_layout_get(layout, o->wlr_output)) {
			continue; /* switched off */
		}
		const struct monitor_spec *s = monitor_find(mc, o->wlr_output->name);
		any = any || (s && s->place != MONITOR_AUTO);
		b[n].name = o->wlr_output->name;
		wlr_output_effective_resolution(o->wlr_output, &b[n].width,
			&b[n].height);
		at[n++] = o;
	}
	if (n == 0 || (!any && !server->monitors_placed)) {
		free(b);
		free(at);
		return;
	}
	monitor_arrange(mc, b, n);
	/* Where each window's monitor goes, worked out before any moves. */
	size_t nviews = wl_list_length(&server->views), i = 0;
	int (*by)[2] = calloc(nviews ? nviews : 1, sizeof(*by));
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		struct place_box f = frame_place_box(view);
		struct wlr_output *on = view->mapped ? wlr_output_layout_output_at(
			layout, f.x + f.width / 2.0, f.y + f.height / 2.0) : NULL;
		for (size_t k = 0; k < n && on; k++) {
			if (at[k]->wlr_output == on) {
				struct wlr_output_layout_output *lo =
					wlr_output_layout_get(layout, on);
				by[i][0] = b[k].x - lo->x;
				by[i][1] = b[k].y - lo->y;
			}
		}
		i++;
	}
	bool moved = false;
	server->monitors_moving = true;
	for (size_t k = 0; k < n; k++) {
		struct wlr_output_layout_output *lo =
			wlr_output_layout_get(layout, at[k]->wlr_output);
		moved = moved || lo->x != b[k].x || lo->y != b[k].y;
		if (any) {
			output_place(at[k], true, b[k].x, b[k].y);
		} else {
			output_place(at[k], false, 0, 0);
		}
	}
	server->monitors_moving = false;
	server->monitors_placed = any;
	i = 0;
	wl_list_for_each(view, &server->views, link) {
		struct frame *f = view->frame;
		if (f->view == view && (by[i][0] || by[i][1])) {
			struct place_box fb = frame_place_box(view);
			frame_set_position(f, fb.x + by[i][0], fb.y + by[i][1]);
			f->restore.x += by[i][0];
			f->restore.y += by[i][1];
		}
		i++;
	}
	free(by);
	free(b);
	free(at);
	if (moved) {
		layout_change(&server->layout_change, layout);
	}
}

void outputs_configure(struct visiwm_server *server) {
	server->monitors_refused = false;
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		static const struct monitor_spec nothing = {0};
		const struct monitor_spec *spec = monitor_find(
			&server->settings.monitors, o->wlr_output->name);
		spec = spec ? spec : &nothing;
		if (!o->wlr_output->enabled || (spec->width == o->asked_width &&
				spec->height == o->asked_height &&
				spec->refresh == o->asked_refresh &&
				spec->scale == o->asked_scale)) {
			continue;
		}
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		bool ok = ask(o, &state, spec);
		if (ok && !(ok = wlr_output_test_state(o->wlr_output, &state) &&
				wlr_output_commit_state(o->wlr_output, &state))) {
			wlr_log(WLR_ERROR, "Monitor %s refused its new settings",
				o->wlr_output->name);
		}
		wlr_output_state_finish(&state);
		if (ok) {
			note_asked(o, spec);
		} else {
			server->monitors_refused = true;
		}
	}
	outputs_arrange(server);
	update_frame_scales(server);
	output_manager_update(server);
}

void output_describe(struct visiwm_output *output, char *out, size_t len) {
	struct wlr_output *o = output->wlr_output;
	struct wlr_output_layout_output *lo =
		wlr_output_layout_get(output->server->output_layout, o);
	if (!lo) {
		snprintf(out, len, "%s off", o->name);
		return;
	}
	struct wlr_box b = output_box(output->server, o);
	snprintf(out, len, "%s %dx%d+%d+%d mode=%dx%d@%.3f scale=%g", o->name,
		b.width, b.height, b.x, b.y, o->width, o->height,
		o->refresh / 1000.0, o->scale);
}

/* ---- Trying a resolution or a scale ----------------------------------- */

/* How long there is to say that the screen can be read, in seconds. */
#define TRIAL_SECONDS 15

static void trial_free(struct visiwm_server *server) {
	struct monitor_trial *t = server->monitor_trial;
	if (t) {
		server->monitor_trial = NULL;
		wl_event_source_remove(t->timer);
		free(t->section);
		free(t->key);
		free(t->old);
		free(t);
	}
}

void monitor_trial_end(struct visiwm_server *server, bool keep) {
	struct monitor_trial *t = server->monitor_trial;
	if (!t) {
		return;
	}
	wlr_log(WLR_INFO, "%s %s: %s", t->section, t->key,
		keep ? "kept" : "going back");
	if (!keep) {
		struct pending_choice *c = calloc(1, sizeof(*c));
		c->section = strdup(t->section);
		c->key = strdup(t->key);
		c->value = t->old ? strdup(t->old) : NULL;
		choice_later(server, c);
	}
	trial_free(server);
	dialog_confirm_tick(server);
}

static int trial_tick(void *data) {
	struct visiwm_server *server = data;
	struct monitor_trial *t = server->monitor_trial;
	if (--t->left <= 0) {
		monitor_trial_end(server, false);
		return 0;
	}
	wl_event_source_timer_update(t->timer, 1000);
	dialog_confirm_tick(server);
	return 0;
}

void monitor_trial_start(struct visiwm_server *server, const char *section,
		const char *key, const char *old) {
	/* Another go at the same thing: back means to before the first. */
	struct monitor_trial *t = server->monitor_trial;
	char *back = t && strcmp(t->section, section) == 0 &&
		strcmp(t->key, key) == 0 ? t->old : (char *)old;
	back = back ? strdup(back) : NULL;
	trial_free(server);
	t = calloc(1, sizeof(*t));
	t->section = strdup(section);
	t->key = strdup(key);
	t->old = back;
	/* The tests can't wait that long. */
	const char *seconds = getenv("VISIWM_TRIAL_SECONDS");
	t->left = seconds && atoi(seconds) > 0 ? atoi(seconds) : TRIAL_SECONDS;
	t->timer = wl_event_loop_add_timer(
		wl_display_get_event_loop(server->wl_display), trial_tick, server);
	wl_event_source_timer_update(t->timer, 1000);
	server->monitor_trial = t;
	dialog_confirm_tick(server);
}

void server_new_output(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new output (aka a display or
	 * monitor) becomes available. */
	struct visiwm_server *server =
		wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	/* Configures the output created by the backend to use our allocator
	 * and our renderer. Must be done once, before commiting the output */
	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	/* The output may be disabled, switch it on. */
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);

	/* Allocates and configures our state for this output */
	struct visiwm_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;
	output->native_width = wlr_output->width;
	output->native_height = wlr_output->height;

	/* The mode and scale the settings give it, else the monitor's preferred
	 * mode. Some backends don't have modes; DRM+KMS does, and needs one set
	 * before the output can be used. */
	const struct monitor_spec *spec = monitor_find(
		&server->settings.monitors, wlr_output->name);
	struct wlr_output_mode *preferred = wlr_output_preferred_mode(wlr_output);
	bool asked = spec && ask(output, &state, spec);
	if (!asked && preferred) {
		wlr_output_state_set_mode(&state, preferred);
	}
	bool done = wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);
	if (done && asked) {
		note_asked(output, spec);
	} else if (!done && asked) {
		wlr_log(WLR_ERROR, "Monitor %s refused its settings; using its own",
			wlr_output->name);
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, true);
		if (preferred) {
			wlr_output_state_set_mode(&state, preferred);
		}
		wlr_output_commit_state(wlr_output, &state);
		wlr_output_state_finish(&state);
	}
	wlr_output->data = output;

	/* Sets up a listener for the frame event. */
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);

	/* Sets up a listener for the state request event. */
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);

	/* Sets up a listener for the destroy event. */
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&server->outputs, &output->link);

	/* Adds this to the output layout. The add_auto function arranges outputs
	 * from left-to-right in the order they appear; then the settings have
	 * their say.
	 *
	 * The output layout utility automatically adds a wl_output global to the
	 * display, which Wayland clients can see to find out information about the
	 * output (such as DPI, scale factor, manufacturer, etc).
	 */
	output_place(output, false, 0, 0);
	outputs_arrange(server);
	update_frame_scales(server);
}

/* Put a monitor in the layout, at x,y or to the right of the others, and
 * give it a place in the scene if it has none. */
static void output_place(struct visiwm_output *output, bool at,
		int x, int y) {
	struct visiwm_server *server = output->server;
	struct wlr_output *wo = output->wlr_output;
	struct wlr_output_layout_output *lo = at ?
		wlr_output_layout_add(server->output_layout, wo, x, y) :
		wlr_output_layout_add_auto(server->output_layout, wo);
	if (lo && !wlr_scene_get_scene_output(server->scene, wo)) {
		struct wlr_scene_output *so = wlr_scene_output_create(server->scene, wo);
		wlr_scene_output_layout_add_output(server->scene_layout, lo, so);
	}
}

/* Tell output-management clients (wlr-randr, kanshi) how the monitors are
 * set up now. */
void output_manager_update(struct visiwm_server *server) {
	if (!server->output_mgr) {
		return;
	}
	struct wlr_output_configuration_v1 *config =
		wlr_output_configuration_v1_create();
	if (!config) {
		return;
	}
	struct visiwm_output *o;
	wl_list_for_each(o, &server->outputs, link) {
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(config, o->wlr_output);
		if (!head) {
			continue;
		}
		struct wlr_output_layout_output *lo =
			wlr_output_layout_get(server->output_layout, o->wlr_output);
		head->state.enabled = lo != NULL;
		if (lo) {
			head->state.x = lo->x;
			head->state.y = lo->y;
		}
	}
	wlr_output_manager_v1_set_configuration(server->output_mgr, config);
}

/* Test, or apply, a whole configuration from an output-management client.
 * Every monitor is tested first, so a bad request changes nothing. Applying
 * then commits each in turn: a monitor that refuses then is reported as a
 * failure, and the ones before it keep their new state. */
static bool output_config_run(struct visiwm_server *server,
		struct wlr_output_configuration_v1 *config, bool apply) {
	struct wlr_output_configuration_head_v1 *head;
	bool ok = true;
	wl_list_for_each(head, &config->heads, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_head_v1_state_apply(&head->state, &state);
		ok = ok && wlr_output_test_state(head->state.output, &state);
		wlr_output_state_finish(&state);
	}
	if (!ok || !apply) {
		return ok;
	}
	wl_list_for_each(head, &config->heads, link) {
		struct wlr_output *wo = head->state.output;
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_head_v1_state_apply(&head->state, &state);
		bool done = wlr_output_commit_state(wo, &state);
		wlr_output_state_finish(&state);
		if (!done) {
			ok = false;
			continue;
		}
		struct visiwm_output *o = wo->data;
		if (!o) {
			continue;
		}
		if (head->state.enabled) {
			output_place(o, true, head->state.x, head->state.y);
		} else {
			/* Its scene output goes with its place in the layout;
			 * its panels close, as when it is unplugged. */
			layers_output_gone(server, wo);
			foreign_output_gone(server, wo);
			wlr_output_layout_remove(server->output_layout, wo);
		}
	}
	update_frame_scales(server);
	return ok;
}

static void output_mgr_apply(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, output_mgr_apply);
	struct wlr_output_configuration_v1 *config = data;
	if (output_config_run(server, config, true)) {
		wlr_output_configuration_v1_send_succeeded(config);
	} else {
		wlr_output_configuration_v1_send_failed(config);
	}
	wlr_output_configuration_v1_destroy(config);
	output_manager_update(server);
}

static void output_mgr_test(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, output_mgr_test);
	struct wlr_output_configuration_v1 *config = data;
	if (output_config_run(server, config, false)) {
		wlr_output_configuration_v1_send_succeeded(config);
	} else {
		wlr_output_configuration_v1_send_failed(config);
	}
	wlr_output_configuration_v1_destroy(config);
}

static void set_gamma(struct wl_listener *listener, void *data) {
	struct visiwm_server *server =
		wl_container_of(listener, server, set_gamma);
	const struct wlr_gamma_control_manager_v1_set_gamma_event *event = data;
	struct visiwm_output *o = event->output->data;
	if (o) {
		o->gamma_changed = true;
		wlr_output_schedule_frame(event->output);
	}
}

static void output_power_set_mode(struct wl_listener *listener, void *data) {
	const struct wlr_output_power_v1_set_mode_event *event = data;
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state,
		event->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
	wlr_output_commit_state(event->output, &state);
	wlr_output_state_finish(&state);
}

void outputs_finish(struct visiwm_server *server) {
	trial_free(server);
	wl_list_remove(&server->set_gamma.link);
	wl_list_remove(&server->output_mgr_apply.link);
	wl_list_remove(&server->output_mgr_test.link);
	wl_list_remove(&server->output_power_set_mode.link);
}

/* The globals for screenshots, screen sharing, night light, monitor
 * set-up and monitor power. */
void outputs_init(struct visiwm_server *server) {
	struct wl_display *d = server->wl_display;
	wlr_xdg_output_manager_v1_create(d, server->output_layout);
	wlr_screencopy_manager_v1_create(d);
	wlr_export_dmabuf_manager_v1_create(d);

	server->gamma_mgr = wlr_gamma_control_manager_v1_create(d);
	server->set_gamma.notify = set_gamma;
	wl_signal_add(&server->gamma_mgr->events.set_gamma, &server->set_gamma);

	server->output_mgr = wlr_output_manager_v1_create(d);
	server->output_mgr_apply.notify = output_mgr_apply;
	wl_signal_add(&server->output_mgr->events.apply, &server->output_mgr_apply);
	server->output_mgr_test.notify = output_mgr_test;
	wl_signal_add(&server->output_mgr->events.test, &server->output_mgr_test);

	server->output_power_mgr = wlr_output_power_manager_v1_create(d);
	server->output_power_set_mode.notify = output_power_set_mode;
	wl_signal_add(&server->output_power_mgr->events.set_mode,
		&server->output_power_set_mode);
}

/* The largest scale of any output, so frames stay sharp on all of them. */
double frame_scale(struct visiwm_server *server) {
	double scale = 1;
	struct visiwm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output->scale > scale) {
			scale = output->wlr_output->scale;
		}
	}
	return scale;
}

static void update_frame_scales(struct visiwm_server *server) {
	double scale = frame_scale(server);
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		frame_set_scale(view->frame, scale);
	}
}
