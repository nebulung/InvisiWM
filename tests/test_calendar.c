// SPDX-License-Identifier: GPL-2.0-or-later
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../bar/calendar.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static struct theme *t;

static struct tm at(int year, int month, int day) {
	return (struct tm){.tm_year = year - 1900, .tm_mon = month - 1,
		.tm_mday = day, .tm_hour = 12};
}

static struct calendar open_at(int year, int month, int day) {
	struct calendar c = {.time_format = "%H:%M", .date_format = "%d %B %Y",
		.first_weekday = 1};
	struct tm now = at(year, month, day);
	calendar_open(&c, &now);
	calendar_layout(&c, t);
	return c;
}

static bool is(struct cal_date d, int year, int month, int day) {
	return d.year == year && d.month == month && d.day == day;
}

static bool shows(const struct calendar *c, int year, int month) {
	return c->year == year && c->month == month &&
		c->selected.year == year && c->selected.month == month;
}

/* Against the C library, day by day. */
static void test_dates(void) {
	for (long day = -800000; day < 2900000; day += 97) {
		time_t when = (time_t)day * 86400;
		struct tm tm;
		char week[8];
		gmtime_r(&when, &tm);
		struct cal_date d = cal_from_days(day);
		strftime(week, sizeof(week), "%V", &tm);
		bool ok = is(d, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday) &&
			cal_to_days(d) == day && cal_weekday(day) == tm.tm_wday;
		if (ok && d.year > 0) {
			ok = cal_iso_week(day) == atoi(week);
		}
		if (!ok) {
			printf("day %ld: %d-%d-%d\n", day, d.year, d.month, d.day);
			failures++;
			break;
		}
	}
	CHECK(cal_month_days(2000, 2) == 29 && cal_month_days(1900, 2) == 28 &&
		cal_month_days(2028, 2) == 29 && cal_month_days(2027, 12) == 31);
	CHECK(cal_iso_week(cal_to_days((struct cal_date){2027, 1, 1})) == 53);
	CHECK(cal_iso_week(cal_to_days((struct cal_date){2024, 12, 30})) == 1);
}

static bool press(struct calendar *c, struct cal_rect r) {
	return calendar_press(c, r.x + r.w / 2, r.y + r.h / 2);
}

static void test_mouse(void) {
	struct calendar c = open_at(2026, 12, 30);
	CHECK(shows(&c, 2026, 12) && c.selected.day == 30);
	int height = c.height;
	CHECK(press(&c, c.later) && shows(&c, 2027, 1) && c.selected.day == 30);
	CHECK(press(&c, c.later) && shows(&c, 2027, 2) && c.selected.day == 28);
	CHECK(press(&c, c.date) && is(c.selected, 2026, 12, 30));
	CHECK(press(&c, c.earlier) && shows(&c, 2026, 11));
	calendar_key(&c, CALENDAR_KEY_TODAY);

	/* December 2026 starts on a Tuesday, so the first cell, a Monday, is in
	 * November; choosing it goes there. */
	CHECK(calendar_press(&c, c.grid.x + 1, c.grid.y + 1) &&
		is(c.selected, 2026, 11, 30) && shows(&c, 2026, 11));
	c.first_weekday = 0;
	calendar_key(&c, CALENDAR_KEY_TODAY);
	CHECK(calendar_press(&c, c.grid.x + 1, c.grid.y + 1) &&
		is(c.selected, 2026, 11, 29));

	/* Out to the years and back in. */
	calendar_key(&c, CALENDAR_KEY_TODAY);
	CHECK(press(&c, c.title) && c.view == CALENDAR_MONTHS);
	CHECK(press(&c, c.later) && shows(&c, 2027, 12));
	CHECK(press(&c, c.title) && c.view == CALENDAR_YEARS);
	CHECK(!press(&c, c.title));
	calendar_layout(&c, t);
	CHECK(c.height == height);
	/* 2017 to 2028: the first cell. */
	CHECK(calendar_press(&c, c.weekdays.x + 1, c.weekdays.y + 1) &&
		c.view == CALENDAR_MONTHS && shows(&c, 2017, 12));
	CHECK(calendar_press(&c, c.weekdays.x + 1, c.weekdays.y + 1) &&
		c.view == CALENDAR_DAYS && shows(&c, 2017, 1));

	CHECK(!calendar_press(&c, -5, -5));
	CHECK(!calendar_wheel(&c, 4) && calendar_wheel(&c, 6) &&
		shows(&c, 2017, 2));
	CHECK(calendar_wheel(&c, -20) && shows(&c, 2016, 12));
	CHECK(calendar_set_hover(&c, (struct calendar_hit){CALENDAR_CELL, 3}) &&
		!calendar_set_hover(&c, (struct calendar_hit){CALENDAR_CELL, 3}));
}

