// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
/* Pictures: theme pixmaps, menu icons and wallpapers, PNG and JPEG, read
 * from the file's first bytes. The size limit is kept small so a fuzzer
 * doesn't spend its time decoding big pictures. */
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "fuzz.h"
#include "../src/image.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	static char path[64];
	if (!path[0]) {
		snprintf(path, sizeof(path), "/tmp/trinitywm-fuzz-image-XXXXXX");
		int fd = mkstemp(path);
		if (fd < 0) {
			path[0] = '\0';
			return 0;
		}
		close(fd);
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		return 0;
	}
	fwrite(data, 1, size, f);
	fclose(f);
	char err[256];
	cairo_surface_t *s = image_load(path, 512, err, sizeof(err));
	if (s) {
		FUZZ_ASSERT(cairo_image_surface_get_width(s) <= 512 &&
			cairo_image_surface_get_height(s) <= 512);
		cairo_surface_destroy(s);
	}
	return 0;
}
