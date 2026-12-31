// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "apps.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_DEPTH 4  /* folders inside applications/ */

/* In the order they are looked for: an app with several goes to the first. */
static const struct {
	const char *name;
	enum app_category category;
} categories[] = {
	{"Settings", APP_SETTINGS}, {"Game", APP_GAMES},
	{"Development", APP_DEVELOPMENT}, {"Education", APP_EDUCATION},
	{"Science", APP_EDUCATION}, {"Office", APP_OFFICE},
	{"Graphics", APP_GRAPHICS}, {"AudioVideo", APP_MULTIMEDIA},
	{"Audio", APP_MULTIMEDIA}, {"Video", APP_MULTIMEDIA},
	{"Network", APP_INTERNET}, {"System", APP_SYSTEM},
	{"Utility", APP_ACCESSORIES},
};

const char *app_category_name(enum app_category category) {
	static const char *const names[APP_CATEGORIES] = {
		[APP_INTERNET] = "Internet", [APP_OFFICE] = "Office",
		[APP_GRAPHICS] = "Graphics", [APP_MULTIMEDIA] = "Multimedia",
		[APP_GAMES] = "Games", [APP_DEVELOPMENT] = "Development",
		[APP_EDUCATION] = "Education", [APP_ACCESSORIES] = "Accessories",
		[APP_SETTINGS] = "Settings", [APP_SYSTEM] = "System",
		[APP_OTHER] = "Other",
	};
	return (unsigned)category < APP_CATEGORIES ? names[category] : "Other";
}

/* ---- Values --------------------------------------------------------------- */

static bool utf8(const char *text) {
	const unsigned char *s = (const unsigned char *)text;
	while (*s) {
		int more;
		uint32_t c, least;
		if (*s < 0x80) {
			s++;
			continue;
		} else if ((*s & 0xe0) == 0xc0) {
			more = 1, c = *s & 0x1f, least = 0x80;
		} else if ((*s & 0xf0) == 0xe0) {
			more = 2, c = *s & 0x0f, least = 0x800;
		} else if ((*s & 0xf8) == 0xf0) {
			more = 3, c = *s & 0x07, least = 0x10000;
		} else {
			return false;
		}
		s++;
		while (more-- > 0) {
			if ((*s & 0xc0) != 0x80) {
				return false;  /* the final NUL too */
			}
			c = c << 6 | (*s++ & 0x3f);
		}
		if (c < least || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
			return false;
		}
	}
	return true;
}

/* A value with its \s \n \t \r \\ undone; any other backslash stays, as
 * Exec has a second round of its own. */
static char *unescape(const char *v, size_t n) {
	char *out = malloc(n + 1), *o = out;
	if (!out) {
		return NULL;
	}
	for (size_t i = 0; i < n; i++) {
		if (v[i] == '\\' && i + 1 < n) {
			const char *from = "sntr\\", *to = " \n\t\r\\";
			const char *at = strchr(from, v[i + 1]);
			if (at && *at) {
				*o++ = to[at - from];
				i++;
				continue;
			}
		}
		*o++ = v[i];
	}
	*o = '\0';
	return out;
}

/* Text to show: one line of UTF-8. NULL, freeing v, if it can't be. */
static char *shown_text(char *v) {
	if (!v || !v[0] || !utf8(v)) {
		free(v);
		return NULL;
	}
	for (char *c = v; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			*c = ' ';
		}
	}
	return v;
}

/* Whether list, words split by any of seps, has word. */
static bool has_word(const char *list, const char *seps, const char *word,
		size_t n) {
	while (list && *list) {
		size_t len = strcspn(list, seps);
		if (len == n && n > 0 && strncmp(list, word, n) == 0) {
			return true;
		}
		list += len;
		list += *list != '\0';
	}
	return false;
}

/* Whether any of desktop's names, split by ':', is in list. */
static bool names_desktop(const char *list, const char *desktop) {
	while (desktop && *desktop) {
		size_t len = strcspn(desktop, ":");
		if (has_word(list, ";", desktop, len)) {
			return true;
		}
		desktop += len;
		desktop += *desktop != '\0';
	}
	return false;
}

