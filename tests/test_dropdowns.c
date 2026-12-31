// SPDX-License-Identifier: GPL-2.0-or-later
/* DropDowns sections: reading them, and where the windows go. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/dropdown_conf.h"

static int failures, warnings;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static void warned(void *data, const char *name, int line, const char *msg) {
	(void)data, (void)name, (void)line, (void)msg;
	warnings++;
}

static struct dropdown_config load(const char *text, int want) {
	struct conf conf;
	struct dropdown_config dc;
	conf_init(&conf);
	warnings = 0;
	conf_add_string(&conf, text, "test", warned, NULL);
	dropdown_config_load(&dc, &conf, warned, NULL);
	conf_finish(&conf);
	if (warnings != want) {
		fprintf(stderr, "%d warnings, wanted %d: %s\n", warnings, want, text);
		failures++;
	}
	return dc;
}

static void test_load(void) {
	struct dropdown_config dc = load("", 0);
	const struct dropdown_spec *s = dropdown_find(&dc, "Terminal");
	CHECK(dc.len == 1 && s && !s->command);
	CHECK(s && strcmp(s->key, "Mod+grave") == 0);
	CHECK(s && s->edge == DROPDOWN_TOP && s->align == DROPDOWN_CENTRE);
	dropdown_config_finish(&dc);

	dc = load("DropDowns {\n terminal { Key = \"\" Height = \"300\" }\n"
		" music { Command = \"foot ncmpcpp\" Key = \"Mod+M\" edge = \"right\""
		" Align = \"Bottom\" Width = \"40%\" Gap = \"12\" Monitor = \"2\""
		" AppId = \"foot\" }\n}\n", 0);
	s = dropdown_find(&dc, "terminal");
	CHECK(s && s->key[0] == '\0' && s->height.value == 300 &&
		!s->height.percent);
	s = dropdown_find(&dc, "music");
	CHECK(s && strcmp(s->command, "foot ncmpcpp") == 0 &&
		s->edge == DROPDOWN_RIGHT && s->align == DROPDOWN_END &&
		s->width.percent && s->width.value == 40 && s->gap == 12 &&
		strcmp(s->monitor, "2") == 0 && strcmp(s->app_id, "foot") == 0);
	dropdown_config_finish(&dc);

	/* Each mistake is one warning, and leaves the rest alone. */
	dc = load("DropDowns {\n Key = \"Mod+A\"\n \"a b\" { Gap = \"1\" }\n"
		" x { Colour = \"red\" Gap = \"-1\" Gap = \"1001\" Width = \"5%\""
		" Width = \"101%\" Width = \"79\" Width = \"50 %\" Height = \"\""
		" Edge = \"Middle\" Align = \"\" Command = \"  \""
		" Monitor = \"\" Gap = \"7\" }\n}\n", 14);
	s = dropdown_find(&dc, "x");
	CHECK(s && s->gap == 7 && !s->width.value && !s->command);
	dropdown_config_finish(&dc);
	dc = load("DropDowns { x { Height = \"99999999999999999999\" } }", 1);
	dropdown_config_finish(&dc);

	char many[4000] = "DropDowns {\n";
	for (int i = 0; i < DROPDOWN_MAX; i++) {
		snprintf(many + strlen(many), sizeof(many) - strlen(many),
			"d%d { Gap = \"1\" }\n", i);
	}
	strcat(many, "}\n");
	dc = load(many, 1); /* terminal takes one place */
	CHECK(dc.len == DROPDOWN_MAX);
	dropdown_config_finish(&dc);
}

static void test_values(void) {
	const char *key = "width";
	CHECK(dropdown_value_ok(&key, "60%") && strcmp(key, "Width") == 0);
	CHECK(!dropdown_value_ok(&key, "60px"));
	key = "Nothing";
	CHECK(!dropdown_value_ok(&key, "1"));
	key = "Key";
	CHECK(dropdown_value_ok(&key, "") && !dropdown_value_ok(&key, "a\nb"));
	CHECK(dropdown_name_ok("my-app_2") && !dropdown_name_ok("") &&
		!dropdown_name_ok("a.b") && !dropdown_name_ok("a b"));
}

static void place(const char *text, double out, int x, int y, int w, int h) {
	char conf[300];
	snprintf(conf, sizeof(conf), "DropDowns { terminal { %s } }", text);
	struct dropdown_config dc = load(conf, 0);
	const struct dropdown_spec *s = &dc.specs[0];
	struct dropdown_box area = {100, 40, 1000, 600};
	int gx, gy, gw, gh;
	dropdown_size(s, area, &gw, &gh);
	dropdown_place(s, area, gw, gh, out, &gx, &gy);
	if (gx != x || gy != y || gw != w || gh != h) {
		fprintf(stderr, "%s: %dx%d at %d,%d, wanted %dx%d at %d,%d\n", text,
			gw, gh, gx, gy, w, h, x, y);
		failures++;
	}
	dropdown_config_finish(&dc);
}

static void test_place(void) {
	place("", 0, 250, 40, 700, 270);
	place("", 1, 250, -230, 700, 270);
	place("Edge = \"Bottom\" Gap = \"10\"", 0, 250, 360, 700, 270);
	place("Edge = \"Bottom\" Gap = \"10\"", 1, 250, 640, 700, 270);
	place("Edge = \"Left\"", 0, 100, 100, 350, 480);
	place("Edge = \"Left\"", 1, -250, 100, 350, 480);
	place("Edge = \"Right\" Align = \"Top\" Gap = \"5\"", 0, 745, 40, 350, 480);
	place("Edge = \"Right\"", 1, 1100, 100, 350, 480);
	place("Align = \"Right\" Width = \"300\" Height = \"9000\"", 0, 800, 40,
		300, 600);
	place("Width = \"100%\" Height = \"100%\" Gap = \"20\"", 0, 100, 60, 1000,
		580);
}

int main(void) {
	test_load();
	test_values();
	test_place();
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
