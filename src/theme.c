// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "theme.h"
#include "png.h"
#include "wallpaper.h"

/* ---- The plain built-in theme ----------------------------------------- */

/* The built-in pictures are drawn at double size, like the themes'. */
#define BUILTIN_SCALE 2

static cairo_surface_t *new_canvas(int width, int height, cairo_t **cr) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		width * BUILTIN_SCALE, height * BUILTIN_SCALE);
	*cr = cairo_create(s);
	cairo_scale(*cr, BUILTIN_SCALE, BUILTIN_SCALE);
	return s;
}

/* A plain frame: a titlebar band, thin sides and a dark outline. It is drawn
 * just big enough for its corners and cut with Slice = Border. */
static cairo_surface_t *draw_builtin_frame(const struct theme *t, bool focused) {
	const struct theme_box *b = &t->border;
	int w = b->left + 8 + b->right, h = b->top + 8 + b->bottom;
	cairo_t *cr;
	cairo_surface_t *s = new_canvas(w, h, &cr);
	if (focused) {
		cairo_set_source_rgb(cr, 0.23, 0.29, 0.39);
	} else {
		cairo_set_source_rgb(cr, 0.19, 0.20, 0.22);
	}
	cairo_paint(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, focused ? 0.10 : 0.04);
	cairo_rectangle(cr, 1, 1, w - 2, b->top / 2.0);
	cairo_fill(cr);
	cairo_set_line_width(cr, 1);
	cairo_set_source_rgb(cr, 0.05, 0.05, 0.06);
	cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
	cairo_rectangle(cr, b->left - 0.5, b->top - 0.5, 9, 9);
	cairo_stroke(cr);
	cairo_destroy(cr);
	return s;
}

const char *theme_button_name(enum theme_button_kind kind) {
	static const char *const names[THEME_BUTTON_KINDS] = {
		"Close", "Maximize", "Minimize", "Shade", "Menu", "Sticky", "Above",
	};
	return names[kind];
}

/* A plain drawn button: a sign for what it does, on a disc when the
 * pointer is over it, red for Close. */
static cairo_surface_t *theme_draw_plain_button(enum theme_button_kind kind,
		int width, int height, enum theme_button_state state) {
	cairo_t *cr;
	cairo_surface_t *s = new_canvas(width, height, &cr);
	bool toggled = state >= THEME_BUTTON_TOGGLED;
	int look = state % THEME_BUTTON_TOGGLED;
	bool unfocused = look >= THEME_BUTTON_UNFOCUSED;
	int press = look % THEME_BUTTON_UNFOCUSED; /* 0 normal, 1 hover, 2 pressed */
	double gray = unfocused ? 0.5 : 0.85;
	double w = width, h = height, m = fmin(w, h) * 0.3;
	if (press) {
		double k = press == THEME_BUTTON_PRESSED ? 0.6 : 1.0;
		if (kind == THEME_BUTTON_CLOSE) {
			cairo_set_source_rgb(cr, 0.75 * k, 0.22 * k, 0.17 * k);
		} else {
			cairo_set_source_rgb(cr, 0.45 * k, 0.45 * k, 0.48 * k);
		}
		cairo_arc(cr, w / 2, h / 2, fmin(w, h) / 2, 0, 2 * 3.14159265358979);
		cairo_fill(cr);
		gray = 1;
	}
	cairo_set_source_rgb(cr, gray, gray, gray);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	switch (kind) {
	case THEME_BUTTON_CLOSE:
		cairo_move_to(cr, m, m);
		cairo_line_to(cr, w - m, h - m);
		cairo_move_to(cr, w - m, m);
		cairo_line_to(cr, m, h - m);
		break;
	case THEME_BUTTON_MAXIMIZE:
		if (toggled) {
			/* Restore: two overlapping boxes. */
			double d = fmin(w, h) * 0.12;
			cairo_rectangle(cr, m + d, m - d, w - 2 * m - d, h - 2 * m - d);
			cairo_rectangle(cr, m - d, m + d, w - 2 * m - d, h - 2 * m - d);
		} else {
			cairo_rectangle(cr, m, m, w - 2 * m, h - 2 * m);
		}
		break;
	case THEME_BUTTON_MINIMIZE:
		cairo_move_to(cr, m, h - m);
		cairo_line_to(cr, w - m, h - m);
		break;
	case THEME_BUTTON_SHADE:
		/* A bar, with a triangle pointing up (or down to unshade). */
		cairo_move_to(cr, m, m);
		cairo_line_to(cr, w - m, m);
		cairo_stroke(cr);
		cairo_move_to(cr, m, toggled ? h / 2 : h - m);
		cairo_line_to(cr, w - m, toggled ? h / 2 : h - m);
		cairo_line_to(cr, w / 2, toggled ? h - m : h / 2);
		cairo_close_path(cr);
		break;
	case THEME_BUTTON_MENU:
		for (int i = 0; i < 3; i++) {
			double y = m + i * (h - 2 * m) / 2;
			cairo_move_to(cr, m, y);
			cairo_line_to(cr, w - m, y);
		}
		break;
	case THEME_BUTTON_STICKY:
		cairo_arc(cr, w / 2, h / 2, fmin(w, h) * 0.2, 0, 2 * 3.14159265358979);
		if (toggled) {
			cairo_fill_preserve(cr);
		}
		break;
	case THEME_BUTTON_ABOVE:
		cairo_move_to(cr, m, h / 2 + m / 2);
		cairo_line_to(cr, w / 2, m);
		cairo_line_to(cr, w - m, h / 2 + m / 2);
		if (toggled) {
			cairo_move_to(cr, m, h - m);
			cairo_line_to(cr, w - m, h - m);
		}
		break;
	case THEME_BUTTON_KINDS:
		break;
	}
	cairo_stroke(cr);
	cairo_destroy(cr);
	return s;
}

/* Give every state of a button the plain drawn look. */
static void draw_plain_buttons(struct theme_button *b,
		enum theme_button_kind kind) {
	for (int i = 0; i < THEME_BUTTON_STATES; i++) {
		if (!b->image[i]) {
			b->image[i] = theme_draw_plain_button(kind, b->width, b->height,
				i);
		}
	}
}

static void set_builtin_menu(struct theme *t);
static void set_builtin_dialog(struct theme *t);

static void set_builtin_layout(struct theme *t) {
	t->image_scale = BUILTIN_SCALE;
	t->border = (struct theme_box){4, 26, 4, 4};
	t->min_width = 100;
	t->min_height = 40;
	t->click_through = 0;
	t->opacity[0] = t->opacity[1] = 100;
	t->titlebar.left = 4;
	t->titlebar.right = 4;
	t->titlebar.top = 4;
	t->titlebar.height = 22;
	t->titlebar.fit_title = false;
	t->title.left = 10;
	t->title.right = 70;
	t->title.middle = 15;
	t->title.align = THEME_ALIGN_LEFT;
	t->title.focused = (struct theme_color){0.93, 0.93, 0.93, 1};
	t->title.unfocused = (struct theme_color){0.60, 0.60, 0.60, 1};
	t->title.attention = t->title.focused;
	/* Close, Maximize and Minimize, from the right. */
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		t->buttons[i] = (struct theme_button){0};
	}
	static const enum theme_button_kind shown[] = {THEME_BUTTON_CLOSE,
		THEME_BUTTON_MAXIMIZE, THEME_BUTTON_MINIMIZE};
	for (int i = 0; i < 3; i++) {
		struct theme_button *b = &t->buttons[shown[i]];
		b->shown = true;
		b->from_right = true;
		b->x = 7 + 20 * i;
		b->y = 7;
		b->width = b->height = 16;
	}
	t->resize.sides = (struct theme_box){0, 0, 0, 0};
	t->resize.outside = (struct theme_box){0, 0, 0, 0};
	t->resize.inside = (struct theme_box){4, 4, 4, 4};
	t->resize.corner = 16;
	t->terminal.pad_x = t->terminal.pad_y = -1;
	t->popup.padding = (struct theme_box){10, 6, 10, 6};
	t->popup.text = (struct theme_color){0.93, 0.93, 0.93, 1};
	t->popup.look.background = (struct theme_color){0.12, 0.12, 0.12, 0.92};
	t->popup.look.border_color = (struct theme_color){0.5, 0.5, 0.5, 1};
	t->popup.look.border_width = 1;
	t->popup.spacing = 6;
	t->popup.item_padding = (struct theme_box){6, 3, 6, 3};
	t->popup.item.text = t->popup.text;
	t->popup.selected.look.background =
		(struct theme_color){0.29, 0.42, 0.62, 1};
	t->popup.selected.text = (struct theme_color){1, 1, 1, 1};
	t->popup.icon_size = 24;
	t->popup.cell_width = 24;
	t->popup.cell_height = 16;
	t->popup.cell_gap = 4;
	t->popup.cell.background = (struct theme_color){0.25, 0.25, 0.25, 1};
	t->popup.cell.border_color = (struct theme_color){0.5, 0.5, 0.5, 1};
	t->popup.cell.border_width = 1;
	t->popup.current_cell.background =
		(struct theme_color){0.29, 0.42, 0.62, 1};
	t->popup.current_cell.border_color =
		(struct theme_color){0.85, 0.85, 0.85, 1};
	t->popup.current_cell.border_width = 1;
	set_builtin_menu(t);
}

/* The menu's look before the theme's Menu blocks: like the popup's. */
static void set_builtin_menu(struct theme *t) {
	t->menu.padding = (struct theme_box){1, 4, 1, 4};
	t->menu.look = t->popup.look;
	t->menu.look.picture = NULL;
	t->menu.overlap = 1;
	t->menu.underline = true;
	t->menu.icon_size = 16;
	t->menu.item_padding = (struct theme_box){12, 4, 12, 4};
	t->menu.item.look = (struct theme_look){0};
	t->menu.item.text = t->popup.text;
	t->menu.selected.look = (struct theme_look){0};
	t->menu.selected.look.background = t->popup.selected.look.background;
	t->menu.selected.text = t->popup.selected.text;
	t->menu.title.look = (struct theme_look){0};
	t->menu.title.look.background = (struct theme_color){1, 1, 1, 0.08};
	t->menu.title.text = (struct theme_color){0.7, 0.7, 0.7, 1};
	t->menu.title_padding = (struct theme_box){12, 4, 12, 4};
	t->menu.separator.look = (struct theme_look){0};  /* a gap, no line */
	t->menu.separator.text = t->menu.title.text;
	t->menu.separator_padding = (struct theme_box){6, 1, 6, 1};
	t->menu.separator_height = 2;
	set_builtin_dialog(t);
}

/* The dialogs' look before the theme's Dialog blocks: like the menu's,
 * with a sunken line to type in. */
static void set_builtin_dialog(struct theme *t) {
	t->dialog.look = t->menu.look;
	t->dialog.look.picture = NULL;
	t->dialog.padding = t->popup.padding;
	t->dialog.width = 480;
	t->dialog.spacing = 6;
	t->dialog.title.look = (struct theme_look){0};
	t->dialog.title.text = t->menu.title.text;
	t->dialog.title_padding = (struct theme_box){2, 0, 2, 0};
	t->dialog.input.look = (struct theme_look){0};
	t->dialog.input.look.background = (struct theme_color){0, 0, 0, 0.35};
	t->dialog.input.look.border_color = (struct theme_color){0.5, 0.5, 0.5, 1};
	t->dialog.input.look.border_width = 1;
	t->dialog.input.text = t->popup.text;
	t->dialog.input_padding = (struct theme_box){6, 4, 6, 4};
	t->dialog.cursor = t->popup.text;
	t->dialog.item_padding = t->menu.item_padding;
	t->dialog.item.look = (struct theme_look){0};
	t->dialog.item.text = t->menu.item.text;
	t->dialog.selected.look = (struct theme_look){0};
	t->dialog.selected.look.background = t->menu.selected.look.background;
	t->dialog.selected.text = t->menu.selected.text;
}

static void clear_picture(struct theme_picture *p) {
	if (p->unfocused && p->unfocused != p->focused) {
		cairo_surface_destroy(p->unfocused);
	}
	if (p->attention && p->attention != p->focused) {
		cairo_surface_destroy(p->attention);
	}
	if (p->focused) {
		cairo_surface_destroy(p->focused);
	}
	*p = (struct theme_picture){0};
}

static void clear_button(struct theme_button *b) {
	for (int i = 0; i < THEME_BUTTON_STATES; i++) {
		if (b->image[i]) {
			cairo_surface_destroy(b->image[i]);
			b->image[i] = NULL;
		}
	}
}

static void clear_buttons(struct theme *t) {
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		clear_button(&t->buttons[i]);
	}
}

/* Use the plain built-in frame, with the built-in layout to match. */
static void use_builtin_frame(struct theme *t) {
	clear_picture(&t->frame);
	clear_picture(&t->titlebar.picture);
	clear_buttons(t);
	set_builtin_layout(t);
	t->frame.focused = draw_builtin_frame(t, true);
	t->frame.unfocused = draw_builtin_frame(t, false);
	t->frame.attention = t->frame.focused;
	t->frame.slice = t->border;
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		if (t->buttons[i].shown) {
			draw_plain_buttons(&t->buttons[i], i);
		}
	}
}

/* A dark slate, so a missing picture never leaves a black screen. */
static void set_builtin_wallpaper(struct theme *t) {
	t->wallpaper.mode = THEME_WALLPAPER_FILL;
	t->wallpaper.focus[0] = t->wallpaper.focus[1] = 0.5;
	t->wallpaper.color = (struct theme_color){0x2b / 255.0, 0x30 / 255.0,
		0x36 / 255.0, 1};
}

struct loader;
static void load_wallpaper(struct loader *ld);
static void load_gtk(struct loader *ld);
static void load_terminal(struct loader *ld);
static void load_menu_title(struct loader *ld, struct theme *t);
static void load_bar_panel(struct loader *ld, struct theme *t);
static void load_outline(struct loader *ld, struct theme *t);
static void load_bar(struct loader *ld, struct theme *t);
static void load_start_menu(struct loader *ld, struct theme *t);
static void load_calendar(struct loader *ld, struct theme *t);
static void load_browser(struct loader *ld, struct theme *t);
static void load_overview(struct loader *ld, struct theme *t);
static void load_status_panel(struct loader *ld, struct theme *t);
static void load_notifications(struct loader *ld, struct theme *t);
static void load_lock(struct loader *ld, struct theme *t);

struct theme *theme_builtin(void) {
	struct theme *t = calloc(1, sizeof(*t));
	t->name = strdup("built-in");
	t->title.font = strdup("Sans Bold 10");
	t->popup.font = strdup("Sans 11");
	t->menu.font = strdup("Sans 11");
	t->menu.title_font = strdup("Sans Bold 10");
	t->menu.arrow = strdup("\u25B8");
	t->menu.mark = strdup("\u2713");
	t->dialog.font = strdup("Sans 11");
	t->dialog.title_font = strdup("Sans Bold 10");
	use_builtin_frame(t);
	set_builtin_wallpaper(t);
	load_menu_title(NULL, t);
	load_lock(NULL, t);
	load_outline(NULL, t);
	load_bar(NULL, t);
	load_start_menu(NULL, t);
	load_bar_panel(NULL, t);
	load_calendar(NULL, t);
	load_browser(NULL, t);
	load_overview(NULL, t);
	load_status_panel(NULL, t);
	load_notifications(NULL, t);
	return t;
}

