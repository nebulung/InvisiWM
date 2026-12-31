// SPDX-License-Identifier: GPL-2.0-or-later
/* Pictures for wallpapers: PNG always, JPEG when VisiWM was built with
 * libjpeg. */
#ifndef VISIWM_IMAGE_H
#define VISIWM_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <cairo.h>

/* The picture at path, as ARGB32, or NULL with the reason in err. The kind
 * is read from the file's first bytes, never its name. As with png_load,
 * only a regular file is read, and its width and height are checked
 * against max_side before anything is decoded (§19). */
cairo_surface_t *image_load(const char *path, int max_side, char *err,
	size_t err_len);

/* The same for a file from picture_open (png.h), which is closed. */
cairo_surface_t *image_load_fd(int fd, int max_side, char *err,
	size_t err_len);

/* The same, but shrunk to fit px by px pixels if it is larger. A JPEG is
 * decoded at a fraction of its size, which is much quicker. */
cairo_surface_t *image_thumb_fd(int fd, int max_side, int px, char *err,
	size_t err_len);

/* Whether JPEG files can be read. */
bool image_has_jpeg(void);

#endif
