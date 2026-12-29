// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
#include "conf.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_DEPTH 8
#define MAX_PATH 256
#define MAX_INCLUDE 16
#define MAX_VALUE 4096
#define MAX_FILE (1024 * 1024)
/* What reading one file may cost, everything it includes and pastes counted:
 * about the bytes it stores and reads, and the names it searches. Templates
 * and INCLUDEs can double at each step, so a small file could otherwise ask
 * for any amount of memory or time. */
#define MAX_COST (16 * 1024 * 1024)
/* A stored entry, section or name, besides its text. It allows about 20,000:
 * the readers of a conf search it once for each entry, so more is slow. */
#define ENTRY_COST 800
#define INCLUDE_COST 4096

struct conf_var {
	char *name;
	char *value;
};

struct conf_template {
	char *name;
	/* section is relative to the template, and so is block: 0 is the
	 * template itself, and each section in it has a number above that. */
	struct conf_entry *entries;
	size_t len;
	unsigned nblocks; /* the highest block among the entries */
	/* The path of each section in it, relative to it, even if empty. */
	char **sections;
	size_t nsections;
};

struct parser {
	struct conf *out;
	const char *name;     /* the file being read, owned by out */
	conf_warn_fn warn;
	void *data;
	int line;
	bool in_comment;      /* inside a block comment */
	char path[MAX_PATH];  /* current section path, dot-joined */
	size_t depth_len[MAX_DEPTH + 1]; /* path length at each depth */
	unsigned block[MAX_DEPTH + 1];   /* block number at each depth */
	int depth;
	int skip_depth;       /* sections being ignored after a mistake */
	int define_depth;     /* depth of the open Define, or 0 */
	size_t define_len;    /* path length inside the open Define */
	size_t tmpl;          /* the template being defined */
	char *stack[MAX_INCLUDE + 1]; /* real paths of the files being read */
	int nstack;
	size_t *left;         /* what is left of MAX_COST; 0 stops the reading */
};

static void warnf(struct parser *p, const char *fmt, const char *arg) {
	if (p->warn == NULL) {
		return;
	}
	char msg[400];
	snprintf(msg, sizeof(msg), fmt, arg ? arg : "");
	p->warn(p->data, p->name, p->line, msg);
}

/* Take cost from what the file may still use. When it runs out, warn once and
 * return false; nothing more is read. */
static bool spend(struct parser *p, size_t cost) {
	if (*p->left == 0) {
		return false;
	}
	if (cost >= *p->left) {
		*p->left = 0;
		warnf(p, "this file grows too large, with what it includes and "
			"pastes; the rest is skipped", NULL);
		return false;
	}
	*p->left -= cost;
	return true;
}

/* Room for one more after count, or NULL. The room doubles each time count
 * reaches a power of two; between those there is enough already. */
static void *grow(void *array, size_t count, size_t size) {
	if ((count & (count - 1)) != 0) {
		return array;
	}
	return realloc(array, (count ? count * 2 : 1) * size);
}

static const char *intern_file(struct conf *c, const char *name) {
	char **files = grow(c->files, c->nfiles, sizeof(*files));
	if (files == NULL) {
		return "?";
	}
	c->files = files;
	char *copy = strdup(name);
	if (copy == NULL) {
		return "?";
	}
	files[c->nfiles++] = copy;
	return copy;
}

/* Where a comment starts at s, or false. */
static bool comment_start(const char *s) {
	return *s == '#' || (s[0] == '/' && (s[1] == '/' || s[1] == '*'));
}

static bool is_name_char(const char *s) {
	/* Names cover keys such as Mod+Shift+E and file-like words. */
	char c = *s;
	return c != '\0' && !isspace((unsigned char)c) && c != '{' && c != '}' &&
		c != '=' && c != '"' && !comment_start(s);
}

static bool is_var_char(char c) {
	return isalnum((unsigned char)c) || c == '_';
}

static const char *skip_space(const char *s) {
	while (*s == ' ' || *s == '\t' || *s == '\r') {
		s++;
	}
	return s;
}

