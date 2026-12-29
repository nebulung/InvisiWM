// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the shared parser, including broken files. */
#define _DEFAULT_SOURCE
#include "../src/conf.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <stdio.h>
#include <string.h>

static int failures;
static int warnings;
static int last_warn_line;

static void count_warn(void *data, const char *name, int line, const char *msg) {
	warnings++;
	last_warn_line = line;
	if (data != NULL) {
		fprintf(stderr, "  (warning) %s:%d: %s\n", name, line, msg);
	}
}

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void parse(struct conf *c, const char *text) {
	warnings = 0;
	last_warn_line = 0;
	conf_parse_string(c, text, "test", count_warn, NULL);
}

static bool eq(const char *a, const char *b) {
	return a != NULL && strcmp(a, b) == 0;
}

static void test_basic(void) {
	struct conf c;
	parse(&c,
		"# comment\n"
		"General {\n"
		"    Theme = \"smoke\"   # trailing comment\n"
		"    Terminal = \"foot # not a comment\"\n"
		"}\n"
		"Keys { Mod+Shift+E = \"Quit\" Mod+Q = \"Close\" }\n");
	CHECK(warnings == 0);
	CHECK(c.len == 4);
	CHECK(eq(conf_get(&c, "General", "Theme"), "smoke"));
	CHECK(eq(conf_get(&c, "general", "TERMINAL"), "foot # not a comment"));
	CHECK(eq(conf_get(&c, "Keys", "Mod+Shift+E"), "Quit"));
	CHECK(eq(conf_get(&c, "Keys", "Mod+Q"), "Close"));
	CHECK(c.entries[0].line == 3);
	CHECK(conf_get(&c, "General", "Missing") == NULL);
	conf_finish(&c);
}

static void test_nested_and_escapes(void) {
	struct conf c;
	parse(&c,
		"Buttons {\n"
		"  Close {\n"
		"    Size = \"20 20\"\n"
		"  }\n"
		"  Top = \"1\"\n"
		"}\n"
		"Title { Text = \"say \\\"hi\\\" \\\\ ok\" Empty = \"\" }\n");
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "Buttons.Close", "Size"), "20 20"));
	CHECK(eq(conf_get(&c, "Buttons", "Top"), "1"));
	CHECK(eq(conf_get(&c, "Title", "Text"), "say \"hi\" \\ ok"));
	CHECK(eq(conf_get(&c, "Title", "Empty"), ""));
	conf_finish(&c);
}

static void test_last_wins(void) {
	struct conf c;
	parse(&c, "A {\n x = \"1\"\n}\nA {\n x = \"2\"\n}\n");
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "x"), "2"));
	conf_finish(&c);
}

/* Each broken line warns once, with its number, and the rest still loads. */
static void test_broken(void) {
	static const struct { const char *text; int line; } cases[] = {
		{ "A {\n x = 1\n y = \"ok\"\n}\n", 2 },          /* no quotes */
		{ "A {\n x = \"open\n y = \"ok\"\n}\n", 2 },     /* unclosed quote */
		{ "A {\n x \"v\"\n y = \"ok\"\n}\n", 2 },        /* no = */
		{ "A {\n = \"v\"\n y = \"ok\"\n}\n", 2 },        /* no name */
		{ "A {\n x =\n y = \"ok\"\n}\n", 2 },            /* no value */
		{ "A {\n { \n y = \"ok\"\n}\n", 2 },             /* stray { */
		{ "x = \"v\"\nA {\n y = \"ok\"\n}\n", 1 },       /* outside section */
		{ "}\nA {\n y = \"ok\"\n}\n", 1 },               /* stray } */
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct conf c;
		parse(&c, cases[i].text);
		if (warnings != 1 || last_warn_line != cases[i].line ||
				!eq(conf_get(&c, "A", "y"), "ok")) {
			fprintf(stderr, "FAIL broken case %zu: %d warnings, line %d\n",
				i, warnings, last_warn_line);
			failures++;
		}
		conf_finish(&c);
	}
}

