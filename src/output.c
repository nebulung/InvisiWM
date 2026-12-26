// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * TrinityWM. Monitors: drawing frames, and windows when the layout changes.
 *
 * Split from trinitywm.c, which was adapted from tinywl (wlroots 0.17.1).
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
#include "server.h"

static void update_frame_scales(struct trinitywm_server *server);

static void output_frame(struct wl_listener *listener, void *data) {
	/* This function is called every time an output is ready to display a frame,
	 * generally at the output's refresh rate (e.g. 60Hz). */
	struct trinitywm_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene *scene = output->server->scene;

	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		scene, output->wlr_output);

	/* Render the scene if needed and commit the output */
	wlr_scene_output_commit(scene_output, NULL);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	/* This function is called when the backend requests a new state for
	 * the output. For example, Wayland and X11 backends request a new mode
	 * when the output window is resized. */
	struct trinitywm_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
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
void views_refit(struct trinitywm_server *server) {
	struct wlr_output_layout *layout = server->output_layout;
	if (wl_list_empty(&layout->outputs)) {
		return;
	}
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		struct frame *f = view->frame;
		if (!view->mapped || f->view != view) {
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
}

/* Run MonitorHook in the background, with the monitors in
 * TRINITYWM_MONITORS: "NAME WxH+X+Y" for each, a line each. */
int monitor_hook_run(void *data) {
	struct trinitywm_server *server = data;
	const char *hook = server->settings.monitor_hook;
	if (!hook) {
		return 0;
	}
	char list[2048] = "";
	size_t n = 0;
	struct trinitywm_output *o;
	wl_list_for_each_reverse(o, &server->outputs, link) {
		struct wlr_box b = output_box(server, o->wlr_output);
		int k = snprintf(list + n, sizeof(list) - n, "%s%s %dx%d+%d+%d",
			n ? "\n" : "", o->wlr_output->name, b.width, b.height, b.x, b.y);
		if (k < 0 || (size_t)k >= sizeof(list) - n) {
			break;
		}
		n += (size_t)k;
	}
	setenv("TRINITYWM_MONITORS", list, 1);
	spawn(hook);
	unsetenv("TRINITYWM_MONITORS");
	return 0;
}

void layout_change(struct wl_listener *listener, void *data) {
	struct trinitywm_server *server =
		wl_container_of(listener, server, layout_change);
	layers_arrange(server);
	views_refit(server);
	if (server->monitor_hook_timer) {
		wl_event_source_timer_update(server->monitor_hook_timer, 200);
	}
}

static void output_destroy(struct wl_listener *listener, void *data) {
	struct trinitywm_output *output = wl_container_of(listener, output, destroy);
	layers_output_gone(output->server, output->wlr_output);
	foreign_output_gone(output->server, output->wlr_output);

	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	struct trinitywm_server *server = output->server;
	free(output);
	update_frame_scales(server);
}

void server_new_output(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new output (aka a display or
	 * monitor) becomes available. */
	struct trinitywm_server *server =
		wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	/* Configures the output created by the backend to use our allocator
	 * and our renderer. Must be done once, before commiting the output */
	wlr_output_init_render(wlr_output, server->allocator, server->renderer);

	/* The output may be disabled, switch it on. */
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);

	/* Some backends don't have modes. DRM+KMS does, and we need to set a mode
	 * before we can use the output. The mode is a tuple of (width, height,
	 * refresh rate), and each monitor supports only a specific set of modes. We
	 * just pick the monitor's preferred mode, a more sophisticated compositor
	 * would let the user configure it. */
	struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
	if (mode != NULL) {
		wlr_output_state_set_mode(&state, mode);
	}

	/* Atomically applies the new output state. */
	wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);

	/* Allocates and configures our state for this output */
	struct trinitywm_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;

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
	 * from left-to-right in the order they appear. A more sophisticated
	 * compositor would let the user configure the arrangement of outputs in the
	 * layout.
	 *
	 * The output layout utility automatically adds a wl_output global to the
	 * display, which Wayland clients can see to find out information about the
	 * output (such as DPI, scale factor, manufacturer, etc).
	 */
	struct wlr_output_layout_output *l_output = wlr_output_layout_add_auto(server->output_layout,
		wlr_output);
	struct wlr_scene_output *scene_output = wlr_scene_output_create(server->scene, wlr_output);
	wlr_scene_output_layout_add_output(server->scene_layout, l_output, scene_output);
	update_frame_scales(server);
}

/* The largest scale of any output, so frames stay sharp on all of them. */
double frame_scale(struct trinitywm_server *server) {
	double scale = 1;
	struct trinitywm_output *output;
	wl_list_for_each(output, &server->outputs, link) {
		if (output->wlr_output->scale > scale) {
			scale = output->wlr_output->scale;
		}
	}
	return scale;
}

static void update_frame_scales(struct trinitywm_server *server) {
	double scale = frame_scale(server);
	struct view *view;
	wl_list_for_each(view, &server->views, link) {
		frame_set_scale(view->frame, scale);
	}
}