/* How well a key's [tag] fits the locale: 0 not at all, up to 4. */
static int locale_fit(const char *tag, size_t n, const char *locale) {
	if (!locale) {
		return 0;
	}
	size_t lang = strcspn(locale, "_.@");
	const char *at = strchr(locale, '@');
	size_t country = strcspn(locale, ".@");
	size_t mod = at ? strlen(at) : 0;
	if (lang == 0 || n < lang || strncmp(tag, locale, lang) != 0) {
		return 0;
	}
	if (n == lang) {
		return 1;
	}
	if (mod && n == lang + mod && memcmp(tag + lang, at, mod) == 0) {
		return 2;
	}
	if (country > lang && n >= country &&
			memcmp(tag, locale, country) == 0) {
		if (n == country) {
			return 3;
		}
		if (mod && n == country + mod &&
				memcmp(tag + country, at, mod) == 0) {
			return 4;
		}
	}
	return 0;
}

/* ---- One file ------------------------------------------------------------- */

void app_finish(struct app *app) {
	free(app->id);
	free(app->file);
	free(app->name);
	free(app->generic);
	free(app->keywords);
	free(app->exec);
	free(app->icon);
	free(app->path);
	free(app->try_exec);
	free(app->wm_class);
	*app = (struct app){0};
}

enum { NAME, GENERIC, KEYWORDS, EXEC, ICON, PATH, TRY_EXEC, TYPE, TERMINAL,
	CATEGORIES, HIDDEN, NO_DISPLAY, ONLY_IN, NOT_IN, WM_CLASS,
	KEYS };

static const char *const key_names[KEYS] = {"Name", "GenericName",
	"Keywords", "Exec", "Icon", "Path", "TryExec", "Type", "Terminal",
	"Categories", "Hidden", "NoDisplay", "OnlyShowIn", "NotShowIn",
	"StartupWMClass"};

static bool is(const char *value, const char *word) {
	return value && strcmp(value, word) == 0;
}

static char *take(char **value) {
	char *v = *value;
	*value = NULL;
	return v;
}

static bool space(char c) {
	return c == ' ' || c == '\t' || c == '\r';
}

bool app_parse(struct app *app, const char *text, size_t size,
		const char *id, const char *file, const char *locale,
		const char *desktop) {
	*app = (struct app){0};
	char *values[KEYS] = {0};
	int fit[KEYS];
	for (int k = 0; k < KEYS; k++) {
		fit[k] = -1;
	}
	bool ours = false, ok = false;
	if (size > APPS_MAX_FILE || memchr(text, '\0', size)) {
		return false;
	}
	for (size_t at = 0; at < size;) {
		const char *line = text + at;
		const char *nl = memchr(line, '\n', size - at);
		size_t n = nl ? (size_t)(nl - line) : size - at;
		at += n + 1;
		while (n && space(line[n - 1])) {
			n--;
		}
		if (n == 0 || line[0] == '#') {
			continue;
		}
		if (line[0] == '[') {
			if (ours) {
				break;  /* the actions and the rest */
			}
			ours = n == 15 && memcmp(line, "[Desktop Entry]", 15) == 0;
			continue;
		}
		const char *eq = memchr(line, '=', n);
		if (!ours || !eq) {
			continue;
		}
		size_t key = eq - line;
		while (key && space(line[key - 1])) {
			key--;
		}
		const char *value = eq + 1, *end = line + n;
		while (value < end && space(*value)) {
			value++;
		}
		if (end - value > APPS_MAX_VALUE) {
			continue;
		}
		int f = 0;
		const char *tag = memchr(line, '[', key);
		if (tag) {
			if (line[key - 1] != ']') {
				continue;
			}
			f = locale_fit(tag + 1, line + key - 1 - (tag + 1), locale);
			key = tag - line;
			if (f == 0) {
				continue;
			}
		}
		for (int k = 0; k < KEYS; k++) {
			if (strlen(key_names[k]) != key ||
					memcmp(key_names[k], line, key) != 0 ||
					(tag && k > KEYWORDS) || f <= fit[k]) {
				continue;
			}
			char *v = unescape(value, end - value);
			if (k <= KEYWORDS) {
				v = shown_text(v);
			}
			if (v) {
				free(values[k]);
				values[k] = v;
				fit[k] = f;
			}
		}
	}
	if (is(values[TYPE], "Application") && values[NAME] && values[EXEC] &&
			!is(values[HIDDEN], "true") && !is(values[NO_DISPLAY], "true") &&
			(!values[ONLY_IN] || names_desktop(values[ONLY_IN], desktop)) &&
			!names_desktop(values[NOT_IN], desktop)) {
		app->id = strdup(id);
		app->file = strdup(file);
		app->name = take(&values[NAME]);
		app->generic = take(&values[GENERIC]);
		app->keywords = take(&values[KEYWORDS]);
		app->exec = take(&values[EXEC]);
		if (values[ICON] && values[ICON][0]) {
			app->icon = take(&values[ICON]);
		}
		if (values[PATH] && values[PATH][0]) {
			app->path = take(&values[PATH]);
		}
		if (values[TRY_EXEC] && values[TRY_EXEC][0]) {
			app->try_exec = take(&values[TRY_EXEC]);
		}
		if (values[WM_CLASS] && values[WM_CLASS][0]) {
			app->wm_class = take(&values[WM_CLASS]);
		}
		app->terminal = is(values[TERMINAL], "true");
		app->category = APP_OTHER;
		for (size_t i = 0; i < sizeof(categories) / sizeof(categories[0]);
				i++) {
			const char *c = categories[i].name;
			if (has_word(values[CATEGORIES], ";", c, strlen(c))) {
				app->category = categories[i].category;
				break;
			}
		}
		char **argv = app->id && app->file ? app_argv(app) : NULL;
		ok = argv != NULL;
		app_argv_free(argv);
		if (!ok) {
			app_finish(app);
		}
	}
	for (int k = 0; k < KEYS; k++) {
		free(values[k]);
	}
	return ok;
}