void theme_destroy(struct theme *t) {
	if (!t) {
		return;
	}
	for (int v = 0; v < THEME_VARIANTS; v++) {
		theme_destroy(t->variants[v]);
	}
	clear_picture(&t->frame);
	clear_picture(&t->titlebar.picture);
	clear_buttons(t);
	struct theme_look *looks[] = {&t->popup.look, &t->popup.item.look,
		&t->popup.selected.look, &t->popup.cell, &t->popup.current_cell,
		&t->outline,
		&t->menu.look, &t->menu.item.look, &t->menu.selected.look,
		&t->menu.title.look, &t->menu.title_hover.look,
		&t->menu.separator.look, &t->menu.heading.look, &t->menu.note.look,
		&t->dialog.look, &t->dialog.title.look, &t->dialog.input.look,
		&t->dialog.item.look, &t->dialog.selected.look,
		&t->bar.look, &t->bar.start.look, &t->bar.start_hover.look,
		&t->bar.workspace.look, &t->bar.workspace_current.look,
		&t->bar.workspace_hover.look, &t->bar.task.look,
		&t->bar.task_focused.look, &t->bar.task_iconified.look,
		&t->bar.task_hover.look, &t->bar.clock.look,
		&t->bar.workspace_current_hover.look,
		&t->bar.task_focused_hover.look, &t->bar.task_iconified_hover.look,
		&t->bar.clock_hover.look,
		&t->bar.tray.look, &t->bar.tray_hover.look,
		&t->bar.status.look, &t->bar.status_hover.look, &t->bar.separator,
		&t->bar.shortcut.look, &t->bar.shortcut_hover.look,
		&t->start_menu.category_selected_hover.look,
		&t->start_menu.app_selected_hover.look,
		&t->start_menu.thumb_hover.look,
		&t->notification.card.look,
		&t->notification.card_hover.look,
		&t->notification.critical.look,
		&t->notification.critical_hover.look,
		&t->notification.app.look,
		&t->notification.title.look,
		&t->notification.body.look,
		&t->notification.button.look,
		&t->notification.button_hover.look,
		&t->notification.close.look,
		&t->notification.close_hover.look,
		&t->notice_panel.look, &t->notice_panel.scrollbar,
		&t->notice_panel.title.look,
		&t->notice_panel.note.look,
		&t->notice_panel.item.look,
		&t->notice_panel.item_hover.look,
		&t->notice_panel.button.look,
		&t->notice_panel.button_hover.look,
		&t->notice_panel.quiet.look,
		&t->notice_panel.quiet_hover.look,
		&t->notice_panel.quiet_on.look,
		&t->notice_panel.quiet_on_hover.look,
		&t->notice_panel.thumb.look,
		&t->notice_panel.thumb_hover.look,
		&t->status_panel.look,
		&t->status_panel.separator,
		&t->status_panel.title.look,
		&t->status_panel.heading.look,
		&t->status_panel.note.look,
		&t->status_panel.item.look,
		&t->status_panel.item_hover.look,
		&t->status_panel.current.look,
		&t->status_panel.current_hover.look,
		&t->status_panel.button.look,
		&t->status_panel.button_hover.look,
		&t->status_panel.input.look,
		&t->status_panel.track.look,
		&t->status_panel.track_hover.look,
		&t->status_panel.fill.look,
		&t->status_panel.fill_hover.look,
		&t->status_panel.fill_muted.look,
		&t->status_panel.knob.look,
		&t->status_panel.knob_hover.look,
		&t->bar_panel.look, &t->bar_panel.title.look,
		&t->bar_panel.heading.look, &t->bar_panel.item.look,
		&t->bar_panel.item_hover.look, &t->bar_panel.item_selected.look,
		&t->bar_panel.item_selected_hover.look, &t->bar_panel.button.look,
		&t->bar_panel.button_hover.look,
		&t->start_menu.look, &t->start_menu.header.look,
		&t->start_menu.search.look, &t->start_menu.categories.look,
		&t->start_menu.apps.look, &t->start_menu.footer.look,
		&t->start_menu.category.look, &t->start_menu.category_selected.look,
		&t->start_menu.category_hover.look, &t->start_menu.app.look,
		&t->start_menu.app_selected.look, &t->start_menu.app_hover.look,
		&t->start_menu.button.look, &t->start_menu.button_hover.look,
		&t->start_menu.scrollbar, &t->start_menu.thumb.look,
		&t->start_menu.separator,
		&t->browser.look, &t->browser.place.look,
		&t->browser.place_hover.look, &t->browser.place_selected.look,
		&t->browser.place_selected_hover.look, &t->browser.item.look,
		&t->browser.item_hover.look, &t->browser.item_selected.look,
		&t->browser.item_selected_hover.look, &t->browser.folder,
		&t->browser.note.look, &t->browser.button.look,
		&t->browser.button_hover.look, &t->browser.scrollbar,
		&t->browser.thumb.look, &t->browser.thumb_hover.look,
		&t->overview.look, &t->overview.workspace.look,
		&t->overview.workspace_hover.look, &t->overview.title.look,
		&t->overview.title_current.look, &t->overview.window.look,
		&t->overview.window_selected.look, &t->preview.look,
		&t->calendar.look, &t->calendar.time.look, &t->calendar.date.look,
		&t->calendar.date_hover.look, &t->calendar.title.look,
		&t->calendar.title_hover.look, &t->calendar.button.look,
		&t->calendar.button_hover.look, &t->calendar.separator,
		&t->calendar.weekday.look, &t->calendar.week.look,
		&t->calendar.day.look, &t->calendar.day_hover.look,
		&t->calendar.weekend.look, &t->calendar.weekend_hover.look,
		&t->calendar.other.look, &t->calendar.other_hover.look,
		&t->calendar.today.look, &t->calendar.today_hover.look,
		&t->calendar.selected.look, &t->calendar.selected_hover.look};
	for (size_t i = 0; i < sizeof(looks) / sizeof(looks[0]); i++) {
		if (looks[i]->picture) {
			cairo_surface_destroy(looks[i]->picture);
		}
	}
	free(t->name);
	free(t->title.font);
	free(t->popup.font);
	free(t->lock.font);
	free(t->menu.font);
	free(t->menu.title_font);
	free(t->menu.arrow);
	free(t->menu.mark);
	free(t->menu.close);
	free(t->menu.heading_font);
	free(t->bar_panel.font);
	free(t->bar_panel.title_font);
	free(t->status_panel.font);
	free(t->status_panel.title_font);
	free(t->status_panel.icons);
	free(t->notification.font);
	free(t->notification.app_font);
	free(t->notification.title_font);
	free(t->notification.close_label);
	free(t->notice_panel.font);
	free(t->notice_panel.title_font);
	free(t->bar_panel.earlier);
	free(t->bar_panel.later);
	free(t->bar_panel.remove);
	free(t->bar_panel.add);
	free(t->browser.font);
	free(t->overview.font);
	free(t->overview.title_font);
	free(t->preview.font);
	free(t->dialog.font);
	free(t->dialog.title_font);
	free(t->bar.font);
	free(t->bar.clock_font);
	free(t->bar.start_label);
	free(t->bar.status_icons);
	free(t->start_menu.font);
	free(t->start_menu.header_font);
	free(t->start_menu.header_label);
	free(t->start_menu.search_hint);
	free(t->start_menu.icons);
	free(t->calendar.font);
	free(t->calendar.time_font);
	free(t->calendar.date_font);
	free(t->calendar.title_font);
	free(t->calendar.earlier);
	free(t->calendar.later);
	free(t->wallpaper.image);
	free(t->gtk.name);
	free(t->gtk.colors);
	free(t->gtk.dir);
	free(t);
}

static const char *const variant_names[THEME_VARIANTS] = {
	"Urgent", "Shaded", "Maximized", "Borderless", "Dialog", "DropDown",
};

const char *theme_variant_name(enum theme_variant variant) {
	return variant < THEME_VARIANTS ? variant_names[variant] : "?";
}

const struct theme *theme_pick(const struct theme *theme, unsigned kinds) {
	for (int v = 0; v < THEME_VARIANTS; v++) {
		if ((kinds & (1u << v)) && theme->variants[v]) {
			return theme->variants[v];
		}
	}
	return theme;
}

/* ---- Loading theme.conf ------------------------------------------------- */

struct loader {
	struct theme *theme;
	const struct conf *conf;
	const char *dir;
	const char *path;      /* theme.conf, for warnings */
	conf_warn_fn warn;
	void *data;
	/* Loading a variant: entries before this index are the main theme's,
	 * already warned about, as is anything not tied to an entry. */
	size_t quiet_below;
};

static void warnf(struct loader *ld, const struct conf_entry *at,
	const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));

static void warnf(struct loader *ld, const struct conf_entry *at,
	const char *fmt, ...) {
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	if (ld->quiet_below &&
			(!at || (size_t)(at - ld->conf->entries) < ld->quiet_below)) {
		return;
	}
	if (ld->warn) {
		ld->warn(ld->data, at ? at->file : ld->path, at ? at->line : 0, msg);
	}
}

/* The last entry for section and key, or NULL. */
static const struct conf_entry *find(struct loader *ld, const char *section,
		const char *key) {
	const struct conf_entry *found = NULL;
	for (size_t i = 0; i < ld->conf->len; i++) {
		const struct conf_entry *e = &ld->conf->entries[i];
		if (strcasecmp(e->section, section) == 0 &&
				strcasecmp(e->key, key) == 0) {
			found = e;
		}
	}
	return found;
}

/* Read up to max whole numbers from text. Returns how many, or -1 if the
 * text has anything else in it. */
static int parse_ints(const char *text, int *out, int max) {
	int n = 0;
	const char *p = text;
	while (*p) {
		while (*p == ' ' || *p == '\t') {
			p++;
		}
		if (!*p) {
			break;
		}
		char *end;
		long v = strtol(p, &end, 10);
		if (end == p || n == max || v < -100000) {
			return -1;
		}
		out[n++] = v > 100000 ? 100000 : (int)v;
		p = end;
	}
	return n;
}

/* Read count numbers of at least min into out; warn and leave out alone if
 * the value is bad. Numbers over max are lowered to it, with a warning.
 * Returns true if the key was there and good. */
static bool get_ints(struct loader *ld, const char *section, const char *key,
		int *out, int count, int min, int max) {
	const struct conf_entry *e = find(ld, section, key);
	if (!e) {
		return false;
	}
	int v[4];
	int n = parse_ints(e->value, v, 4);
	bool ok = n == count;
	for (int i = 0; ok && i < n; i++) {
		ok = v[i] >= min;
	}
	if (!ok) {
		warnf(ld, e, "%s %s: expected %d whole number%s of at least %d, "
			"got \"%s\"; skipped", section, key, count, count > 1 ? "s" : "",
			min, e->value);
		return false;
	}
	bool over = false;
	for (int i = 0; i < n; i++) {
		if (v[i] > max) {
			v[i] = max;
			over = true;
		}
	}
	if (over) {
		warnf(ld, e, "%s %s: at most %d; %d used", section, key, max, max);
	}
	memcpy(out, v, count * sizeof(int));
	return true;
}

static bool get_box(struct loader *ld, const char *section, const char *key,
		struct theme_box *box, int max) {
	int v[4];
	if (!get_ints(ld, section, key, v, 4, 0, max)) {
		return false;
	}
	*box = (struct theme_box){v[0], v[1], v[2], v[3]};
	return true;
}

/* The size in a Pango font text, in points or pixels: its last word, before
 * any @variations or #features. 0 if it gives none. */
static double font_size(const char *font) {
	size_t len = strcspn(font, "@#");
	while (len > 0 && strchr(" \t,", font[len - 1])) {
		len--;
	}
	size_t start = len;
	while (start > 0 && !strchr(" \t,", font[start - 1])) {
		start--;
	}
	char *end;
	double size = strtod(font + start, &end);
	if (end == font + start) {
		return 0;
	}
	if (strncmp(end, "px", 2) == 0) {
		end += 2;
	}
	return end == font + len ? size : 0;
}

/* The section's Font, or a copy of fallback if it is missing or huge. */
static char *get_font(struct loader *ld, const char *section,
		const char *fallback) {
	const struct conf_entry *e = find(ld, section, "Font");
	if (e && font_size(e->value) > THEME_MAX_FONT) {
		warnf(ld, e, "%s Font: size at most %d, got \"%s\"; skipped",
			section, THEME_MAX_FONT, e->value);
		e = NULL;
	}
	return strdup(e ? e->value : fallback);
}

/* "#rrggbb" or "#rrggbbaa", the first len characters of v. */
static bool parse_color(const char *v, size_t len,
		struct theme_color *color) {
	unsigned int c[4] = {0, 0, 0, 255};
	bool ok = len > 0 && v[0] == '#' && (len == 7 || len == 9);
	for (size_t i = 1; ok && i < len; i++) {
		ok = strchr("0123456789abcdefABCDEF", v[i]) != NULL && v[i];
	}
	for (size_t i = 0; ok && i < (len - 1) / 2; i++) {
		char hex[3] = {v[1 + 2 * i], v[2 + 2 * i], 0};
		c[i] = strtoul(hex, NULL, 16);
	}
	if (ok) {
		*color = (struct theme_color){c[0] / 255.0, c[1] / 255.0,
			c[2] / 255.0, c[3] / 255.0};
	}
	return ok;
}

static void get_color(struct loader *ld, const char *section, const char *key,
		struct theme_color *color) {
	const struct conf_entry *e = find(ld, section, key);
	if (!e) {
		return;
	}
	if (!parse_color(e->value, strlen(e->value), color)) {
		warnf(ld, e, "%s %s: expected a color like \"#rrggbb\" or "
			"\"#rrggbbaa\", got \"%s\"; skipped", section, key, e->value);
	}
}

/* Title Shadow: "#rrggbbaa X Y", or "none". */
static void get_title_shadow(struct loader *ld, struct theme *t) {
	const struct conf_entry *e = find(ld, "Title", "Shadow");
	if (!e) {
		return;
	}
	if (strcasecmp(e->value, "none") == 0) {
		t->title.shadow = (struct theme_color){0};
		return;
	}
	const char *v = e->value;
	size_t len = strcspn(v, " \t");
	struct theme_color c;
	int xy[4];
	if (!parse_color(v, len, &c) || parse_ints(v + len, xy, 4) != 2 ||
			abs(xy[0]) > 100 || abs(xy[1]) > 100) {
		warnf(ld, e, "Title Shadow: expected a color and an x and y offset, "
			"like \"#000000aa 1 1\", or \"none\"; got \"%s\"; skipped", v);
		return;
	}
	t->title.shadow = c;
	t->title.shadow_x = xy[0];
	t->title.shadow_y = xy[1];
}

/* The Shadow section: Radius, Color and Offset. */
static void get_shadow(struct loader *ld, struct theme *t) {
	get_ints(ld, "Shadow", "Radius", &t->shadow.radius, 1, 0, 100);
	get_color(ld, "Shadow", "Colour", &t->shadow.color);
	get_color(ld, "Shadow", "Color", &t->shadow.color);
	const struct conf_entry *e = find(ld, "Shadow", "Offset");
	int xy[4];
	if (e && (parse_ints(e->value, xy, 4) != 2 || abs(xy[0]) > 100 ||
			abs(xy[1]) > 100)) {
		warnf(ld, e, "Shadow Offset: expected an x and a y from -100 to 100, "
			"got \"%s\"; skipped", e->value);
	} else if (e) {
		t->shadow.x = xy[0];
		t->shadow.y = xy[1];
	}
}

/* The Blur section: Radius and Frost. */
static void get_blur(struct loader *ld, struct theme *t) {
	get_ints(ld, "Blur", "Radius", &t->blur.radius, 1, 0, 64);
	get_color(ld, "Blur", "Frost", &t->blur.frost);
	t->blur.glass = 50;
	get_ints(ld, "Blur", "Glass", &t->blur.glass, 1, 1, 100);
}

static theme_image_fn load_image = png_load;

void theme_set_image_loader(theme_image_fn fn) {
	load_image = fn;
}

/* A PNG from the theme's folder, as ARGB32, or NULL with a warning. */
static cairo_surface_t *get_image(struct loader *ld, const char *section,
		const char *key) {
	const struct conf_entry *e = find(ld, section, key);
	if (!e) {
		return NULL;
	}
	if (e->value[0] == '/' || strstr(e->value, "..")) {
		warnf(ld, e, "%s %s: \"%s\" must be a file in the theme's "
			"folder; skipped", section, key, e->value);
		return NULL;
	}
	char path[4096], err[128];
	snprintf(path, sizeof(path), "%s/%s", ld->dir, e->value);
	cairo_surface_t *png = load_image(path, THEME_MAX_IMAGE_SIDE, err,
		sizeof(err));
	if (!png) {
		warnf(ld, e, "%s %s: can't load \"%s\": %s; skipped", section,
			key, e->value, err);
	}
	return png;
}

/* Keep the slice inside the picture: each pair may use at most all of it. */
static void fit_slice(struct loader *ld, const char *section,
		struct theme_box *slice, cairo_surface_t *image, double scale) {
	double w = cairo_image_surface_get_width(image) / scale;
	double h = cairo_image_surface_get_height(image) / scale;
	if (slice->left + slice->right > w || slice->top + slice->bottom > h) {
		const struct conf_entry *e = find(ld, section, "Slice");
		warnf(ld, e, "%s Slice is bigger than the picture "
			"(%gx%g); cut in half instead", section, w, h);
		*slice = (struct theme_box){w / 2, h / 2, w / 2, h / 2};
	}
}

static void get_fill(struct loader *ld, const char *section,
	enum theme_fill out[4]);

/* A word from a list for section's key, as its index; warns and returns
 * -1 if the value is none of them. */
static int get_word(struct loader *ld, const char *section, const char *key,
		const char *const *words, size_t count, const char *expected) {
	const struct conf_entry *e = find(ld, section, key);
	if (!e) {
		return -1;
	}
	for (size_t i = 0; i < count; i++) {
		if (strcasecmp(e->value, words[i]) == 0) {
			return (int)i;
		}
	}
	warnf(ld, e, "%s %s: expected %s, got \"%s\"; skipped", section, key,
		expected, e->value);
	return -1;
}

/* The largest BevelWidth; wider would only hide the box. */
#define THEME_MAX_BEVEL 64

/* A box's code-drawn look from section: Background, BackgroundTo and
 * Gradient; BorderColor and BorderWidth; Bevel, BevelWidth, BevelLight and
 * BevelDark. Keys not there keep what look has. */
static void get_texture(struct loader *ld, const char *section,
		struct theme_look *look) {
	get_color(ld, section, "Background", &look->background);
	if (find(ld, section, "Background") &&
			!find(ld, section, "BackgroundTo")) {
		look->background_to = look->background;
	}
	get_color(ld, section, "BackgroundTo", &look->background_to);
	static const char *const gradients[] = {"None", "Horizontal",
		"Vertical", "Diagonal", "CrossDiagonal", "MirrorHorizontal",
		"MirrorVertical", "Rectangle", "Radial"};
	int g = get_word(ld, section, "Gradient", gradients,
		sizeof(gradients) / sizeof(gradients[0]), "None, Horizontal, "
		"Vertical, Diagonal, CrossDiagonal, MirrorHorizontal, "
		"MirrorVertical, Rectangle or Radial");
	if (g >= 0) {
		look->gradient = g;
	}
	get_color(ld, section, "BorderColor", &look->border_color);
	get_color(ld, section, "BorderColour", &look->border_color);
	get_ints(ld, section, "BorderWidth", &look->border_width, 1, 0,
		THEME_MAX_THICK);
	static const char *const bevels[] = {"None", "Raised", "Sunken"};
	int b = get_word(ld, section, "Bevel", bevels, 3,
		"None, Raised or Sunken");
	if (b >= 0) {
		look->bevel = b;
	}
	if (look->bevel != THEME_BEVEL_NONE) {
		/* A look that never had a bevel starts from a plain one. */
		static const struct theme_color zero;
		if (look->bevel_width == 0) {
			look->bevel_width = 1;
		}
		if (!memcmp(&look->bevel_light, &zero, sizeof(zero))) {
			look->bevel_light = (struct theme_color){1, 1, 1, 0.25};
		}
		if (!memcmp(&look->bevel_dark, &zero, sizeof(zero))) {
			look->bevel_dark = (struct theme_color){0, 0, 0, 0.35};
		}
	}
	get_ints(ld, section, "BevelWidth", &look->bevel_width, 1, 0,
		THEME_MAX_BEVEL);
	get_color(ld, section, "BevelLight", &look->bevel_light);
	get_color(ld, section, "BevelDark", &look->bevel_dark);
}

