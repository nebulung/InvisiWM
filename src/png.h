// SPDX-License-Identifier: GPL-2.0-or-later
/* PNG files, read with a size check first, for themes and menu icons. */
#ifndef TRINITYWM_PNG_H
#define TRINITYWM_PNG_H

#include <stddef.h>
#include <cairo.h>

/* The PNG at path, as ARGB32, or NULL with the reason in err, such as
 * "file not found". Only a regular file is read, and its size is checked
 * in its header before it is decoded, so a file can't make the compositor
 * allocate a huge picture or wait on a pipe (§19). */
cairo_surface_t *png_load(const char *path, int max_side, char *err,
	size_t err_len);

#endif
