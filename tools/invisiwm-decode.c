// SPDX-License-Identifier: GPL-2.0-or-later
/* Decodes one picture for InvisiWM, so that a hostile or broken file can't
 * crash or stall the compositor. src/decode.h says how it is run. InvisiWM
 * limits its memory and CPU time, and kills it if it takes too long. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "../src/decode.h"
#include "../src/image.h"
#include "../src/png.h"

/* Copy the pixels to the shared memory. */
static bool hand_over(cairo_surface_t *s, int w, int h) {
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

int main(int argc, char *argv[]) {
	int max_side = argc == 3 ? atoi(argv[2]) : 0;
	if (max_side < 1 || isatty(1)) {
		fprintf(stderr, "invisiwm-decode is run by InvisiWM, to read pictures\n");
		return 2;
	}
	/* Not to outlive InvisiWM, and never to gain rights. */
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	struct decode_reply r = { .magic = DECODE_MAGIC };
	cairo_surface_t *s = strcmp(argv[1], "png") == 0 ?
		png_load_fd(0, max_side, r.err, sizeof(r.err)) :
		image_load_fd(0, max_side, r.err, sizeof(r.err));
	if (s && cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) {
		int w = cairo_image_surface_get_width(s);
		int h = cairo_image_surface_get_height(s);
		if (hand_over(s, w, h)) {
			r.w = w;
			r.h = h;
		}
	}
	if (!r.w && !r.err[0]) {
		snprintf(r.err, sizeof(r.err), "not enough memory for it");
	}
	bool ok = write(1, &r, sizeof(r)) == (ssize_t)sizeof(r);
	/* The system takes the memory back faster than we'd free it. */
	_exit(ok ? 0 : 1);
}
