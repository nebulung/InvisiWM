// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "screenshot.h"

#include <cairo.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/util/transform.h>
#include "blur.h"
#include "decode.h"
#include "outline.h"
#include "popup.h"
#include "server.h"

/* The widest or tallest picture, over every monitor. */
#define MAX_SIDE 32767

/* One being written by visiwm-shot. */
struct shot_job {
	struct wl_list link;
	struct visiwm_server *server;
	int reply;                 /* what it says, until it closes it */
	int png;                   /* where it puts the PNG to copy, or -1 */
	struct wl_event_source *source;
	char text[4400];
	size_t len;
};

struct screenshot {
	struct outline *outline;   /* round what would be taken */
	struct popup *popup;       /* what to do, then the size */
	bool picking, pressed, dragged;
	int what;                  /* where the picture goes */
	double x, y;               /* where the button went down */
	struct wlr_box box;        /* empty: nothing under the pointer */
	struct wlr_output *output; /* what the popup was drawn on, and for */
	char text[64];
	struct wl_list jobs;
};

void screenshot_init(struct visiwm_server *server) {
	struct screenshot *s = calloc(1, sizeof(*s));
	s->outline = outline_create(server->overlay_tree);
	s->popup = popup_create(server->overlay_tree);
	wl_list_init(&s->jobs);
	server->screenshot = s;
}

static void job_free(struct shot_job *job) {
	wl_event_source_remove(job->source);
	wl_list_remove(&job->link);
	close(job->reply);
	if (job->png >= 0) {
		close(job->png);
	}
	free(job);
}

void screenshot_finish(struct visiwm_server *server) {
	struct screenshot *s = server->screenshot;
	struct shot_job *job, *tmp;
	wl_list_for_each_safe(job, tmp, &s->jobs, link) {
		job_free(job); /* the program still finishes the file */
	}
	popup_destroy(s->popup);
	outline_destroy(s->outline);
	free(s);
	server->screenshot = NULL;
}

/* ---- The program -------------------------------------------------------- */

/* Run visiwm-shot detached, as spawn does, with these as its files 0, 1 and
 * 3 (-1: none). They are all above 3. */
static bool run_helper(char *const argv[], int in, int out, int extra) {
	char buf[4200];
	const char *path = helper_program("visiwm-shot", "VISIWM_SHOT",
		VISIWM_INSTALLED_SHOT, buf, sizeof(buf));
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log_errno(WLR_ERROR, "fork failed");
		return false;
	}
	if (pid == 0) {
		setsid();
		sigset_t set;
		sigemptyset(&set);
		sigprocmask(SIG_SETMASK, &set, NULL);
		if (fork() == 0) {
			if (dup2(in, 0) >= 0 && dup2(out, 1) >= 0 &&
					(extra < 0 || dup2(extra, 3) >= 0)) {
				execv(path, argv);
			}
			_exit(127);
		}
		_exit(0);
	}
	waitpid(pid, NULL, 0);
	return true;
}

/* fd, or a copy of it above the numbers the program's files get. */
static int above(int fd) {
	if (fd < 0 || fd > 3) {
		return fd;
	}
	int up = fcntl(fd, F_DUPFD_CLOEXEC, 4);
	close(fd);
	return up;
}

/* ---- The clipboard ------------------------------------------------------ */

struct png_source {
	struct wlr_data_source base;
	int png;
};

/* An app pastes: visiwm-shot writes to it, as it may read slowly or go. */
static void source_send(struct wlr_data_source *base, const char *mime,
		int32_t fd) {
	struct png_source *source = wl_container_of(base, source, base);
	fd = above(fd);
	if (fd >= 0) {
		char *argv[] = {"visiwm-shot", "send", NULL};
		run_helper(argv, source->png, fd, -1);
		close(fd);
	}
}

static void source_destroy(struct wlr_data_source *base) {
	struct png_source *source = wl_container_of(base, source, base);
	close(source->png);
	free(source);
}

static const struct wlr_data_source_impl source_impl = {
	.send = source_send,
	.destroy = source_destroy,
};

/* png on the clipboard, which closes it in time. */
static void copy_png(struct visiwm_server *server, int png) {
	struct png_source *source = calloc(1, sizeof(*source));
	wlr_data_source_init(&source->base, &source_impl);
	source->png = png;
	char **mime = wl_array_add(&source->base.mime_types, sizeof(*mime));
	*mime = strdup("image/png");
	wlr_seat_set_selection(server->seat, &source->base,
		wl_display_next_serial(server->wl_display));
}