static struct conf_var *find_var(const struct conf *c, const char *name,
		size_t len) {
	for (size_t i = 0; i < c->nvars; i++) {
		if (strlen(c->vars[i].name) == len &&
				strncasecmp(c->vars[i].name, name, len) == 0) {
			return &c->vars[i];
		}
	}
	return NULL;
}

static struct conf_template *find_template(const struct conf *c,
		const char *name, size_t len) {
	for (size_t i = 0; i < c->ntemplates; i++) {
		if (strlen(c->templates[i].name) == len &&
				strncasecmp(c->templates[i].name, name, len) == 0) {
			return &c->templates[i];
		}
	}
	return NULL;
}

struct buf {
	char *s;
	size_t n, size;
	bool full;
};

static void put(struct buf *b, const char *s, size_t len) {
	for (size_t i = 0; i < len; i++) {
		if (b->n + 1 < b->size) {
			b->s[b->n++] = s[i];
		} else {
			b->full = true;
		}
	}
	b->s[b->n] = '\0';
}

/* Expand the $variable starting at *s (on the $) into b. */
static void expand_var(struct parser *p, const char **s, struct buf *b) {
	const char *start = *s;
	const char *name = start + 1;
	bool braced = *name == '{';
	if (braced) {
		name++;
	}
	const char *end = name;
	while (is_var_char(*end)) {
		end++;
	}
	if (end == name || (braced && *end != '}')) {
		put(b, "$", 1); /* a lone $ is just a $ */
		*s = start + 1;
		return;
	}
	*s = braced ? end + 1 : end;
	size_t len = end - name;
	if (name[0] == '_' && p->out->untrusted) {
		warnf(p, "this text can't read the environment; the variable is left "
			"empty", NULL);
		return;
	}
	if (name[0] == '_') {
		char env[256];
		if (len - 1 < sizeof(env)) {
			memcpy(env, name + 1, len - 1);
			env[len - 1] = '\0';
			const char *v = getenv(env);
			put(b, v ? v : "", v ? strlen(v) : 0);
		}
		return;
	}
	if (!spend(p, p->out->nvars + 1)) {
		return;
	}
	struct conf_var *v = find_var(p->out, name, len);
	if (v != NULL) {
		if (!spend(p, strlen(v->value))) {
			return;
		}
		put(b, v->value, strlen(v->value));
		return;
	}
	char shown[80];
	snprintf(shown, sizeof(shown), "%.*s", (int)(*s - start), start);
	warnf(p, "unknown variable %s, kept as written (write \\$ for a plain $)",
		shown);
	put(b, start, *s - start);
}

/* Read a quoted value starting at *s (on the opening quote) into out,
 * expanding variables. Returns false if it doesn't end on this line. */
static bool read_value(struct parser *p, const char **s, char *out,
		size_t size) {
	struct buf b = {out, 0, size, false};
	out[0] = '\0';
	const char *q = *s + 1;
	while (*q != '"') {
		if (*p->left == 0) {
			return true; /* the caller stops too */
		}
		if (*q == '\0' || *q == '\n') {
			return false;
		}
		if (*q == '\\' && (q[1] == '"' || q[1] == '\\' || q[1] == '$')) {
			put(&b, q + 1, 1);
			q += 2;
		} else if (*q == '$') {
			expand_var(p, &q, &b);
		} else {
			put(&b, q++, 1);
		}
	}
	if (b.full) {
		warnf(p, "value too long; cut short", NULL);
	}
	*s = q + 1;
	return true;
}

static void free_strings(char **strings, size_t len) {
	for (size_t i = 0; i < len; i++) {
		free(strings[i]);
	}
	free(strings);
}

static void push_entry(struct conf_entry **entries, size_t *len,
		const char *file, const char *section, const char *key,
		size_t key_len, const char *value, int line, unsigned block) {
	struct conf_entry *e = grow(*entries, *len, sizeof(*e));
	if (e == NULL) {
		return;
	}
	*entries = e;
	e = &e[*len];
	e->file = file;
	e->section = strdup(section);
	e->key = strndup(key, key_len);
	e->value = strdup(value);
	e->line = line;
	e->block = block;
	if (!e->section || !e->key || !e->value) {
		free(e->section);
		free(e->key);
		free(e->value);
		return;
	}
	(*len)++;
}