/* ---- The command ---------------------------------------------------------- */

struct word {
	char *text;
	size_t len, size;
	bool failed;
};

static void add(struct word *w, const char *text, size_t n) {
	if (w->len + n + 1 > w->size) {
		size_t size = (w->len + n + 1) * 2;
		char *grown = realloc(w->text, size);
		if (!grown) {
			w->failed = true;
			return;
		}
		w->text = grown;
		w->size = size;
	}
	memcpy(w->text + w->len, text, n);
	w->len += n;
	w->text[w->len] = '\0';
}

void app_argv_free(char **argv) {
	for (char **a = argv; a && *a; a++) {
		free(*a);
	}
	free(argv);
}

char **app_argv(const struct app *app) {
	char **argv = calloc(APPS_MAX_ARGS + 1, sizeof(*argv));
	size_t argc = 0;
	const char *s = app->exec;
	if (!argv) {
		return NULL;
	}
	for (;;) {
		s += strspn(s, " \t\n\r");
		if (!*s) {
			break;
		}
		struct word w = {0};
		bool quoted = false, keep = false, bad = false;
		add(&w, "", 0);
		for (; *s && !bad && (quoted || !strchr(" \t\n\r", *s)); s++) {
			if (*s == '"') {
				quoted = !quoted;
				keep = true;  /* "" is an empty argument */
			} else if (*s == '\\' && s[1]) {
				add(&w, ++s, 1);
			} else if (*s != '%') {
				add(&w, s, 1);
			} else if (s[1] == '%') {
				add(&w, ++s, 1);
			} else if (s[1] == 'c') {
				s++;
				add(&w, app->name, strlen(app->name));
			} else if (s[1] == 'k') {
				s++;
				add(&w, app->file, strlen(app->file));
			} else if (s[1] == 'i') {
				/* Two arguments, if there is an icon. */
				s++;
				if (app->icon && w.len == 0 && argc + 2 < APPS_MAX_ARGS) {
					argv[argc] = strdup("--icon");
					bad = !argv[argc++];
					add(&w, app->icon, strlen(app->icon));
				}
			} else if (s[1] && strchr("fFuUdDnNvm", s[1])) {
				s++;
			} else {
				bad = true;
			}
		}
		if (bad || quoted || w.failed || argc >= APPS_MAX_ARGS) {
			free(w.text);
			app_argv_free(argv);
			return NULL;
		}
		if (w.len || keep) {
			argv[argc++] = w.text;
		} else {
			free(w.text);
		}
	}
	if (argc == 0 || !argv[0][0]) {
		app_argv_free(argv);
		return NULL;
	}
	return argv;
}