/* ---- Writing it --------------------------------------------------------- */

/* A line of the program's answer: "copied", "saved PATH" or "error WHY". */
static void job_line(struct shot_job *job, const char *line) {
	if (strcmp(line, "copied") == 0 && job->png >= 0) {
		copy_png(job->server, job->png);
		job->png = -1;
		wlr_log(WLR_INFO, "Screenshot copied");
	} else if (strncmp(line, "saved ", 6) == 0) {
		wlr_log(WLR_INFO, "Screenshot saved: %s", line + 6);
	} else if (line[0]) {
		wlr_log(WLR_ERROR, "Screenshot: %s", line);
	}
}

static int job_readable(int fd, uint32_t mask, void *data) {
	struct shot_job *job = data;
	ssize_t n = read(fd, job->text + job->len,
		sizeof(job->text) - 1 - job->len);
	if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
		return 0;
	}
	if (n > 0) {
		job->len += (size_t)n;
		return 0; /* full, the next read is 0 */
	}
	job->text[job->len] = '\0';
	if (!job->len) {
		wlr_log(WLR_ERROR, "Screenshot: visiwm-shot can't be run, or "
			"crashed");
	}
	for (char *line = job->text; line;) {
		char *end = strchr(line, '\n');
		if (end) {
			*end = '\0';
		}
		job_line(job, line);
		line = end ? end + 1 : NULL;
	}
	job_free(job);
	return 0;
}

/* Hand the picture to visiwm-shot. pixels: a memfd of w by h of them. */
static void write_shot(struct visiwm_server *server, int pixels, int w, int h,
		int what) {
	bool save = what & ACTION_SHOT_SAVE, copy = what & ACTION_SHOT_COPY;
	if (!save && !copy) {
		save = server->settings.shot_save;
		copy = server->settings.shot_copy;
	}
	int reply[2] = {-1, -1}, png = -1;
	if (pipe(reply) == 0) {
		fcntl(reply[0], F_SETFD, FD_CLOEXEC);
		reply[1] = above(reply[1]);
		fcntl(reply[1], F_SETFD, FD_CLOEXEC);
	}
	if (copy) {
		png = above(helper_memory("visiwm-screenshot"));
	}
	char width[16], height[16];
	snprintf(width, sizeof(width), "%d", w);
	snprintf(height, sizeof(height), "%d", h);
	const char *folder = server->settings.shot_folder;
	char *argv[] = {"visiwm-shot", "write", width, height,
		save && copy ? "both" : save ? "save" : "copy",
		(char *)(folder ? folder : ""), NULL};
	if (reply[0] < 0 || reply[1] < 0 || (copy && png < 0) ||
			fcntl(reply[0], F_SETFL, O_NONBLOCK) != 0 ||
			!run_helper(argv, pixels, reply[1], png)) {
		wlr_log_errno(WLR_ERROR, "Can't run visiwm-shot");
		int fds[] = {reply[0], reply[1], png};
		for (int i = 0; i < 3; i++) {
			if (fds[i] >= 0) {
				close(fds[i]);
			}
		}
		return;
	}
	close(reply[1]);
	struct shot_job *job = calloc(1, sizeof(*job));
	job->server = server;
	job->reply = reply[0];
	job->png = png;
	wl_list_insert(&server->screenshot->jobs, &job->link);
	job->source = wl_event_loop_add_fd(
		wl_display_get_event_loop(server->wl_display), job->reply,
		WL_EVENT_READABLE, job_readable, job);
}

/* ---- Taking it ---------------------------------------------------------- */

