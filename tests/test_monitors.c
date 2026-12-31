// SPDX-License-Identifier: GPL-2.0-or-later
/* Monitors sections: reading them, and placing the monitors. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/monitor_conf.h"

static int failures, warnings;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static void warned(void *data, const char *name, int line, const char *msg) {
	(void)data, (void)name, (void)line, (void)msg;
	warnings++;
}

static struct monitor_config load(const char *text, int want) {
	struct conf conf;
	struct monitor_config mc;
	conf_init(&conf);
	warnings = 0;
	conf_add_string(&conf, text, "test", warned, NULL);
	monitor_config_load(&mc, &conf, warned, NULL);
	conf_finish(&conf);
	if (warnings != want) {
		fprintf(stderr, "%d warnings, wanted %d: %s\n", warnings, want, text);
		failures++;
	}
	return mc;
}

static void test_values(void) {
	int w, h, r;
	CHECK(monitor_parse_mode("1920x1080", &w, &h, &r) && w == 1920 &&
		h == 1080 && r == 0);
	CHECK(monitor_parse_mode("2560X1440@59.94", &w, &h, &r) && r == 59940);
	const char *bad_modes[] = {"", "1920", "x1080", "1920x", "1920x1080@",
		"1920x1080@0", "1920x1080@inf", "1920x1080@60Hz", "1920x1080 ",
		"99999999999x10", "10x10", "-1920x1080", "1920x1080@1e2"};
	for (size_t i = 0; i < sizeof(bad_modes) / sizeof(char *); i++) {
		CHECK(!monitor_parse_mode(bad_modes[i], &w, &h, &r));
	}
	double s;
	CHECK(monitor_parse_scale("1.25", &s) && s == 1.25);
	const char *bad_scales[] = {"", "0", "0.4", "4.1", "nan", "1,5", "0x2",
		"1.2.3", "."};
	for (size_t i = 0; i < sizeof(bad_scales) / sizeof(char *); i++) {
		CHECK(!monitor_parse_scale(bad_scales[i], &s));
	}
	enum monitor_place p;
	char *other;
	CHECK(monitor_parse_place("-1920, 0", &p, &w, &h, &other) &&
		p == MONITOR_AT && w == -1920 && h == 0 && !other);
	CHECK(monitor_parse_place("rightof  eDP-1", &p, &w, &h, &other) &&
		p == MONITOR_RIGHT_OF && strcmp(other, "eDP-1") == 0);
	free(other);
	const char *bad_places[] = {"", "RightOf", "RightOf ", "Near eDP-1", "1",
		"1,", "1,2,3", "99999999,0", "Above a b"};
	for (size_t i = 0; i < sizeof(bad_places) / sizeof(char *); i++) {
		CHECK(!monitor_parse_place(bad_places[i], &p, &w, &h, &other));
		CHECK(!other);
	}
}

static void test_load(void) {
	struct monitor_config mc = load("Monitors { eDP-1 { Scale = \"1.5\" "
		"Mode = \"1920x1080@60\" } HDMI-A-1 { Position = \"Above eDP-1\" } "
		"edp-1 { Scale = \"2\" Mode = \"Preferred\" } }", 0);
	const struct monitor_spec *s = monitor_find(&mc, "eDP-1");
	CHECK(mc.len == 2 && s && s->scale == 2 && s->width == 0);
	s = monitor_find(&mc, "HDMI-A-1");
	CHECK(s && s->place == MONITOR_ABOVE && strcmp(s->other, "eDP-1") == 0);
	CHECK(!monitor_find(&mc, "DP-1"));
	monitor_config_finish(&mc);
	/* A mistake leaves the rest. */
	mc = load("Monitors { Scale = \"2\" a { Mode = \"big\" Scale = \"2\" "
		"Colour = \"red\" Position = \"near\" b { Scale = \"2\" } } }", 5);
	s = monitor_find(&mc, "a");
	CHECK(mc.len == 1 && s && s->scale == 2 && s->place == MONITOR_AUTO);
	monitor_config_finish(&mc);
	mc = load("Monitors { a { Position = \"Above b\" } }\n"
		"Monitors { a { Position = \"Auto\" } }", 0);
	CHECK(mc.len == 1 && mc.specs[0].place == MONITOR_AUTO &&
		!mc.specs[0].other);
	monitor_config_finish(&mc);
}

/* a is 1000x500, b 800x600 and c 400x300, connected in that order. */
static void placed(const char *text, const char *want) {
	struct monitor_config mc = load(text, 0);
	struct monitor_box b[] = {{"a", 1000, 500, 7, 7, true},
		{"b", 800, 600, 7, 7, true}, {"c", 400, 300, 7, 7, true}};
	monitor_arrange(&mc, b, 3);
	char got[100];
	snprintf(got, sizeof(got), "%d,%d %d,%d %d,%d", b[0].x, b[0].y, b[1].x,
		b[1].y, b[2].x, b[2].y);
	if (strcmp(got, want) != 0) {
		fprintf(stderr, "%s: got %s, wanted %s\n", text, got, want);
		failures++;
	}
	monitor_config_finish(&mc);
}

static void test_arrange(void) {
	placed("", "0,0 1000,0 1800,0");
	placed("Monitors { b { Position = \"LeftOf a\" } }", "800,0 0,0 1800,0");
	placed("Monitors { a { Position = \"RightOf b\" } }", "800,0 0,0 1800,0");
	placed("Monitors { b { Position = \"Above a\" } c { Position = "
		"\"Below a\" } }", "0,600 0,0 0,1100");
	/* A chain, and two on the same side: the second goes past the first. */
	placed("Monitors { a { Position = \"RightOf b\" } b { Position = "
		"\"RightOf c\" } }", "1200,0 400,0 0,0");
	placed("Monitors { b { Position = \"RightOf a\" } c { Position = "
		"\"RightOf a\" } }", "0,0 1000,0 1800,0");
	/* Each by the other: the later one wins. */
	placed("Monitors { a { Position = \"RightOf b\" } b { Position = "
		"\"RightOf a\" } }", "400,0 1400,0 0,0");
	placed("Monitors { b { Position = \"RightOf a\" } a { Position = "
		"\"RightOf b\" } }", "1200,0 400,0 0,0");
	/* Itself, or one that isn't there: on its own. */
	placed("Monitors { a { Position = \"LeftOf a\" } b { Position = "
		"\"LeftOf z\" } }", "0,0 1000,0 1800,0");
	/* As told, and moved right and down so nothing is below 0,0. */
	placed("Monitors { a { Position = \"-1000,-50\" } b { Position = "
		"\"0,0\" } }", "0,0 1000,50 1800,50");
}

int main(void) {
	test_values();
	test_load();
	test_arrange();
	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("monitor tests passed\n");
	return 0;
}
