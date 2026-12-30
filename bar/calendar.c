// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "calendar.h"

#include <langinfo.h>
#include <stdio.h>
#include <string.h>

#include <pango/pangocairo.h>

#include "draw.h"

#define ROWS 6          /* weeks; every month fits, so its height never jumps */
#define WIDE_COLUMNS 3  /* the twelve months, and the twelve years */
#define WIDE_ROWS 4

static int max(int a, int b) {
	return a > b ? a : b;
}

static int clamp(int v, int low, int high) {
	return v < low ? low : v > high ? high : v;
}

/* ---- Dates ---------------------------------------------------------------- */

/* Counted from March of year 0, so that a leap day ends its year. An era is
 * the 400 years after which the calendar repeats. */
long cal_to_days(struct cal_date d) {
	long y = d.month <= 2 ? d.year - 1 : d.year;
	long era = (y >= 0 ? y : y - 399) / 400;
	long of_era = y - era * 400;
	long of_year = (153 * (d.month + (d.month > 2 ? -3 : 9)) + 2) / 5 +
		d.day - 1;
	return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + of_year -
		719468;
}

struct cal_date cal_from_days(long days) {
	days += 719468;
	long era = (days >= 0 ? days : days - 146096) / 146097;
	long day = days - era * 146097;
	long year = (day - day / 1460 + day / 36524 - day / 146096) / 365;
	long of_year = day - (365 * year + year / 4 - year / 100);
	long month = (5 * of_year + 2) / 153;
	struct cal_date d;
	d.day = (int)(of_year - (153 * month + 2) / 5 + 1);
	d.month = (int)(month < 10 ? month + 3 : month - 9);
	d.year = (int)(year + era * 400 + (d.month <= 2));
	return d;
}

int cal_weekday(long days) {
	return (int)(((days + 4) % 7 + 7) % 7);  /* 1970-01-01 was a Thursday */
}

int cal_month_days(int year, int month) {
	static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
	return days[month - 1] + (month == 2 && leap);
}

int cal_iso_week(long days) {
	/* A week belongs to the year its Thursday is in. */
	long thursday = days - (cal_weekday(days) + 6) % 7 + 3;
	struct cal_date first = {cal_from_days(thursday).year, 1, 1};
	return (int)((thursday - cal_to_days(first)) / 7) + 1;
}

static bool same(struct cal_date a, struct cal_date b) {
	return a.year == b.year && a.month == b.month && a.day == b.day;
}

int calendar_locale_weekday(void) {
#ifdef __GLIBC__
	/* The first weekday, from 1, counted from the day of this date: a
	 * Sunday, 19971130, or a Monday, 19971201. glibc has no public name for
	 * either. */
	int first = *nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
	int from = (int)(long)nl_langinfo(_NL_TIME_WEEK_1STDAY) == 19971201;
	if (first >= 1 && first <= 7) {
		return (first - 1 + from) % 7;
	}
#endif
	return 1;
}

/* ---- What it shows -------------------------------------------------------- */

static struct cal_date date_of(const struct tm *tm) {
	return (struct cal_date){clamp(tm->tm_year + 1900, 1, CALENDAR_LAST_YEAR),
		tm->tm_mon + 1, tm->tm_mday};
}

static void show(struct calendar *c, struct cal_date d) {
	c->selected = d;
	c->year = d.year;
	c->month = d.month;
}

void calendar_open(struct calendar *c, const struct tm *now) {
	c->now = *now;
	c->today = date_of(now);
	c->view = CALENDAR_DAYS;
	c->hover = (struct calendar_hit){0};
	c->scrolled = 0;
	show(c, c->today);
}

void calendar_tick(struct calendar *c, const struct tm *now) {
	struct cal_date today = date_of(now);
	c->now = *now;
	if (same(today, c->today)) {
		return;
	}
	if (same(c->selected, c->today)) {
		bool shown = c->year == c->today.year && c->month == c->today.month;
		c->selected = today;
		if (shown) {
			c->year = today.year;
			c->month = today.month;
		}
	}
	c->today = today;
}

/* The day in the first cell. */
static long first_cell(const struct calendar *c) {
	long first = cal_to_days((struct cal_date){c->year, c->month, 1});
	return first - (cal_weekday(first) - c->first_weekday + 7) % 7;
}

/* The first of the twelve years shown. */
static int first_year(const struct calendar *c) {
	return (c->year - 1) / 12 * 12 + 1;
}