/* The number of the section being read, or 0 outside any. */
static unsigned cur_block(const struct parser *p) {
	return p->depth > 0 ? p->block[p->depth - 1] : 0;
}

/* Path, less the open Define's own at its start. */
static const char *in_define(const struct parser *p, const char *path) {
	path += p->define_len;
	return *path == '.' ? path + 1 : path;
}

/* Add an entry, or store it in the template being defined. */
static void emit(struct parser *p, const char *section, const char *key,
		size_t key_len, const char *value, const char *file, int line,
		unsigned block) {
	if (!spend(p, ENTRY_COST + strlen(section) + key_len + strlen(value))) {
		return;
	}
	if (p->define_depth > 0) {
		const char *rel = in_define(p, section);
		struct conf_template *t = &p->out->templates[p->tmpl];
		block -= p->block[p->define_depth - 1];
		if (block > t->nblocks) {
			t->nblocks = block;
		}
		push_entry(&t->entries, &t->len, file, rel, key, key_len, value,
			line, block);
		return;
	}
	if (section[0] == '\0') {
		warnf(p, "setting outside any section; skipped", NULL);
		return;
	}
	push_entry(&p->out->entries, &p->out->len, file, section, key, key_len,
		value, line, block);
}

/* Note that a section was opened, in the conf or in the template being
 * defined. */
static void add_section(struct parser *p, const char *path) {
	char ***list = &p->out->sections;
	size_t *len = &p->out->nsections;
	if (p->define_depth > 0) {
		struct conf_template *t = &p->out->templates[p->tmpl];
		path = in_define(p, path);
		list = &t->sections;
		len = &t->nsections;
	}
	char **grown = grow(*list, *len, sizeof(*grown));
	if (grown == NULL) {
		return;
	}
	*list = grown;
	char *copy = strdup(path);
	if (copy != NULL) {
		grown[(*len)++] = copy;
	}
}

static bool open_section(struct parser *p, const char *name, size_t len) {
	if (p->skip_depth > 0 || p->depth >= MAX_DEPTH) {
		if (p->skip_depth == 0) {
			warnf(p, "sections nested too deeply; this one is ignored", NULL);
		}
		p->skip_depth++;
		return false;
	}
	size_t cur = strlen(p->path);
	size_t need = cur + (cur ? 1 : 0) + len;
	if (need + 1 > sizeof(p->path)) {
		warnf(p, "section name too long; this section is ignored", NULL);
		p->skip_depth++;
		return false;
	}
	if (!spend(p, ENTRY_COST + need)) {
		return false;
	}
	p->depth_len[p->depth] = cur;
	if (cur) {
		p->path[cur++] = '.';
	}
	memcpy(p->path + cur, name, len);
	p->path[cur + len] = '\0';
	p->block[p->depth] = ++p->out->nblocks;
	p->depth++;
	if (strcmp(name, "@define") != 0) {
		add_section(p, p->path);
	}
	return true;
}

static void close_section(struct parser *p) {
	if (p->skip_depth > 0) {
		p->skip_depth--;
	} else if (p->depth == 0) {
		warnf(p, "'}' without a section to close", NULL);
	} else {
		if (p->depth == p->define_depth) {
			p->define_depth = 0;
		}
		p->depth--;
		p->path[p->depth_len[p->depth]] = '\0';
	}
}