/* A box's look from section: Picture (with Fill and Slice), or a texture
 * (see get_texture). Keys not there keep what look has. */
static void get_look(struct loader *ld, const char *section,
		struct theme_look *look) {
	get_texture(ld, section, look);
	look->radius_set = look->radius_set || find(ld, section, "Radius");
	get_ints(ld, section, "Radius", &look->radius, 1, 0, THEME_MAX_THICK);
	look->picture = get_image(ld, section, "Picture");
	if (look->picture) {
		get_fill(ld, section, look->fill);
		get_box(ld, section, "Slice", &look->slice, THEME_MAX_IMAGE_SIDE);
		fit_slice(ld, section, &look->slice, look->picture,
			ld->theme->image_scale);
	}
}

/* Each known section and its keys; anything else gets a warning. */
#define KNOWN_KEYS 25 /* the most in a row, with its name and a NULL */
static const char *const known_keys[][KNOWN_KEYS] = {
	{"Theme", "Name", "Format"},
	{"Frame", "Focused", "Unfocused", "ImageScale", "Border", "Slice",
		"MinimumSize", "ClickThrough", "Fill", "Attention", "Opacity"},
	{"Titlebar", "Left", "Right", "Top", "Height", "Width", "Focused",
		"Unfocused", "Slice", "Fill", "Attention"},
	{"Title", "Left", "Right", "Middle", "Align", "Font", "Focused",
		"Unfocused", "Attention", "Shadow"},
	{"Shadow", "Radius", "Colour", "Color", "Offset"},
	{"Blur", "Radius", "Frost", "Glass"},
	{"Lock", "Colour", "Color", "Abandoned", "Wallpaper", "Blur", "Shade",
		"Font", "Radius", "Thickness", "Fill", "Ring", "Text", "Key",
		"Erase", "Wrong"},
	{"Wallpaper", "Image", "Mode", "Focus", "Colour", "Color"},
	{"Gtk", "Theme", "Colours", "Colors"},
	{"Terminal", "Background", "Text", "Cursor", "CursorText", "Selection",
		"SelectionText", "Black", "Red", "Green", "Yellow", "Blue",
		"Magenta", "Cyan", "White", "BrightBlack", "BrightRed",
		"BrightGreen", "BrightYellow", "BrightBlue", "BrightMagenta",
		"BrightCyan", "BrightWhite", "Padding"},
	{"Resize", "Sides", "Outside", "Inside", "Corner"},
	{"Popup", "Picture", "Slice", "Fill", "Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth", "Spacing"},
	{"Popup.Item", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Popup.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Popup.Cell", "Picture", "Slice", "Fill", "Size", "Gap",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Popup.CurrentCell", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Outline", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu", "Picture", "Slice", "Fill", "Padding", "Font", "Arrow", "Mark",
		"Overlap", "Underline", "IconSize", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Menu.Item", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Title", "Picture", "Slice", "Fill", "Padding", "Font", "Text",
		"Close",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Title.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Heading", "Picture", "Slice", "Fill", "Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Note", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Menu.Separator", "Picture", "Slice", "Fill", "Padding", "Text",
		"Height", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Dialog", "Picture", "Slice", "Fill", "Padding", "Font", "Width",
		"Spacing", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Dialog.Title", "Picture", "Slice", "Fill", "Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Dialog.Input", "Picture", "Slice", "Fill", "Padding", "Text",
		"Cursor", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Dialog.Item", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Dialog.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar", "Picture", "Slice", "Fill", "Padding", "Font", "Text", "Height",
		"Reserve", "Spacing", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Start", "Picture", "Slice", "Fill", "Padding", "Text", "Label",
		"Width", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Start.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Workspace", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Workspace.Current", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Workspace.Current.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Workspace.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task.Focused", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task.Focused.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task.Iconified", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task.Iconified.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Task.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Clock", "Picture", "Slice", "Fill", "Padding", "Text", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Tray", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Tray.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Status", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize",
		"Icons", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Status.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Shortcut", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Shortcut.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Separator", "Picture", "Slice", "Fill", "Padding", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Bar.Clock.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu", "Picture", "Slice", "Fill", "Padding", "Font", "Text", "Width",
		"Height", "Spacing", "Gap", "Icons",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Header", "Picture", "Slice", "Fill", "Padding", "Font", "Text", "Label",
		"Height",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Search", "Picture", "Slice", "Fill", "Padding", "Text", "Hint",
		"HintText", "Cursor", "IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Categories", "Picture", "Slice", "Fill", "Padding", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Category", "Picture", "Slice", "Fill", "Padding", "Text",
		"IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Category.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Category.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Category.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Apps", "Picture", "Slice", "Fill", "Padding", "Columns",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.App", "Picture", "Slice", "Fill", "Padding", "Text", "IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.App.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.App.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.App.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Footer", "Picture", "Slice", "Fill", "Padding", "Height", "Spacing",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Separator", "Picture", "Slice", "Fill", "Padding", "Height",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Button", "Picture", "Slice", "Fill", "Padding", "Text",
		"IconSize",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Button.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Scrollbar", "Picture", "Slice", "Fill", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Scrollbar.Thumb", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StartMenu.Scrollbar.Thumb.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Width", "Height", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Place", "Picture", "Slice", "Fill", "Padding", "Text", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Item", "Picture", "Slice", "Fill",
		"Padding", "Text", "Width", "Height", "Spacing",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Place.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Place.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Place.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Item.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Item.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Item.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Button.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Note", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Button", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Scrollbar", "Picture", "Slice", "Fill", "Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Folder", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Scrollbar.Thumb", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Browser.Scrollbar.Thumb.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Font", "Iconified",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Workspace", "Picture", "Slice", "Fill",
		"Padding",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Workspace.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Title", "Picture", "Slice", "Fill",
		"Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Title.Current", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Window", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Overview.Window.Selected", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Preview", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Width", "Height", "Gap", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar", "Picture", "Slice", "Fill", "Padding", "Spacing",
		"Width", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Time", "Picture", "Slice", "Fill", "Text", "Padding", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Date", "Picture", "Slice", "Fill", "Text", "Padding", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Date.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Separator", "Picture", "Slice", "Fill", "Padding", "Height",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Title", "Picture", "Slice", "Fill", "Text", "Padding", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Title.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Button", "Picture", "Slice", "Fill", "Text", "Padding",
		"Earlier", "Later",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Button.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Weekday", "Picture", "Slice", "Fill", "Text", "Padding",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Week", "Picture", "Slice", "Fill", "Text", "Padding",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day", "Picture", "Slice", "Fill", "Text", "Padding", "Height",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Weekend", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Weekend.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Other", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Other.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Today", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Today.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Calendar.Day.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Width", "Font", "Icons", "IconSize", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Separator", "Picture", "Slice", "Fill",
		"Padding", "Height", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Title", "Picture", "Slice", "Fill",
		"Padding", "Font", "Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Heading", "Picture", "Slice", "Fill",
		"Padding", "Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Note", "Picture", "Slice", "Fill",
		"Padding", "Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Item", "Picture", "Slice", "Fill",
		"Padding", "Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Button", "Picture", "Slice", "Fill",
		"Padding", "Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Item.Hover", "Picture", "Slice", "Fill",
		"Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Item.Current", "Picture", "Slice", "Fill",
		"Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Item.Current.Hover", "Picture", "Slice", "Fill",
		"Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Button.Hover", "Picture", "Slice", "Fill",
		"Text", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Input", "Picture", "Slice", "Fill",
		"Padding", "Text", "Cursor", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Track", "Picture", "Slice", "Fill",
		"Height", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Track.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Fill", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Fill.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Fill.Muted", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Knob", "Picture", "Slice", "Fill",
		"Width", "Height", "Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"StatusPanel.Knob.Hover", "Picture", "Slice", "Fill",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Width", "Gap", "Margin", "Font", "IconSize", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Critical", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Critical.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.App", "Picture", "Slice", "Fill",
		"Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Title", "Picture", "Slice", "Fill",
		"Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Body", "Picture", "Slice", "Fill",
		"Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Button", "Picture", "Slice", "Fill",
		"Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Button.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Close", "Picture", "Slice", "Fill",
		"Padding", "Text", "Label",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Notification.Close.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel", "Picture", "Slice", "Fill",
		"Padding", "Spacing", "Width", "Height", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Title", "Picture", "Slice", "Fill",
		"Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Note", "Picture", "Slice", "Fill",
		"Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Item", "Picture", "Slice", "Fill",
		"Padding",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Item.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Button", "Picture", "Slice", "Fill",
		"Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Button.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Switch", "Picture", "Slice", "Fill",
		"Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Switch.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Switch.On", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Switch.On.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Scrollbar", "Picture", "Slice", "Fill",
		"Width",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Scrollbar.Thumb", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"NotificationPanel.Scrollbar.Thumb.Hover", "Picture", "Slice", "Fill",
		"Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel", "Picture", "Slice", "Fill", "Padding", "Spacing",
		"Width", "Font",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Title", "Picture", "Slice", "Fill", "Padding", "Font", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Heading", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Item", "Picture", "Slice", "Fill", "Padding", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Item.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Item.Selected", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Item.Selected.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Button", "Picture", "Slice", "Fill", "Padding", "Text",
		"Earlier", "Later", "Remove", "Add",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"BarPanel.Button.Hover", "Picture", "Slice", "Fill", "Text",
		"Background", "BorderColour", "BorderColor", "BorderWidth"},
	{"Frame.Focused", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Frame.Unfocused", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Frame.Attention", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Titlebar.Focused", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Titlebar.Unfocused", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
	{"Titlebar.Attention", "Background", "BorderColour", "BorderColor",
		"BorderWidth"},
};

/* Keys every section with a Background key also takes: the rest of a
 * code-drawn look. */
static const char *const texture_keys[] = {
	"BackgroundTo", "Gradient", "Bevel", "BevelWidth", "BevelLight",
	"BevelDark",
};

/* A button's keys. The pictures come first, in enum theme_button_state
 * order. */
static const char *const button_keys[] = {
	"Normal", "Hover", "Pressed",
	"Unfocused", "UnfocusedHover", "UnfocusedPressed",
	"Toggled", "ToggledHover", "ToggledPressed",
	"Left", "Right", "Top", "Size", "Strip", "ToggledStrip",
};

/* The button a section is for, from the name after "Buttons.", or -1. */
static int button_kind(const char *name) {
	if (strcasecmp(name, "Iconify") == 0) {
		return THEME_BUTTON_MINIMIZE;
	}
	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		if (strcasecmp(name, theme_button_name(i)) == 0) {
			return i;
		}
	}
	return -1;
}

/* Whether section is prefix or inside it. Names ignore case. */
static bool in_section(const char *section, const char *prefix) {
	size_t n = strlen(prefix);
	return strncasecmp(section, prefix, n) == 0 &&
		(section[n] == '\0' || section[n] == '.');
}

static int variant_kind(const char *name, size_t len) {
	for (int v = 0; v < THEME_VARIANTS; v++) {
		if (strlen(variant_names[v]) == len &&
				strncasecmp(name, variant_names[v], len) == 0) {
			return v;
		}
	}
	return -1;
}

/* Warn about an entry no section or key of the theme matches. section is
 * e's section, or the part after "Variant.Name." in a variant. */
static void check_entry(struct loader *ld, const struct conf_entry *e,
		const char *section) {
	if (strncasecmp(section, "Buttons.", 8) == 0) {
		if (button_kind(section + 8) < 0) {
			warnf(ld, e, "unknown button \"%s\"; use Close, Maximize, "
				"Minimize, Shade, Menu, Sticky or Above; skipped",
				section + 8);
			return;
		}
		bool known = false;
		for (size_t k = 0; k < sizeof(button_keys) /
				sizeof(button_keys[0]); k++) {
			known = known || strcasecmp(e->key, button_keys[k]) == 0;
		}
		if (!known) {
			warnf(ld, e, "unknown key \"%s\" in %s; skipped", e->key,
				e->section);
		}
		return;
	}
	bool known_section = false, known = false;
	for (size_t s = 0; s < sizeof(known_keys) / sizeof(known_keys[0]); s++) {
		if (strcasecmp(section, known_keys[s][0]) != 0) {
			continue;
		}
		known_section = true;
		bool textured = false, pictured = false;
		for (int k = 1; k < KNOWN_KEYS && known_keys[s][k]; k++) {
			known = known || strcasecmp(e->key, known_keys[s][k]) == 0;
			/* A terminal's Background is only a color. */
			textured = textured || (strcasecmp(section, "Terminal") != 0 &&
				strcmp(known_keys[s][k], "Background") == 0);
			pictured = pictured || strcmp(known_keys[s][k], "Picture") == 0;
		}
		known = known || (textured && pictured &&
			strcasecmp(e->key, "Radius") == 0);
		for (size_t k = 0; textured && k < sizeof(texture_keys) /
				sizeof(texture_keys[0]); k++) {
			known = known || strcasecmp(e->key, texture_keys[k]) == 0;
		}
	}
	if (!known_section) {
		warnf(ld, e, "unknown section \"%s\"; skipped", e->section);
	} else if (!known) {
		warnf(ld, e, "unknown key \"%s\" in %s; skipped", e->key,
			e->section);
	}
}

static void warn_unknown(struct loader *ld) {
	for (size_t i = 0; i < ld->conf->len; i++) {
		const struct conf_entry *e = &ld->conf->entries[i];
		if (!in_section(e->section, "Variant")) {
			check_entry(ld, e, e->section);
			continue;
		}
		const char *name = e->section + 7;
		name += *name == '.';
		const char *dot = strchr(name, '.');
		size_t len = dot ? (size_t)(dot - name) : strlen(name);
		if (variant_kind(name, len) < 0) {
			warnf(ld, e, "unknown variant \"%.*s\"; use Urgent, Shaded, "
				"Maximized, Borderless, Dialog or DropDown; skipped", (int)len, name);
		} else if (!dot) {
			warnf(ld, e, "\"%s\" needs a section, such as Frame, around "
				"it; skipped", e->key);
		} else {
			check_entry(ld, e, dot + 1);
		}
	}
}

/* Fill = "Stretch Tile Stretch Tile": one word per strip, left top right
 * bottom. One word sets all four. */
static void get_fill(struct loader *ld, const char *section,
		enum theme_fill out[4]) {
	const struct conf_entry *e = find(ld, section, "Fill");
	if (!e) {
		return;
	}
	enum theme_fill fill[4];
	int n = 0;
	const char *s = e->value;
	while (*s) {
		while (*s == ' ' || *s == '\t') {
			s++;
		}
		if (!*s) {
			break;
		}
		const char *w = s;
		while (*s && *s != ' ' && *s != '\t') {
			s++;
		}
		size_t len = s - w;
		if (n == 4) {
			n = -1;
			break;
		}
		if (len == 7 && strncasecmp(w, "Stretch", 7) == 0) {
			fill[n++] = THEME_FILL_STRETCH;
		} else if (len == 4 && strncasecmp(w, "Tile", 4) == 0) {
			fill[n++] = THEME_FILL_TILE;
		} else if (len == 6 && (strncasecmp(w, "Center", 6) == 0 ||
				strncasecmp(w, "Centre", 6) == 0)) {
			fill[n++] = THEME_FILL_CENTER;
		} else if (len == 4 && strncasecmp(w, "Grow", 4) == 0) {
			fill[n++] = THEME_FILL_GROW;
		} else {
			n = -1;
			break;
		}
	}
	if (n != 1 && n != 4) {
		warnf(ld, e, "%s Fill: expected Stretch, Tile, Center or Grow, once or "
			"four times (left top right bottom), got \"%s\"; skipped", section,
			e->value);
		return;
	}
	for (int i = 0; i < 4; i++) {
		out[i] = fill[n == 1 ? 0 : i];
	}
}

/* Cut a strip of six equal pictures, side by side, into out[0..5]. */
static void cut_strip(struct loader *ld, const char *section,
		const char *key, cairo_surface_t *out[6]) {
	cairo_surface_t *strip = get_image(ld, section, key);
	if (!strip) {
		return;
	}
	int w = cairo_image_surface_get_width(strip) / 6;
	int h = cairo_image_surface_get_height(strip);
	if (w <= 0) {
		warnf(ld, find(ld, section, key), "%s %s: a strip needs six "
			"pictures side by side; skipped", section, key);
		cairo_surface_destroy(strip);
		return;
	}
	for (int i = 0; i < 6; i++) {
		cairo_t *cr;
		out[i] = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		cr = cairo_create(out[i]);
		cairo_set_source_surface(cr, strip, -i * w, 0);
		cairo_paint(cr);
		cairo_destroy(cr);
	}
	cairo_surface_destroy(strip);
}

/* The state a missing picture borrows: unfocused hover and pressed take
 * the focused ones, plain unfocused takes normal, and each toggled state
 * takes the untoggled one, except that unfocused toggled ones take the
 * focused toggled picture first, so a toggled look isn't lost. */
static int fallback_state(int state, const bool given[]) {
	if (state >= THEME_BUTTON_TOGGLED) {
		int look = state - THEME_BUTTON_TOGGLED;
		if (look >= THEME_BUTTON_UNFOCUSED) {
			int focused = THEME_BUTTON_TOGGLED + look - THEME_BUTTON_UNFOCUSED;
			if (given[focused] || given[THEME_BUTTON_TOGGLED]) {
				return focused;
			}
		} else if (look != THEME_BUTTON_NORMAL &&
				given[THEME_BUTTON_TOGGLED]) {
			/* Toggled hover without its own picture: plain hover would
			 * hide the toggle, so stay toggled. */
			return look == THEME_BUTTON_PRESSED && given[state - 1] ?
				state - 1 : THEME_BUTTON_TOGGLED;
		}
		return look;
	}
	if (state == THEME_BUTTON_UNFOCUSED) {
		return THEME_BUTTON_NORMAL;
	}
	if (state > THEME_BUTTON_UNFOCUSED) {
		return state - THEME_BUTTON_UNFOCUSED;
	}
	return THEME_BUTTON_NORMAL;
}