/* What buffer shows, as it is in memory. */
static cairo_surface_t *read_buffer(struct wlr_renderer *renderer,
		struct wlr_buffer *buffer) {
	struct wlr_texture *t = wlr_texture_from_buffer(renderer, buffer);
	if (!t) {
		return NULL;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24,
		buffer->width, buffer->height);
	bool ok = false;
	if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
		struct wlr_texture_read_pixels_options o = {
			.data = cairo_image_surface_get_data(s),
			.format = DRM_FORMAT_XRGB8888,
			.stride = (uint32_t)cairo_image_surface_get_stride(s),
		};
		ok = wlr_texture_read_pixels(t, &o);
		if (!ok) {
			/* GLES2 without BGRA: red and blue the other way round. */
			o.format = DRM_FORMAT_XBGR8888;
			ok = wlr_texture_read_pixels(t, &o);
			uint32_t *p = o.data;
			size_t n = ok ? (size_t)o.stride / 4 * (size_t)buffer->height : 0;
			for (size_t i = 0; i < n; i++) {
				p[i] = (p[i] & 0xff00) | (p[i] & 0xff) << 16 |
					(p[i] >> 16 & 0xff);
			}
		}
		cairo_surface_mark_dirty(s);
	}
	wlr_texture_destroy(t);
	if (!ok) {
		cairo_surface_destroy(s);
		return NULL;
	}
	return s;
}

/* s, from a monitor turned by transform, the way up it is seen. */
static cairo_surface_t *upright(cairo_surface_t *s,
		enum wl_output_transform transform) {
	if (transform == WL_OUTPUT_TRANSFORM_NORMAL) {
		return s;
	}
	int bw = cairo_image_surface_get_width(s);
	int bh = cairo_image_surface_get_height(s);
	int w = bw, h = bh;
	wlr_output_transform_coords(transform, &w, &h);
	cairo_surface_t *up = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	if (cairo_surface_status(up) == CAIRO_STATUS_SUCCESS) {
		/* Where three pixels come from says where the rest do. */
		struct wlr_box at[3] = {{0, 0, 1, 1}, {1, 0, 1, 1}, {0, 1, 1, 1}};
		for (int i = 0; i < 3; i++) {
			wlr_box_transform(&at[i], &at[i],
				wlr_output_transform_invert(transform), w, h);
		}
		int stride = cairo_image_surface_get_stride(s) / 4;
		int up_stride = cairo_image_surface_get_stride(up) / 4;
		const uint32_t *from = (void *)cairo_image_surface_get_data(s);
		uint32_t *to = (void *)cairo_image_surface_get_data(up);
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				int bx = at[0].x + x * (at[1].x - at[0].x) +
					y * (at[2].x - at[0].x);
				int by = at[0].y + x * (at[1].y - at[0].y) +
					y * (at[2].y - at[0].y);
				to[y * up_stride + x] = from[by * stride + bx];
			}
		}
		cairo_surface_mark_dirty(up);
	}
	cairo_surface_destroy(s);
	return up;
}

/* What output shows now, but for the pointer. It is drawn into buffers of
 * its own, so the monitor's next frame isn't touched. */
static cairo_surface_t *read_output(struct visiwm_output *output) {
	struct visiwm_server *server = output->server;
	struct wlr_output *wo = output->wlr_output;
	struct wlr_scene_output *so =
		wlr_scene_get_scene_output(server->scene, wo);
	if (!so || !wo->enabled || !wo->swapchain) {
		return NULL;
	}
	blur_update(server, output);
	struct wlr_swapchain *swapchain = wlr_swapchain_create(server->allocator,
		wo->width, wo->height, &wo->swapchain->format);
	if (!swapchain) {
		return NULL;
	}
	/* A pointer drawn into the frame, where the hardware can't, stays out.
	 * The lock keeps an app's own buffer from being shown as the frame. */
	size_t n = (size_t)wl_list_length(&wo->cursors), i = 0;
	bool *was = calloc(n ? n : 1, sizeof(*was));
	struct wlr_output_cursor *cursor;
	wl_list_for_each(cursor, &wo->cursors, link) {
		was[i++] = cursor->enabled;
		cursor->enabled = false;
	}
	wlr_output_lock_attach_render(wo, true);
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	struct wlr_scene_output_state_options options = {.swapchain = swapchain};
	cairo_surface_t *s = NULL;
	if (wlr_scene_output_build_state(so, &state, &options) &&
			(state.committed & WLR_OUTPUT_STATE_BUFFER)) {
		s = read_buffer(server->renderer, state.buffer);
	}
	wlr_output_state_finish(&state);
	wlr_output_lock_attach_render(wo, false);
	i = 0;
	wl_list_for_each(cursor, &wo->cursors, link) {
		cursor->enabled = was[i++];
	}
	free(was);
	wlr_swapchain_destroy(swapchain);
	return s ? upright(s, wo->transform) : NULL;
}

/* Take what is in box, in layout coordinates, at the sharpest scale of the
 * monitors it is on. */