static void start_define(struct parser *p, const char *name, size_t len) {
	if (p->define_depth > 0 || p->skip_depth > 0) {
		if (p->skip_depth == 0) {
			warnf(p, "Define inside a Define; this one is ignored", NULL);
		}
		p->skip_depth++;
		return;
	}
	struct conf *c = p->out;
	if (!spend(p, ENTRY_COST + len + c->ntemplates)) {
		return;
	}
	struct conf_template *t = find_template(c, name, len);
	if (t != NULL) {
		/* Defining it again replaces it. */
		for (size_t i = 0; i < t->len; i++) {
			free(t->entries[i].section);
			free(t->entries[i].key);
			free(t->entries[i].value);
		}
		t->len = 0;
		t->nblocks = 0;
		free_strings(t->sections, t->nsections);
		t->sections = NULL;
		t->nsections = 0;
	} else {
		t = grow(c->templates, c->ntemplates, sizeof(*t));
		if (t == NULL) {
			p->skip_depth++;
			return;
		}
		c->templates = t;
		t = &t[c->ntemplates];
		*t = (struct conf_template){.name = strndup(name, len)};
		if (t->name == NULL) {
			p->skip_depth++;
			return;
		}
		c->ntemplates++;
	}
	if (!open_section(p, "@define", 7)) {
		return;
	}
	p->tmpl = t - c->templates;
	p->define_depth = p->depth;
	p->define_len = strlen(p->path);
}

static void use_template(struct parser *p, const char *name, size_t len) {
	if (!spend(p, p->out->ntemplates + 1)) {
		return;
	}
	struct conf_template *t = find_template(p->out, name, len);
	char shown[80];
	snprintf(shown, sizeof(shown), "%.*s", (int)len, name);
	if (t == NULL) {
		warnf(p, "no template named %s; skipped", shown);
		return;
	}
	if (p->define_depth > 0 && t == &p->out->templates[p->tmpl]) {
		warnf(p, "template %s uses itself; skipped", shown);
		return;
	}
	/* Each section in the template gets a new number each time it is pasted,
	 * so it is a section of its own, as if it were written there. They count
	 * towards the limit, which also keeps the numbers from running out. */
	if (!spend(p, t->nblocks)) {
		return;
	}
	char section[MAX_PATH * 2];
	const char *here = p->path;
	for (size_t i = 0; i < t->nsections; i++) {
		int n = snprintf(section, sizeof(section), "%s%s%s", here,
			here[0] ? "." : "", t->sections[i]);
		if (!spend(p, ENTRY_COST + n)) {
			return;
		}
		add_section(p, section);
	}
	unsigned base = p->out->nblocks;
	p->out->nblocks += t->nblocks;
	for (size_t i = 0; i < t->len && *p->left > 0; i++) {
		const struct conf_entry *e = &t->entries[i];
		snprintf(section, sizeof(section), "%s%s%s", here,
			here[0] && e->section[0] ? "." : "", e->section);
		emit(p, section, e->key, strlen(e->key), e->value, e->file, e->line,
			e->block > 0 ? base + e->block : cur_block(p));
	}
}

static void set_var(struct parser *p, const char *name, size_t len,
		const char *value) {
	if (name[0] == '_') {
		warnf(p, "$_ names read the environment and can't be set; skipped",
			NULL);
		return;
	}
	struct conf *c = p->out;
	if (!spend(p, ENTRY_COST + len + strlen(value) + c->nvars)) {
		return;
	}
	struct conf_var *v = find_var(c, name, len);
	char *copy = strdup(value);
	if (copy == NULL) {
		return;
	}
	if (v != NULL) {
		free(v->value);
		v->value = copy;
		return;
	}
	v = grow(c->vars, c->nvars, sizeof(*v));
	if (v == NULL) {
		free(copy);
		return;
	}
	c->vars = v;
	v[c->nvars] = (struct conf_var){strndup(name, len), copy};
	if (v[c->nvars].name == NULL) {
		free(copy);
		return;
	}
	c->nvars++;
}

/* A file's text, or NULL, with why, and whether there is no such file. Any
 * path may be asked for: only a real file is read, never a device or a pipe,
 * which may have no end or wait for ever. */
