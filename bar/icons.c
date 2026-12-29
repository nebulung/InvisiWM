// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "icons.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef HAVE_RSVG
#include <librsvg/rsvg.h>
#endif

#include "png.h"

#define MAX_DIRS 2048       /* in one index.theme */
#define MAX_THEMES 16       /* a theme and all it inherits */
#define MAX_KEPT 4096       /* icons */
#define MAX_PNG_SIDE 1024
#define MAX_SVG_FILE (2 * 1024 * 1024)
#define MAX_BASES 32

/* ---- index.theme ---------------------------------------------------------- */

static char *copy_text(const char *text, size_t n) {
	char *s = malloc(n + 1);
	if (s) {
		memcpy(s, text, n);
		s[n] = '\0';
	}
	return s;
}

void icon_index_finish(struct icon_index *index) {
	for (size_t i = 0; i < index->len; i++) {
		free(index->dirs[i].path);
	}
	free(index->dirs);
	free(index->inherits);
	*index = (struct icon_index){0};
}

/* A small whole number, or otherwise. */
static int number(const char *text, size_t n, int otherwise) {
	int v = 0;
	for (size_t i = 0; i < n; i++) {
		if (text[i] < '0' || text[i] > '9' || v > 10000) {
			return otherwise;
		}
		v = v * 10 + text[i] - '0';
	}
	return n ? v : otherwise;
}

/* A folder of the theme as it is read; done once its section ends. */
struct section {
	const char *name;
	size_t len;
	int size, scale, min, max, threshold;
	enum { FIXED, SCALABLE, THRESHOLD } type;
};

static void end_section(struct icon_index *index, size_t *room,
		const struct section *s) {
	if (!s->name || s->size <= 0 || index->len == MAX_DIRS ||
			s->name[0] == '/' || memmem(s->name, s->len, "..", 2)) {
		return;
	}
	if (index->len == *room) {
		size_t size = *room ? *room * 2 : 64;
		struct icon_dir *grown = realloc(index->dirs, size * sizeof(*grown));
		if (!grown) {
			return;
		}
		index->dirs = grown;
		*room = size;
	}
	int scale = s->scale > 0 && s->scale <= 16 ? s->scale : 1;
	int min = s->size, max = s->size;
	if (s->type == SCALABLE) {
		min = s->min > 0 ? s->min : s->size;
		max = s->max > 0 ? s->max : s->size;
	} else if (s->type == THRESHOLD) {
		min = s->size - s->threshold;
		max = s->size + s->threshold;
	}
	char *path = copy_text(s->name, s->len);
	if (path) {
		index->dirs[index->len++] = (struct icon_dir){path, s->size * scale,
			min * scale, max * scale};
	}
}

void icon_index_parse(struct icon_index *index, const char *text,
		size_t size) {
	*index = (struct icon_index){0};
	if (size > ICONS_MAX_INDEX || memchr(text, '\0', size)) {
		return;
	}
	size_t room = 0;
	struct section s = {0};
	bool top = false;
	for (size_t at = 0; at < size;) {
		const char *line = text + at;
		const char *nl = memchr(line, '\n', size - at);
		size_t n = nl ? (size_t)(nl - line) : size - at;
		at += n + 1;
		while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) {
			n--;
		}
		if (n > 2 && line[0] == '[' && line[n - 1] == ']') {
			end_section(index, &room, &s);
			top = n == 12 && memcmp(line, "[Icon Theme]", 12) == 0;
			s = (struct section){.name = top ? NULL : line + 1, .len = n - 2,
				.scale = 1, .threshold = 2, .type = THRESHOLD};
			continue;
		}
		const char *eq = memchr(line, '=', n);
		if (!eq) {
			continue;
		}
		const char *v = eq + 1;
		size_t key = eq - line, len = line + n - v;
		while (key && line[key - 1] == ' ') {
			key--;
		}
		while (len && *v == ' ') {
			v++;
			len--;
		}
#define KEY(k) (key == sizeof(k) - 1 && memcmp(line, k, key) == 0)
		if (top && KEY("Inherits") && !index->inherits) {
			index->inherits = copy_text(v, len);
		} else if (KEY("Size")) {
			s.size = number(v, len, 0);
		} else if (KEY("Scale")) {
			s.scale = number(v, len, 1);
		} else if (KEY("MinSize")) {
			s.min = number(v, len, 0);
		} else if (KEY("MaxSize")) {
			s.max = number(v, len, 0);
		} else if (KEY("Threshold")) {
			s.threshold = number(v, len, 2);
		} else if (KEY("Type")) {
			s.type = len == 5 && memcmp(v, "Fixed", 5) == 0 ? FIXED :
				len == 8 && memcmp(v, "Scalable", 8) == 0 ? SCALABLE :
				THRESHOLD;
		}
#undef KEY
	}
	end_section(index, &room, &s);
}