static void take_box(struct visiwm_server *server, struct wlr_box box,
		int what) {
	struct wlr_box all;
	wlr_output_layout_get_box(server->output_layout, NULL, &all);
	if (!wlr_box_intersection(&box, &box, &all)) {
		wlr_log(WLR_ERROR, "Screenshot: that is on no monitor");
		return;
	}
	double scale = 0;
	struct visiwm_output *o;
	struct wlr_box b, part;
	wl_list_for_each(o, &server->outputs, link) {
		wlr_output_layout_get_box(server->output_layout, o->wlr_output, &b);
		if (wlr_box_intersection(&part, &box, &b)) {
			scale = fmax(scale, o->wlr_output->scale);
		}
	}
	int w = (int)round(box.width * scale), h = (int)round(box.height * scale);
	if (w < 1 || h < 1 || w > MAX_SIDE || h > MAX_SIDE) {
		wlr_log(WLR_ERROR, "Screenshot: can't take one of %dx%d", w, h);
		return;
	}
	/* Drawn straight into the memory visiwm-shot reads. */
	size_t len = (size_t)w * (size_t)h * 4;
	int pixels = above(helper_memory("visiwm-pixels"));
	void *map = MAP_FAILED;
	if (pixels >= 0 && ftruncate(pixels, (off_t)len) == 0) {
		map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, pixels, 0);
	}
	if (map == MAP_FAILED) {
		wlr_log_errno(WLR_ERROR, "Screenshot: no memory for it");
		if (pixels >= 0) {
			close(pixels);
		}
		return;
	}
	cairo_surface_t *to = cairo_image_surface_create_for_data(map,
		CAIRO_FORMAT_RGB24, w, h, w * 4);
	cairo_t *cr = cairo_create(to);
	bool any = false;
	wl_list_for_each(o, &server->outputs, link) {
		wlr_output_layout_get_box(server->output_layout, o->wlr_output, &b);
		if (!wlr_box_intersection(&part, &box, &b)) {
			continue;
		}
		cairo_surface_t *s = read_output(o);
		if (!s) {
			wlr_log(WLR_ERROR, "Screenshot: can't read %s",
				o->wlr_output->name);
			continue;
		}
		any = true;
		double ratio = scale / o->wlr_output->scale;
		cairo_save(cr);
		cairo_rectangle(cr, round((b.x - box.x) * scale),
			round((b.y - box.y) * scale), round(b.width * scale),
			round(b.height * scale));
		cairo_clip(cr);
		cairo_translate(cr, round((b.x - box.x) * scale),
			round((b.y - box.y) * scale));
		cairo_scale(cr, ratio, ratio);
		cairo_set_source_surface(cr, s, 0, 0);
		if (ratio == 1) {
			cairo_pattern_set_filter(cairo_get_source(cr),
				CAIRO_FILTER_NEAREST);
		}
		cairo_paint(cr);
		cairo_restore(cr);
		cairo_surface_destroy(s);
	}
	bool ok = any && cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	cairo_destroy(cr);
	cairo_surface_finish(to);
	cairo_surface_destroy(to);
	munmap(map, len);
	if (ok) {
		write_shot(server, pixels, w, h, what);
	}
	close(pixels);
}

static struct wlr_box window_box(struct view *view) {
	struct place_box b = frame_place_box(view);
	return (struct wlr_box){ b.x, b.y, b.width, b.height };
}

/* ---- Picking an area ---------------------------------------------------- */