static void test_unclosed_and_odd(void) {
	struct conf c;
	parse(&c, "A {\n y = \"ok\"\n");
	CHECK(warnings == 1);
	CHECK(eq(conf_get(&c, "A", "y"), "ok"));
	conf_finish(&c);

	parse(&c, "");
	CHECK(warnings == 0 && c.len == 0);
	conf_finish(&c);

	parse(&c, "A {\r\n y = \"ok\"\r\n}\r\n"); /* Windows line ends */
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "y"), "ok"));
	conf_finish(&c);

	parse(&c, "A{y=\"ok\"}"); /* no spaces, no final newline */
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "y"), "ok"));
	conf_finish(&c);

	parse(&c, "\x01\xff garbage {{{ \"\n");
	CHECK(warnings >= 1);
	conf_finish(&c);

	CHECK(!conf_parse_file(&c, "/nonexistent/trinitywm.conf", NULL, NULL));
	CHECK(c.len == 0);
}

static void test_comments(void) {
	struct conf c;
	parse(&c,
		"// line comment\n"
		"A { // after a brace\n"
		"  x = \"1\" /* inline */ y = \"2\"\n"
		"  /* across\n"
		"     z = \"no\"\n"
		"  lines */ w = \"3\"\n"
		"  u = \"a // b /* c\"\n"
		"  Mod+/ = \"slash\"\n"
		"}\n");
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "x"), "1"));
	CHECK(eq(conf_get(&c, "A", "y"), "2"));
	CHECK(conf_get(&c, "A", "z") == NULL);
	CHECK(eq(conf_get(&c, "A", "w"), "3"));
	CHECK(eq(conf_get(&c, "A", "u"), "a // b /* c"));
	CHECK(eq(conf_get(&c, "A", "Mod+/"), "slash"));
	conf_finish(&c);

	parse(&c, "A { x = \"1\" }\n/* never closed\n");
	CHECK(warnings == 1);
	conf_finish(&c);
}

static void test_variables(void) {
	struct conf c;
	setenv("TRINITYWM_TEST_ENV", "from-env", 1);
	parse(&c,
		"$Term = \"foot\"\n"
		"$Cmd = \"$Term -e top\"\n"
		"$Term = \"$Term --big\"\n"  /* refers to the old value: no loop */
		"A {\n"
		"  a = \"$Cmd\"\n"
		"  b = \"${Term}x\"\n"
		"  c = \"$_TRINITYWM_TEST_ENV\"\n"
		"  d = \"\\$Term costs $ 5\"\n"
		"  $Local = \"in a section\"\n"
		"  e = \"$Local\"\n"
		"}\n");
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "a"), "foot -e top"));
	CHECK(eq(conf_get(&c, "A", "b"), "foot --bigx"));
	CHECK(eq(conf_get(&c, "A", "c"), "from-env"));
	CHECK(eq(conf_get(&c, "A", "d"), "$Term costs $ 5"));
	CHECK(eq(conf_get(&c, "A", "e"), "in a section"));
	CHECK(eq(conf_var(&c, "term"), "foot --big"));
	conf_finish(&c);

	parse(&c, "A {\n x = \"$Nope here\"\n}\n");
	CHECK(warnings == 1 && last_warn_line == 2);
	CHECK(eq(conf_get(&c, "A", "x"), "$Nope here"));
	conf_finish(&c);

	parse(&c, "$_HOME = \"x\"\n$bad-name = \"x\"\n");
	CHECK(warnings == 2);
	conf_finish(&c);
}

static void test_templates(void) {
	struct conf c;
	parse(&c,
		"Define Base {\n"
		"  Height = \"20\"\n"
		"  Close { Size = \"16 16\" }\n"
		"}\n"
		"Define More { @Base Width = \"5\" }\n"
		"Frame { @Base Height = \"24\" }\n"
		"Other { @More }\n");
	CHECK(warnings == 0);
	CHECK(conf_get(&c, "Base", "Height") == NULL);
	CHECK(eq(conf_get(&c, "Frame", "Height"), "24"));
	CHECK(eq(conf_get(&c, "Frame.Close", "Size"), "16 16"));
	CHECK(eq(conf_get(&c, "Other", "Height"), "20"));
	CHECK(eq(conf_get(&c, "Other", "Width"), "5"));
	CHECK(eq(conf_get(&c, "Other.Close", "Size"), "16 16"));
	conf_finish(&c);

	/* Each section in a template gets its own block each time it is pasted;
	 * what is outside them is in the block it is pasted into. */
	parse(&c,
		"Define T { a = \"1\" S { b = \"2\" N { c = \"3\" } d = \"4\" } "
		"S { e = \"5\" } f = \"6\" }\n"
		"X { g = \"7\" @T @T h = \"8\" }\n");
	CHECK(warnings == 0);
	CHECK(c.len == 14);
	if (c.len == 14) {
		const struct conf_entry *e = c.entries;
		unsigned x = e[0].block;
		CHECK(x != 0 && e[13].block == x);
		for (int i = 1; i <= 7; i += 6) {
			CHECK(e[i].block == x && e[i + 5].block == x);
			CHECK(e[i + 1].block > x && e[i + 3].block == e[i + 1].block);
			CHECK(e[i + 2].block > e[i + 1].block);
			CHECK(e[i + 4].block > e[i + 2].block);
		}
		CHECK(e[8].block > e[5].block);
	}
	conf_finish(&c);

	parse(&c, "A { @Missing }\nDefine S { @S }\n");
	CHECK(warnings == 2);
	conf_finish(&c);
}

