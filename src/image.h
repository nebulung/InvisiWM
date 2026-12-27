// SPDX-License-Identifier: GPL-2.0-or-later
/* Pictures for wallpapers: PNG always, JPEG when TrinityWM was built with
 * libjpeg. */
#ifndef TRINITYWM_IMAGE_H
#define TRINITYWM_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <cairo.h>

/* The picture at path, as ARGB32, or NULL with the reason in err. The kind
 * is read from the file's first bytes, never its name. As with png_load,
 * only a regular file is read, and its width and height are checked
 * against max_side before anything is decoded (§19). */
cairo_surface_t *image_load(const char *path, int max_side, char *err,
	size_t err_len);

/* Whether JPEG files can be read. */
bool image_has_jpeg(void);

#endif
