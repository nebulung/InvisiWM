// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for .desktop files: what is shown, languages, commands, and which
 * folder wins. Argument: a folder to make files in. */
#define _GNU_SOURCE
#include "../src/apps.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define HEAD "[Desktop Entry]\nType=Application\n"

static bool parse(struct app *app, const char *text, const char *locale) {
	return app_parse(app, text, strlen(text), "a.desktop", "/x/a.desktop",
		locale, "Test:VisiWM");
}

static bool shown(const char *text) {
	struct app app;
	bool ok = parse(&app, text, NULL);
	app_finish(&app);
	return ok;
}

static void test_fields(void) {
	struct app app;
	CHECK(parse(&app, "# hello\n\n" HEAD "Name = Foo\r\nGenericName=Bar\n"
		"Keywords=a;b;\nExec=foo\nIcon=foo-icon\nPath=/tmp\nTerminal=true\n"
		"Categories=GTK;Utility;Game;\n"
		"[Desktop Action new]\nName=Wrong\nExec=wrong\n", NULL));
	CHECK(app.name && strcmp(app.name, "Foo") == 0);
	CHECK(app.generic && strcmp(app.generic, "Bar") == 0);
	CHECK(app.keywords && strcmp(app.keywords, "a;b;") == 0);
	CHECK(app.exec && strcmp(app.exec, "foo") == 0);
	CHECK(app.icon && strcmp(app.icon, "foo-icon") == 0);
	CHECK(app.path && strcmp(app.path, "/tmp") == 0);
	CHECK(app.terminal);
	CHECK(app.category == APP_GAMES);
	app_finish(&app);
	CHECK(strcmp(app_category_name(APP_OTHER), "Other") == 0);
}

static void test_shown(void) {
#define APP HEAD "Name=A\nExec=a\n"
	CHECK(shown(APP));
	CHECK(!shown(""));
	CHECK(!shown("Name=A\nExec=a\nType=Application\n"));
	CHECK(!shown("[Desktop Entry]\nType=Link\nName=A\nExec=a\n"));
	CHECK(!shown(HEAD "Name=A\n"));
	CHECK(!shown(HEAD "Exec=a\n"));
	CHECK(!shown(APP "NoDisplay=true\n"));
	CHECK(!shown(APP "Hidden=true\n"));
	CHECK(shown(APP "NoDisplay=false\n"));
	CHECK(!shown(APP "OnlyShowIn=GNOME;KDE;\n"));
	CHECK(shown(APP "OnlyShowIn=GNOME;VisiWM;\n"));
	CHECK(!shown(APP "NotShowIn=VisiWM\n"));
	CHECK(shown(APP "NotShowIn=Trinity;\n"));
	/* Not UTF-8, and overlong. */
	CHECK(!shown(HEAD "Name=\xff\nExec=a\n"));
	CHECK(!shown(HEAD "Name=\xc0\x80\nExec=a\n"));
	CHECK(!shown(HEAD "Name=\xe2\x82\nExec=a\n"));
	struct app app;
	CHECK(!app_parse(&app, APP "\0", sizeof(APP), "a", "a", NULL, NULL));
	char *big = malloc(APPS_MAX_FILE + 1);
	memset(big, '#', APPS_MAX_FILE + 1);
	CHECK(!app_parse(&app, big, APPS_MAX_FILE + 1, "a", "a", NULL, NULL));
	free(big);
}

static void check_name(const char *locale, const char *want) {
	struct app app;
	CHECK(parse(&app, HEAD "Exec=a\nName[sr]=sr\nName[sr_YU]=sr_YU\n"
		"Name[sr@Latn]=sr@Latn\nName[sr_YU@Latn]=sr_YU@Latn\nName=plain\n"
		"Name[de]=de\nName[]=none\nName[=broken\n", locale));
	if (!app.name || strcmp(app.name, want) != 0) {
		fprintf(stderr, "FAIL locale %s: %s, not %s\n", locale ? locale : "-",
			app.name ? app.name : "-", want);
		failures++;
	}
	app_finish(&app);
}

static void test_locale(void) {
	check_name(NULL, "plain");
	check_name("C", "plain");
	check_name("fr_FR.UTF-8", "plain");
	check_name("de_AT.UTF-8", "de");
	check_name("sr_YU.UTF-8@Latn", "sr_YU@Latn");
	check_name("sr_YU.UTF-8", "sr_YU");
	check_name("sr_RS@Latn", "sr@Latn");
	check_name("sr", "sr");
}

/* The arguments joined with '|', or "-" for a command that is refused. */
static void check_argv(const char *exec, const char *want) {
	struct app app = {.name = "My App", .file = "/x/a.desktop",
		.icon = "pic", .exec = (char *)exec};
	char got[1024] = "";
	char **argv = app_argv(&app);
	for (char **a = argv; a && *a; a++) {
		strcat(got, a == argv ? "" : "|");
		strcat(got, *a);
	}
	if (strcmp(argv ? got : "-", want) != 0) {
		fprintf(stderr, "FAIL %s: got %s, not %s\n", exec, argv ? got : "-",
			want);
		failures++;
	}
	app_argv_free(argv);
}