bool app_start(const struct app *app, const char *terminal) {
	char **argv = app_argv(app);
	if (!argv) {
		return false;
	}
	char *full[2 * APPS_MAX_ARGS + 3], **before = NULL;
	size_t n = 0;
	if (app->terminal) {
		/* Split as an app's command is, for "foot --app-id=x". */
		const struct app t = {.name = "", .file = "",
			.exec = (char *)(terminal ? terminal : "")};
		before = app_argv(&t);
		if (!before) {
			app_argv_free(argv);
			return false;
		}
		for (char **a = before; *a; a++) {
			full[n++] = *a;
		}
		full[n++] = "-e";
	}
	for (char **a = argv; *a; a++) {
		full[n++] = *a;
	}
	full[n] = NULL;

	/* Forked twice, so it isn't our child. The pipe closes when the program
	 * starts, and says so if it can't. */
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) != 0) {
		app_argv_free(argv);
		app_argv_free(before);
		return false;
	}
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		pid_t inner = fork();
		if (inner == 0) {
			sigset_t none;
			sigemptyset(&none);
			sigprocmask(SIG_SETMASK, &none, NULL);
			signal(SIGPIPE, SIG_DFL);
			signal(SIGCHLD, SIG_DFL);
			if (app->path && chdir(app->path) != 0) {
				/* Start it where we are. */
			}
			execvp(full[0], full);
		}
		if (inner <= 0) {
			ssize_t w = write(fds[1], "x", 1);
			(void)w;
		}
		_exit(0);
	}
	close(fds[1]);
	bool ok = pid > 0;
	if (ok) {
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
		}
		char c;
		ssize_t r;
		while ((r = read(fds[0], &c, 1)) < 0 && errno == EINTR) {
		}
		ok = r == 0;
	}
	close(fds[0]);
	app_argv_free(argv);
	app_argv_free(before);
	return ok;
}

/* ---- All of them ---------------------------------------------------------- */

struct loader {
	struct app_list *list;
	size_t size;
	int looked_at;
	const char *locale, *desktop;
};

static bool program_there(const char *name) {
	if (strchr(name, '/')) {
		return access(name, X_OK) == 0;
	}
	const char *path = getenv("PATH");
	while (path && *path) {
		size_t n = strcspn(path, ":");
		char full[4096];
		int len = snprintf(full, sizeof(full), "%.*s/%s", (int)n, path, name);
		if (n && len > 0 && (size_t)len < sizeof(full) &&
				access(full, X_OK) == 0) {
			return true;
		}
		path += n;
		path += *path != '\0';
	}
	return false;
}

/* The file's text, or NULL. Only a regular file, so a pipe can't hang us. */
static char *read_file(int dir, const char *name, size_t *size) {
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
	if (fd < 0) {
		return NULL;
	}
	struct stat st;
	char *text = NULL;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
			st.st_size <= APPS_MAX_FILE) {
		text = malloc(APPS_MAX_FILE + 1);
	}
	*size = 0;
	while (text && *size <= APPS_MAX_FILE) {
		ssize_t r = read(fd, text + *size, APPS_MAX_FILE + 1 - *size);
		if (r < 0 && errno == EINTR) {
			continue;
		}
		if (r <= 0) {
			break;
		}
		*size += r;
	}
	close(fd);
	return text;
}

/* prefix is the id so far, "" or "kde-". */
static void load_folder(struct loader *ld, const char *folder,
		const char *prefix, int depth) {
	DIR *dir = opendir(folder);
	if (!dir) {
		return;
	}
	const struct dirent *d;
	while (ld->looked_at < APPS_MAX && (d = readdir(dir))) {
		if (d->d_name[0] == '.') {
			continue;
		}
		size_t n = strlen(d->d_name);
		char id[1024], file[4096];
		int a = snprintf(id, sizeof(id), "%s%s", prefix, d->d_name);
		int b = snprintf(file, sizeof(file), "%s/%s", folder, d->d_name);
		if ((size_t)a + 2 > sizeof(id) || (size_t)b >= sizeof(file)) {
			continue;
		}
		struct stat st;
		if (fstatat(dirfd(dir), d->d_name, &st, 0) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			if (depth < MAX_DEPTH) {
				ld->looked_at++;
				strcat(id, "-");
				load_folder(ld, file, id, depth + 1);
			}
			continue;
		}
		if (n < 9 || strcmp(d->d_name + n - 8, ".desktop") != 0) {
			continue;
		}
		ld->looked_at++;
		struct app_list *l = ld->list;
		bool known = false;
		for (size_t i = 0; i < l->len && !known; i++) {
			known = strcmp(l->apps[i].id, id) == 0;
		}
		if (known) {
			continue;
		}
		if (l->len == ld->size) {
			size_t size = ld->size ? ld->size * 2 : 128;
			struct app *grown = realloc(l->apps, size * sizeof(*grown));
			if (!grown) {
				break;
			}
			l->apps = grown;
			ld->size = size;
		}
		size_t size;
		char *text = read_file(dirfd(dir), d->d_name, &size);
		struct app *app = &l->apps[l->len];
		if (!text || !app_parse(app, text, size, id, file, ld->locale,
				ld->desktop) ||
				(app->try_exec && !program_there(app->try_exec))) {
			/* Not shown, but its id still hides the same one in a later
			 * folder; apps_load drops it at the end. */
			if (text) {
				app_finish(app);
			}
			*app = (struct app){.id = strdup(id)};
		}
		free(text);
		l->len += app->id != NULL;
	}
	closedir(dir);
}