static void pick_update(struct visiwm_server *server) {
	struct screenshot *s = server->screenshot;
	double x = server->cursor->x, y = server->cursor->y;
	if (s->pressed && !s->dragged) {
		double t = server->settings.drag_threshold;
		double dx = x - s->x, dy = y - s->y;
		s->dragged = (dx != 0 || dy != 0) && dx * dx + dy * dy >= t * t;
	}
	char text[64];
	if (s->dragged) {
		int x0 = (int)floor(fmin(x, s->x)), y0 = (int)floor(fmin(y, s->y));
		s->box = (struct wlr_box){ x0, y0,
			(int)ceil(fmax(x, s->x)) - x0, (int)ceil(fmax(y, s->y)) - y0 };
		snprintf(text, sizeof(text), "%d × %d", s->box.width, s->box.height);
	} else {
		/* Not dragged, a click takes the window there. */
		double sx, sy;
		struct wlr_surface *surface;
		struct view *view = view_at(server, x, y, NULL, &surface, &sx, &sy);
		s->box = view ? window_box(view) : (struct wlr_box){0};
		snprintf(text, sizeof(text),
			"Drag over an area, or click a window. Esc cancels.");
	}
	double scale = frame_scale(server);
	outline_show(s->outline, server->theme, s->box, scale);
	/* At the top of the monitor with the pointer. */
	struct wlr_output *output = wlr_output_layout_output_at(
		server->output_layout, x, y);
	if (output && (output != s->output || strcmp(text, s->text) != 0)) {
		s->output = output;
		snprintf(s->text, sizeof(s->text), "%s", text);
		struct wlr_box area = output_box(server, output);
		area.height /= 6;
		struct popup_content c = { .title = text, .selected = -1,
			.current = -1 };
		popup_show_centered(s->popup, server->theme, &c, scale, area);
	}
	wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "crosshair");
	wlr_seat_pointer_clear_focus(server->seat);
}

static void pick_start(struct visiwm_server *server, int what) {
	struct screenshot *s = server->screenshot;
	if (server->cursor_mode != TINYWL_CURSOR_PASSTHROUGH) {
		return; /* a window is being moved */
	}
	menu_close(server);
	dialog_close(server);
	overview_close(server);
	popup_hide(server->workspace_popup);
	s->picking = true;
	s->pressed = s->dragged = false;
	s->what = what;
	s->output = NULL;
	pick_update(server);
}

bool screenshot_picking(struct visiwm_server *server) {
	return server->screenshot && server->screenshot->picking;
}

const char *screenshot_text(struct visiwm_server *server) {
	return popup_text(server->screenshot->popup);
}

void screenshot_cancel(struct visiwm_server *server) {
	struct screenshot *s = server->screenshot;
	if (!screenshot_picking(server)) {
		return;
	}
	s->picking = false;
	outline_hide(s->outline);
	popup_hide(s->popup);
	if (!session_locked(server)) {
		pointer_refresh(server);
	}
}

bool screenshot_key(struct visiwm_server *server, xkb_keysym_t sym) {
	if (!screenshot_picking(server)) {
		return false;
	}
	if (sym == XKB_KEY_Escape) {
		screenshot_cancel(server);
	}
	return true;
}

bool screenshot_motion(struct visiwm_server *server) {
	if (!screenshot_picking(server)) {
		return false;
	}
	pick_update(server);
	return true;
}

bool screenshot_button(struct visiwm_server *server,
		const struct wlr_pointer_button_event *event) {
	struct screenshot *s = server->screenshot;
	if (!screenshot_picking(server)) {
		return false;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		if (event->button != BTN_LEFT) {
			/* Its release goes nowhere, as a menu's does. */
			server->menu_swallow_button = event->button;
			screenshot_cancel(server);
		} else {
			s->pressed = true;
			s->x = server->cursor->x;
			s->y = server->cursor->y;
		}
		return true;
	}
	if (event->button != BTN_LEFT || !s->pressed) {
		return false; /* pressed before this began */
	}
	pick_update(server);
	struct wlr_box box = s->box;
	int what = s->what;
	if (box.width < 1 || box.height < 1) {
		s->pressed = s->dragged = false; /* the desktop: go on */
		pick_update(server);
		return true;
	}
	screenshot_cancel(server);
	take_box(server, box, what);
	return true;
}

/* ---- The action --------------------------------------------------------- */

void screenshot_take(struct visiwm_server *server, int what,
		struct view *view) {
	if (session_locked(server)) {
		wlr_log(WLR_ERROR, "Screenshot: not while the session is locked");
		return;
	}
	screenshot_cancel(server);
	struct wlr_box box = {0};
	switch (what & ACTION_SHOT_TARGET) {
	case ACTION_SHOT_AREA:
		pick_start(server, what);
		return;
	case ACTION_SHOT_WINDOW:
		if (!view || !view->mapped || !frame_on_screen(server, view->frame)) {
			wlr_log(WLR_ERROR, "Screenshot: no window to take");
			return;
		}
		box = window_box(view);
		break;
	case ACTION_SHOT_SCREEN:
		box = active_output_box(server);
		break;
	default:
		wlr_output_layout_get_box(server->output_layout, NULL, &box);
		break;
	}
	take_box(server, box, what);
}