static bool in_range(int year) {
	return year >= 1 && year <= CALENDAR_LAST_YEAR;
}

static void select_day(struct calendar *c, long days) {
	struct cal_date d = cal_from_days(days);
	if (in_range(d.year)) {
		show(c, d);
	}
}

/* months on, the day kept where the month has it. */
static void go(struct calendar *c, int months) {
	int all = clamp(c->year * 12 + c->month - 1 + months, 12,
		CALENDAR_LAST_YEAR * 12 + 11);
	struct cal_date d = {all / 12, all % 12 + 1, c->selected.day};
	d.day = clamp(d.day, 1, cal_month_days(d.year, d.month));
	show(c, d);
}

/* A page of the view shown. */
static void turn(struct calendar *c, int pages) {
	static const int months[] = {1, 12, 144};
	go(c, pages * months[c->view]);
}

/* A cell chosen: the day, or that month's days, or that year's months. */
static void choose(struct calendar *c, int cell) {
	if (c->view == CALENDAR_DAYS) {
		select_day(c, first_cell(c) + cell);
	} else if (c->view == CALENDAR_MONTHS) {
		go(c, cell + 1 - c->month);
		c->view = CALENDAR_DAYS;
	} else if (in_range(first_year(c) + cell)) {
		go(c, (first_year(c) + cell - c->year) * 12);
		c->view = CALENDAR_MONTHS;
	}
}

static void widen(struct calendar *c) {
	c->view = c->view == CALENDAR_DAYS ? CALENDAR_MONTHS : CALENDAR_YEARS;
}

/* ---- Where it is ---------------------------------------------------------- */

static struct cal_rect inside(struct cal_rect r, const struct theme_box *p) {
	return (struct cal_rect){r.x + p->left, r.y + p->top,
		max(r.w - p->left - p->right, 0), max(r.h - p->top - p->bottom, 0)};
}

static PangoLayout *layout_text(cairo_t *cr, const char *font,
		const char *text, int width, bool large) {
	PangoLayout *l = draw_layout(cr, font, text, width);
	if (large) {
		PangoFontDescription *d = pango_font_description_copy(
			pango_layout_get_font_description(l));
		int size = pango_font_description_get_size(d);
		if (pango_font_description_get_size_is_absolute(d)) {
			pango_font_description_set_absolute_size(d, size * 2.0);
		} else {
			pango_font_description_set_size(d, (size ? size :
				10 * PANGO_SCALE) * 2);
		}
		pango_layout_set_font_description(l, d);
		pango_font_description_free(d);
	}
	return l;
}

static int text_size(cairo_t *cr, const char *font, const char *text,
		bool large, int *w) {
	PangoLayout *l = layout_text(cr, font, text, -1, large);
	int h;
	pango_layout_get_pixel_size(l, w, &h);
	g_object_unref(l);
	return h;
}