static char *read_file(const char *path, const char **why, bool *missing) {
	/* Non-blocking, so opening a FIFO doesn't wait for a writer. */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	*missing = fd < 0 && (errno == ENOENT || errno == ENOTDIR);
	if (fd < 0) {
		*why = strerror(errno);
		return NULL;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		*why = "it is not a file";
		close(fd);
		return NULL;
	}
	char *text = NULL;
	size_t len = 0, cap = 0;
	for (;;) {
		if (len + 1 >= cap) {
			cap = cap ? cap * 2 : 4096;
			char *t = realloc(text, cap);
			if (t == NULL) {
				*why = "out of memory";
				break;
			}
			text = t;
		}
		ssize_t n = read(fd, text + len, cap - len - 1);
		if (n == 0) {
			close(fd);
			text[len] = '\0';
			return text;
		}
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			*why = strerror(errno);
			break;
		}
		len += n;
		if (len > MAX_FILE) {
			*why = "it is larger than 1 MB";
			break;
		}
	}
	free(text);
	close(fd);
	return NULL;
}

static void parse_text(struct parser *p, const char *text);

static void include(struct parser *p, const char *file) {
	if (p->skip_depth > 0) {
		return;
	}
	char path[PATH_MAX];
	const char *home = getenv("HOME");
	int n;
	if (strncmp(file, "~/", 2) == 0) {
		n = snprintf(path, sizeof(path), "%s/%s", home ? home : "", file + 2);
	} else if (file[0] == '/' || strchr(p->name, '/') == NULL) {
		n = snprintf(path, sizeof(path), "%s", file);
	} else {
		int dir = strrchr(p->name, '/') - p->name;
		n = snprintf(path, sizeof(path), "%.*s/%s", dir, p->name, file);
	}
	if (n < 0 || (size_t)n >= sizeof(path)) {
		warnf(p, "INCLUDE path too long; \"%.64s...\" skipped", file);
		return;
	}
	if (p->nstack >= MAX_INCLUDE) {
		warnf(p, "INCLUDE nested too deeply; \"%s\" skipped", file);
		return;
	}
	char *real = realpath(path, NULL);
	if (real == NULL) {
		warnf(p, "can't read INCLUDE \"%s\"; skipped", file);
		return;
	}
	for (int i = 0; i < p->nstack; i++) {
		if (p->stack[i] && strcmp(p->stack[i], real) == 0) {
			warnf(p, "INCLUDE \"%s\" would read itself again; skipped", file);
			free(real);
			return;
		}
	}
	const char *why;
	bool missing;
	char *text = read_file(path, &why, &missing);
	if (text == NULL) {
		char shown[300];
		snprintf(shown, sizeof(shown), "\"%.200s\": %s", file, why);
		warnf(p, "can't read INCLUDE %s; skipped", shown);
		free(real);
		return;
	}
	if (!spend(p, INCLUDE_COST + strlen(text))) {
		free(text);
		free(real);
		return;
	}
	/* The included file may not change which section we are in. */
	struct parser saved = *p;
	p->stack[p->nstack++] = real;
	p->name = intern_file(p->out, path);
	p->line = 0;
	p->in_comment = false;
	parse_text(p, text);
	free(text);
	free(real);
	bool unbalanced = p->depth != saved.depth ||
		p->skip_depth != saved.skip_depth;
	if (unbalanced && *p->left > 0) {
		warnf(p, "sections left open or closed at the end of this file; "
			"they end here", NULL);
	}
	*p = saved;
}

