// SPDX-License-Identifier: GPL-2.0-or-later
/* PNG files, read with a size check first, for themes and menu icons. The
 * compositor has them read by a helper program: see decode.h. */
#ifndef INVISIWM_PNG_H
#define INVISIWM_PNG_H

#include <stddef.h>
#include <cairo.h>

/* The PNG at path, as ARGB32, or NULL with the reason in err, such as
 * "file not found". Only a regular file is read, and its size is checked
 * in its header before it is decoded, so a file can't make the compositor
 * allocate a huge picture or wait on a pipe (§19). */
cairo_surface_t *png_load(const char *path, int max_side, char *err,
	size_t err_len);

/* The same for a file from picture_open, which is closed. */
cairo_surface_t *png_load_fd(int fd, int max_side, char *err,
	size_t err_len);

/* Open the regular file at path to read, never waiting on a pipe; -1 with
 * the reason in err. */
int picture_open(const char *path, char *err, size_t err_len);

#endif