/* ---- The themes ----------------------------------------------------------- */

struct theme_dirs {
	char *name;
	struct icon_dir *dirs;  /* full paths of folders that are there */
	size_t len, room;
};

struct kept {
	char *name;
	int px;
	cairo_surface_t *icon;  /* NULL: not found */
};

struct icons {
	char *bases[MAX_BASES];  /* folders that hold icon themes */
	int nbases;
	struct theme_dirs themes[MAX_THEMES];
	int nthemes;
	struct kept *kept;
	size_t nkept, room;
};

/* The whole of a regular file of at most max bytes, or NULL. */
static char *read_whole(const char *path, size_t max, size_t *size) {
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
	struct stat st;
	char *text = NULL;
	*size = 0;
	if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
			st.st_size > 0 && (size_t)st.st_size <= max) {
		text = malloc(st.st_size);
	}
	while (text && *size < (size_t)st.st_size) {
		ssize_t r = read(fd, text + *size, st.st_size - *size);
		if (r < 0 && errno == EINTR) {
			continue;
		}
		if (r <= 0) {
			break;
		}
		*size += r;
	}
	if (fd >= 0) {
		close(fd);
	}
	return text;
}

static void add_base(struct icons *icons, const char *root, size_t n,
		const char *end) {
	char path[PATH_MAX];
	int len = snprintf(path, sizeof(path), "%.*s%s", (int)n, root, end);
	if (root[0] == '/' && n && len > 0 && (size_t)len < sizeof(path) &&
			icons->nbases < MAX_BASES && access(path, X_OK) == 0) {
		icons->bases[icons->nbases++] = strdup(path);
	}
}

static bool plain_name(const char *name, size_t n) {
	return n > 0 && n < 256 && name[0] != '.' && !memchr(name, '/', n);
}

static void add_theme(struct icons *icons, const char *name, size_t n) {
	if (!plain_name(name, n) || icons->nthemes == MAX_THEMES) {
		return;
	}
	for (int i = 0; i < icons->nthemes; i++) {
		if (strlen(icons->themes[i].name) == n &&
				memcmp(icons->themes[i].name, name, n) == 0) {
			return;
		}
	}
	/* The first index.theme counts, for the theme's folders in every base. */
	struct icon_index index = {0};
	bool found = false;
	for (int b = 0; b < icons->nbases && !found; b++) {
		char path[PATH_MAX];
		size_t size;
		int len = snprintf(path, sizeof(path), "%s/%.*s/index.theme",
			icons->bases[b], (int)n, name);
		char *text = (size_t)len < sizeof(path) ?
			read_whole(path, ICONS_MAX_INDEX, &size) : NULL;
		if (text) {
			icon_index_parse(&index, text, size);
			found = true;
		}
		free(text);
	}
	if (!found) {
		return;
	}
	struct theme_dirs *t = &icons->themes[icons->nthemes++];
	t->name = copy_text(name, n);
	for (int b = 0; b < icons->nbases; b++) {
		for (size_t d = 0; d < index.len; d++) {
			char path[PATH_MAX];
			int len = snprintf(path, sizeof(path), "%s/%.*s/%s",
				icons->bases[b], (int)n, name, index.dirs[d].path);
			if ((size_t)len >= sizeof(path) || access(path, X_OK) != 0) {
				continue;
			}
			if (t->len == t->room) {
				size_t room = t->room ? t->room * 2 : 64;
				struct icon_dir *grown = realloc(t->dirs,
					room * sizeof(*grown));
				if (!grown) {
					break;
				}
				t->dirs = grown;
				t->room = room;
			}
			t->dirs[t->len] = index.dirs[d];
			t->dirs[t->len++].path = strdup(path);
		}
	}
	const char *p = index.inherits;
	while (p && *p) {
		p += strspn(p, ", ");
		size_t len = strcspn(p, ",");
		size_t word = len;
		while (word && p[word - 1] == ' ') {
			word--;
		}
		/* These two come after all the others. */
		if (!(word == 7 && memcmp(p, "hicolor", 7) == 0) &&
				!(word == 7 && memcmp(p, "Adwaita", 7) == 0)) {
			add_theme(icons, p, word);
		}
		p += len;
	}
	icon_index_finish(&index);
}