/* Parse one line. On a mistake, warn and drop the rest of the line. */
static void parse_line(struct parser *p, const char *s) {
	char value[MAX_VALUE];
	while (*p->left > 0) {
		if (p->in_comment) {
			/* Looks no further than this line, or a long comment would be
			 * searched to its end again for each line of it. */
			while (*s && *s != '\n' && (s[0] != '*' || s[1] != '/')) {
				s++;
			}
			if (*s != '*') {
				return;
			}
			s += 2;
			p->in_comment = false;
		}
		s = skip_space(s);
		if (*s == '\0' || *s == '\n' || *s == '#' ||
				(s[0] == '/' && s[1] == '/')) {
			return;
		}
		if (s[0] == '/' && s[1] == '*') {
			p->in_comment = true;
			s += 2;
			continue;
		}
		if (*s == '}') {
			close_section(p);
			s++;
			continue;
		}
		if (*s == '{') {
			warnf(p, "'{' without a section name; rest of line skipped", NULL);
			return;
		}
		if (*s == '=') {
			warnf(p, "expected a name; rest of line skipped", NULL);
			return;
		}
		/* A name in quotes may hold spaces, such as "Mod4 Shift a". It is
		 * taken as written: never a variable, template or keyword. */
		char qname[MAX_PATH];
		bool quoted = *s == '"';
		const char *name = s;
		size_t name_len;
		if (quoted) {
			if (!read_value(p, &s, qname, sizeof(qname))) {
				warnf(p, "missing closing quote; rest of line skipped", NULL);
				return;
			}
			name = qname;
			name_len = strlen(qname);
			if (name_len == 0) {
				warnf(p, "empty name; rest of line skipped", NULL);
				return;
			}
		} else {
			while (is_name_char(s)) {
				s++;
			}
			name_len = s - name;
		}
		if (!quoted && name[0] == '@') {
			if (p->skip_depth == 0) {
				use_template(p, name + 1, name_len - 1);
			}
			continue;
		}
		s = skip_space(s);
		if (!quoted && name_len == 6 && strncasecmp(name, "Define", 6) == 0 &&
				is_name_char(s)) {
			const char *tname = s;
			while (is_name_char(s)) {
				s++;
			}
			size_t tlen = s - tname;
			s = skip_space(s);
			if (*s != '{') {
				warnf(p, "expected '{' after Define and a name; rest of line "
					"skipped", NULL);
				return;
			}
			start_define(p, tname, tlen);
			s++;
			continue;
		}
		/* "Variant Dialog {" is short for "Variant { Dialog {". */
		if (!quoted && name_len == 7 && strncasecmp(name, "Variant", 7) == 0 &&
				is_name_char(s)) {
			const char *vname = s;
			while (is_name_char(s)) {
				s++;
			}
			size_t vlen = s - vname;
			s = skip_space(s);
			if (*s != '{') {
				warnf(p, "expected '{' after Variant and a name; rest of line "
					"skipped", NULL);
				return;
			}
			char both[MAX_PATH];
			int n = snprintf(both, sizeof(both), "Variant.%.*s", (int)vlen,
				vname);
			if (memchr(vname, '.', vlen) || n < 0 ||
					(size_t)n >= sizeof(both)) {
				warnf(p, "bad Variant name; it is ignored", NULL);
				p->skip_depth++;
			} else {
				open_section(p, both, (size_t)n);
			}
			s++;
			continue;
		}
		if (*s == '{') {
			if (!quoted && name[0] == '$') {
				warnf(p, "a section name can't start with $; it is ignored",
					NULL);
				p->skip_depth++;
			} else if (!quoted && memchr(name, '.', name_len)) {
				warnf(p, "a section name can't hold a dot; it is ignored",
					NULL);
				p->skip_depth++;
			} else {
				open_section(p, name, name_len);
			}
			s++;
			continue;
		}
		if (*s != '=') {
			warnf(p, "expected '=' or '{' after a name; rest of line skipped",
				NULL);
			return;
		}
		s = skip_space(s + 1);
		if (*s != '"') {
			warnf(p, "values must be in double quotes; rest of line skipped",
				NULL);
			return;
		}
		if (!read_value(p, &s, value, sizeof(value))) {
			warnf(p, "missing closing quote; rest of line skipped", NULL);
			return;
		}
		if (p->skip_depth > 0) {
			continue;
		}
		if (!quoted && name[0] == '$') {
			size_t n = 1;
			while (n < name_len && is_var_char(name[n])) {
				n++;
			}
			if (n == 1 || n != name_len) {
				warnf(p, "variable names use letters, digits and _; skipped",
					NULL);
			} else {
				set_var(p, name + 1, name_len - 1, value);
			}
			continue;
		}
		if (!quoted && name_len == 7 &&
				strncasecmp(name, "INCLUDE", 7) == 0) {
			if (p->out->untrusted) {
				warnf(p, "this text can't INCLUDE files; skipped", NULL);
			} else {
				include(p, value);
			}
			continue;
		}
		emit(p, p->path, name, name_len, value, p->name, p->line,
			cur_block(p));
	}
}