void calendar_layout(struct calendar *c, const struct theme *t) {
	c->theme = t;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	const struct theme_box *pad = &t->calendar.padding;
	int gap = t->calendar.spacing, w, y = pad->top;
	c->width = t->calendar.width;
	int x = pad->left, in = max(c->width - pad->left - pad->right, 7);

	c->time = (struct cal_rect){x, y, in, 0};
	if (c->time_format[0]) {
		const struct theme_box *p = &t->calendar.time.padding;
		c->time.h = text_size(cr, t->calendar.time_font, "0123456789:Ag",
			t->calendar.time_large, &w) + p->top + p->bottom;
		y += c->time.h;
	}
	c->date = (struct cal_rect){x, y, in, 0};
	if (c->date_format[0]) {
		const struct theme_box *p = &t->calendar.date.padding;
		c->date.h = text_size(cr, t->calendar.date_font, "Ag", false, &w) +
			p->top + p->bottom;
		y += c->date.h;
	}
	c->separator = (struct cal_rect){x, y, in, 0};
	if ((c->time.h || c->date.h) && t->calendar.separator_height > 0) {
		const struct theme_box *p = &t->calendar.separator_padding;
		c->separator = (struct cal_rect){x + p->left, y + p->top,
			max(in - p->left - p->right, 0), t->calendar.separator_height};
		y += p->top + t->calendar.separator_height + p->bottom;
	}

	const struct theme_box *b = &t->calendar.button.padding;
	const struct theme_box *p = &t->calendar.title.padding;
	int ew, lw;
	int bh = max(text_size(cr, t->calendar.title_font, t->calendar.earlier, false,
		&ew), text_size(cr, t->calendar.title_font, t->calendar.later, false, &lw));
	int th = text_size(cr, t->calendar.title_font, "Ag", false, &w);
	int h = max(bh + b->top + b->bottom, th + p->top + p->bottom);
	int button = clamp(max(ew, lw) + b->left + b->right, 1, in / 3);
	button = clamp(h, button, max(button, in / 3));  /* square, if it's thin */
	c->earlier = (struct cal_rect){x, y, button, h};
	c->later = (struct cal_rect){x + in - button, y, button, h};
	c->title = (struct cal_rect){x + button, y, in - 2 * button, h};
	y += h + gap;

	int text = text_size(cr, t->calendar.font, "Ag", false, &w);
	p = &t->calendar.weekday.padding;
	int columns = c->week_numbers ? 8 : 7;
	c->cell_w = in / columns;
	c->week_w = c->week_numbers ? c->cell_w : 0;
	int left = x + (in - c->cell_w * columns) / 2 + c->week_w;
	c->weekdays = (struct cal_rect){left, y, c->cell_w * 7,
		text + p->top + p->bottom};
	y += c->weekdays.h;
	p = &t->calendar.day.padding;
	c->cell_h = max(t->calendar.day_height > 0 ? t->calendar.day_height :
		text + p->top + p->bottom, 1);
	c->grid = (struct cal_rect){left, y, c->cell_w * 7, c->cell_h * ROWS};
	c->height = y + c->grid.h + pad->bottom;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

static int cells(const struct calendar *c) {
	return c->view == CALENDAR_DAYS ? ROWS * 7 : WIDE_ROWS * WIDE_COLUMNS;
}

/* The months and years fill the weekdays' place and the week numbers' too. */
static struct cal_rect cell_at(const struct calendar *c, int i) {
	if (c->view == CALENDAR_DAYS) {
		return (struct cal_rect){c->grid.x + i % 7 * c->cell_w,
			c->grid.y + i / 7 * c->cell_h, c->cell_w, c->cell_h};
	}
	int w = (c->grid.w + c->week_w) / WIDE_COLUMNS;
	int h = (c->grid.h + c->weekdays.h) / WIDE_ROWS;
	return (struct cal_rect){c->grid.x - c->week_w + i % WIDE_COLUMNS * w,
		c->weekdays.y + i / WIDE_COLUMNS * h, w, h};
}

static bool within(struct cal_rect r, double x, double y) {
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* Whether a cell holds a date there is. */
static bool cell_exists(const struct calendar *c, int i) {
	return c->view == CALENDAR_MONTHS || in_range(c->view == CALENDAR_YEARS ?
		first_year(c) + i : cal_from_days(first_cell(c) + i).year);
}

struct calendar_hit calendar_hit(const struct calendar *c, double x,
		double y) {
	if (within(c->date, x, y)) {
		return (struct calendar_hit){CALENDAR_DATE, 0};
	}
	if (within(c->earlier, x, y)) {
		return (struct calendar_hit){CALENDAR_EARLIER, 0};
	}
	if (within(c->later, x, y)) {
		return (struct calendar_hit){CALENDAR_LATER, 0};
	}
	if (within(c->title, x, y) && c->view != CALENDAR_YEARS) {
		return (struct calendar_hit){CALENDAR_TITLE, 0};
	}
	for (int i = 0; i < cells(c); i++) {
		if (within(cell_at(c, i), x, y) && cell_exists(c, i)) {
			return (struct calendar_hit){CALENDAR_CELL, i};
		}
	}
	return (struct calendar_hit){0};
}

/* ---- Moving in it --------------------------------------------------------- */

bool calendar_set_hover(struct calendar *c, struct calendar_hit hit) {
	if (hit.kind == c->hover.kind && hit.index == c->hover.index) {
		return false;
	}
	c->hover = hit;
	return true;
}

bool calendar_press(struct calendar *c, double x, double y) {
	struct calendar_hit hit = calendar_hit(c, x, y);
	switch (hit.kind) {
	case CALENDAR_NONE:
		return false;
	case CALENDAR_DATE:
		calendar_key(c, CALENDAR_KEY_TODAY);
		break;
	case CALENDAR_EARLIER:
		turn(c, -1);
		break;
	case CALENDAR_LATER:
		turn(c, 1);
		break;
	case CALENDAR_TITLE:
		widen(c);
		break;
	case CALENDAR_CELL:
		choose(c, hit.index);
		break;
	}
	c->hover = calendar_hit(c, x, y);  /* something else is under it now */
	return true;
}

bool calendar_wheel(struct calendar *c, double amount) {
	c->scrolled += amount;
	int steps = (int)(c->scrolled / 10);
	if (steps == 0) {
		return false;
	}
	c->scrolled -= steps * 10;
	turn(c, clamp(steps, -100, 100));
	return true;
}

void calendar_key(struct calendar *c, enum calendar_key key) {
	int across = c->view == CALENDAR_DAYS ? 7 : WIDE_COLUMNS;
	int step = key == CALENDAR_KEY_UP ? -across : key == CALENDAR_KEY_DOWN ?
		across : key == CALENDAR_KEY_LEFT ? -1 : key == CALENDAR_KEY_RIGHT;
	switch (key) {
	case CALENDAR_KEY_UP:
	case CALENDAR_KEY_DOWN:
	case CALENDAR_KEY_LEFT:
	case CALENDAR_KEY_RIGHT:
		if (c->view == CALENDAR_DAYS) {
			select_day(c, cal_to_days(c->selected) + step);
		} else {
			go(c, c->view == CALENDAR_MONTHS ? step : step * 12);
		}
		break;
	case CALENDAR_KEY_PAGE_UP:
		turn(c, -1);
		break;
	case CALENDAR_KEY_PAGE_DOWN:
		turn(c, 1);
		break;
	case CALENDAR_KEY_TODAY:
		c->view = CALENDAR_DAYS;
		show(c, c->today);
		break;
	case CALENDAR_KEY_ENTER:
		if (c->view != CALENDAR_DAYS) {
			c->view--;
		}
		break;
	case CALENDAR_KEY_BACK:
		widen(c);
		break;
	}
}

/* ---- Drawing -------------------------------------------------------------- */

static void draw_text(cairo_t *cr, const char *font, const char *text,
		const struct theme_colour *colour, struct cal_rect r, bool large) {
	if (!text[0] || r.w <= 0) {
		return;
	}
	PangoLayout *l = layout_text(cr, font, text, r.w, large);
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	draw_colour(cr, colour);
	cairo_move_to(cr, r.x + (r.w - w) / 2, r.y + (r.h - h) / 2);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void draw_part(cairo_t *cr, const struct theme *t, const char *font,
		const char *text, const struct theme_bar_item *item,
		struct cal_rect r, bool large) {
	if (r.w > 0 && r.h > 0) {
		draw_item(cr, t, item, r.x, r.y, r.w, r.h);
		draw_text(cr, font, text, &item->text, inside(r, &item->padding),
			large);
	}
}

/* Words for a date; "" if they don't fit. */
static void words(char *out, size_t size, const char *format,
		struct cal_date d) {
	struct tm tm = {.tm_year = d.year - 1900, .tm_mon = d.month - 1,
		.tm_mday = d.day};
	tm.tm_wday = cal_weekday(cal_to_days(d));
	if (strftime(out, size, format, &tm) == 0) {
		out[0] = '\0';
	}
}

static const struct theme_bar_item *cell_look(const struct calendar *c, int i,
		bool today, bool selected, bool other, bool weekend) {
	const struct theme *t = c->theme;
	bool hover = c->hover.kind == CALENDAR_CELL && c->hover.index == i;
	return today ? hover ? &t->calendar.today_hover : &t->calendar.today :
		selected ? hover ? &t->calendar.selected_hover :
		&t->calendar.selected :
		other ? hover ? &t->calendar.other_hover : &t->calendar.other :
		weekend ? hover ? &t->calendar.weekend_hover : &t->calendar.weekend :
		hover ? &t->calendar.day_hover : &t->calendar.day;
}

static void paint_days(const struct calendar *c, cairo_t *cr) {
	const struct theme *t = c->theme;
	const char *font = t->calendar.font;
	long first = first_cell(c);
	char text[64];
	struct cal_rect r = c->weekdays;
	r.w = c->cell_w;
	for (int i = 0; i < 7; i++, r.x += r.w) {
		/* Any week has the names; 1970-01-04 was a Sunday. */
		words(text, sizeof(text), "%a",
			cal_from_days(3 + (c->first_weekday + i) % 7));
		draw_part(cr, t, font, text, &t->calendar.weekday, r, false);
	}
	for (int row = 0; c->week_w && row < ROWS; row++) {
		/* The week most of the row is in. */
		snprintf(text, sizeof(text), "%d", cal_iso_week(first + row * 7 +
			(4 - c->first_weekday + 7) % 7));
		draw_part(cr, t, font, text, &t->calendar.week, (struct cal_rect){
			c->grid.x - c->week_w, c->grid.y + row * c->cell_h, c->week_w,
			c->cell_h}, false);
	}
	for (int i = 0; i < ROWS * 7; i++) {
		struct cal_date d = cal_from_days(first + i);
		if (!in_range(d.year)) {
			continue;
		}
		int weekday = cal_weekday(first + i);
		const struct theme_bar_item *look = cell_look(c, i,
			same(d, c->today), same(d, c->selected),
			d.month != c->month, weekday == 0 || weekday == 6);
		struct cal_rect cell = cell_at(c, i);
		draw_item(cr, t, look, cell.x, cell.y, cell.w, cell.h);
		snprintf(text, sizeof(text), "%d", d.day);
		draw_text(cr, font, text, &look->text, cell, false);
	}
}

static void paint_wide(const struct calendar *c, cairo_t *cr) {
	const struct theme *t = c->theme;
	bool months = c->view == CALENDAR_MONTHS;
	for (int i = 0; i < cells(c); i++) {
		int year = months ? c->year : first_year(c) + i, month = i + 1;
		if (!in_range(year)) {
			continue;
		}
		char text[64];
		if (months) {
			words(text, sizeof(text), "%b", (struct cal_date){year, month, 1});
		} else {
			snprintf(text, sizeof(text), "%d", year);
		}
		const struct theme_bar_item *look = cell_look(c, i,
			year == c->today.year && (!months || month == c->today.month),
			year == c->year && (!months || month == c->month), false, false);
		struct cal_rect cell = cell_at(c, i);
		draw_item(cr, t, look, cell.x, cell.y, cell.w, cell.h);
		draw_text(cr, t->calendar.font, text, &look->text, cell, false);
	}
}

void calendar_paint(const struct calendar *c, cairo_t *cr) {
	const struct theme *t = c->theme;
	char text[256];
	draw_look(cr, t, &t->calendar.look, 0, 0, c->width, c->height);
	if (strftime(text, sizeof(text), c->time_format, &c->now) == 0) {
		text[0] = '\0';
	}
	draw_part(cr, t, t->calendar.time_font, text, &t->calendar.time, c->time,
		t->calendar.time_large);
	if (strftime(text, sizeof(text), c->date_format, &c->now) == 0) {
		text[0] = '\0';
	}
	draw_part(cr, t, t->calendar.date_font, text,
		c->hover.kind == CALENDAR_DATE ? &t->calendar.date_hover :
		&t->calendar.date, c->date, false);
	if (c->separator.w > 0 && c->separator.h > 0) {
		draw_separator(cr, t, &t->calendar.separator, c->separator.x,
			c->separator.y, c->separator.w, c->separator.h);
	}

	draw_part(cr, t, t->calendar.title_font, t->calendar.earlier,
		c->hover.kind == CALENDAR_EARLIER ? &t->calendar.button_hover :
		&t->calendar.button, c->earlier, false);
	draw_part(cr, t, t->calendar.title_font, t->calendar.later,
		c->hover.kind == CALENDAR_LATER ? &t->calendar.button_hover :
		&t->calendar.button, c->later, false);
	struct cal_date shown = {c->year, c->month, 1};
	if (c->view == CALENDAR_DAYS) {
		/* The month's name by itself: some languages bend it in a date. */
		char month[128];
		words(month, sizeof(month), "%OB", shown);
		snprintf(text, sizeof(text), "%s %d", month, c->year);
	} else if (c->view == CALENDAR_MONTHS) {
		snprintf(text, sizeof(text), "%d", c->year);
	} else {
		int last = first_year(c) + 11;
		snprintf(text, sizeof(text), "%d\u2013%d", first_year(c),
			last > CALENDAR_LAST_YEAR ? CALENDAR_LAST_YEAR : last);
	}
	draw_part(cr, t, t->calendar.title_font, text,
		c->hover.kind == CALENDAR_TITLE ? &t->calendar.title_hover :
		&t->calendar.title, c->title, false);
	if (c->view == CALENDAR_DAYS) {
		paint_days(c, cr);
	} else {
		paint_wide(c, cr);
	}
}
