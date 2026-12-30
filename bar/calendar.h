// SPDX-License-Identifier: GPL-2.0-or-later
/* The calendar a click on the systembar's clock opens: the time, the date,
 * and a month, a year or twelve years to look through. No Wayland here, as
 * in start_menu.h. All lengths are in logical pixels. */
#ifndef INVISIWM_CALENDAR_H
#define INVISIWM_CALENDAR_H

#include <cairo.h>
#include <stdbool.h>
#include <time.h>
#include "theme.h"

#define CALENDAR_LAST_YEAR 9999   /* the first is 1 */

struct cal_date {
	int year, month, day;     /* month and day from 1 */
};

/* Days from 1970-01-01, in the Gregorian calendar for all years. */
long cal_to_days(struct cal_date d);
struct cal_date cal_from_days(long days);
/* 0 Sunday to 6 Saturday. */
int cal_weekday(long days);
int cal_month_days(int year, int month);
/* The ISO 8601 week a day is in. */
int cal_iso_week(long days);

enum calendar_view { CALENDAR_DAYS, CALENDAR_MONTHS, CALENDAR_YEARS };

enum calendar_kind {
	CALENDAR_NONE,
	CALENDAR_DATE,       /* today's date: goes back to it */
	CALENDAR_EARLIER, CALENDAR_LATER,
	CALENDAR_TITLE,      /* the month or year shown: a wider view */
	CALENDAR_CELL,       /* a day, month or year; index: which, from 0 */
};

struct calendar_hit {
	enum calendar_kind kind;
	int index;
};

struct cal_rect {
	int x, y, w, h;
};

struct calendar {
	/* Settings, kept by calendar_open. The formats are strftime's; "" leaves
	 * that line out. */
	char time_format[128], date_format[128];
	int first_weekday;       /* 0 Sunday to 6 Saturday */
	bool week_numbers;

	enum calendar_view view;
	struct cal_date today, selected;
	int year, month;         /* shown */
	struct tm now;
	struct calendar_hit hover;
	double scrolled;         /* the wheel, not yet a step */

	/* From calendar_layout. */
	const struct theme *theme;
	int width, height;
	struct cal_rect time, date, separator, earlier, title, later, weekdays,
		grid;
	int cell_w, cell_h, week_w;
};

/* The first weekday where the user is, from the locale. */
int calendar_locale_weekday(void);

/* Back to how it opens: this month, today selected. */
void calendar_open(struct calendar *c, const struct tm *now);
/* The time went on. A selected today moves with it. */
void calendar_tick(struct calendar *c, const struct tm *now);
/* Measure it. Its size is the same for every month and view. */
void calendar_layout(struct calendar *c, const struct theme *theme);
/* After calendar_layout. */
void calendar_paint(const struct calendar *c, cairo_t *cr);

struct calendar_hit calendar_hit(const struct calendar *c, double x,
	double y);
/* These return true if it changed, so it needs drawing. */
bool calendar_set_hover(struct calendar *c, struct calendar_hit hit);
bool calendar_press(struct calendar *c, double x, double y);
/* The wheel; a notch is 10. */
bool calendar_wheel(struct calendar *c, double amount);

enum calendar_key {
	CALENDAR_KEY_UP, CALENDAR_KEY_DOWN, CALENDAR_KEY_LEFT,
	CALENDAR_KEY_RIGHT, CALENDAR_KEY_PAGE_UP, CALENDAR_KEY_PAGE_DOWN,
	CALENDAR_KEY_TODAY, CALENDAR_KEY_ENTER, CALENDAR_KEY_BACK,
};
void calendar_key(struct calendar *c, enum calendar_key key);

#endif