static void parse_text(struct parser *p, const char *text) {
	const char *s = text;
	while (*s && *p->left > 0) {
		p->line++;
		parse_line(p, s);
		const char *nl = strchr(s, '\n');
		if (nl == NULL) {
			break;
		}
		s = nl + 1;
	}
	if (p->in_comment && *p->left > 0) {
		warnf(p, "comment not closed at the end of the file", NULL);
	}
}

static void parse_top(struct conf *c, const char *text, const char *name,
		conf_warn_fn warn, void *data) {
	size_t left = MAX_COST;
	struct parser p = {
		.out = c, .warn = warn, .data = data, .left = &left,
	};
	p.name = intern_file(c, name ? name : "-");
	p.stack[0] = name ? realpath(name, NULL) : NULL;
	p.nstack = 1;
	parse_text(&p, text);
	if (left > 0 && (p.depth > 0 || p.skip_depth > 0)) {
		warnf(&p, "section '%s' is not closed at the end of the file",
			p.depth > 0 ? p.path : "?");
	}
	free(p.stack[0]);
}

void conf_init(struct conf *conf) {
	*conf = (struct conf){0};
}

void conf_add_string(struct conf *conf, const char *text, const char *name,
		conf_warn_fn warn, void *data) {
	parse_top(conf, text, name, warn, data);
}

bool conf_add_file(struct conf *conf, const char *path,
		conf_warn_fn warn, void *data) {
	const char *why;
	bool missing;
	char *text = read_file(path, &why, &missing);
	if (text == NULL) {
		if (!missing && warn != NULL) {
			char msg[100];
			snprintf(msg, sizeof(msg), "not read: %s", why);
			warn(data, path, 0, msg);
		}
		return false;
	}
	parse_top(conf, text, path, warn, data);
	free(text);
	return true;
}

void conf_parse_string(struct conf *out, const char *text, const char *name,
		conf_warn_fn warn, void *data) {
	conf_init(out);
	conf_add_string(out, text, name, warn, data);
}

bool conf_parse_file(struct conf *out, const char *path,
		conf_warn_fn warn, void *data) {
	conf_init(out);
	return conf_add_file(out, path, warn, data);
}

const char *conf_get(const struct conf *conf, const char *section,
		const char *key) {
	for (size_t i = conf->len; i-- > 0;) {
		const struct conf_entry *e = &conf->entries[i];
		if (strcasecmp(e->section, section) == 0 &&
				strcasecmp(e->key, key) == 0) {
			return e->value;
		}
	}
	return NULL;
}

const char *conf_var(const struct conf *conf, const char *name) {
	struct conf_var *v = find_var(conf, name, strlen(name));
	return v ? v->value : NULL;
}

static void free_entries(struct conf_entry *entries, size_t len) {
	for (size_t i = 0; i < len; i++) {
		free(entries[i].section);
		free(entries[i].key);
		free(entries[i].value);
	}
	free(entries);
}

bool conf_has_section(const struct conf *conf, const char *path) {
	for (size_t i = 0; i < conf->nsections; i++) {
		if (strcasecmp(conf->sections[i], path) == 0) {
			return true;
		}
	}
	return false;
}

void conf_finish(struct conf *conf) {
	free_entries(conf->entries, conf->len);
	free_strings(conf->sections, conf->nsections);
	for (size_t i = 0; i < conf->nfiles; i++) {
		free(conf->files[i]);
	}
	free(conf->files);
	for (size_t i = 0; i < conf->nvars; i++) {
		free(conf->vars[i].name);
		free(conf->vars[i].value);
	}
	free(conf->vars);
	for (size_t i = 0; i < conf->ntemplates; i++) {
		free(conf->templates[i].name);
		free_entries(conf->templates[i].entries, conf->templates[i].len);
		free_strings(conf->templates[i].sections,
			conf->templates[i].nsections);
	}
	free(conf->templates);
	conf_init(conf);
}
