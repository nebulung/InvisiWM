// SPDX-License-Identifier: GPL-2.0-or-later
/* Pictures decoded outside the compositor (§19). Each file is decoded by a
 * run of visiwm-decode, a small program with limits on its memory and CPU
 * time; the pixels come back in shared memory. A picture that crashes a
 * decoder, or keeps it busy for ever, costs that picture and nothing else.
 * The caller's deadline is what stops a busy one: Linux doesn't always act
 * on the CPU limit (seen on 7.0 in a VM), which is there as a backstop.
 * Whatever the program answers is checked as hostile. If it can't be run,
 * there is no picture: the compositor never decodes one itself.
 *
 * This file knows nothing of Wayland. To decode in the background, watch
 * decode_fd and call decode_read when it's readable. */
#ifndef VISIWM_DECODE_H
#define VISIWM_DECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <cairo.h>

enum decode_kind {
	DECODE_PNG,  /* PNG only: theme pictures and menu icons */
	DECODE_ANY,  /* PNG or JPEG: wallpapers */
};

/* The program is run as "visiwm-decode png|any MAX_SIDE", with the file as
 * its standard input, a pipe for one struct decode_reply as its standard
 * output, and memory for the pixels as DECODE_PIXELS_FD: ARGB32 as Cairo
 * has it, rows w * 4 bytes apart. */
#define DECODE_PIXELS_FD 3
/* "visiwm-decode thumb MAX_SIDE PX" answers with the picture shrunk to fit
 * PX by PX. */
/* visiwm-icon, which finds an app's icon, is the same but for its
 * arguments, "visiwm-icon PX APP_ID", and has no file. */
#define DECODE_MAX_ICON 1024
#define DECODE_MAGIC 0x4c58440au

struct decode_reply {
	uint32_t magic;
	int32_t w, h;   /* 0: it failed, for the reason in err */
	char err[200];
};

struct decode_job;

/* Start decoding the picture at path, at most max_side pixels wide or tall
 * and with cpu_seconds of CPU time. NULL if it can't start, with the reason
 * in err, such as "file not found". */
struct decode_job *decode_start(const char *path, enum decode_kind kind,
	int max_side, int cpu_seconds, char *err, size_t err_len);

/* Start decoding the picture at path, PNG or JPEG and at most max_side pixels
 * wide or tall, shrunk to fit px by px pixels if it is larger. */
struct decode_job *decode_start_thumb(const char *path, int max_side, int px,
	int cpu_seconds, char *err, size_t err_len);

/* Start finding the icon of the app whose windows call themselves app_id, px
 * pixels square. */
struct decode_job *decode_start_icon(const char *app_id, int px,
	int cpu_seconds, char *err, size_t err_len);

/* Readable when there's something for decode_read. */
int decode_fd(const struct decode_job *job);

/* Read what there is of the answer, without waiting. True once
 * decode_finish has all it needs. */
bool decode_read(struct decode_job *job);

/* End the job, and the program if it still runs. The picture, or NULL with
 * the reason in err; "took too long" if there was no answer yet. */
cairo_surface_t *decode_finish(struct decode_job *job, char *err,
	size_t err_len);

/* Where a program of VisiWM's own is: what the variable env says, for tests;
 * or next to this one, as in the build folder; or installed. May use buf. */
const char *helper_program(const char *name, const char *env,
	const char *installed, char *buf, size_t size);

/* An empty file in memory, to share with one, or -1. */
int helper_memory(const char *name);

/* Milliseconds on the clock decode_wait's deadline goes by. */
int64_t decode_now(void);

/* Decode the picture at path and wait for it, until decode_now() reaches
 * deadline at the latest. */
cairo_surface_t *decode_wait(const char *path, enum decode_kind kind,
	int max_side, int64_t deadline, char *err, size_t err_len);

#endif