/* A button, shown only if its block is there: a position and size, and
 * pictures from strips, separate files, or both (files win). */
static void load_button(struct loader *ld, enum theme_button_kind kind) {
	struct theme_button *b = &ld->theme->buttons[kind];
	clear_button(b);
	*b = (struct theme_button){0};
	char section[64];
	const char *name = NULL;
	const char *names[] = {theme_button_name(kind),
		kind == THEME_BUTTON_MINIMIZE ? "Iconify" : NULL};
	for (int n = 0; n < 2 && !name && names[n]; n++) {
		snprintf(section, sizeof(section), "Buttons.%s", names[n]);
		for (size_t i = 0; i < ld->conf->len; i++) {
			if (strcasecmp(ld->conf->entries[i].section, section) == 0) {
				name = names[n];
				break;
			}
		}
	}
	if (!name) {
		return;
	}
	b->shown = true;
	b->width = b->height = 16;
	if (get_ints(ld, section, "Right", &b->x, 1, 0, THEME_MAX_LENGTH)) {
		b->from_right = true;
	}
	if (find(ld, section, "Left")) {
		if (b->from_right) {
			warnf(ld, find(ld, section, "Left"),
				"%s has both Left and Right; using Left", section);
		}
		if (get_ints(ld, section, "Left", &b->x, 1, 0, THEME_MAX_LENGTH)) {
			b->from_right = false;
		}
	}
	get_ints(ld, section, "Top", &b->y, 1, 0, THEME_MAX_THICK);
	int size[2];
	if (get_ints(ld, section, "Size", size, 2, 1, THEME_MAX_THICK)) {
		b->width = size[0];
		b->height = size[1];
	}
	cut_strip(ld, section, "Strip", b->image);
	cut_strip(ld, section, "ToggledStrip", b->image + THEME_BUTTON_TOGGLED);
	/* Separate files; the toggled ones have no unfocused keys. */
	for (int i = 0; i < THEME_BUTTON_STATES; i++) {
		if (i >= THEME_BUTTON_TOGGLED + THEME_BUTTON_UNFOCUSED) {
			continue;
		}
		cairo_surface_t *image = get_image(ld, section, button_keys[i]);
		if (image) {
			if (b->image[i]) {
				cairo_surface_destroy(b->image[i]);
			}
			b->image[i] = image;
		}
	}
	if (!b->image[THEME_BUTTON_NORMAL]) {
		const struct conf_entry *e = find(ld, section, "Normal");
		if (!e) {
			e = find(ld, section, "Strip");
		}
		warnf(ld, e, "no usable %s Normal picture; drawing a plain one",
			section);
		for (int i = 0; i < THEME_BUTTON_STATES; i++) {
			if (b->image[i]) {
				cairo_surface_destroy(b->image[i]);
				b->image[i] = NULL;
			}
		}
		draw_plain_buttons(b, kind);
		return;
	}
	/* In order: a state always borrows from a lower one, already
	 * filled. */
	bool given[THEME_BUTTON_STATES];
	for (int i = 0; i < THEME_BUTTON_STATES; i++) {
		given[i] = b->image[i] != NULL;
	}
	for (int i = 1; i < THEME_BUTTON_STATES; i++) {
		if (!b->image[i]) {
			b->image[i] = cairo_surface_reference(
				b->image[fallback_state(i, given)]);
		}
	}
}

/* Whether section has any entry (blocks inside it don't count). Unlike
 * conf_has_section, this works in a variant too. */
static bool has_entries(struct loader *ld, const char *section) {
	for (size_t i = 0; i < ld->conf->len; i++) {
		if (strcasecmp(ld->conf->entries[i].section, section) == 0) {
			return true;
		}
	}
	return false;
}

/* The code-drawn looks of name's Focused, Unfocused and Attention blocks,
 * such as Frame.Focused, laid over pic->texture[0] as it is. Unfocused
 * and Attention start from Focused. False, with pic untouched, if there is
 * no Focused block. */
static bool get_textures(struct loader *ld, const char *name,
		struct theme_picture *pic) {
	static const char *const states[3] = {"Focused", "Unfocused",
		"Attention"};
	char section[3][32];
	for (int i = 0; i < 3; i++) {
		snprintf(section[i], sizeof(section[i]), "%s.%s", name, states[i]);
	}
	if (!has_entries(ld, section[0])) {
		return false;
	}
	for (int i = 0; i < 3; i++) {
		const struct conf_entry *e = find(ld, name, states[i]);
		if (e && has_entries(ld, section[i])) {
			warnf(ld, e, "%s %s: both a picture and a block; the block is "
				"used", name, states[i]);
		}
	}
	pic->textured = true;
	get_texture(ld, section[0], &pic->texture[0]);
	for (int i = 1; i < 3; i++) {
		pic->texture[i] = pic->texture[0];
		get_texture(ld, section[i], &pic->texture[i]);
	}
	return true;
}

static void load_frame(struct loader *ld) {
	struct theme *t = ld->theme;
	const struct conf_entry *e;

	if ((e = find(ld, "Frame", "ImageScale"))) {
		char *end;
		double v = strtod(e->value, &end);
		if (*e->value && !*end && v >= 0.25 && v <= 8) {
			t->image_scale = v;
		} else {
			warnf(ld, e, "Frame ImageScale: expected a number from "
				"0.25 to 8, got \"%s\"; skipped", e->value);
		}
	}
	/* A code-drawn frame starts from the built-in frame's colors. */
	t->frame.texture[0].background = (struct theme_color){0.23, 0.29,
		0.39, 1};
	t->frame.texture[0].background_to = t->frame.texture[0].background;
	t->frame.texture[0].border_color = (struct theme_color){0.05, 0.05,
		0.06, 1};
	t->frame.texture[0].border_width = 1;
	if (!get_textures(ld, "Frame", &t->frame)) {
		t->frame.focused = get_image(ld, "Frame", "Focused");
		if (!t->frame.focused) {
			e = find(ld, "Frame", "Focused");
			warnf(ld, e, "no usable Frame Focused picture or block; using "
				"the plain built-in frame");
			use_builtin_frame(t);
			return;
		}
		t->frame.unfocused = get_image(ld, "Frame", "Unfocused");
		if (!t->frame.unfocused) {
			t->frame.unfocused = t->frame.focused;
		}
		t->frame.attention = get_image(ld, "Frame", "Attention");
		if (!t->frame.attention) {
			t->frame.attention = t->frame.focused;
		}
		get_fill(ld, "Frame", t->frame.fill);
	}

	get_box(ld, "Frame", "Border", &t->border, THEME_MAX_THICK);
	t->frame.slice = t->border;
	get_box(ld, "Frame", "Slice", &t->frame.slice, THEME_MAX_IMAGE_SIDE);
	if (!t->frame.textured) {
		fit_slice(ld, "Frame", &t->frame.slice, t->frame.focused,
			t->image_scale);
	}
	int v[2];
	if (get_ints(ld, "Frame", "MinimumSize", v, 2, 1, THEME_MAX_LENGTH)) {
		t->min_width = v[0];
		t->min_height = v[1];
	}
	get_ints(ld, "Frame", "ClickThrough", &t->click_through, 1, 0, 100);
	/* "90", or "95 80": with focus and without. */
	const struct conf_entry *o = find(ld, "Frame", "Opacity");
	if (o && parse_ints(o->value, v, 2) == 1) {
		if (get_ints(ld, "Frame", "Opacity", v, 1, 10, 100)) {
			t->opacity[0] = t->opacity[1] = v[0];
		}
	} else if (o) {
		get_ints(ld, "Frame", "Opacity", t->opacity, 2, 10, 100);
	}

	/* Titlebar: by default the whole top border. */
	t->titlebar.left = t->border.left;
	t->titlebar.right = t->border.right;
	t->titlebar.top = 0;
	t->titlebar.height = t->border.top;
	get_ints(ld, "Titlebar", "Left", &t->titlebar.left, 1, 0, THEME_MAX_LENGTH);
	get_ints(ld, "Titlebar", "Right", &t->titlebar.right, 1, 0,
		THEME_MAX_LENGTH);
	get_ints(ld, "Titlebar", "Top", &t->titlebar.top, 1, 0, THEME_MAX_THICK);
	get_ints(ld, "Titlebar", "Height", &t->titlebar.height, 1, 0,
		THEME_MAX_THICK);
	if ((e = find(ld, "Titlebar", "Width"))) {
		if (strcasecmp(e->value, "Title") == 0) {
			t->titlebar.fit_title = true;
		} else if (strcasecmp(e->value, "Full") != 0) {
			warnf(ld, e, "Titlebar Width: expected \"Full\" or "
				"\"Title\", got \"%s\"; skipped", e->value);
		}
	}
	struct theme_picture *tp = &t->titlebar.picture;
	if (!get_textures(ld, "Titlebar", tp)) {
		tp->focused = get_image(ld, "Titlebar", "Focused");
	}
	if (tp->focused) {
		tp->unfocused = get_image(ld, "Titlebar", "Unfocused");
		if (!tp->unfocused) {
			tp->unfocused = tp->focused;
		}
		tp->attention = get_image(ld, "Titlebar", "Attention");
		if (!tp->attention) {
			tp->attention = tp->focused;
		}
		get_fill(ld, "Titlebar", tp->fill);
		get_box(ld, "Titlebar", "Slice", &tp->slice, THEME_MAX_IMAGE_SIDE);
		fit_slice(ld, "Titlebar", &tp->slice, tp->focused, t->image_scale);
	}

	/* Title text: by default inside the titlebar. */
	t->title.left = t->titlebar.left + 6;
	t->title.right = t->titlebar.right + 6;
	t->title.middle = t->titlebar.top + t->titlebar.height / 2;
	get_ints(ld, "Title", "Left", &t->title.left, 1, 0, THEME_MAX_LENGTH);
	get_ints(ld, "Title", "Right", &t->title.right, 1, 0, THEME_MAX_LENGTH);
	get_ints(ld, "Title", "Middle", &t->title.middle, 1, 0, THEME_MAX_THICK);
	if ((e = find(ld, "Title", "Align"))) {
		if (strcasecmp(e->value, "Left") == 0) {
			t->title.align = THEME_ALIGN_LEFT;
		} else if (strcasecmp(e->value, "Center") == 0 ||
				strcasecmp(e->value, "Center") == 0) {
			t->title.align = THEME_ALIGN_CENTER;
		} else if (strcasecmp(e->value, "Right") == 0) {
			t->title.align = THEME_ALIGN_RIGHT;
		} else {
			warnf(ld, e, "Title Align: expected Left, Center or Right, "
				"got \"%s\"; skipped", e->value);
		}
	}

	for (int i = 0; i < THEME_BUTTON_KINDS; i++) {
		load_button(ld, i);
	}

	/* Resize zones: by default just inside the outer edge. */
	t->resize.sides = (struct theme_box){0, 0, 0, 0};
	t->resize.outside = (struct theme_box){0, 0, 0, 0};
	t->resize.inside = (struct theme_box){4, 4, 4, 4};
	get_box(ld, "Resize", "Sides", &t->resize.sides, THEME_MAX_THICK);
	get_box(ld, "Resize", "Outside", &t->resize.outside, THEME_MAX_THICK);
	get_box(ld, "Resize", "Inside", &t->resize.inside, THEME_MAX_THICK);
	get_ints(ld, "Resize", "Corner", &t->resize.corner, 1, 0, THEME_MAX_THICK);
}

/* Very thin resize zones are widened so a window can always be resized. */
static void widen_resize_zones(struct theme *t) {
	int *side = &t->resize.sides.left, *out = &t->resize.outside.left,
		*in = &t->resize.inside.left;
	for (int i = 0; i < 4; i++) {
		int room = side[i] < THEME_MIN_GRAB ? side[i] : THEME_MIN_GRAB;
		if (out[i] < room) {
			out[i] = room;
		}
		if (in[i] < THEME_MIN_GRAB) {
			in[i] = THEME_MIN_GRAB;
		}
	}
	if (t->resize.corner < 2 * THEME_MIN_GRAB) {
		t->resize.corner = 2 * THEME_MIN_GRAB;
	}
}

/* A copy of look that owns its own reference to the picture. */
static struct theme_look share_look(const struct theme_look *look) {
	struct theme_look copy = *look;
	if (copy.picture) {
		cairo_surface_reference(copy.picture);
	}
	return copy;
}

/* get_look, for a block the theme may leave out: only if it is there, so a
 * picture shared from the popup stays. */
static void get_look_if(struct loader *ld, const char *section,
		struct theme_look *look) {
	if (conf_has_section(ld->conf, section)) {
		get_look(ld, section, look);
	}
}

static void load_menu(struct loader *ld) {
	struct theme *t = ld->theme;
	const struct conf_entry *e;
	/* Fonts and the arrow, before anything can fail. */
	t->menu.font = get_font(ld, "Menu", t->popup.font);
	t->menu.title_font = get_font(ld, "Menu.Title", "Sans Bold 10");
	e = find(ld, "Menu", "Arrow");
	t->menu.arrow = strdup(e ? e->value : "\u25B8");
	if (strlen(t->menu.arrow) > 32) {
		warnf(ld, e, "Menu Arrow: at most 32 bytes; skipped");
		free(t->menu.arrow);
		t->menu.arrow = strdup("\u25B8");
	}
	e = find(ld, "Menu", "Mark");
	free(t->menu.mark);
	t->menu.mark = strdup(e ? e->value : "\u2713");
	if (strlen(t->menu.mark) > 32) {
		warnf(ld, e, "Menu Mark: at most 32 bytes; skipped");
		free(t->menu.mark);
		t->menu.mark = strdup("\u2713");
	}
	/* Parts the theme has no block for are drawn as its popup. */
	if (!conf_has_section(ld->conf, "Menu")) {
		t->menu.look = share_look(&t->popup.look);
	}
	if (!conf_has_section(ld->conf, "Menu.Item")) {
		t->menu.item.look = share_look(&t->popup.item.look);
		t->menu.item.text = t->popup.item.text;
		t->menu.item_padding = t->popup.item_padding;
	}
	if (!conf_has_section(ld->conf, "Menu.Selected")) {
		t->menu.selected.look = share_look(&t->popup.selected.look);
		t->menu.selected.text = t->popup.selected.text;
	}
	get_box(ld, "Menu", "Padding", &t->menu.padding, THEME_MAX_THICK);
	get_look_if(ld, "Menu", &t->menu.look);
	get_ints(ld, "Menu", "Overlap", &t->menu.overlap, 1, 0, THEME_MAX_THICK);
	get_ints(ld, "Menu", "IconSize", &t->menu.icon_size, 1, 0,
		THEME_MAX_ICON_SIZE);
	if ((e = find(ld, "Menu", "Underline"))) {
		if (strcasecmp(e->value, "yes") == 0) {
			t->menu.underline = true;
		} else if (strcasecmp(e->value, "no") == 0) {
			t->menu.underline = false;
		} else {
			warnf(ld, e, "Menu Underline: expected yes or no, got \"%s\"; "
				"skipped", e->value);
		}
	}
	get_box(ld, "Menu.Item", "Padding", &t->menu.item_padding, THEME_MAX_THICK);
	get_color(ld, "Menu.Item", "Text", &t->menu.item.text);
	get_look_if(ld, "Menu.Item", &t->menu.item.look);
	get_color(ld, "Menu.Selected", "Text", &t->menu.selected.text);
	get_look_if(ld, "Menu.Selected", &t->menu.selected.look);
	get_box(ld, "Menu.Title", "Padding", &t->menu.title_padding,
		THEME_MAX_THICK);
	get_color(ld, "Menu.Title", "Text", &t->menu.title.text);
	get_look_if(ld, "Menu.Title", &t->menu.title.look);
	get_box(ld, "Menu.Separator", "Padding", &t->menu.separator_padding,
		THEME_MAX_THICK);
	get_color(ld, "Menu.Separator", "Text", &t->menu.separator.text);
	get_ints(ld, "Menu.Separator", "Height", &t->menu.separator_height, 1, 0,
		THEME_MAX_THICK);
	get_look_if(ld, "Menu.Separator", &t->menu.separator.look);
}

/* After load_menu: parts the theme has no block for are drawn as its
 * menu's. */
static void load_dialog(struct loader *ld) {
	struct theme *t = ld->theme;
	t->dialog.font = get_font(ld, "Dialog", t->menu.font);
	t->dialog.title_font = get_font(ld, "Dialog.Title", t->menu.title_font);
	if (!conf_has_section(ld->conf, "Dialog")) {
		t->dialog.look = share_look(&t->menu.look);
		/* Its picture's edges need the room the menu gives them. */
		const struct theme_box *room = &t->menu.padding;
		struct theme_box *pad = &t->dialog.padding;
		pad->left = pad->left < room->left ? room->left : pad->left;
		pad->top = pad->top < room->top ? room->top : pad->top;
		pad->right = pad->right < room->right ? room->right : pad->right;
		pad->bottom = pad->bottom < room->bottom ? room->bottom :
			pad->bottom;
	}
	if (!conf_has_section(ld->conf, "Dialog.Title")) {
		t->dialog.title.look = share_look(&t->menu.title.look);
		t->dialog.title.text = t->menu.title.text;
		t->dialog.title_padding = t->menu.title_padding;
	}
	if (!conf_has_section(ld->conf, "Dialog.Item")) {
		t->dialog.item.look = share_look(&t->menu.item.look);
		t->dialog.item.text = t->menu.item.text;
		t->dialog.item_padding = t->menu.item_padding;
	}
	if (!conf_has_section(ld->conf, "Dialog.Selected")) {
		t->dialog.selected.look = share_look(&t->menu.selected.look);
		t->dialog.selected.text = t->menu.selected.text;
	}
	get_box(ld, "Dialog", "Padding", &t->dialog.padding, THEME_MAX_THICK);
	get_ints(ld, "Dialog", "Width", &t->dialog.width, 1, 0, 100000);
	if (t->dialog.width < 100 || t->dialog.width > 4000) {
		warnf(ld, find(ld, "Dialog", "Width"), "Dialog Width: from 100 "
			"to 4000; 480 used");
		t->dialog.width = 480;
	}
	get_ints(ld, "Dialog", "Spacing", &t->dialog.spacing, 1, 0,
		THEME_MAX_THICK);
	get_look_if(ld, "Dialog", &t->dialog.look);
	get_box(ld, "Dialog.Title", "Padding", &t->dialog.title_padding,
		THEME_MAX_THICK);
	get_color(ld, "Dialog.Title", "Text", &t->dialog.title.text);
	get_look_if(ld, "Dialog.Title", &t->dialog.title.look);
	get_box(ld, "Dialog.Input", "Padding", &t->dialog.input_padding,
		THEME_MAX_THICK);
	get_color(ld, "Dialog.Input", "Text", &t->dialog.input.text);
	t->dialog.cursor = t->dialog.input.text;
	get_color(ld, "Dialog.Input", "Cursor", &t->dialog.cursor);
	get_look_if(ld, "Dialog.Input", &t->dialog.input.look);
	get_box(ld, "Dialog.Item", "Padding", &t->dialog.item_padding,
		THEME_MAX_THICK);
	get_color(ld, "Dialog.Item", "Text", &t->dialog.item.text);
	get_look_if(ld, "Dialog.Item", &t->dialog.item.look);
	get_color(ld, "Dialog.Selected", "Text", &t->dialog.selected.text);
	get_look_if(ld, "Dialog.Selected", &t->dialog.selected.look);
}

