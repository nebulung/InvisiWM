// SPDX-License-Identifier: GPL-2.0-or-later
/* How the helper programs give VisiWM a picture: see src/decode.h. */
#ifndef VISIWM_DECODE_REPLY_H
#define VISIWM_DECODE_REPLY_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../src/decode.h"

/* Copy the pixels to the shared memory. */
static bool decode_hand_over(cairo_surface_t *s, int w, int h) {
	size_t row = (size_t)w * 4, len = row * (size_t)h;
	if (len == 0 || ftruncate(DECODE_PIXELS_FD, (off_t)len) != 0) {
		return false;
	}
	unsigned char *to = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED,
		DECODE_PIXELS_FD, 0);
	if (to == MAP_FAILED) {
		return false;
	}
	cairo_surface_flush(s);
	const unsigned char *from = cairo_image_surface_get_data(s);
	size_t stride = (size_t)cairo_image_surface_get_stride(s);
	for (int y = 0; y < h; y++) {
		memcpy(to + (size_t)y * row, from + (size_t)y * stride, row);
	}
	munmap(to, len);
	return true;
}

/* Answer with s, or with why there is none, and exit. */
_Noreturn static int decode_answer(cairo_surface_t *s, const char *err) {
	struct decode_reply r = { .magic = DECODE_MAGIC };
	if (s && cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
		int w = cairo_image_surface_get_width(s);
		int h = cairo_image_surface_get_height(s);
		if (decode_hand_over(s, w, h)) {
			r.w = w;
			r.h = h;
		}
	}
	if (!r.w) {
		snprintf(r.err, sizeof(r.err), "%s", !s && err[0] ? err :
			"not enough memory for it");
	}
	bool ok = write(1, &r, sizeof(r)) == (ssize_t)sizeof(r);
	/* The system takes the memory back faster than we'd free it. */
	_exit(ok ? 0 : 1);
}

#endif
