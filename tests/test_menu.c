// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the menu model: menu.conf, layering, mistakes, and pipe menus'
 * output treated as hostile. Argument: config/menu.conf. */
#define _POSIX_C_SOURCE 200809L
#include "../src/menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int warnings;
static char last_warning[512];

static void count_warn(void *data, const char *name, int line, const char *msg) {
	(void)data;
	warnings++;
	snprintf(last_warning, sizeof(last_warning), "%s:%d: %s", name, line, msg);
	if (getenv("VERBOSE")) {
		fprintf(stderr, "  (warning) %s\n", last_warning);
	}
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void load(struct menu_set *set, const char *text) {
	struct conf conf;
	warnings = 0;
	last_warning[0] = '\0';
	conf_parse_string(&conf, text, "test", count_warn, NULL);
	menu_set_load(set, &conf, count_warn, NULL);
	conf_finish(&conf);
}

/* The menu that ships parses with no warnings and has the basics. */
static void test_system_file(const char *path) {
	struct conf conf;
	warnings = 0;
	CHECK(conf_parse_file(&conf, path, count_warn, NULL));
	struct menu_set set;
	menu_set_load(&set, &conf, count_warn, NULL);
	conf_finish(&conf);
	CHECK(warnings == 0);
	const struct menu *root = menu_find(&set, "root");
	CHECK(root && root->title && strcmp(root->title, "TrinityWM") == 0);
	CHECK(root && root->len >= 3);
	if (root) {
		const struct menu_item *last = &root->items[root->len - 1];
		CHECK(last->kind == MENU_ENTRY && strcmp(last->label, "Exit") == 0);
		CHECK(last->mnemonic == 1); /* the x */
		CHECK(last->actions.len == 1 &&
			last->actions.v[0].type == ACTION_EXIT);
	}
	menu_set_finish(&set);
}

static void test_items(void) {
	struct menu_set set;
	load(&set,
		"Root {\n"
		"  Entry = \"_Web\"  Actions = \"Execute firefox\" Icon = \"web.png\"\n"
		"  Separator = \"Tools\"\n"
		"  Submenu = \"_More\"  Menu = \"More\"\n"
		"  Pipe = \"Places\"  Command = \"echo hi\"\n"
		"  Entry = \"snake__case\" Actions = \"Terminal\"\n"
		"}\n"
		"More { Entry = \"Close\" Actions = \"Close\" }\n");
	CHECK(warnings == 0);
	const struct menu *m = menu_find(&set, "Root");
	CHECK(m && m->len == 5);
	if (m && m->len == 5) {
		CHECK(m->items[0].kind == MENU_ENTRY && m->items[0].mnemonic == 0);
		CHECK(strcmp(m->items[0].label, "Web") == 0);
		CHECK(m->items[0].icon && strcmp(m->items[0].icon, "./web.png") == 0);
		CHECK(m->items[1].kind == MENU_SEPARATOR &&
			strcmp(m->items[1].label, "Tools") == 0);
		CHECK(m->items[2].kind == MENU_SUBMENU &&
			strcmp(m->items[2].menu, "More") == 0);
		CHECK(m->items[3].kind == MENU_PIPE && m->items[3].mnemonic == -1 &&
			strcmp(m->items[3].command, "echo hi") == 0);
		CHECK(strcmp(m->items[4].label, "snake_case") == 0 &&
			m->items[4].mnemonic == -1);
	}
	CHECK(set.len == 2);
	menu_set_finish(&set);
}

/* Each mistake is one warning, and only its item is lost. */
static void test_mistakes(void) {
	struct menu_set set;
	load(&set, "Root { Actions = \"Close\"  Entry = \"A\" Actions = \"Close\" }");
	CHECK(warnings == 1 && strstr(last_warning, "before any Entry"));
	CHECK(menu_find(&set, "Root")->len == 1);
	menu_set_finish(&set);

	load(&set, "Root { Entry = \"No actions\"  Entry = \"B\" Actions = \"Close\" }");
	CHECK(warnings == 1 && strstr(last_warning, "has no Actions"));
	CHECK(menu_find(&set, "Root")->len == 1);
	menu_set_finish(&set);

	load(&set, "Root { Entry = \"A\" Actions = \"Wibble\" }");
	CHECK(warnings == 2); /* the bad action, then the empty entry */
	CHECK(menu_find(&set, "Root")->len == 0);
	menu_set_finish(&set);

	load(&set, "Root { Submenu = \"Gone\" Menu = \"Nowhere\" }");
	CHECK(warnings == 1 && strstr(last_warning, "isn't defined"));
	CHECK(menu_find(&set, "Root")->len == 0);
	menu_set_finish(&set);

	load(&set, "Root { Separator = \"\" Menu = \"X\" }");
	CHECK(warnings == 1 && strstr(last_warning, "doesn't belong"));
	menu_set_finish(&set);

	load(&set, "Windows { Entry = \"A\" Actions = \"Close\" }");
	CHECK(warnings == 1 && strstr(last_warning, "built-in"));
	CHECK(set.len == 0);
	menu_set_finish(&set);

	load(&set, "Root { Inner { Entry = \"A\" Actions = \"Close\" } }");
	CHECK(warnings == 2 && strstr(last_warning, "can't hold a section"));
	menu_set_finish(&set);

	/* Built-in menus may be opened as submenus. */
	load(&set, "Root { Submenu = \"W\" Menu = \"windows\" }");
	CHECK(warnings == 0 && menu_find(&set, "Root")->len == 1);
	menu_set_finish(&set);
}

/* A menu named again later replaces the first whole. */
static void test_layering(void) {
	struct menu_set set;
	load(&set,
		"Root { Entry = \"Old 1\" Actions = \"Close\"\n"
		"       Entry = \"Old 2\" Actions = \"Close\" }\n"
		"Other { Entry = \"Kept\" Actions = \"Close\" }\n"
		"Root { Entry = \"New\" Actions = \"Close\" }\n");
	CHECK(warnings == 0);
	const struct menu *m = menu_find(&set, "Root");
	CHECK(m && m->len == 1 && strcmp(m->items[0].label, "New") == 0);
	CHECK(menu_find(&set, "Other") != NULL);
	menu_set_finish(&set);
}

/* Menus from a template used at the top level (found by fuzzing: this read a
 * NULL section name), where a later one replaces the first whole, as usual. */
static void test_template_top_level(void) {
	struct menu_set set;
	load(&set,
		"Define T { Mine { Entry = \"A\" Actions = \"Close\" } }\n"
		"@T\n");
	const struct menu *m = menu_find(&set, "Mine");
	CHECK(m && m->len == 1 && strcmp(m->items[0].label, "A") == 0);
	menu_set_finish(&set);

	load(&set,
		"Define T { Mine { Entry = \"A\" Actions = \"Close\" }\n"
		"           Mine { Entry = \"B\" Actions = \"Close\" } }\n"
		"@T\n");
	m = menu_find(&set, "Mine");
	CHECK(m && m->len == 1 && strcmp(m->items[0].label, "B") == 0);
	menu_set_finish(&set);
}

static void test_limits(void) {
	size_t size = 64 + (MENU_MAX_ITEMS + 5) * 48;
	char *text = malloc(size);
	size_t n = (size_t)snprintf(text, size, "Root {\n");
	for (int i = 0; i < MENU_MAX_ITEMS + 5; i++) {
		n += (size_t)snprintf(text + n, size - n,
			"Entry = \"%d\" Actions = \"Close\"\n", i);
	}
	snprintf(text + n, size - n, "}\n");
	struct menu_set set;
	load(&set, text);
	free(text);
	CHECK(warnings == 1 && strstr(last_warning, "more than"));
	CHECK(menu_find(&set, "Root")->len == MENU_MAX_ITEMS);
	menu_set_finish(&set);
}

/* Icon paths: full, from ~/, or beside the file; a pipe menu's are full. */
static void test_icons(void) {
	setenv("HOME", "/home/me", 1);
	struct conf conf;
	warnings = 0;
	conf_parse_string(&conf,
		"Root {\n"
		"  Entry = \"A\" Actions = \"Close\" Icon = \"/usr/a.png\"\n"
		"  Entry = \"B\" Actions = \"Close\" Icon = \"~/b.png\"\n"
		"  Entry = \"C\" Actions = \"Close\" Icon = \"icons/c.png\"\n"
		"  Separator = \"D\" Icon = \"d.png\"\n"
		"}\n", "/etc/tw/menu.conf", count_warn, NULL);
	struct menu_set set;
	menu_set_load(&set, &conf, count_warn, NULL);
	conf_finish(&conf);
	const struct menu *m = menu_find(&set, "Root");
	CHECK(warnings == 1 && m && m->len == 4);
	if (m && m->len == 4) {
		CHECK(strcmp(m->items[0].icon, "/usr/a.png") == 0);
		CHECK(strcmp(m->items[1].icon, "/home/me/b.png") == 0);
		CHECK(strcmp(m->items[2].icon, "/etc/tw/icons/c.png") == 0);
		CHECK(m->items[3].icon == NULL);
	}
	menu_set_finish(&set);

	struct menu p;
	const char *out =
		"Entry = \"A\" Actions = \"Close\" Icon = \"/usr/a.png\"\n"
		"Entry = \"B\" Actions = \"Close\" Icon = \"b.png\"\n";
	warnings = 0;
	CHECK(menu_parse_pipe(&p, out, strlen(out), "pipe", count_warn, NULL));
	CHECK(warnings == 1 && strstr(last_warning, "full path"));
	CHECK(p.len == 2 && strcmp(p.items[0].icon, "/usr/a.png") == 0 &&
		p.items[1].icon == NULL);
	menu_finish(&p);
}

static void test_pipe(void) {
	struct menu m;
	const char *out =
		"Entry = \"_One\" Actions = \"Execute one\"\n"
		"Separator = \"\"\n"
		"Pipe = \"Deeper\" Command = \"more\"\n";
	warnings = 0;
	CHECK(menu_parse_pipe(&m, out, strlen(out), "places", count_warn, NULL));
	CHECK(warnings == 0 && m.len == 3 && strcmp(m.name, "places") == 0);
	menu_finish(&m);

	/* Hostile output: no files, no environment, nothing outside. */
	out = "INCLUDE = \"/etc/passwd\"\n"
		"Entry = \"$_HOME\" Actions = \"Close\"\n"
		"} Sneaky { Entry = \"X\" Actions = \"Close\" }\n";
	warnings = 0;
	CHECK(menu_parse_pipe(&m, out, strlen(out), "evil", count_warn, NULL));
	CHECK(m.len == 1 && strcmp(m.items[0].label, "") == 0);
	CHECK(warnings >= 3);
	menu_finish(&m);

	char nul[] = "Entry = \"A\"\0 Actions = \"Close\"";
	CHECK(!menu_parse_pipe(&m, nul, sizeof(nul) - 1, "nul", count_warn,
		NULL));
	CHECK(m.len == 0);
	menu_finish(&m);

	size_t big = MENU_MAX_PIPE_OUTPUT + 1;
	char *huge = malloc(big);
	memset(huge, ' ', big);
	CHECK(!menu_parse_pipe(&m, huge, big, "huge", count_warn, NULL));
	CHECK(strstr(last_warning, "more than"));
	free(huge);
	menu_finish(&m);
}

int main(int argc, char *argv[]) {
	if (argc < 2) {
		fprintf(stderr, "usage: test_menu MENU_CONF\n");
		return 2;
	}
	test_system_file(argv[1]);
	test_items();
	test_mistakes();
	test_layering();
	test_template_top_level();
	test_limits();
	test_pipe();
	test_icons();
	if (failures == 0) {
		printf("menu: all tests passed\n");
	}
	return failures == 0 ? 0 : 1;
}