static void write_file(const char *path, const char *text) {
	FILE *f = fopen(path, "w");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void test_include_and_layers(void) {
	char dir[] = "/tmp/trinitywm-test-XXXXXX";
	if (mkdtemp(dir) == NULL) {
		CHECK(!"mkdtemp");
		return;
	}
	char main_path[300], inc[300], loop[300], user[300];
	snprintf(main_path, sizeof(main_path), "%s/main.conf", dir);
	snprintf(inc, sizeof(inc), "%s/inc.conf", dir);
	snprintf(loop, sizeof(loop), "%s/loop.conf", dir);
	snprintf(user, sizeof(user), "%s/user.conf", dir);
	write_file(main_path,
		"$Colour = \"red\"\n"
		"A {\n"
		"  INCLUDE = \"inc.conf\"\n"
		"  after = \"yes\"\n"
		"}\n"
		"INCLUDE = \"loop.conf\"\n"
		"INCLUDE = \"missing.conf\"\n");
	write_file(inc, "x = \"$Colour\"\nB { y = \"2\" }\n");
	write_file(loop, "L { z = \"1\" }\nINCLUDE = \"loop.conf\"\n");
	write_file(user, "A { x = \"blue\" }\nU { c = \"$Colour\" }\n");

	struct conf c;
	conf_init(&c);
	warnings = 0;
	CHECK(conf_add_file(&c, main_path, count_warn, NULL));
	CHECK(warnings == 2); /* the loop and the missing file */
	CHECK(eq(conf_get(&c, "A", "x"), "red"));
	CHECK(eq(conf_get(&c, "A.B", "y"), "2"));
	CHECK(eq(conf_get(&c, "A", "after"), "yes"));
	CHECK(eq(conf_get(&c, "L", "z"), "1"));
	for (size_t i = 0; i < c.len; i++) {
		if (strcmp(c.entries[i].key, "y") == 0) {
			CHECK(strstr(c.entries[i].file, "inc.conf") != NULL);
			CHECK(c.entries[i].line == 2);
		}
	}
	/* A second layer overrides and sees the first layer's variables. */
	warnings = 0;
	CHECK(conf_add_file(&c, user, count_warn, NULL));
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "x"), "blue"));
	CHECK(eq(conf_get(&c, "U", "c"), "red"));
	conf_finish(&c);

	remove(main_path);
	remove(inc);
	remove(loop);
	remove(user);
	rmdir(dir);
}

/* The two real files must parse with no warnings. */
static void test_real_file(const char *path, const char *section,
		const char *key, const char *want) {
	struct conf c;
	warnings = 0;
	CHECK(conf_parse_file(&c, path, count_warn, (void *)1));
	CHECK(warnings == 0);
	if (!eq(conf_get(&c, section, key), want)) {
		fprintf(stderr, "FAIL %s: %s/%s\n", path, section, key);
		failures++;
	}
	conf_finish(&c);
}

static void test_variant(void) {
	struct conf c;
	parse(&c,
		"Variant Dialog { Buttons { Maximize { } } Frame { Border = \"1\" } }\n"
		"Variant { Shaded { Frame { Border = \"2\" } } }\n"
		"Variant Bad.Name { Frame { Border = \"3\" } }\n");
	CHECK(warnings == 1);
	CHECK(eq(conf_get(&c, "Variant.Dialog.Frame", "Border"), "1"));
	CHECK(eq(conf_get(&c, "Variant.Shaded.Frame", "Border"), "2"));
	CHECK(conf_has_section(&c, "variant.dialog.buttons.maximize"));
	CHECK(conf_has_section(&c, "Variant.Dialog"));
	CHECK(!conf_has_section(&c, "Variant.Maximized"));
	CHECK(c.len == 2);
	conf_finish(&c);
}

