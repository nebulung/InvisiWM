// SPDX-License-Identifier: GPL-2.0-or-later
/* The pixel work behind blur, with no compositor in it: blurring an image
 * and finding where a drawn picture is glass. */
#ifndef TRINITYWM_BLUR_MATH_H
#define TRINITYWM_BLUR_MATH_H

#include <stdint.h>
#include <pixman.h>

/* Blur a premultiplied ARGB32 image in place, stride in bytes: three box
 * passes of radius r across and three down, close to a gaussian. Edges
 * repeat the outermost pixel, so nothing dark creeps in. r < 1 does
 * nothing. */
void blur_pixels(uint32_t *px, int w, int h, int stride, int r);

/* Into out (initialised here), the parts of an ARGB32 image that are
 * glass: at least min_alpha (1 to 255) opaque, but not fully. Fainter
 * pixels, such as a painted shadow, are left out. Worked in square blocks
 * of block pixels; a block is glass if any pixel in it is. In image
 * pixels. */
void blur_glass_region(pixman_region32_t *out, const uint8_t *data, int w,
	int h, int stride, int min_alpha, int block);

/* The most rectangles one picture's glass is cut into. */
#define BLUR_MAX_RECTS 96

/* The same, with the block grown until the region has at most max_rects
 * rectangles (or the block is 16 pixels). */
void blur_glass_region_max(pixman_region32_t *out, const uint8_t *data,
	int w, int h, int stride, int min_alpha, int max_rects);

#endif
