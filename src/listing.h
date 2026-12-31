// SPDX-License-Identifier: GPL-2.0-or-later
/* The folders and pictures in a folder, read in a thread of their own: a
 * folder can be on a disk that is asleep or a server that is gone, and the
 * compositor must not wait for either. */
#ifndef VISIWM_LISTING_H
#define VISIWM_LISTING_H

#include <stdbool.h>
#include <stddef.h>

/* The most lines one folder gives; the rest are left out. */
#define LISTING_MAX 5000

struct listing_entry {
	char *name;      /* as on the disk: any bytes but control characters */
	bool folder;     /* else a picture, by its name */
};

struct listing {
	char *dir;       /* the folder's full path, "/" or with no / at its end */
	char *pick;      /* the file that was asked for, if it was one, or NULL */
	struct listing_entry *entries; /* folders first, each kind by name */
	size_t len;
	size_t folders;
	bool cut;        /* there were more than LISTING_MAX */
	char err[200];   /* why it can't be read, or "" */
};

struct listing_job;

/* Start reading path, a full path: a folder, or a file, whose folder is then
 * read. nearest: if there's no such folder, the nearest one above it. NULL if
 * no thread can be started. */
struct listing_job *listing_start(const char *path, bool nearest);

/* Readable when it is done. */
int listing_fd(const struct listing_job *job);

/* End the job: what was read, or NULL if it wasn't done, which gives it up
 * without waiting. */
struct listing *listing_finish(struct listing_job *job);
void listing_free(struct listing *l);

/* Whether a file called name is a picture that can be shown. */
bool listing_is_picture(const char *name);

#endif