static int by_name(const void *a, const void *b) {
	const struct app *x = a, *y = b;
	int c = strcasecmp(x->name, y->name);
	return c ? c : strcmp(x->id, y->id);
}

static const char *env(const char *name) {
	const char *v = getenv(name);
	return v && v[0] ? v : NULL;
}

void apps_load(struct app_list *list) {
	*list = (struct app_list){0};
	struct loader ld = {.list = list, .desktop = env("XDG_CURRENT_DESKTOP")};
	ld.locale = env("LC_ALL");
	if (!ld.locale) {
		ld.locale = env("LC_MESSAGES");
	}
	if (!ld.locale) {
		ld.locale = env("LANG");
	}
	char folder[4096];
	const char *home = env("XDG_DATA_HOME");
	int n = -1;
	if (home) {
		n = snprintf(folder, sizeof(folder), "%s/applications", home);
	} else if ((home = env("HOME"))) {
		n = snprintf(folder, sizeof(folder), "%s/.local/share/applications",
			home);
	}
	if (n > 0 && (size_t)n < sizeof(folder) && folder[0] == '/') {
		load_folder(&ld, folder, "", 0);
	}
	const char *dirs = env("XDG_DATA_DIRS");
	if (!dirs) {
		dirs = "/usr/local/share:/usr/share";
	}
	while (*dirs) {
		size_t len = strcspn(dirs, ":");
		n = snprintf(folder, sizeof(folder), "%.*s/applications", (int)len,
			dirs);
		if (n > 0 && (size_t)n < sizeof(folder) && folder[0] == '/') {
			load_folder(&ld, folder, "", 0);
		}
		dirs += len;
		dirs += *dirs != '\0';
	}
	size_t kept = 0;
	for (size_t i = 0; i < list->len; i++) {
		if (list->apps[i].name) {
			list->apps[kept++] = list->apps[i];
		} else {
			app_finish(&list->apps[i]);
		}
	}
	list->len = kept;
	if (kept) {
		qsort(list->apps, kept, sizeof(*list->apps), by_name);
	}
}

void apps_finish(struct app_list *list) {
	for (size_t i = 0; i < list->len; i++) {
		app_finish(&list->apps[i]);
	}
	free(list->apps);
	*list = (struct app_list){0};
}

/* How well app fits a window of that name: 0 not at all. */
static int window_fit(const struct app *app, const char *name) {
	size_t len = strlen(app->id), end = strlen(".desktop");
	if (len > end && strcmp(app->id + len - end, ".desktop") == 0) {
		len -= end;
	}
	size_t n = strlen(name);
	if (n == len && memcmp(app->id, name, n) == 0) {
		return 4;
	}
	if (app->wm_class && strcasecmp(app->wm_class, name) == 0) {
		return 3;
	}
	if (n == len && strncasecmp(app->id, name, n) == 0) {
		return 2;
	}
	/* "nautilus" for org.gnome.Nautilus. */
	return len > n && app->id[len - n - 1] == '.' &&
		strncasecmp(app->id + len - n, name, n) == 0;
}

const struct app *app_of_window(const struct app_list *list,
		const char *app_id) {
	const struct app *best = NULL;
	int fit = 0;
	for (size_t i = 0; app_id && app_id[0] && i < list->len; i++) {
		int f = window_fit(&list->apps[i], app_id);
		if (f > fit) {
			fit = f;
			best = &list->apps[i];
		}
	}
	return best;
}
