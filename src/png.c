// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "png.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static cairo_status_t read_png(void *closure, unsigned char *data,
		unsigned int length) {
	return fread(data, 1, length, closure) == length ?
		CAIRO_STATUS_SUCCESS : CAIRO_STATUS_READ_ERROR;
}

int picture_open(const char *path, char *err, size_t err_len) {
	/* Non-blocking, so opening a FIFO doesn't wait for a writer. */
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		snprintf(err, err_len, "%s", errno == ENOENT ? "file not found" :
			strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, err_len, "not a file");
		close(fd);
		return -1;
	}
	return fd;
}

cairo_surface_t *png_load(const char *path, int max_side, char *err,
		size_t err_len) {
	int fd = picture_open(path, err, err_len);
	return fd < 0 ? NULL : png_load_fd(fd, max_side, err, err_len);
}

cairo_surface_t *png_load_fd(int fd, int max_side, char *err,
		size_t err_len) {
	FILE *f = fdopen(fd, "rb");
	if (!f) {
		snprintf(err, err_len, "%s", strerror(errno));
		close(fd);
		return NULL;
	}
	unsigned char head[24];
	static const unsigned char sig[] = {0x89, 'P', 'N', 'G', '\r', '\n',
		0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
	if (fread(head, 1, sizeof(head), f) != sizeof(head) ||
			memcmp(head, sig, sizeof(sig)) != 0) {
		snprintf(err, err_len, "not a PNG file it can read");
		fclose(f);
		return NULL;
	}
	uint32_t w = (uint32_t)head[16] << 24 | head[17] << 16 |
		head[18] << 8 | head[19];
	uint32_t h = (uint32_t)head[20] << 24 | head[21] << 16 |
		head[22] << 8 | head[23];
	if (w > (uint32_t)max_side || h > (uint32_t)max_side) {
		snprintf(err, err_len, "it is %ux%u, and may be at most %dx%d",
			(unsigned)w, (unsigned)h, max_side, max_side);
		fclose(f);
		return NULL;
	}
	rewind(f);
	/* Decode the file already opened and checked, not the path again. */
	cairo_surface_t *png = cairo_image_surface_create_from_png_stream(
		read_png, f);
	fclose(f);
	if (cairo_surface_status(png) != CAIRO_STATUS_SUCCESS) {
		/* Cairo reports a file that isn't a PNG as "out of memory". */
		snprintf(err, err_len, "not a PNG file it can read");
		cairo_surface_destroy(png);
		return NULL;
	}
	if (cairo_image_surface_get_format(png) == CAIRO_FORMAT_ARGB32) {
		return png;
	}
	/* Draw anything else, such as a PNG without alpha, into ARGB32. */
	cairo_surface_t *argb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		cairo_image_surface_get_width(png),
		cairo_image_surface_get_height(png));
	cairo_t *cr = cairo_create(argb);
	cairo_set_source_surface(cr, png, 0, 0);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(png);
	return argb;
}