/* A section pasted from a template counts as one, even with nothing in it. */
static void test_template_sections(void) {
	struct conf c;
	parse(&c,
		"Define T { Menu { Color = \"#fff\" Item { } } }\n"
		"Define Outer { Skin { @T } }\n"
		"Unused { }\n");
	CHECK(!conf_has_section(&c, "Menu") && !conf_has_section(&c, "Skin"));
	conf_add_string(&c, "@T\nVariant Dialog { @T }\n@Outer\n", "next",
		count_warn, NULL);
	CHECK(warnings == 0);
	CHECK(conf_has_section(&c, "Menu"));
	CHECK(conf_has_section(&c, "Menu.Item"));
	CHECK(conf_has_section(&c, "Variant.Dialog.Menu.Item"));
	CHECK(conf_has_section(&c, "Skin.Menu.Item"));
	CHECK(!conf_has_section(&c, "Item") && !conf_has_section(&c, "T"));
	/* Defined again, the old sections are gone. */
	conf_add_string(&c, "Define T { New { } }\nX { @T }\n", "last",
		count_warn, NULL);
	CHECK(warnings == 0);
	CHECK(conf_has_section(&c, "X.New") && !conf_has_section(&c, "X.Menu"));
	conf_finish(&c);
}

static void test_quoted_names(void) {
	struct conf c;
	parse(&c,
		"Keys {\n"
		"  \"Mod4 Shift a\" = \"Close\"\n"
		"  \"Ctrl x\" { b = \"Exit\" }\n"
		"  \"$Not a var\" = \"v\"\n"
		"  \"INCLUDE\" = \"just a key\"\n"
		"  \"a.b\" { c = \"d\" }\n"
		"  \"\" = \"x\"\n"
		"}\n");
	CHECK(warnings == 2); /* $Not unknown, the empty name */
	CHECK(eq(conf_get(&c, "Keys", "Mod4 Shift a"), "Close"));
	CHECK(eq(conf_get(&c, "Keys.Ctrl x", "b"), "Exit"));
	CHECK(eq(conf_get(&c, "Keys", "$Not a var"), "v"));
	CHECK(eq(conf_get(&c, "Keys", "INCLUDE"), "just a key"));
	CHECK(eq(conf_get(&c, "Keys.a.b", "c"), "d")); /* a dot in quotes */
	conf_finish(&c);
}

/* Small files that ask for endless work. Each must stop, with one warning,
 * and keep what came before. alarm() in main ends a test that hangs. */
static void test_templates_doubling(void) {
	char text[4096];
	int n = snprintf(text, sizeof(text),
		"A { before = \"1\" }\nDefine T0 { k = \"v\" }\n");
	for (int i = 1; i <= 30; i++) {
		n += snprintf(text + n, sizeof(text) - n,
			"Define T%d { @T%d @T%d }\n", i, i - 1, i - 1);
	}
	snprintf(text + n, sizeof(text) - n, "B { @T30 }\nC { after = \"1\" }\n");
	struct conf c;
	parse(&c, text);
	CHECK(warnings == 1);
	CHECK(eq(conf_get(&c, "A", "before"), "1"));
	CHECK(conf_get(&c, "C", "after") == NULL);
	/* The next file starts afresh. */
	conf_add_string(&c, "C { after = \"2\" }\n", "next", count_warn, NULL);
	CHECK(warnings == 1);
	CHECK(eq(conf_get(&c, "C", "after"), "2"));
	conf_finish(&c);

	/* Ten levels of it is fine. */
	n = snprintf(text, sizeof(text), "Define T0 { k = \"v\" }\n");
	for (int i = 1; i <= 10; i++) {
		n += snprintf(text + n, sizeof(text) - n,
			"Define T%d { @T%d @T%d }\n", i, i - 1, i - 1);
	}
	snprintf(text + n, sizeof(text) - n, "B { @T10 }\n");
	parse(&c, text);
	CHECK(warnings == 0);
	CHECK(c.len == 1024);
	conf_finish(&c);
}