/* A theme from the entries in ld->conf. */
static struct theme *load_theme(struct loader *ld_) {
	struct loader ld = *ld_;
	struct theme *t = calloc(1, sizeof(*t));
	ld.theme = t;
	set_builtin_layout(t);
	t->image_scale = 1;
	const struct conf_entry *e = find(&ld, "Theme", "Name");
	t->name = strdup(e ? e->value : ld.dir);
	if ((e = find(&ld, "Theme", "Format")) && strcmp(e->value, "1") != 0 &&
			strcmp(e->value, "2") != 0) {
		warnf(&ld, e, "Theme Format \"%s\" is newer than this "
			"VisiWM understands (2); loading what it can", e->value);
	}
	t->title.font = get_font(&ld, "Title", "Sans Bold 10");
	get_title_shadow(&ld, t);
	t->shadow.color = (struct theme_color){0, 0, 0, 0.5};
	get_shadow(&ld, t);
	get_blur(&ld, t);
	t->popup.font = get_font(&ld, "Popup", "Sans 11");

	load_frame(&ld);
	/* After the frame, which sets ImageScale and may reset the layout and
	 * these colors. */
	get_color(&ld, "Title", "Focused", &t->title.focused);
	get_color(&ld, "Title", "Unfocused", &t->title.unfocused);
	t->title.attention = t->title.focused;
	get_color(&ld, "Title", "Attention", &t->title.attention);
	get_box(&ld, "Popup", "Padding", &t->popup.padding, THEME_MAX_THICK);
	get_color(&ld, "Popup", "Text", &t->popup.text);
	get_ints(&ld, "Popup", "Spacing", &t->popup.spacing, 1, 0, THEME_MAX_THICK);
	get_look(&ld, "Popup", &t->popup.look);
	t->popup.item.text = t->popup.text;
	get_box(&ld, "Popup.Item", "Padding", &t->popup.item_padding,
		THEME_MAX_THICK);
	get_color(&ld, "Popup.Item", "Text", &t->popup.item.text);
	get_look(&ld, "Popup.Item", &t->popup.item.look);
	get_ints(&ld, "Popup.Item", "IconSize", &t->popup.icon_size, 1, 0, 256);
	get_color(&ld, "Popup.Selected", "Text", &t->popup.selected.text);
	get_look(&ld, "Popup.Selected", &t->popup.selected.look);
	int size[2];
	if (get_ints(&ld, "Popup.Cell", "Size", size, 2, 1, THEME_MAX_THICK)) {
		t->popup.cell_width = size[0];
		t->popup.cell_height = size[1];
	}
	get_ints(&ld, "Popup.Cell", "Gap", &t->popup.cell_gap, 1, 0,
		THEME_MAX_THICK);
	get_look(&ld, "Popup.Cell", &t->popup.cell);
	get_look(&ld, "Popup.CurrentCell", &t->popup.current_cell);
	load_outline(&ld, t);
	load_menu(&ld);
	load_dialog(&ld);
	load_menu_title(&ld, t);
	load_lock(&ld, t);
	load_bar(&ld, t);
	load_start_menu(&ld, t);
	load_bar_panel(&ld, t);
	load_calendar(&ld, t);
	load_browser(&ld, t);
	load_overview(&ld, t);
	load_status_panel(&ld, t);
	load_notifications(&ld, t);
	widen_resize_zones(t);
	set_builtin_wallpaper(t);
	load_wallpaper(&ld);
	load_gtk(&ld);
	load_terminal(&ld);
	return t;
}

/* One part of the bar, from section if the theme has it, else a copy of
 * base (look, padding and text). state: no Padding key of its own. */
static void get_bar_item(struct loader *ld, const char *section, bool state,
		const struct theme_bar_item *base, struct theme_bar_item *out) {
	*out = *base;
	out->look = share_look(&base->look);
	if (!ld || !conf_has_section(ld->conf, section)) {
		return;
	}
	if (out->look.picture) {
		cairo_surface_destroy(out->look.picture);
	}
	out->look = (struct theme_look){0};
	get_look(ld, section, &out->look);
	if (!state) {
		get_box(ld, section, "Padding", &out->padding, THEME_MAX_THICK);
	}
	get_color(ld, section, "Text", &out->text);
}

/* The look under the pointer: section, else base tinted. */
static void get_hover(struct loader *ld, const char *section,
		const struct theme_bar_item *base, struct theme_bar_item *out) {
	get_bar_item(ld, section, true, base, out);
	out->tint = !ld || !conf_has_section(ld->conf, section);
}

/* A few words to show, or otherwise if the theme doesn't say. */
static char *get_label(struct loader *ld, const char *section,
		const char *key, const char *otherwise) {
	const struct conf_entry *e = ld ? find(ld, section, key) : NULL;
	if (e && strlen(e->value) > 64) {
		warnf(ld, e, "%s %s: at most 64 bytes; skipped", section, key);
		e = NULL;
	}
	return strdup(e ? e->value : otherwise);
}

/* The full path of a folder in the theme that section's Icons names, or
 * NULL. */
static char *get_icons(struct loader *ld, const char *section) {
	const struct conf_entry *e = ld ? find(ld, section, "Icons") : NULL;
	if (!e || !e->value[0]) {
		return NULL;
	}
	if (e->value[0] == '/' || strstr(e->value, "..")) {
		warnf(ld, e, "%s Icons: \"%s\" must be a folder in the theme's "
			"folder; skipped", section, e->value);
		return NULL;
	}
	size_t n = strlen(ld->dir) + strlen(e->value) + 2;
	char *path = malloc(n);
	snprintf(path, n, "%s/%s", ld->dir, e->value);
	return path;
}

/* The parts of a menu's title that answer to the pointer. After load_menu.
 * ld is NULL for the built-in theme. */
static void load_menu_title(struct loader *ld, struct theme *t) {
	const struct theme_bar_item title = {t->menu.title.look,
		t->menu.title_padding, t->menu.title.text, false};
	/* Just the title, unless the theme asks for something else. */
	get_bar_item(ld, "Menu.Title.Hover", true, &title, &t->menu.title_hover);
	t->menu.close = get_label(ld, "Menu.Title", "Close", "\u00d7");
	struct theme_bar_item base = {{0}, t->menu.item_padding,
		t->menu.separator.text, false};
	get_bar_item(ld, "Menu.Heading", false, &base, &t->menu.heading);
	t->menu.heading_font = ld ? get_font(ld, "Menu.Heading", t->menu.font) :
		strdup(t->menu.font);
	base.text = t->menu.item.text;
	base.text.a *= 0.5;
	get_bar_item(ld, "Menu.Note", false, &base, &t->menu.note);
}

/* After the popup, whose colors it takes unless the theme says otherwise:
 * the chosen row's, or if that's a picture or faint, the text's. ld is NULL
 * for the built-in theme. */
static void load_outline(struct loader *ld, struct theme *t) {
	const struct theme_look *row = &t->popup.selected.look;
	t->outline.border_width = 3;
	t->outline.border_color = !row->picture && row->background.a >= 0.5 ?
		row->background : t->popup.text;
	t->outline.border_color.a = 1;
	if (ld) {
		get_look(ld, "Outline", &t->outline);
	}
}

/* The one color that stands for a look: its picture's average, or its
 * background. otherwise if it has neither. Always opaque. */
static struct theme_color look_color(const struct theme_look *look,
		struct theme_color otherwise) {
	struct theme_color c = look->background.a > 0 ? look->background :
		otherwise;
	cairo_surface_t *s = look->picture;
	if (s && cairo_image_surface_get_format(s) == CAIRO_FORMAT_ARGB32) {
		cairo_surface_flush(s);
		const unsigned char *data = cairo_image_surface_get_data(s);
		int w = cairo_image_surface_get_width(s);
		int h = cairo_image_surface_get_height(s);
		int stride = cairo_image_surface_get_stride(s);
		uint64_t sum[4] = {0};
		for (int y = 0; data && y < h; y++) {
			const uint32_t *row = (const uint32_t *)(data + y * stride);
			for (int x = 0; x < w; x++) {
				for (int i = 0; i < 4; i++) {
					sum[i] += row[x] >> (8 * i) & 0xff;
				}
			}
		}
		if (sum[3] > 0) {  /* premultiplied, so this weighs by opacity */
			double a = sum[3];
			c = (struct theme_color){sum[2] / a, sum[1] / a, sum[0] / a, 1};
		}
	}
	c.a = 1;
	return c;
}

/* After the popup and the menu, whose colors the lock screen takes unless
 * the theme says otherwise. ld is NULL for the built-in theme. */
static void load_lock(struct loader *ld, struct theme *t) {
	t->lock.color = (struct theme_color){0, 0, 0, 1};
	t->lock.abandoned = (struct theme_color){0.3, 0, 0, 1};
	t->lock.wallpaper = true;
	t->lock.blur = 24;
	t->lock.radius = 90;
	t->lock.thickness = 8;
	t->lock.text = t->popup.text;
	t->lock.fill = look_color(&t->popup.look, t->lock.color);
	t->lock.fill.a = 0.85;
	t->lock.ring = t->popup.text;
	t->lock.ring.a = 0.25;
	t->lock.key = look_color(&t->menu.selected.look, t->popup.text);
	t->lock.erase = t->popup.text;
	t->lock.wrong = (struct theme_color){0.85, 0.25, 0.2, 1};
	t->lock.font = ld ? get_font(ld, "Lock", t->popup.font) :
		strdup(t->popup.font);
	if (ld) {
		get_color(ld, "Lock", "Colour", &t->lock.color);
		get_color(ld, "Lock", "Color", &t->lock.color);
		get_color(ld, "Lock", "Abandoned", &t->lock.abandoned);
	}
	/* Nothing may show through. */
	t->lock.color.a = t->lock.abandoned.a = 1;
	t->lock.shade = t->lock.color;
	t->lock.shade.a = 0.4;
	if (!ld) {
		return;
	}
	static const char *const words[] = {"no", "yes"};
	int word = get_word(ld, "Lock", "Wallpaper", words, 2, "yes or no");
	if (word >= 0) {
		t->lock.wallpaper = word == 1;
	}
	get_ints(ld, "Lock", "Blur", &t->lock.blur, 1, 0, 64);
	get_ints(ld, "Lock", "Radius", &t->lock.radius, 1, 10, 400);
	get_ints(ld, "Lock", "Thickness", &t->lock.thickness, 1, 1, 100);
	get_color(ld, "Lock", "Shade", &t->lock.shade);
	get_color(ld, "Lock", "Fill", &t->lock.fill);
	get_color(ld, "Lock", "Ring", &t->lock.ring);
	get_color(ld, "Lock", "Text", &t->lock.text);
	get_color(ld, "Lock", "Key", &t->lock.key);
	get_color(ld, "Lock", "Erase", &t->lock.erase);
	get_color(ld, "Lock", "Wrong", &t->lock.wrong);
}

/* After load_menu. ld is NULL for the built-in theme. */
static void load_bar(struct loader *ld, struct theme *t) {
	t->bar.font = ld ? get_font(ld, "Bar", t->menu.font) :
		strdup(t->menu.font);
	t->bar.clock_font = ld ? get_font(ld, "Bar.Clock", t->bar.font) :
		strdup(t->bar.font);
	t->bar.start_label = get_label(ld, "Bar.Start", "Label", "Menu");
	t->bar.padding = (struct theme_box){2, 2, 2, 2};
	t->bar.spacing = 4;
	t->bar.reserve = -1;
	t->bar.task_width = 220;
	t->bar.text = t->popup.text;
	if (ld && conf_has_section(ld->conf, "Bar")) {
		get_look(ld, "Bar", &t->bar.look);
	} else {
		t->bar.look = share_look(&t->popup.look);
	}
	if (ld) {
		get_box(ld, "Bar", "Padding", &t->bar.padding, THEME_MAX_THICK);
		get_color(ld, "Bar", "Text", &t->bar.text);
		get_ints(ld, "Bar", "Height", &t->bar.height, 1, 0, 512);
		get_ints(ld, "Bar", "Spacing", &t->bar.spacing, 1, 0, THEME_MAX_THICK);
		get_ints(ld, "Bar", "Reserve", &t->bar.reserve, 1, 0, THEME_MAX_LENGTH);
		get_ints(ld, "Bar.Start", "Width", &t->bar.start_width, 1, 0,
			THEME_MAX_LENGTH);
		get_ints(ld, "Bar.Task", "Width", &t->bar.task_width, 1, 0,
			THEME_MAX_LENGTH);
		get_ints(ld, "Bar.Task", "IconSize", &t->bar.task_icon_size, 1, 0,
			256);
	}
	if (t->bar.task_width < 16) {
		t->bar.task_width = 16;
	}
	const struct theme_bar_item item = {t->menu.item.look,
		t->menu.item_padding, t->menu.item.text, false};
	const struct theme_bar_item selected = {t->menu.selected.look,
		t->menu.item_padding, t->menu.selected.text, false};
	struct theme_bar_item base;
	get_bar_item(ld, "Bar.Start", false, &item, &t->bar.start);
	get_hover(ld, "Bar.Start.Hover", &t->bar.start, &t->bar.start_hover);
	get_bar_item(ld, "Bar.Workspace", false, &item, &t->bar.workspace);
	base = selected;
	base.padding = t->bar.workspace.padding;
	get_bar_item(ld, "Bar.Workspace.Current", true, &base,
		&t->bar.workspace_current);
	get_hover(ld, "Bar.Workspace.Current.Hover", &t->bar.workspace_current,
		&t->bar.workspace_current_hover);
	get_hover(ld, "Bar.Workspace.Hover", &t->bar.workspace,
		&t->bar.workspace_hover);
	get_bar_item(ld, "Bar.Task", false, &item, &t->bar.task);
	base.padding = t->bar.task.padding;
	get_bar_item(ld, "Bar.Task.Focused", true, &base, &t->bar.task_focused);
	base = t->bar.task;
	base.text.a /= 2;
	get_bar_item(ld, "Bar.Task.Iconified", true, &base,
		&t->bar.task_iconified);
	get_hover(ld, "Bar.Task.Hover", &t->bar.task, &t->bar.task_hover);
	get_hover(ld, "Bar.Task.Focused.Hover", &t->bar.task_focused,
		&t->bar.task_focused_hover);
	if (ld && conf_has_section(ld->conf, "Bar.Task.Iconified.Hover")) {
		get_hover(ld, "Bar.Task.Iconified.Hover", &t->bar.task_iconified,
			&t->bar.task_iconified_hover);
	} else {
		t->bar.task_iconified_hover = t->bar.task_hover;
		t->bar.task_iconified_hover.look =
			share_look(&t->bar.task_hover.look);
	}
	base = (struct theme_bar_item){{0}, t->menu.item_padding, t->bar.text,
		false};
	get_bar_item(ld, "Bar.Clock", false, &base, &t->bar.clock);
	get_hover(ld, "Bar.Clock.Hover", &t->bar.clock, &t->bar.clock_hover);
	base.padding = (struct theme_box){2, 2, 2, 2};
	get_bar_item(ld, "Bar.Tray", false, &base, &t->bar.tray);
	get_hover(ld, "Bar.Tray.Hover", &t->bar.tray, &t->bar.tray_hover);
	base.padding = t->bar.tray.padding;
	base.look = t->bar.tray.look;
	base.text = t->bar.tray.text;
	get_bar_item(ld, "Bar.Status", false, &base, &t->bar.status);
	get_hover(ld, "Bar.Status.Hover", &t->bar.status, &t->bar.status_hover);
	get_bar_item(ld, "Bar.Shortcut", false, &base, &t->bar.shortcut);
	get_hover(ld, "Bar.Shortcut.Hover", &t->bar.shortcut,
		&t->bar.shortcut_hover);
	if (ld) {
		get_ints(ld, "Bar.Tray", "IconSize", &t->bar.tray_icon_size, 1, 0, 256);
		t->bar.status_icon_size = t->bar.tray_icon_size;
		get_ints(ld, "Bar.Status", "IconSize", &t->bar.status_icon_size, 1, 0,
			256);
		t->bar.shortcut_icon_size = t->bar.tray_icon_size;
		get_ints(ld, "Bar.Shortcut", "IconSize", &t->bar.shortcut_icon_size,
			1, 0, 256);
	}
	t->bar.status_icons = get_icons(ld, "Bar.Status");
	/* A clock with a box of its own already stands apart. */
	const struct theme_look *clock = &t->bar.clock.look;
	bool boxed = clock->picture || clock->background.a > 0 ||
		clock->background_to.a > 0 || clock->border_width > 0;
	t->bar.separator_width = boxed ? 0 : 2;
	t->bar.separator_padding = (struct theme_box){0, 4, 0, 4};
	if (ld && conf_has_section(ld->conf, "Bar.Separator")) {
		t->bar.separator_width = 2;
		get_look(ld, "Bar.Separator", &t->bar.separator);
		get_box(ld, "Bar.Separator", "Padding", &t->bar.separator_padding,
			THEME_MAX_THICK);
		get_ints(ld, "Bar.Separator", "Width", &t->bar.separator_width, 1, 0,
			64);
	} else {
		/* Not a Picture: that one is drawn to lie flat. */
		const struct theme_look *menu = &t->menu.separator.look;
		t->bar.separator = menu->picture ?
			(struct theme_look){0} : *menu;
	}
}