static void test_keys(void) {
	struct calendar c = open_at(2026, 12, 30);
	calendar_key(&c, CALENDAR_KEY_RIGHT);
	calendar_key(&c, CALENDAR_KEY_RIGHT);
	CHECK(is(c.selected, 2027, 1, 1) && shows(&c, 2027, 1));
	calendar_key(&c, CALENDAR_KEY_UP);
	CHECK(is(c.selected, 2026, 12, 25));
	calendar_key(&c, CALENDAR_KEY_PAGE_DOWN);
	CHECK(is(c.selected, 2027, 1, 25));
	calendar_key(&c, CALENDAR_KEY_BACK);
	calendar_key(&c, CALENDAR_KEY_DOWN);
	CHECK(c.view == CALENDAR_MONTHS && is(c.selected, 2027, 4, 25));
	calendar_key(&c, CALENDAR_KEY_BACK);
	calendar_key(&c, CALENDAR_KEY_LEFT);
	CHECK(c.view == CALENDAR_YEARS && is(c.selected, 2026, 4, 25));
	calendar_key(&c, CALENDAR_KEY_ENTER);
	calendar_key(&c, CALENDAR_KEY_ENTER);
	calendar_key(&c, CALENDAR_KEY_ENTER);
	CHECK(c.view == CALENDAR_DAYS && shows(&c, 2026, 4));
	calendar_key(&c, CALENDAR_KEY_TODAY);
	CHECK(is(c.selected, 2026, 12, 30));
}

static void test_midnight(void) {
	struct calendar c = open_at(2026, 12, 31);
	struct tm next = at(2027, 1, 1);
	calendar_tick(&c, &next);
	CHECK(is(c.today, 2027, 1, 1) && shows(&c, 2027, 1));
	/* Another day chosen stays so. */
	calendar_key(&c, CALENDAR_KEY_PAGE_DOWN);
	next = at(2027, 1, 2);
	calendar_tick(&c, &next);
	CHECK(is(c.today, 2027, 1, 2) && is(c.selected, 2027, 2, 1));
}

static void paint(struct calendar *c) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		c->width, c->height);
	cairo_t *cr = cairo_create(s);
	calendar_paint(c, cr);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

/* The ends of time, tiny and bare calendars, and any key anywhere. */
static void test_limits(void) {
	static const int years[] = {1, 2026, CALENDAR_LAST_YEAR};
	for (int i = 0; i < 3; i++) {
		struct calendar c = open_at(years[i], i == 2 ? 12 : 1, 1);
		c.week_numbers = true;
		for (int k = 0; k < 600; k++) {
			calendar_key(&c, (enum calendar_key)(k * 7 % 23 % 9));
			calendar_press(&c, k * 37 % c.width, k * 53 % c.height);
			calendar_wheel(&c, i == 0 ? -1e6 : 1e6);
			calendar_layout(&c, t);
			CHECK(c.year >= 1 && c.year <= CALENDAR_LAST_YEAR &&
				c.month >= 1 && c.month <= 12 && c.selected.day >= 1 &&
				c.selected.day <= cal_month_days(c.year, c.month));
			if (k % 20 == 0) {
				paint(&c);
			}
		}
	}
	struct calendar c = open_at(2026, 12, 30);
	c.time_format[0] = c.date_format[0] = '\0';
	t->calendar.width = 20;
	calendar_layout(&c, t);
	CHECK(c.time.h == 0 && c.date.h == 0 && c.separator.h == 0);
	paint(&c);
	t->calendar.width = 300;
}

int main(void) {
	setlocale(LC_ALL, "C");
	t = theme_builtin();
	CHECK(calendar_locale_weekday() == 0);
	test_dates();
	test_mouse();
	test_keys();
	test_midnight();
	test_limits();
	theme_destroy(t);
	if (failures == 0) {
		printf("calendar: all passed\n");
	}
	return failures != 0;
}