/* A comment of very many lines, and very many comments on one line. */
static void test_long_comments(void) {
	alarm(5); /* takes milliseconds, unless each line searches them all */
	size_t size = 1000000;
	char *text = malloc(size + 64);
	memcpy(text, "/*", 2);
	memset(text + 2, '\n', size);
	strcpy(text + 2 + size, "*/ A { k = \"v\" }\n");
	struct conf c;
	parse(&c, text);
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "k"), "v"));
	conf_finish(&c);
	for (size_t i = 0; i < size; i += 4) {
		memcpy(text + i, "/**/", 4);
	}
	strcpy(text + size, " A { k = \"v\" }\n");
	parse(&c, text);
	CHECK(warnings == 0);
	CHECK(eq(conf_get(&c, "A", "k"), "v"));
	conf_finish(&c);
	free(text);
	alarm(60);
}

static void test_include_hostile(void) {
	char dir[] = "/tmp/trinitywm-test-XXXXXX";
	if (mkdtemp(dir) == NULL) {
		CHECK(!"mkdtemp");
		return;
	}
	char main_path[300], fifo[300], big[300], path[300], text[300];
	snprintf(main_path, sizeof(main_path), "%s/main.conf", dir);
	snprintf(fifo, sizeof(fifo), "%s/fifo", dir);
	snprintf(big, sizeof(big), "%s/big.conf", dir);
	CHECK(mkfifo(fifo, 0600) == 0);
	write_file(big, "# big\n");
	CHECK(truncate(big, 1024 * 1024 + 1) == 0);
	write_file(main_path,
		"INCLUDE = \"/dev/zero\"\n"
		"INCLUDE = \"fifo\"\n"
		"INCLUDE = \"big.conf\"\n"
		"INCLUDE = \".\"\n"
		"A { after = \"yes\" }\n");
	struct conf c;
	warnings = 0;
	CHECK(conf_parse_file(&c, main_path, count_warn, NULL));
	CHECK(warnings == 4);
	CHECK(eq(conf_get(&c, "A", "after"), "yes"));
	conf_finish(&c);

	/* The same as the file itself; a missing one is no mistake. */
	warnings = 0;
	CHECK(!conf_parse_file(&c, "/dev/zero", count_warn, NULL));
	CHECK(!conf_parse_file(&c, fifo, count_warn, NULL));
	CHECK(!conf_parse_file(&c, big, count_warn, NULL));
	CHECK(warnings == 3);
	CHECK(!conf_parse_file(&c, "/nonexistent/x.conf", count_warn, NULL));
	CHECK(warnings == 3);

	/* Files that each include the next one eight times. */
	for (int i = 0; i < 14; i++) {
		snprintf(path, sizeof(path), "%s/%d.conf", dir, i);
		int n = 0;
		for (int j = 0; j < 8; j++) {
			n += snprintf(text + n, sizeof(text) - n,
				"INCLUDE = \"%d.conf\"\n", i + 1);
		}
		write_file(path, i < 13 ? text : "A { k = \"v\" }\n");
	}
	snprintf(path, sizeof(path), "%s/0.conf", dir);
	warnings = 0;
	CHECK(conf_parse_file(&c, path, count_warn, NULL));
	CHECK(warnings == 1);
	CHECK(eq(conf_get(&c, "A", "k"), "v"));
	conf_finish(&c);

	for (int i = 0; i < 14; i++) {
		snprintf(path, sizeof(path), "%s/%d.conf", dir, i);
		unlink(path);
	}
	unlink(main_path);
	unlink(fifo);
	unlink(big);
	rmdir(dir);
}

int main(int argc, char **argv) {
	alarm(60);
	test_basic();
	test_nested_and_escapes();
	test_last_wins();
	test_broken();
	test_unclosed_and_odd();
	test_comments();
	test_variables();
	test_templates();
	test_template_sections();
	test_include_and_layers();
	test_quoted_names();
	test_variant();
	test_templates_doubling();
	test_long_comments();
	test_include_hostile();
	if (argc == 3) {
		test_real_file(argv[1], "General", "NestedModifier", "Ctrl+Alt");
		test_real_file(argv[2], "Buttons.Close", "Size", "16 16");
	}
	if (failures == 0) {
		printf("conf tests passed\n");
	}
	return failures ? 1 : 0;
}