static int max_int(int a, int b) {
	return a > b ? a : b;
}

/* At least this much room on each side. */
static void widen_box(struct theme_box *b, int across, int down) {
	b->left = b->left < across ? across : b->left;
	b->right = b->right < across ? across : b->right;
	b->top = b->top < down ? down : b->top;
	b->bottom = b->bottom < down ? down : b->bottom;
}

/* A look borrowed from the menus: round corners, if it is drawn in code and
 * the theme didn't choose. */
static struct theme_look rounded(struct theme_look look, int radius) {
	if (!look.picture && !look.radius_set && look.radius == 0) {
		look.radius = radius;
	}
	return look;
}

/* The look of one of the bar's panels. One that names no Background or
 * Picture of its own keeps the menus', with whatever else it sets (a border,
 * a Radius) on top, so a block that only sets a size isn't see-through. */
static struct theme_look panel_look(struct loader *ld, const char *section,
		const struct theme_look *menu, int radius) {
	struct theme_look look = {0};
	if (ld && (find(ld, section, "Background") ||
			find(ld, section, "BackgroundTo") ||
			find(ld, section, "Picture"))) {
		get_look(ld, section, &look);
		return look;
	}
	look = share_look(menu);
	if (ld) {
		get_texture(ld, section, &look);
		look.radius_set = look.radius_set || find(ld, section, "Radius");
		get_ints(ld, section, "Radius", &look.radius, 1, 0, THEME_MAX_THICK);
	}
	return rounded(look, radius);
}

/* After load_menu and load_dialog. ld is NULL for the built-in theme.
 * What the theme leaves out is drawn as its menus are, but roomier and with
 * round corners: a panel, not a list of lines. */
static void load_start_menu(struct loader *ld, struct theme *t) {
	t->start_menu.font = ld ? get_font(ld, "StartMenu", t->menu.font) :
		strdup(t->menu.font);
	t->start_menu.header_font = ld ? get_font(ld, "StartMenu.Header",
		t->menu.title_font) : strdup(t->menu.title_font);
	t->start_menu.header_label = get_label(ld, "StartMenu.Header", "Label",
		"VisiWM");
	t->start_menu.search_hint = get_label(ld, "StartMenu.Search", "Hint",
		"Type to search");
	t->start_menu.padding = t->menu.padding;
	widen_box(&t->start_menu.padding, 10, 10);
	t->start_menu.text = t->menu.item.text;
	t->start_menu.width = 540;
	t->start_menu.height = 540;
	t->start_menu.icons = get_icons(ld, "StartMenu");
	t->start_menu.search_icon_size = 16;
	t->start_menu.category_icon_size = 16;
	t->start_menu.button_icon_size = 16;
	t->start_menu.separator_padding = t->menu.separator_padding;
	t->start_menu.separator_height = t->menu.separator_height;
	if (ld && conf_has_section(ld->conf, "StartMenu.Separator")) {
		get_look(ld, "StartMenu.Separator", &t->start_menu.separator);
	} else {
		t->start_menu.separator = share_look(&t->menu.separator.look);
	}
	t->start_menu.spacing = 8;
	t->start_menu.categories_width = 150;
	t->start_menu.columns = 1;
	t->start_menu.icon_size = 24;
	t->start_menu.footer_spacing = 4;
	t->start_menu.scrollbar_width = 6;
	t->start_menu.look = panel_look(ld, "StartMenu", &t->menu.look, 10);
	if (ld) {
		get_box(ld, "StartMenu", "Padding", &t->start_menu.padding,
			THEME_MAX_THICK);
		get_color(ld, "StartMenu", "Text", &t->start_menu.text);
		get_ints(ld, "StartMenu", "Width", &t->start_menu.width, 1, 160,
			4000);
		get_ints(ld, "StartMenu", "Height", &t->start_menu.height, 1, 120,
			4000);
		get_ints(ld, "StartMenu", "Spacing", &t->start_menu.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "StartMenu", "Gap", &t->start_menu.gap, 1, 0,
			THEME_MAX_THICK);
		get_box(ld, "StartMenu.Separator", "Padding",
			&t->start_menu.separator_padding, THEME_MAX_THICK);
		get_ints(ld, "StartMenu.Separator", "Height",
			&t->start_menu.separator_height, 1, 0, 64);
		get_ints(ld, "StartMenu.Search", "IconSize",
			&t->start_menu.search_icon_size, 1, 0, 256);
		get_ints(ld, "StartMenu.Category", "IconSize",
			&t->start_menu.category_icon_size, 1, 0, 256);
		get_ints(ld, "StartMenu.Button", "IconSize",
			&t->start_menu.button_icon_size, 1, 0, 256);
		get_ints(ld, "StartMenu.Header", "Height",
			&t->start_menu.header_height, 1, 0, 512);
		get_ints(ld, "StartMenu.Categories", "Width",
			&t->start_menu.categories_width, 1, 0, 2000);
		get_ints(ld, "StartMenu.Apps", "Columns", &t->start_menu.columns, 1,
			1, 16);
		get_ints(ld, "StartMenu.App", "IconSize", &t->start_menu.icon_size,
			1, 0, 256);
		get_ints(ld, "StartMenu.Footer", "Height",
			&t->start_menu.footer_height, 1, 0, 512);
		get_ints(ld, "StartMenu.Footer", "Spacing",
			&t->start_menu.footer_spacing, 1, 0, THEME_MAX_THICK);
		get_ints(ld, "StartMenu.Scrollbar", "Width",
			&t->start_menu.scrollbar_width, 1, 0, 64);
	}
	const struct theme_color text = t->start_menu.text;
	const struct theme_bar_item none = {.text = text};
	struct theme_bar_item title = {t->menu.title.look,
		t->menu.title_padding, t->menu.title.text, false};
	if (!title.look.picture) {
		title.look = (struct theme_look){0};  /* a strip looks out of place */
	}
	struct theme_bar_item input = {rounded(t->dialog.input.look, 6),
		t->dialog.input_padding, t->dialog.input.text, false};
	struct theme_bar_item item = {rounded(t->menu.item.look, 6),
		t->menu.item_padding, text, false};
	/* A Padding that the theme chose stays as it is. */
	if (!ld || !find(ld, "Menu.Title", "Padding")) {
		widen_box(&title.padding, 10, 5);
	}
	if (!ld || !find(ld, "Dialog.Input", "Padding")) {
		widen_box(&input.padding, 10, 7);
	}
	if (!ld || (!find(ld, "Menu.Item", "Padding") &&
			(conf_has_section(ld->conf, "Menu.Item") ||
			!find(ld, "Popup.Item", "Padding")))) {
		widen_box(&item.padding, 10, 5);
	}
	const struct theme_bar_item selected = {rounded(t->menu.selected.look, 6),
		item.padding, t->menu.selected.text, false};
	get_bar_item(ld, "StartMenu.Header", false, &title,
		&t->start_menu.header);
	get_bar_item(ld, "StartMenu.Search", false, &input,
		&t->start_menu.search);
	t->start_menu.search_cursor = t->start_menu.search.text;
	t->start_menu.search_hint_text = t->start_menu.search.text;
	t->start_menu.search_hint_text.a /= 2;
	if (ld) {
		get_color(ld, "StartMenu.Search", "Cursor",
			&t->start_menu.search_cursor);
		get_color(ld, "StartMenu.Search", "HintText",
			&t->start_menu.search_hint_text);
	}
	get_bar_item(ld, "StartMenu.Categories", false, &none,
		&t->start_menu.categories);
	get_bar_item(ld, "StartMenu.Apps", false, &none, &t->start_menu.apps);
	get_bar_item(ld, "StartMenu.Footer", false, &none,
		&t->start_menu.footer);

	struct theme_bar_item base = selected;
	get_bar_item(ld, "StartMenu.Category", false, &item,
		&t->start_menu.category);
	base.padding = t->start_menu.category.padding;
	get_bar_item(ld, "StartMenu.Category.Selected", true, &base,
		&t->start_menu.category_selected);
	get_hover(ld, "StartMenu.Category.Hover", &t->start_menu.category,
		&t->start_menu.category_hover);
	get_hover(ld, "StartMenu.Category.Selected.Hover",
		&t->start_menu.category_selected,
		&t->start_menu.category_selected_hover);
	get_bar_item(ld, "StartMenu.App", false, &item, &t->start_menu.app);
	base.padding = t->start_menu.app.padding;
	get_bar_item(ld, "StartMenu.App.Selected", true, &base,
		&t->start_menu.app_selected);
	get_hover(ld, "StartMenu.App.Hover", &t->start_menu.app,
		&t->start_menu.app_hover);
	get_hover(ld, "StartMenu.App.Selected.Hover",
		&t->start_menu.app_selected, &t->start_menu.app_selected_hover);
	get_bar_item(ld, "StartMenu.Button", false, &item,
		&t->start_menu.button);
	base.padding = t->start_menu.button.padding;
	get_bar_item(ld, "StartMenu.Button.Hover", true, &base,
		&t->start_menu.button_hover);

	if (ld && conf_has_section(ld->conf, "StartMenu.Scrollbar")) {
		get_look(ld, "StartMenu.Scrollbar", &t->start_menu.scrollbar);
	}
	if (ld && conf_has_section(ld->conf, "StartMenu.Scrollbar.Thumb")) {
		get_look(ld, "StartMenu.Scrollbar.Thumb", &t->start_menu.thumb.look);
	} else {
		t->start_menu.thumb.look.background = text;
		t->start_menu.thumb.look.background.a /= 2;
		t->start_menu.thumb_round = true;
	}
	t->start_menu.thumb.text = text;
	get_hover(ld, "StartMenu.Scrollbar.Thumb.Hover", &t->start_menu.thumb,
		&t->start_menu.thumb_hover);
}

static void load_wallpaper(struct loader *ld) {
	struct theme *t = ld->theme;
	const struct conf_entry *e = find(ld, "Wallpaper", "Image");
	if (e && e->value[0]) {
		if (e->value[0] == '/' || strstr(e->value, "..")) {
			warnf(ld, e, "Wallpaper Image: \"%s\" must be a file in the "
				"theme's folder; skipped", e->value);
		} else {
			size_t n = strlen(ld->dir) + strlen(e->value) + 2;
			t->wallpaper.image = malloc(n);
			snprintf(t->wallpaper.image, n, "%s/%s", ld->dir, e->value);
		}
	}
	if ((e = find(ld, "Wallpaper", "Mode"))) {
		int m = wallpaper_parse_mode(e->value);
		if (m < 0) {
			warnf(ld, e, "Wallpaper Mode: expected Fill, Fit, Stretch, Tile "
				"or Center, got \"%s\"; skipped", e->value);
		} else {
			t->wallpaper.mode = m;
		}
	}
	if ((e = find(ld, "Wallpaper", "Focus")) &&
			!wallpaper_parse_focus(e->value, t->wallpaper.focus)) {
		warnf(ld, e, "Wallpaper Focus: expected \"X%% Y%%\", each 0 to "
			"100, got \"%s\"; skipped", e->value);
	}
	get_color(ld, "Wallpaper", "Colour", &t->wallpaper.color);
	get_color(ld, "Wallpaper", "Color", &t->wallpaper.color);
}

/* The name becomes a file name and a setting's value. */
static bool gtk_name_ok(const char *name) {
	return name[0] && name[0] != '.' && name[0] != '-' &&
		strlen(name) <= 100 && name[strspn(name, "abcdefghijklmnopqrstuvwxyz"
			"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._+-")] == '\0';
}

static void load_gtk(struct loader *ld) {
	struct theme *t = ld->theme;
	const struct conf_entry *e = find(ld, "Gtk", "Theme");
	if (e && !gtk_name_ok(e->value)) {
		warnf(ld, e, "Gtk Theme: \"%s\" is not a GTK theme's name; "
			"skipped", e->value);
	} else if (e) {
		t->gtk.name = strdup(e->value);
		char dir[4096];
		int n = snprintf(dir, sizeof(dir), "%s/gtk/%s", ld->dir, e->value);
		if (n > 0 && (size_t)n < sizeof(dir) && access(dir, R_OK) == 0) {
			t->gtk.dir = strdup(dir);
		}
	}
	if ((e = find(ld, "Gtk", "Colours")) || (e = find(ld, "Gtk", "Colors"))) {
		if (strcasecmp(e->value, "dark") == 0) {
			t->gtk.colors = strdup("dark");
		} else if (strcasecmp(e->value, "light") == 0) {
			t->gtk.colors = strdup("light");
		} else {
			warnf(ld, e, "Gtk Colors: expected Dark or Light, got "
				"\"%s\"; skipped", e->value);
		}
	}
}

/* The most of a GTK theme's CSS that is read for its colors. */
#define GTK_CSS_MAX (1024 * 1024)

/* The theme's own GTK theme's CSS, without comments; NULL if there is none.
 * Not a plain fopen: a theme's file may be a pipe, or endless. */
static char *read_gtk_css(const char *dir) {
	char path[4200];
	int n = snprintf(path, sizeof(path), "%s/gtk-3.0/gtk.css", dir);
	int fd = n > 0 && (size_t)n < sizeof(path) ?
		open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC) : -1;
	struct stat st;
	char *css = NULL;
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
			st.st_size <= GTK_CSS_MAX) {
		css = malloc(st.st_size + 1);
	}
	size_t len = 0;
	while (css && len < (size_t)st.st_size) {
		ssize_t got = read(fd, css + len, st.st_size - len);
		if (got <= 0) {
			break;
		}
		len += got;
	}
	if (fd >= 0) {
		close(fd);
	}
	if (!css) {
		return NULL;
	}
	css[len] = '\0';
	for (char *p = css; (p = strstr(p, "/*")); ) {
		char *end = strstr(p + 2, "*/");
		if (!end) {
			*p = '\0';
			break;
		}
		memset(p, ' ', end + 2 - p);
		p = end + 2;
	}
	return css;
}

/* The color CSS gives name with @define-color, straight or by another name.
 * Only "#rgb" and "#rrggbb" are read: the rest is GTK's to work out. */
static bool gtk_color(const char *css, const char *name, size_t name_len,
		int depth, struct theme_color *out) {
	static const char define[] = "@define-color";
	const char *value = NULL;
	for (const char *p = css; (p = strstr(p, define)); ) {
		p += sizeof(define) - 1;
		const char *word = p + strspn(p, " \t\r\n");
		size_t len = strcspn(word, " \t\r\n;");
		if (len == name_len && strncmp(word, name, len) == 0) {
			value = word + len; /* the last one counts */
		}
	}
	if (!value) {
		return false;
	}
	value += strspn(value, " \t\r\n");
	size_t len = strcspn(value, " \t\r\n;");
	if (value[0] == '@') {
		return depth > 0 &&
			gtk_color(css, value + 1, len - 1, depth - 1, out);
	}
	if (len == 4 && value[0] == '#') {
		const char full[] = {'#', value[1], value[1], value[2], value[2],
			value[3], value[3]};
		return parse_color(full, sizeof(full), out);
	}
	return len == 7 && parse_color(value, len, out);
}

static void load_terminal(struct loader *ld) {
	struct theme *t = ld->theme;
	/* In the order of enum theme_terminal_color. */
	static const struct {
		const char *key, *gtk;
	} colors[THEME_TERMINAL_COLORS] = {
		{"Background", "theme_base_color"},
		{"Text", "theme_text_color"},
		{"Cursor", NULL}, {"CursorText", NULL},
		{"Selection", "theme_selected_bg_color"},
		{"SelectionText", "theme_selected_fg_color"},
		{"Black", NULL}, {"Red", NULL}, {"Green", NULL}, {"Yellow", NULL},
		{"Blue", NULL}, {"Magenta", NULL}, {"Cyan", NULL}, {"White", NULL},
		{"BrightBlack", NULL}, {"BrightRed", NULL}, {"BrightGreen", NULL},
		{"BrightYellow", NULL}, {"BrightBlue", NULL},
		{"BrightMagenta", NULL}, {"BrightCyan", NULL}, {"BrightWhite", NULL},
	};
	/* Two numbers, not four: foot has one for both sides and one for the top
	 * and bottom. */
	int pad[2];
	if (get_ints(ld, "Terminal", "Padding", pad, 2, 0, THEME_MAX_THICK)) {
		t->terminal.pad_x = pad[0];
		t->terminal.pad_y = pad[1];
	}
	char *css = t->gtk.dir ? read_gtk_css(t->gtk.dir) : NULL;
	for (int i = 0; i < THEME_TERMINAL_COLORS; i++) {
		struct theme_color c = {.a = -1};
		get_color(ld, "Terminal", colors[i].key, &c);
		if (c.a < 0 && css && colors[i].gtk) {
			gtk_color(css, colors[i].gtk, strlen(colors[i].gtk), 8, &c);
		}
		if (c.a >= 0) {
			t->terminal.color[i] = c;
			t->terminal.set[i] = true;
		}
	}
	free(css);
}

/* The sections a Variant block empties: those it has a block for with nothing
 * in it at all. "Buttons { Maximize { } }" in a variant takes the Maximize
 * button away. Paths without the prefix, owned by c, in *out, an array to
 * free; returns how many. Found once for a variant, as it searches all of c
 * for each block. */