/* gtk-icon-theme-name in GTK's settings files, the user's first. */
static bool gtk_theme(struct icons *icons) {
	const char *config = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	char user[2][PATH_MAX];
	for (int i = 0; i < 2; i++) {
		bool xdg = config && config[0];
		int n = snprintf(user[i], sizeof(user[i]), "%s%s/gtk-%d.0/settings.ini",
			xdg ? config : home ? home : "", xdg ? "" : "/.config", 3 + i);
		if ((size_t)n >= sizeof(user[i])) {
			user[i][0] = '\0';
		}
	}
	const char *const files[] = {user[0], user[1],
		"/etc/gtk-3.0/settings.ini", "/etc/gtk-4.0/settings.ini"};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE *f = fopen(files[i], "re");
		char line[512], name[256];
		while (f && fgets(line, sizeof(line), f)) {
			if (sscanf(line, " gtk-icon-theme-name = %255[^\r\n]", name) ==
					1) {
				char *start = name + strspn(name, "\"");
				add_theme(icons, start, strcspn(start, "\""));
			}
		}
		if (f) {
			fclose(f);
		}
		if (icons->nthemes) {
			return true;
		}
	}
	return false;
}

struct icons *icons_create(const char *theme) {
	struct icons *icons = calloc(1, sizeof(*icons));
	if (!icons) {
		return NULL;
	}
	const char *home = getenv("HOME");
	const char *data = getenv("XDG_DATA_HOME");
	const char *dirs = getenv("XDG_DATA_DIRS");
	if (home) {
		add_base(icons, home, strlen(home), "/.icons");
	}
	if (data && data[0]) {
		add_base(icons, data, strlen(data), "/icons");
	} else if (home) {
		add_base(icons, home, strlen(home), "/.local/share/icons");
	}
	dirs = dirs && dirs[0] ? dirs : "/usr/local/share:/usr/share";
	while (*dirs) {
		size_t n = strcspn(dirs, ":");
		add_base(icons, dirs, n, "/icons");
		dirs += n;
		dirs += *dirs != '\0';
	}
	if (theme && theme[0]) {
		add_theme(icons, theme, strlen(theme));
		if (!icons->nthemes) {
			fprintf(stderr, "trinitywm-bar: no icon theme called \"%s\"\n",
				theme);
		}
	}
	if (!icons->nthemes) {
		gtk_theme(icons);
	}
	add_theme(icons, "hicolor", 7);
	add_theme(icons, "Adwaita", 7);
	return icons;
}

static void drop(struct kept *k) {
	free(k->name);
	if (k->icon) {
		cairo_surface_destroy(k->icon);
	}
}

void icons_destroy(struct icons *icons) {
	if (!icons) {
		return;
	}
	for (int i = 0; i < icons->nbases; i++) {
		free(icons->bases[i]);
	}
	for (int i = 0; i < icons->nthemes; i++) {
		struct theme_dirs *t = &icons->themes[i];
		for (size_t d = 0; d < t->len; d++) {
			free(t->dirs[d].path);
		}
		free(t->dirs);
		free(t->name);
	}
	for (size_t i = 0; i < icons->nkept; i++) {
		drop(&icons->kept[i]);
	}
	free(icons->kept);
	free(icons);
}

void icons_retry(struct icons *icons) {
	size_t n = 0;
	for (size_t i = 0; icons && i < icons->nkept; i++) {
		if (icons->kept[i].icon) {
			icons->kept[n++] = icons->kept[i];
		} else {
			drop(&icons->kept[i]);
		}
	}
	if (icons) {
		icons->nkept = n;
	}
}

/* ---- One icon ------------------------------------------------------------- */

static bool ends(const char *name, const char *end) {
	size_t n = strlen(name), e = strlen(end);
	return n > e && strcasecmp(name + n - e, end) == 0;
}

static cairo_surface_t *load_png(const char *path, int px) {
	char err[128];
	cairo_surface_t *png = png_load(path, MAX_PNG_SIDE, err, sizeof(err));
	if (!png) {
		return NULL;
	}
	int w = cairo_image_surface_get_width(png);
	int h = cairo_image_surface_get_height(png);
	if (w == px && h == px) {
		return png;
	}
	double fit = (double)px / (w > h ? w : h);
	cairo_surface_t *icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		px, px);
	cairo_t *cr = cairo_create(icon);
	cairo_translate(cr, (px - w * fit) / 2, (px - h * fit) / 2);
	cairo_scale(cr, fit, fit);
	cairo_set_source_surface(cr, png, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(png);
	return icon;
}