static void test_argv(void) {
	check_argv("foo", "foo");
	check_argv("  foo   --bar  baz ", "foo|--bar|baz");
	check_argv("foo %U", "foo");
	check_argv("foo --file=%f end", "foo|--file=|end");
	check_argv("foo 100%%", "foo|100%");
	check_argv("foo %c", "foo|My App");
	check_argv("foo %k", "foo|/x/a.desktop");
	check_argv("foo %i x", "foo|--icon|pic|x");
	check_argv("\"/opt/My App/run\" \"\" a", "/opt/My App/run||a");
	check_argv("sh -c \"echo \\\"\\$HOME\\\"\"", "sh|-c|echo \"$HOME\"");
	/* Nothing here is for a shell. */
	check_argv("foo; rm $(x) `y` | z", "foo;|rm|$(x)|`y`|||z");
	check_argv("", "-");
	check_argv("%f", "-");
	check_argv("\"\"", "-");
	check_argv("foo \"open", "-");
	check_argv("foo %z", "-");
	check_argv("foo %", "-");
	char many[2 * APPS_MAX_ARGS + 8] = "";
	for (int i = 0; i <= APPS_MAX_ARGS; i++) {
		strcat(many, "a ");
	}
	check_argv(many, "-");
}

static void put(const char *root, const char *file, const char *text) {
	char path[4096];
	snprintf(path, sizeof(path), "%s/%s", root, file);
	for (char *s = path + 1; (s = strchr(s, '/')); s++) {
		*s = '\0';
		mkdir(path, 0755);
		*s = '/';
	}
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static void test_folders(const char *root) {
	char v[16384];
	put(root, "home/applications/b.desktop", HEAD "Name=Mine\nExec=b\n");
	put(root, "home/applications/gone.desktop", HEAD "Hidden=true\n");
	put(root, "one/applications/b.desktop", HEAD "Name=Theirs\nExec=b\n");
	put(root, "one/applications/gone.desktop", HEAD "Name=G\nExec=g\n");
	put(root, "one/applications/kde/a.desktop", HEAD "Name=alpha\nExec=a\n");
	put(root, "two/applications/no.desktop",
		HEAD "Name=No\nExec=no\nTryExec=/not/there\n");
	put(root, "two/applications/sh.desktop",
		HEAD "Name=Shell\nExec=sh\nTryExec=sh\n");
	put(root, "two/applications/readme.txt", HEAD "Name=T\nExec=t\n");
	snprintf(v, sizeof(v), "%s/home", root);
	setenv("XDG_DATA_HOME", v, 1);
	snprintf(v, sizeof(v), "%s/one:%s/two:relative:%s/none", root, root,
		root);
	setenv("XDG_DATA_DIRS", v, 1);
	unsetenv("XDG_CURRENT_DESKTOP");
	setenv("LC_ALL", "C", 1);
	struct app_list list;
	apps_load(&list);
	CHECK(list.len == 3);
	if (list.len == 3) {
		CHECK(strcmp(list.apps[0].id, "kde-a.desktop") == 0);
		CHECK(strcmp(list.apps[1].name, "Mine") == 0);
		CHECK(strcmp(list.apps[2].name, "Shell") == 0);
	}
	apps_finish(&list);
	CHECK(list.len == 0 && !list.apps);
}

static void test_windows(void) {
	struct app apps[] = {
		{.id = "org.gnome.Nautilus.desktop"},
		{.id = "nautilus-other.desktop"},
		{.id = "google-chrome.desktop", .wm_class = "Google-chrome"},
		{.id = "Foot.desktop"},
		{.id = "foot.desktop"},
		{.id = "web.desktop", .wm_class = "foot"},
		{.id = "odd"},
	};
	struct app_list list = {apps, sizeof(apps) / sizeof(apps[0])};
	CHECK(app_of_window(&list, "org.gnome.Nautilus") == &apps[0]);
	CHECK(app_of_window(&list, "nautilus") == &apps[0]);
	CHECK(app_of_window(&list, "Google-chrome") == &apps[2]);
	/* The exact name first, whatever else claims it. */
	CHECK(app_of_window(&list, "foot") == &apps[4]);
	CHECK(app_of_window(&list, "FOOT") == &apps[5]);
	CHECK(app_of_window(&list, "odd") == &apps[6]);
	CHECK(!app_of_window(&list, "gnome.nautilu"));
	CHECK(!app_of_window(&list, ".desktop"));
	CHECK(!app_of_window(&list, "") && !app_of_window(&list, NULL));
	CHECK(!app_of_window(&(struct app_list){0}, "foot"));
	struct app app;
	CHECK(parse(&app, HEAD "Name=C\nExec=c\nStartupWMClass=See\n", NULL));
	CHECK(app.wm_class && strcmp(app.wm_class, "See") == 0);
	app_finish(&app);
	CHECK(parse(&app, HEAD "Name=C\nExec=c\nStartupWMClass=\n", NULL));
	CHECK(!app.wm_class);
	app_finish(&app);
}

static void test_start(const char *root) {
	char exec[4200], out[4096];
	snprintf(out, sizeof(out), "%s/started", root);
	unlink(out);
	snprintf(exec, sizeof(exec), "touch \"%s\"", out);
	struct app app = {.name = "T", .file = "t", .exec = exec};
	CHECK(app_start(&app, NULL));
	for (int i = 0; i < 100 && access(out, F_OK) != 0; i++) {
		usleep(50000);
	}
	CHECK(access(out, F_OK) == 0);
	app.exec = "/not/there";
	CHECK(!app_start(&app, NULL));
	app.exec = "true";
	app.terminal = true;
	CHECK(!app_start(&app, NULL));
	CHECK(app_start(&app, "true"));
}

int main(int argc, char *argv[]) {
	char root[4000];
	snprintf(root, sizeof(root), "%s/test-apps", argc > 1 ? argv[1] : "/tmp");
	test_fields();
	test_shown();
	test_locale();
	test_argv();
	test_windows();
	test_folders(root);
	test_start(root);
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	printf("apps: all passed\n");
	return 0;
}