static size_t find_emptied(const struct conf *c, const char *prefix,
		const char ***out) {
	size_t n = strlen(prefix), count = 0;
	*out = calloc(c->nsections + 1, sizeof(**out));
	if (!*out) {
		return 0;
	}
	for (size_t i = 0; i < c->nsections; i++) {
		const char *path = c->sections[i];
		if (strncasecmp(path, prefix, n) != 0 || path[n] != '.') {
			continue;
		}
		/* Empty: no entries and no blocks inside it. */
		bool empty = true;
		for (size_t k = 0; k < c->len && empty; k++) {
			empty = !in_section(c->entries[k].section, path);
		}
		for (size_t k = 0; k < c->nsections && empty; k++) {
			empty = strcasecmp(c->sections[k], path) == 0 ||
				!in_section(c->sections[k], path);
		}
		if (empty) {
			(*out)[count++] = path + n + 1;
		}
	}
	return count;
}

/* Whether section is one of the emptied ones, or inside one. */
static bool is_emptied(const char *const *emptied, size_t count,
		const char *section) {
	for (size_t i = 0; i < count; i++) {
		if (in_section(section, emptied[i])) {
			return true;
		}
	}
	return false;
}

static bool copy_entry(struct conf *to, const struct conf_entry *e,
		const char *section) {
	struct conf_entry *grown = realloc(to->entries,
		(to->len + 1) * sizeof(*grown));
	if (grown == NULL) {
		return false;
	}
	to->entries = grown;
	struct conf_entry *c = &grown[to->len];
	*c = *e; /* file stays owned by the main conf */
	c->section = strdup(section);
	c->key = strdup(e->key);
	c->value = strdup(e->value);
	if (!c->section || !c->key || !c->value) {
		free(c->section);
		free(c->key);
		free(c->value);
		return false;
	}
	to->len++;
	return true;
}

/* The main theme's entries, less any the variant empties, then the
 * variant's own with "Variant.Name." taken off, so they win. Returns the
 * count of main entries in *nmain. */
static void variant_conf(const struct conf *c, const char *prefix,
		struct conf *out, size_t *nmain) {
	conf_init(out);
	const char **emptied;
	size_t nemptied = find_emptied(c, prefix, &emptied);
	for (size_t i = 0; i < c->len; i++) {
		const struct conf_entry *e = &c->entries[i];
		if (!in_section(e->section, "Variant") &&
				!is_emptied(emptied, nemptied, e->section)) {
			copy_entry(out, e, e->section);
		}
	}
	free(emptied);
	*nmain = out->len;
	size_t n = strlen(prefix);
	for (size_t i = 0; i < c->len; i++) {
		const struct conf_entry *e = &c->entries[i];
		if (strncasecmp(e->section, prefix, n) == 0 && e->section[n] == '.') {
			copy_entry(out, e, e->section + n + 1);
		}
	}
}

/* The theme as if its Borderless variant were the main one, with the
 * entries of the variant prefix names kept as they are, to lay over it. */
static void borderless_conf(const struct conf *c, const char *prefix,
		struct conf *out) {
	size_t nmain;
	variant_conf(c, "Variant.Borderless", out, &nmain);
	for (size_t i = 0; i < c->len; i++) {
		if (in_section(c->entries[i].section, prefix)) {
			copy_entry(out, &c->entries[i], c->entries[i].section);
		}
	}
	/* Its empty blocks too: those take a part away. */
	for (size_t i = 0; i < c->nsections; i++) {
		char **grown = in_section(c->sections[i], prefix) ?
			realloc(out->sections, (out->nsections + 1) * sizeof(*grown)) :
			NULL;
		if (grown) {
			out->sections = grown;
			grown[out->nsections] = strdup(c->sections[i]);
			out->nsections += grown[out->nsections] != NULL;
		}
	}
}

struct theme *theme_load_dir(const char *dir, conf_warn_fn warn, void *data) {
	char path[4096];
	snprintf(path, sizeof(path), "%s/theme.conf", dir);
	struct conf conf;
	struct loader ld = {.conf = &conf, .dir = dir, .path = path,
		.warn = warn, .data = data};
	if (!conf_parse_file(&conf, path, warn, data)) {
		warnf(&ld, NULL, "can't read the theme; using the built-in theme");
		return theme_builtin();
	}
	warn_unknown(&ld);
	struct theme *t = load_theme(&ld);
	for (int v = 0; v < THEME_VARIANTS; v++) {
		char prefix[64];
		snprintf(prefix, sizeof(prefix), "Variant.%s", variant_names[v]);
		if (!conf_has_section(&conf, prefix)) {
			continue;
		}
		struct conf vc, over;
		size_t nmain;
		if (v == THEME_VARIANT_DROPDOWN && t->variants[THEME_VARIANT_BORDERLESS]) {
			borderless_conf(&conf, prefix, &over);
			variant_conf(&over, prefix, &vc, &nmain);
			conf_finish(&over);
		} else {
			variant_conf(&conf, prefix, &vc, &nmain);
		}
		struct loader vl = ld;
		vl.conf = &vc;
		vl.quiet_below = nmain; /* 0: warn about everything */
		t->variants[v] = load_theme(&vl);
		conf_finish(&vc);
	}
	conf_finish(&conf);
	return t;
}

struct theme *theme_load(const char *name, const char *const *dirs,
		conf_warn_fn warn, void *data) {
	if (!name || !name[0] || strchr(name, '/') || strcmp(name, "..") == 0) {
		if (warn) {
			warn(data, "theme", 0, "bad theme name; using the built-in theme");
		}
		return theme_builtin();
	}
	for (int i = 0; dirs && dirs[i]; i++) {
		char dir[4096], path[4200];
		snprintf(dir, sizeof(dir), "%s/%s", dirs[i], name);
		snprintf(path, sizeof(path), "%s/theme.conf", dir);
		if (access(path, R_OK) == 0) {
			return theme_load_dir(dir, warn, data);
		}
	}
	if (warn) {
		char msg[300];
		snprintf(msg, sizeof(msg), "theme \"%s\" not found; using the "
			"built-in theme", name);
		warn(data, "theme", 0, msg);
	}
	return theme_builtin();
}

/* After load_menu. ld is NULL for the built-in theme. */
static void load_bar_panel(struct loader *ld, struct theme *t) {
	t->bar_panel.font = ld ? get_font(ld, "BarPanel", t->menu.font) :
		strdup(t->menu.font);
	t->bar_panel.title_font = ld ? get_font(ld, "BarPanel.Title",
		t->menu.title_font) : strdup(t->menu.title_font);
	t->bar_panel.earlier = get_label(ld, "BarPanel.Button", "Earlier",
		"\u25b4");
	t->bar_panel.later = get_label(ld, "BarPanel.Button", "Later", "\u25be");
	t->bar_panel.remove = get_label(ld, "BarPanel.Button", "Remove",
		"\u00d7");
	t->bar_panel.add = get_label(ld, "BarPanel.Button", "Add", "+");
	t->bar_panel.padding = t->menu.padding;
	t->bar_panel.width = 300;
	t->bar_panel.spacing = 6;
	if (ld && conf_has_section(ld->conf, "BarPanel")) {
		get_look(ld, "BarPanel", &t->bar_panel.look);
	} else {
		t->bar_panel.look = share_look(&t->menu.look);
	}
	if (ld) {
		get_box(ld, "BarPanel", "Padding", &t->bar_panel.padding,
			THEME_MAX_THICK);
		get_ints(ld, "BarPanel", "Width", &t->bar_panel.width, 1, 160,
			THEME_MAX_LENGTH);
		get_ints(ld, "BarPanel", "Spacing", &t->bar_panel.spacing, 1, 0,
			THEME_MAX_THICK);
	}
	const struct theme_box *ipad = &t->menu.item_padding;
	struct theme_bar_item base = {t->menu.title.look, t->menu.title_padding,
		t->menu.title.text, false};
	get_bar_item(ld, "BarPanel.Title", false, &base, &t->bar_panel.title);
	base = (struct theme_bar_item){{0}, *ipad, t->menu.separator.text, false};
	get_bar_item(ld, "BarPanel.Heading", false, &base,
		&t->bar_panel.heading);
	base = (struct theme_bar_item){t->menu.item.look, *ipad,
		t->menu.item.text, false};
	get_bar_item(ld, "BarPanel.Item", false, &base, &t->bar_panel.item);
	get_hover(ld, "BarPanel.Item.Hover", &t->bar_panel.item,
		&t->bar_panel.item_hover);
	base = (struct theme_bar_item){t->menu.selected.look,
		t->bar_panel.item.padding, t->menu.selected.text, false};
	get_bar_item(ld, "BarPanel.Item.Selected", true, &base,
		&t->bar_panel.item_selected);
	get_hover(ld, "BarPanel.Item.Selected.Hover", &t->bar_panel.item_selected,
		&t->bar_panel.item_selected_hover);
	base = (struct theme_bar_item){{0}, {8, ipad->top, 8, ipad->bottom},
		t->menu.item.text, false};
	get_bar_item(ld, "BarPanel.Button", false, &base, &t->bar_panel.button);
	base = (struct theme_bar_item){t->menu.selected.look,
		t->bar_panel.button.padding, t->menu.selected.text, false};
	get_bar_item(ld, "BarPanel.Button.Hover", true, &base,
		&t->bar_panel.button_hover);
}

/* One of the calendar's parts and its Hover. */
static void get_with_hover(struct loader *ld, const char *section, bool state,
		const struct theme_bar_item *base, struct theme_bar_item *out,
		struct theme_bar_item *hover) {
	char name[64];
	get_bar_item(ld, section, state, base, out);
	snprintf(name, sizeof(name), "%s.Hover", section);
	get_hover(ld, name, out, hover);
}

/* After load_menu and load_dialog. ld is NULL for the built-in theme. */
static void load_overview(struct loader *ld, struct theme *t) {
	t->overview.font = ld ? get_font(ld, "Overview", t->dialog.font) :
		strdup(t->dialog.font);
	t->overview.title_font = ld ? get_font(ld, "Overview.Title",
		t->dialog.title_font) : strdup(t->dialog.title_font);
	if (ld && conf_has_section(ld->conf, "Overview") &&
			(find(ld, "Overview", "Background") ||
			find(ld, "Overview", "BackgroundTo") ||
			find(ld, "Overview", "Picture"))) {
		get_look(ld, "Overview", &t->overview.look);
	} else {
		t->overview.look.background = (struct theme_color){0, 0, 0, 0.55};
	}
	t->overview.padding = (struct theme_box){24, 24, 24, 24};
	t->overview.spacing = 16;
	t->overview.iconified = 50;
	t->overview.label_gap = 4;
	if (ld) {
		get_box(ld, "Overview", "Padding", &t->overview.padding,
			THEME_MAX_THICK);
		get_ints(ld, "Overview", "Spacing", &t->overview.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Overview", "Iconified", &t->overview.iconified, 1, 0,
			100);
		get_ints(ld, "Overview.Window", "Spacing", &t->overview.label_gap, 1,
			0, THEME_MAX_THICK);
	}
	struct theme_box pad = t->dialog.padding;
	widen_box(&pad, 10, 8);
	struct theme_bar_item base = {t->dialog.look, pad, t->menu.item.text,
		false};
	get_with_hover(ld, "Overview.Workspace", false, &base,
		&t->overview.workspace, &t->overview.workspace_hover);
	pad = t->dialog.title_padding;
	widen_box(&pad, 8, 3);
	base = (struct theme_bar_item){t->dialog.title.look, pad,
		t->dialog.title.text, false};
	get_bar_item(ld, "Overview.Title", false, &base, &t->overview.title);
	base = (struct theme_bar_item){rounded(t->menu.selected.look, 6),
		t->overview.title.padding, t->menu.selected.text, false};
	get_bar_item(ld, "Overview.Title.Current", true, &base,
		&t->overview.title_current);
	base = (struct theme_bar_item){{0}, {6, 6, 6, 6}, t->menu.item.text,
		false};
	get_bar_item(ld, "Overview.Window", false, &base, &t->overview.window);
	base = (struct theme_bar_item){rounded(t->menu.selected.look, 6),
		t->overview.window.padding, t->menu.selected.text, false};
	get_bar_item(ld, "Overview.Window.Selected", true, &base,
		&t->overview.window_selected);

	t->preview.font = ld ? get_font(ld, "Preview", t->popup.font) :
		strdup(t->popup.font);
	t->preview.look = panel_look(ld, "Preview", &t->popup.look, 0);
	t->preview.padding = t->popup.padding;
	widen_box(&t->preview.padding, 6, 6);
	t->preview.text = t->popup.text;
	t->preview.width = 240;
	t->preview.height = 160;
	t->preview.spacing = 4;
	t->preview.gap = 6;
	if (ld) {
		get_box(ld, "Preview", "Padding", &t->preview.padding,
			THEME_MAX_THICK);
		get_color(ld, "Preview", "Text", &t->preview.text);
		get_ints(ld, "Preview", "Width", &t->preview.width, 1, 0, 1024);
		get_ints(ld, "Preview", "Height", &t->preview.height, 1, 16, 1024);
		get_ints(ld, "Preview", "Spacing", &t->preview.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Preview", "Gap", &t->preview.gap, 1, 0,
			THEME_MAX_THICK);
	}
}

/* After load_dialog and load_start_menu. ld is NULL for the built-in theme. */
static void load_browser(struct loader *ld, struct theme *t) {
	t->browser.font = ld ? get_font(ld, "Browser", t->dialog.font) :
		strdup(t->dialog.font);
	t->browser.look = panel_look(ld, "Browser", &t->dialog.look, 0);
	t->browser.padding = t->dialog.padding;
	widen_box(&t->browser.padding, 12, 12);
	t->browser.width = 860;
	t->browser.height = 580;
	t->browser.spacing = 8;
	t->browser.places_width = 150;
	t->browser.picture_width = 160;
	t->browser.picture_height = 96;
	t->browser.item_spacing = 4;
	t->browser.scrollbar_width = t->start_menu.scrollbar_width;
	if (ld) {
		get_box(ld, "Browser", "Padding", &t->browser.padding,
			THEME_MAX_THICK);
		get_ints(ld, "Browser", "Width", &t->browser.width, 1, 300,
			THEME_MAX_LENGTH);
		get_ints(ld, "Browser", "Height", &t->browser.height, 1, 200,
			THEME_MAX_LENGTH);
		get_ints(ld, "Browser", "Spacing", &t->browser.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Browser.Place", "Width", &t->browser.places_width, 1,
			0, THEME_MAX_LENGTH);
		get_ints(ld, "Browser.Item", "Width", &t->browser.picture_width, 1,
			16, 512);
		get_ints(ld, "Browser.Item", "Height", &t->browser.picture_height,
			1, 16, 512);
		get_ints(ld, "Browser.Item", "Spacing", &t->browser.item_spacing, 1,
			0, THEME_MAX_THICK);
		get_ints(ld, "Browser.Scrollbar", "Width",
			&t->browser.scrollbar_width, 1, 0, 64);
	}
	struct theme_box pad = t->menu.item_padding;
	widen_box(&pad, 10, 5);
	struct theme_bar_item base = {rounded(t->menu.item.look, 6), pad,
		t->menu.item.text, false};
	get_with_hover(ld, "Browser.Place", false, &base, &t->browser.place,
		&t->browser.place_hover);
	base = (struct theme_bar_item){rounded(t->menu.item.look, 6),
		{6, 6, 6, 6}, t->menu.item.text, false};
	get_with_hover(ld, "Browser.Item", false, &base, &t->browser.item,
		&t->browser.item_hover);
	base = (struct theme_bar_item){rounded(t->menu.selected.look, 6),
		t->browser.place.padding, t->menu.selected.text, false};
	get_with_hover(ld, "Browser.Place.Selected", true, &base,
		&t->browser.place_selected, &t->browser.place_selected_hover);
	base.padding = t->browser.item.padding;
	get_with_hover(ld, "Browser.Item.Selected", true, &base,
		&t->browser.item_selected, &t->browser.item_selected_hover);
	base = (struct theme_bar_item){{0}, pad, t->menu.item.text, false};
	base.text.a *= 0.7;
	get_bar_item(ld, "Browser.Note", false, &base, &t->browser.note);
	/* A thin line round it, so it looks like something to press. */
	base.text = t->menu.item.text;
	base.look.border_color = base.text;
	base.look.border_color.a *= 0.35;
	base.look.border_width = 1;
	base.look.radius = 6;
	get_with_hover(ld, "Browser.Button", false, &base, &t->browser.button,
		&t->browser.button_hover);
	if (ld && conf_has_section(ld->conf, "Browser.Folder")) {
		get_look(ld, "Browser.Folder", &t->browser.folder);
		t->browser.has_folder = true;
	}
	if (ld && conf_has_section(ld->conf, "Browser.Scrollbar")) {
		get_look(ld, "Browser.Scrollbar", &t->browser.scrollbar);
	} else {
		t->browser.scrollbar = share_look(&t->start_menu.scrollbar);
	}
	get_bar_item(ld, "Browser.Scrollbar.Thumb", true, &t->start_menu.thumb,
		&t->browser.thumb);
	bool own = ld && conf_has_section(ld->conf, "Browser.Scrollbar.Thumb");
	t->browser.thumb_round = t->start_menu.thumb_round && !own;
	if (own || (ld && conf_has_section(ld->conf,
			"Browser.Scrollbar.Thumb.Hover"))) {
		get_hover(ld, "Browser.Scrollbar.Thumb.Hover", &t->browser.thumb,
			&t->browser.thumb_hover);
	} else {
		t->browser.thumb_hover = t->start_menu.thumb_hover;
		t->browser.thumb_hover.look =
			share_look(&t->start_menu.thumb_hover.look);
	}
}