#ifdef HAVE_RSVG
static cairo_surface_t *load_svg(const char *path, int px) {
	size_t size;
	char *text = read_whole(path, MAX_SVG_FILE, &size);
	if (!text) {
		return NULL;
	}
	/* From memory, with no base address: it can't load other files. */
	RsvgHandle *svg = rsvg_handle_new_from_data((const guint8 *)text, size,
		NULL);
	free(text);
	if (!svg) {
		return NULL;
	}
	cairo_surface_t *icon = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		px, px);
	cairo_t *cr = cairo_create(icon);
	RsvgRectangle all = {0, 0, px, px};
	bool ok = rsvg_handle_render_document(svg, cr, &all, NULL) &&
		cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	cairo_destroy(cr);
	g_object_unref(svg);
	if (!ok) {
		cairo_surface_destroy(icon);
		return NULL;
	}
	return icon;
}
#endif

static cairo_surface_t *load(const char *path, int px) {
#ifdef HAVE_RSVG
	if (ends(path, ".svg")) {
		return load_svg(path, px);
	}
#endif
	return ends(path, ".png") ? load_png(path, px) : NULL;
}

/* How far a folder's icons are from px: 0 fits. One to be made smaller
 * looks better than one made larger. */
static int distance(const struct icon_dir *d, int px) {
	if (px >= d->min && px <= d->max) {
		return 0;
	}
	return px < d->min ? d->min - px : (px - d->max) * 4;
}

static cairo_surface_t *find_in(const struct theme_dirs *t, const char *name,
		int px) {
	/* The nearest size first; a file that can't be read is passed over. */
	int above = -1;
	for (;;) {
		int next = INT_MAX;
		for (size_t i = 0; i < t->len; i++) {
			int far = distance(&t->dirs[i], px);
			if (far > above && far < next) {
				next = far;
			}
		}
		if (next == INT_MAX) {
			return NULL;
		}
		for (size_t i = 0; i < t->len; i++) {
			if (distance(&t->dirs[i], px) != next) {
				continue;
			}
			static const char *const kinds[] = {".png", ".svg"};
			for (int k = 0; k < 2; k++) {
				char path[PATH_MAX];
				int n = snprintf(path, sizeof(path), "%s/%s%s",
					t->dirs[i].path, name, kinds[k]);
				if ((size_t)n < sizeof(path) && access(path, R_OK) == 0) {
					cairo_surface_t *icon = load(path, px);
					if (icon) {
						return icon;
					}
				}
			}
		}
		above = next;
	}
}

static cairo_surface_t *find(const struct icons *icons, const char *name,
		int px) {
	if (name[0] == '/') {
		return load(name, px);
	}
	/* Some name a file here, though they shouldn't. */
	char plain[256];
	size_t n = strlen(name);
	if (ends(name, ".png") || ends(name, ".svg") || ends(name, ".xpm")) {
		n -= 4;
	}
	if (!plain_name(name, n)) {
		return NULL;
	}
	memcpy(plain, name, n);
	plain[n] = '\0';
	for (int i = 0; i < icons->nthemes; i++) {
		cairo_surface_t *icon = find_in(&icons->themes[i], plain, px);
		if (icon) {
			return icon;
		}
	}
	/* The places from before there were themes. */
	for (int b = 0; b <= icons->nbases; b++) {
		for (int k = 0; k < 2; k++) {
			char path[PATH_MAX];
			int len = snprintf(path, sizeof(path), "%s/%s%s",
				b < icons->nbases ? icons->bases[b] : "/usr/share/pixmaps",
				plain, k ? ".svg" : ".png");
			if ((size_t)len < sizeof(path) && access(path, R_OK) == 0) {
				cairo_surface_t *icon = load(path, px);
				if (icon) {
					return icon;
				}
			}
		}
	}
	return NULL;
}

cairo_surface_t *icons_get(struct icons *icons, const char *name, int px) {
	if (!icons || !name || px < 1 || px > MAX_PNG_SIDE) {
		return NULL;
	}
	for (size_t i = 0; i < icons->nkept; i++) {
		if (icons->kept[i].px == px &&
				strcmp(icons->kept[i].name, name) == 0) {
			return icons->kept[i].icon;
		}
	}
	if (icons->nkept == MAX_KEPT) {
		return NULL;
	}
	if (icons->nkept == icons->room) {
		size_t room = icons->room ? icons->room * 2 : 64;
		struct kept *grown = realloc(icons->kept, room * sizeof(*grown));
		if (!grown) {
			return NULL;
		}
		icons->kept = grown;
		icons->room = room;
	}
	struct kept *k = &icons->kept[icons->nkept++];
	*k = (struct kept){strdup(name), px, find(icons, name, px)};
	return k->icon;
}
