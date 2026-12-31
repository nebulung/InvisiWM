// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "listing.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

/* A longer path is no use: visiwm.conf's values are shorter. */
#define MAX_PATH_LEN 4000

struct listing_job {
	int fd;
};

/* The thread's own: the other end may be gone before it is done. */
struct work {
	char *path;
	bool nearest;
	int fd;
};

bool listing_is_picture(const char *name) {
	const char *dot = strrchr(name, '.');
	return dot && (strcasecmp(dot, ".png") == 0
#ifdef HAVE_JPEG
		|| strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0
#endif
		);
}

void listing_free(struct listing *l) {
	if (!l) {
		return;
	}
	for (size_t i = 0; i < l->len; i++) {
		free(l->entries[i].name);
	}
	free(l->entries);
	free(l->dir);
	free(l->pick);
	free(l);
}

/* Cut path's last name off. False if there is nothing above it. */
static bool go_up(char *path) {
	char *slash = strrchr(path, '/');
	if (!slash || !path[1]) {
		return false;
	}
	slash[slash == path] = '\0';
	return true;
}

/* No double slashes, and none at the end; real folders for . and .. */
static char *tidy(const char *path) {
	char *out = malloc(strlen(path) + 2), *o = out;
	for (const char *p = path; *p; p++) {
		if (*p != '/' || p[1] != '/') {
			*o++ = *p;
		}
	}
	while (o > out + 1 && o[-1] == '/') {
		o--;
	}
	*o = '\0';
	char *dotted = strstr(out, "/.");
	while (dotted && dotted[2] && dotted[2] != '/' &&
			!(dotted[2] == '.' && (!dotted[3] || dotted[3] == '/'))) {
		dotted = strstr(dotted + 1, "/.");
	}
	char *real = dotted ? realpath(out, NULL) : NULL;
	if (real) {
		free(out);
		return real;
	}
	return out;
}

struct sorted {
	char *key;
	struct listing_entry entry;
};

static int by_kind_and_name(const void *a, const void *b) {
	const struct sorted *x = a, *y = b;
	if (x->entry.folder != y->entry.folder) {
		return x->entry.folder ? -1 : 1;
	}
	int c = strcmp(x->key, y->key);
	return c ? c : strcmp(x->entry.name, y->entry.name);
}

static bool plain_name(const char *name) {
	for (const char *c = name; *c; c++) {
		if ((unsigned char)*c < 0x20 || *c == 0x7f) {
			return false;
		}
	}
	return true;
}

static void read_entries(struct listing *l, DIR *d) {
	struct sorted *found = NULL;
	size_t n = 0, cap = 0, room = MAX_PATH_LEN - strlen(l->dir) - 1;
	struct dirent *de;
	while ((de = readdir(d))) {
		const char *name = de->d_name;
		if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
				!plain_name(name) || strlen(name) > room) {
			continue;
		}
		bool folder = de->d_type == DT_DIR, file = de->d_type == DT_REG;
		if (de->d_type == DT_LNK || de->d_type == DT_UNKNOWN) {
			struct stat st;
			if (fstatat(dirfd(d), name, &st, 0) != 0) {
				continue;
			}
			folder = S_ISDIR(st.st_mode);
			file = S_ISREG(st.st_mode);
		}
		if (!folder && !(file && listing_is_picture(name))) {
			continue;
		}
		if (n == LISTING_MAX) {
			l->cut = true;
			break;
		}
		if (n == cap) {
			cap = cap ? cap * 2 : 64;
			found = realloc(found, cap * sizeof(*found));
			if (!found) {
				abort();
			}
		}
		/* So "2" comes before "10". */
		char *valid = g_utf8_make_valid(name, -1);
		char *key = g_utf8_collate_key_for_filename(valid, -1);
		g_free(valid);
		found[n++] = (struct sorted){key, {strdup(name), folder}};
	}
	if (n) {
		qsort(found, n, sizeof(*found), by_kind_and_name);
		l->entries = malloc(n * sizeof(*l->entries));
	}
	for (size_t i = 0; i < n; i++) {
		l->entries[i] = found[i].entry;
		l->folders += found[i].entry.folder;
		g_free(found[i].key);
	}
	l->len = n;
	free(found);
}

static struct listing *read_folder(const char *path, bool nearest) {
	struct listing *l = calloc(1, sizeof(*l));
	l->dir = tidy(path);
	struct stat st;
	if (stat(l->dir, &st) == 0 && !S_ISDIR(st.st_mode)) {
		l->pick = strdup(strrchr(l->dir, '/') + 1);
		go_up(l->dir);
	}
	DIR *d = strlen(l->dir) < MAX_PATH_LEN ? opendir(l->dir) : NULL;
	while (!d && nearest && go_up(l->dir)) {
		d = opendir(l->dir);
	}
	if (!d) {
		snprintf(l->err, sizeof(l->err), "%s", errno == ENOENT ||
			errno == ENOTDIR ? "There is no such folder" :
			errno == EACCES ? "You may not look in this folder" :
			strerror(errno));
		return l;
	}
	read_entries(l, d);
	closedir(d);
	return l;
}

static void *run(void *data) {
	struct work *w = data;
	struct listing *l = read_folder(w->path, w->nearest);
	/* Handed over as its address, all or nothing. */
	if (send(w->fd, &l, sizeof(l), MSG_NOSIGNAL) != sizeof(l)) {
		listing_free(l);
	}
	close(w->fd);
	free(w->path);
	free(w);
	return NULL;
}

struct listing_job *listing_start(const char *path, bool nearest) {
	int fds[2];
	if (path[0] != '/' || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC,
			0, fds) != 0) {
		return NULL;
	}
	struct work *w = malloc(sizeof(*w));
	*w = (struct work){strdup(path), nearest, fds[1]};
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	/* Signals are for the event loop, not for this thread. */
	sigset_t all, old;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old);
	pthread_t thread;
	int e = pthread_create(&thread, &attr, run, w);
	pthread_sigmask(SIG_SETMASK, &old, NULL);
	pthread_attr_destroy(&attr);
	if (e) {
		close(fds[0]);
		close(fds[1]);
		free(w->path);
		free(w);
		return NULL;
	}
	struct listing_job *job = malloc(sizeof(*job));
	job->fd = fds[0];
	return job;
}

int listing_fd(const struct listing_job *job) {
	return job->fd;
}

struct listing *listing_finish(struct listing_job *job) {
	/* From here a send fails, and the thread frees what it read; what was
	 * sent before is still there to take. */
	shutdown(job->fd, SHUT_RD);
	struct listing *l = NULL;
	if (recv(job->fd, &l, sizeof(l), MSG_DONTWAIT) != sizeof(l)) {
		l = NULL;
	}
	close(job->fd);
	free(job);
	return l;
}