/* After load_menu. ld is NULL for the built-in theme. */
static void load_calendar(struct loader *ld, struct theme *t) {
	t->calendar.font = ld ? get_font(ld, "Calendar", t->menu.font) :
		strdup(t->menu.font);
	t->calendar.title_font = ld ? get_font(ld, "Calendar.Title",
		t->menu.title_font) : strdup(t->menu.title_font);
	t->calendar.date_font = ld ? get_font(ld, "Calendar.Date",
		t->calendar.font) : strdup(t->calendar.font);
	t->calendar.time_font = ld ? get_font(ld, "Calendar.Time",
		t->calendar.font) : strdup(t->calendar.font);
	t->calendar.time_large = !ld || !find(ld, "Calendar.Time", "Font");
	t->calendar.earlier = get_label(ld, "Calendar.Button", "Earlier",
		"\u2039");
	t->calendar.later = get_label(ld, "Calendar.Button", "Later", "\u203a");
	/* A menu's, but with some air around the days. */
	t->calendar.padding = t->menu.padding;
	int *sides[] = {&t->calendar.padding.left, &t->calendar.padding.top,
		&t->calendar.padding.right, &t->calendar.padding.bottom};
	for (int i = 0; i < 4; i++) {
		*sides[i] = *sides[i] < 12 ? 12 : *sides[i];
	}
	t->calendar.text = t->menu.item.text;
	t->calendar.width = 316;
	t->calendar.spacing = 4;
	t->calendar.separator_padding = t->menu.separator_padding;
	t->calendar.separator_height = t->menu.separator_height;
	t->calendar.look = panel_look(ld, "Calendar", &t->menu.look, 0);
	if (ld && conf_has_section(ld->conf, "Calendar.Separator")) {
		get_look(ld, "Calendar.Separator", &t->calendar.separator);
	} else {
		t->calendar.separator = share_look(&t->menu.separator.look);
	}
	if (ld) {
		get_box(ld, "Calendar", "Padding", &t->calendar.padding,
			THEME_MAX_THICK);
		get_color(ld, "Calendar", "Text", &t->calendar.text);
		get_ints(ld, "Calendar", "Width", &t->calendar.width, 1, 160, 4000);
		get_ints(ld, "Calendar", "Spacing", &t->calendar.spacing, 1, 0,
			THEME_MAX_THICK);
		get_box(ld, "Calendar.Separator", "Padding",
			&t->calendar.separator_padding, THEME_MAX_THICK);
		get_ints(ld, "Calendar.Separator", "Height",
			&t->calendar.separator_height, 1, 0, 64);
		get_ints(ld, "Calendar.Day", "Height", &t->calendar.day_height, 1, 0,
			256);
	}
	const struct theme_color text = t->calendar.text;
	struct theme_bar_item base = {{0}, {8, 8, 8, 0}, text, false};
	get_bar_item(ld, "Calendar.Time", false, &base, &t->calendar.time);
	base.padding = (struct theme_box){8, 4, 8, 4};
	get_with_hover(ld, "Calendar.Date", false, &base, &t->calendar.date,
		&t->calendar.date_hover);
	base.text = t->menu.title.text;
	get_with_hover(ld, "Calendar.Title", false, &base, &t->calendar.title,
		&t->calendar.title_hover);
	base.text = text;
	get_with_hover(ld, "Calendar.Button", false, &base, &t->calendar.button,
		&t->calendar.button_hover);
	base.padding = (struct theme_box){1, 4, 1, 4};
	base.text = t->menu.separator.text;
	get_bar_item(ld, "Calendar.Weekday", false, &base, &t->calendar.weekday);
	base.text = text;
	base.text.a *= 0.4;
	get_bar_item(ld, "Calendar.Week", false, &base, &t->calendar.week);
	base.padding = (struct theme_box){0, 6, 0, 6};
	base.text = text;
	get_with_hover(ld, "Calendar.Day", false, &base, &t->calendar.day,
		&t->calendar.day_hover);
	base = t->calendar.day;
	base.text.a *= 0.75;
	get_with_hover(ld, "Calendar.Day.Weekend", true, &base,
		&t->calendar.weekend, &t->calendar.weekend_hover);
	base.text.a = t->calendar.day.text.a * 0.35;
	get_with_hover(ld, "Calendar.Day.Other", true, &base, &t->calendar.other,
		&t->calendar.other_hover);
	base.look = t->menu.selected.look;
	base.text = t->menu.selected.text;
	get_with_hover(ld, "Calendar.Day.Today", true, &base, &t->calendar.today,
		&t->calendar.today_hover);
	/* Left out, a thin line around the day. */
	base = t->calendar.day;
	base.look.border_width = 1;
	base.look.border_color = base.text;
	base.look.border_color.a /= 2;
	base.look.radius = 6;
	get_with_hover(ld, "Calendar.Day.Selected", true, &base,
		&t->calendar.selected, &t->calendar.selected_hover);
}

/* A part of a slider: drawn in code with round ends unless the theme has it. */
static struct theme_bar_item slider_part(struct theme_color color,
		int radius) {
	struct theme_bar_item part = {.text = color};
	part.look.background = color;
	part.look.radius = radius;
	return part;
}

/* After load_menu, load_dialog and load_bar. ld is NULL for the built-in
 * theme. Left out, it is drawn as the start menu is: the menus' colors,
 * with room around things and round corners. */
static void load_status_panel(struct loader *ld, struct theme *t) {
	t->status_panel.font = ld ? get_font(ld, "StatusPanel", t->menu.font) :
		strdup(t->menu.font);
	t->status_panel.title_font = ld ? get_font(ld, "StatusPanel.Title",
		t->menu.title_font) : strdup(t->menu.title_font);
	t->status_panel.icons = get_icons(ld, "StatusPanel");
	if (!t->status_panel.icons && t->bar.status_icons) {
		t->status_panel.icons = strdup(t->bar.status_icons);
	}
	t->status_panel.padding = t->menu.padding;
	widen_box(&t->status_panel.padding, 10, 10);
	t->status_panel.width = 300;
	t->status_panel.spacing = 2;
	t->status_panel.icon_size = 16;
	t->status_panel.separator_padding = t->menu.separator_padding;
	t->status_panel.separator_height = t->menu.separator_height;
	t->status_panel.track_height = 6;
	t->status_panel.knob_width = t->status_panel.knob_height = 14;
	t->status_panel.look = panel_look(ld, "StatusPanel", &t->menu.look, 10);
	if (ld && conf_has_section(ld->conf, "StatusPanel.Separator")) {
		get_look(ld, "StatusPanel.Separator", &t->status_panel.separator);
	} else {
		t->status_panel.separator = share_look(&t->menu.separator.look);
	}
	if (ld) {
		get_box(ld, "StatusPanel", "Padding", &t->status_panel.padding,
			THEME_MAX_THICK);
		get_ints(ld, "StatusPanel", "Width", &t->status_panel.width, 1, 160,
			THEME_MAX_LENGTH);
		get_ints(ld, "StatusPanel", "Spacing", &t->status_panel.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "StatusPanel", "IconSize", &t->status_panel.icon_size, 1,
			0, 256);
		get_box(ld, "StatusPanel.Separator", "Padding",
			&t->status_panel.separator_padding, THEME_MAX_THICK);
		get_ints(ld, "StatusPanel.Separator", "Height",
			&t->status_panel.separator_height, 1, 0, 64);
		get_ints(ld, "StatusPanel.Track", "Height",
			&t->status_panel.track_height, 1, 1, 128);
		get_ints(ld, "StatusPanel.Knob", "Width",
			&t->status_panel.knob_width, 1, 0, 128);
		get_ints(ld, "StatusPanel.Knob", "Height",
			&t->status_panel.knob_height, 1, 0, 128);
	}
	struct theme_box pad = t->menu.item_padding;
	widen_box(&pad, 10, 5);
	struct theme_bar_item base = {{0}, pad, t->menu.title.text, false};
	get_bar_item(ld, "StatusPanel.Title", false, &base,
		&t->status_panel.title);
	base.text = t->menu.separator.text;
	get_bar_item(ld, "StatusPanel.Heading", false, &base,
		&t->status_panel.heading);
	base.text = t->menu.item.text;
	base.text.a *= 0.6;
	get_bar_item(ld, "StatusPanel.Note", false, &base, &t->status_panel.note);
	base = (struct theme_bar_item){rounded(t->menu.item.look, 6), pad,
		t->menu.item.text, false};
	get_with_hover(ld, "StatusPanel.Item", false, &base,
		&t->status_panel.item, &t->status_panel.item_hover);
	base = (struct theme_bar_item){rounded(t->menu.selected.look, 6),
		t->status_panel.item.padding, t->menu.selected.text, false};
	get_with_hover(ld, "StatusPanel.Item.Current", true, &base,
		&t->status_panel.current, &t->status_panel.current_hover);
	base = (struct theme_bar_item){{0}, {6, 5, 6, 5}, t->menu.item.text,
		false};
	base.look.radius = 6;
	get_with_hover(ld, "StatusPanel.Button", false, &base,
		&t->status_panel.button, &t->status_panel.button_hover);
	base = (struct theme_bar_item){rounded(t->dialog.input.look, 6),
		t->dialog.input_padding, t->dialog.input.text, false};
	widen_box(&base.padding, 10, 6);
	get_bar_item(ld, "StatusPanel.Input", false, &base,
		&t->status_panel.input);
	t->status_panel.cursor = t->status_panel.input.text;
	if (ld) {
		get_color(ld, "StatusPanel.Input", "Cursor",
			&t->status_panel.cursor);
	}
	/* The slider: the chosen line's color over a faint groove, if that
	 * color is one that shows. */
	const struct theme_color text = t->menu.item.text;
	int round = t->status_panel.track_height / 2;
	struct theme_color color = text;
	color.a *= 0.2;
	base = slider_part(color, round);
	base.text = text;
	get_with_hover(ld, "StatusPanel.Track", true, &base,
		&t->status_panel.track, &t->status_panel.track_hover);
	color = t->menu.selected.look.background;
	if (t->menu.selected.look.picture || color.a < 0.5) {
		color = text;
		color.a *= 0.7;
	}
	base = slider_part(color, round);
	base.text = text;
	get_with_hover(ld, "StatusPanel.Fill", true, &base,
		&t->status_panel.fill, &t->status_panel.fill_hover);
	base = slider_part(text, round);
	base.look.background.a *= 0.3;
	get_bar_item(ld, "StatusPanel.Fill.Muted", true, &base,
		&t->status_panel.fill_muted);
	base = slider_part(text, t->status_panel.knob_height / 2);
	/* Hover's tint is drawn in the text's color, which would not show. */
	base.text = t->menu.selected.look.background;
	base.text.a = 1;
	get_with_hover(ld, "StatusPanel.Knob", true, &base,
		&t->status_panel.knob, &t->status_panel.knob_hover);
}

/* A part of the notifications and its Hover: with a Background or Picture of
 * its own, or base's box with what else it sets on top. */
static void get_card(struct loader *ld, const char *section, bool state,
		const struct theme_bar_item *base, struct theme_bar_item *item,
		struct theme_bar_item *hover) {
	*item = *base;
	item->look = panel_look(ld, section, &base->look, 0);
	if (ld) {
		if (!state) {
			get_box(ld, section, "Padding", &item->padding, THEME_MAX_THICK);
		}
		get_color(ld, section, "Text", &item->text);
	}
	char name[64];
	snprintf(name, sizeof(name), "%s.Hover", section);
	get_hover(ld, name, item, hover);
}

/* After load_start_menu and load_status_panel. ld is NULL for the built-in
 * theme. */
static void load_notifications(struct loader *ld, struct theme *t) {
	const struct theme_color text = t->menu.item.text;
	t->notification.font = ld ? get_font(ld, "Notification", t->menu.font) :
		strdup(t->menu.font);
	t->notification.app_font = ld ? get_font(ld, "Notification.App",
		t->notification.font) : strdup(t->notification.font);
	t->notification.title_font = ld ? get_font(ld, "Notification.Title",
		t->menu.title_font) : strdup(t->menu.title_font);
	t->notification.close_label = get_label(ld, "Notification.Close", "Label",
		"\u00d7");
	t->notification.width = 360;
	t->notification.spacing = 10;
	t->notification.gap = 10;
	t->notification.margin = 12;
	t->notification.icon_size = 40;
	if (ld) {
		get_ints(ld, "Notification", "Width", &t->notification.width, 1, 160,
			THEME_MAX_LENGTH);
		get_ints(ld, "Notification", "Spacing", &t->notification.spacing, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Notification", "Gap", &t->notification.gap, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Notification", "Margin", &t->notification.margin, 1, 0,
			THEME_MAX_THICK);
		get_ints(ld, "Notification", "IconSize", &t->notification.icon_size, 1,
			0, 256);
	}
	/* The menus' lines have a padding of their own past their frame. */
	struct theme_box pad = t->menu.padding;
	pad.left += 6;
	pad.right += 6;
	pad.top += 4;
	pad.bottom += 4;
	widen_box(&pad, 12, 10);
	struct theme_bar_item base = {rounded(t->menu.look, 10), pad, text, false};
	get_card(ld, "Notification", false, &base, &t->notification.card,
		&t->notification.card_hover);
	base = t->notification.card;
	if (!base.look.picture) {
		/* The color that stands out, as the outline of Alt-Tab has it. */
		base.look.border_width = max_int(base.look.border_width, 2);
		base.look.border_color = t->outline.border_color;
	}
	get_card(ld, "Notification.Critical", true, &base,
		&t->notification.critical, &t->notification.critical_hover);
	base = (struct theme_bar_item){.text = t->notification.card.text};
	base.text.a *= 0.6;
	get_bar_item(ld, "Notification.App", false, &base, &t->notification.app);
	base.text = t->notification.card.text;
	base.padding.top = 2;
	get_bar_item(ld, "Notification.Title", false, &base,
		&t->notification.title);
	base.text.a *= 0.85;
	get_bar_item(ld, "Notification.Body", false, &base, &t->notification.body);
	/* A critical one's title, as a Picture can't be given a border: that
	 * color, half way to the text's so it can be read on what is behind. */
	struct theme_color *title = &t->notification.critical_title;
	const struct theme_color *plain = &t->notification.title.text;
	const struct theme_color *strong = &t->outline.border_color;
	*title = (struct theme_color){(plain->r + strong->r) / 2,
		(plain->g + strong->g) / 2, (plain->b + strong->b) / 2, 1};
	if (ld) {
		get_color(ld, "Notification.Critical", "Text", title);
	}
	/* A button has a faint box, as it is not one line of many. */
	base = (struct theme_bar_item){{0}, {8, 5, 8, 5},
		t->notification.card.text, false};
	base.look.background = base.text;
	base.look.background.a *= 0.1;
	base.look.radius = 6;
	get_with_hover(ld, "Notification.Button", false, &base,
		&t->notification.button, &t->notification.button_hover);
	base.look.background.a = 0;
	base.padding = (struct theme_box){4, 1, 4, 1};
	get_with_hover(ld, "Notification.Close", false, &base,
		&t->notification.close, &t->notification.close_hover);

	t->notice_panel.font = ld ? get_font(ld, "NotificationPanel",
		t->status_panel.font) : strdup(t->status_panel.font);
	t->notice_panel.title_font = ld ? get_font(ld, "NotificationPanel.Title",
		t->status_panel.title_font) : strdup(t->status_panel.title_font);
	t->notice_panel.look = panel_look(ld, "NotificationPanel",
		&t->status_panel.look, 0);
	t->notice_panel.padding = t->status_panel.padding;
	t->notice_panel.width = 380;
	t->notice_panel.height = 560;
	t->notice_panel.spacing = 6;
	t->notice_panel.scrollbar_width = t->start_menu.scrollbar_width;
	if (ld) {
		get_box(ld, "NotificationPanel", "Padding", &t->notice_panel.padding,
			THEME_MAX_THICK);
		get_ints(ld, "NotificationPanel", "Width", &t->notice_panel.width, 1,
			160, THEME_MAX_LENGTH);
		get_ints(ld, "NotificationPanel", "Height", &t->notice_panel.height, 1,
			120, 4000);
		get_ints(ld, "NotificationPanel", "Spacing", &t->notice_panel.spacing,
			1, 0, THEME_MAX_THICK);
		get_ints(ld, "NotificationPanel.Scrollbar", "Width",
			&t->notice_panel.scrollbar_width, 1, 0, 64);
	}
	get_bar_item(ld, "NotificationPanel.Title", false, &t->status_panel.title,
		&t->notice_panel.title);
	get_bar_item(ld, "NotificationPanel.Note", false, &t->status_panel.note,
		&t->notice_panel.note);
	/* The cards: a faint box each, so that one ends where it does. */
	base = (struct theme_bar_item){{0}, {10, 8, 10, 8}, text, false};
	base.look.background = text;
	base.look.background.a *= 0.06;
	base.look.radius = 8;
	get_with_hover(ld, "NotificationPanel.Item", false, &base,
		&t->notice_panel.item, &t->notice_panel.item_hover);
	base = t->status_panel.item;
	get_with_hover(ld, "NotificationPanel.Button", false, &base,
		&t->notice_panel.button, &t->notice_panel.button_hover);
	get_with_hover(ld, "NotificationPanel.Switch", false, &base,
		&t->notice_panel.quiet, &t->notice_panel.quiet_hover);
	base = t->status_panel.current;
	base.padding = t->notice_panel.quiet.padding;
	get_with_hover(ld, "NotificationPanel.Switch.On", true, &base,
		&t->notice_panel.quiet_on, &t->notice_panel.quiet_on_hover);
	if (ld && conf_has_section(ld->conf, "NotificationPanel.Scrollbar")) {
		get_look(ld, "NotificationPanel.Scrollbar",
			&t->notice_panel.scrollbar);
	} else {
		t->notice_panel.scrollbar = share_look(&t->start_menu.scrollbar);
	}
	base = t->start_menu.thumb;
	if (t->start_menu.thumb_round) {
		base.look.radius = t->notice_panel.scrollbar_width / 2;
	}
	get_with_hover(ld, "NotificationPanel.Scrollbar.Thumb", true, &base,
		&t->notice_panel.thumb, &t->notice_panel.thumb_hover);
}
