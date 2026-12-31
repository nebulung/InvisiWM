// SPDX-License-Identifier: GPL-2.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "image.h"
#include "png.h"
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef HAVE_JPEG
#include <jpeglib.h>
#endif

/* A JPEG this big is a hostile file, not a picture. */
#define MAX_FILE_SIZE (256L * 1024 * 1024)

bool image_has_jpeg(void) {
#ifdef HAVE_JPEG
	return true;
#else
	return false;
#endif
}

#ifdef HAVE_JPEG
struct jpeg_fail {
	struct jpeg_error_mgr mgr;
	jmp_buf jump;
	char msg[JMSG_LENGTH_MAX];
};

static void jpeg_fail_exit(j_common_ptr cinfo) {
	struct jpeg_fail *fail = (struct jpeg_fail *)cinfo->err;
	fail->mgr.format_message(cinfo, fail->msg);
	longjmp(fail->jump, 1);
}

/* Warnings, such as a few bytes missing at the end, aren't worth a line in
 * the log each time the wallpaper is drawn. */
static void jpeg_quiet(j_common_ptr cinfo) {
	(void)cinfo;
}

static void jpeg_quiet_level(j_common_ptr cinfo, int level) {
	(void)cinfo;
	(void)level;
}

/* px: a picture about that large will do; 0: its full size. */
static cairo_surface_t *load_jpeg(FILE *f, int max_side, int px, char *err,
		size_t err_len) {
	struct jpeg_decompress_struct cinfo;
	struct jpeg_fail fail = {0};
	/* volatile: set after setjmp, read after a longjmp back to it. */
	cairo_surface_t *volatile out = NULL;
	unsigned char *volatile row = NULL;
	cinfo.err = jpeg_std_error(&fail.mgr);
	fail.mgr.error_exit = jpeg_fail_exit;
	fail.mgr.output_message = jpeg_quiet;
	fail.mgr.emit_message = jpeg_quiet_level;
	if (setjmp(fail.jump)) {
		snprintf(err, err_len, "not a JPEG file it can read (%s)", fail.msg);
		jpeg_destroy_decompress(&cinfo);
		if (out) {
			cairo_surface_destroy(out);
		}
		free(row);
		return NULL;
	}
	jpeg_create_decompress(&cinfo);
	/* libjpeg's own working memory, for progressive files. */
	cinfo.mem->max_memory_to_use = 512L * 1024 * 1024;
	jpeg_stdio_src(&cinfo, f);
	jpeg_read_header(&cinfo, TRUE);
	if (cinfo.image_width == 0 || cinfo.image_height == 0 ||
			cinfo.image_width > (unsigned)max_side ||
			cinfo.image_height > (unsigned)max_side) {
		snprintf(err, err_len, "it is %ux%u, and may be at most %dx%d",
			(unsigned)cinfo.image_width, (unsigned)cinfo.image_height,
			max_side, max_side);
		jpeg_destroy_decompress(&cinfo);
		return NULL;
	}
	/* CMYK and YCCK files are decoded as they are, and turned to RGB
	 * below; everything else libjpeg turns to RGB itself. */
	bool cmyk = cinfo.jpeg_color_space == JCS_CMYK ||
		cinfo.jpeg_color_space == JCS_YCCK;
	cinfo.out_color_space = cmyk ? JCS_CMYK : JCS_RGB;
	if (px > 0) {
		unsigned side = cinfo.image_width > cinfo.image_height ?
			cinfo.image_width : cinfo.image_height;
		cinfo.scale_num = 1;
		cinfo.scale_denom = 1;
		while (cinfo.scale_denom < 8 &&
				side / (cinfo.scale_denom * 2) >= (unsigned)px) {
			cinfo.scale_denom *= 2;
		}
	}
	jpeg_start_decompress(&cinfo);
	int w = (int)cinfo.output_width, h = (int)cinfo.output_height;
	int comps = cinfo.output_components;
	if ((cmyk && comps != 4) || (!cmyk && comps != 3)) {
		snprintf(err, err_len, "not a JPEG file it can read (%d colour "
			"channels)", comps);
		jpeg_destroy_decompress(&cinfo);
		return NULL;
	}
	out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) {
		snprintf(err, err_len, "not enough memory for %dx%d", w, h);
		cairo_surface_destroy(out);
		jpeg_destroy_decompress(&cinfo);
		return NULL;
	}
	row = malloc((size_t)w * comps);
	unsigned char *data = cairo_image_surface_get_data(out);
	int stride = cairo_image_surface_get_stride(out);
	while (cinfo.output_scanline < cinfo.output_height) {
		unsigned char *rows[1] = {row};
		int y = (int)cinfo.output_scanline;
		if (jpeg_read_scanlines(&cinfo, rows, 1) != 1) {
			break;
		}
		uint32_t *px = (uint32_t *)(data + (size_t)y * stride);
		for (int x = 0; x < w; x++) {
			const unsigned char *s = row + (size_t)x * comps;
			unsigned r, g, b;
			if (cmyk) {
				/* Adobe's files store CMYK inverted, which is how
				 * nearly every such JPEG is written. */
				r = s[0] * s[3] / 255;
				g = s[1] * s[3] / 255;
				b = s[2] * s[3] / 255;
			} else {
				r = s[0];
				g = s[1];
				b = s[2];
			}
			px[x] = 0xff000000u | r << 16 | g << 8 | b;
		}
	}
	free(row);
	row = NULL;
	jpeg_finish_decompress(&cinfo);
	jpeg_destroy_decompress(&cinfo);
	cairo_surface_mark_dirty(out);
	return out;
}
#endif

cairo_surface_t *image_load(const char *path, int max_side, char *err,
		size_t err_len) {
	int fd = picture_open(path, err, err_len);
	return fd < 0 ? NULL : image_load_fd(fd, max_side, err, err_len);
}

static cairo_surface_t *load_fd(int fd, int max_side, int px, char *err,
		size_t err_len) {
	struct stat st;
	if (fstat(fd, &st) != 0) {
		snprintf(err, err_len, "%s", strerror(errno));
		close(fd);
		return NULL;
	}
	if (st.st_size > MAX_FILE_SIZE) {
		snprintf(err, err_len, "the file is over %ld MiB",
			MAX_FILE_SIZE / 1024 / 1024);
		close(fd);
		return NULL;
	}
	unsigned char head[3] = {0};
	ssize_t got = read(fd, head, sizeof(head));
	if (got == 3 && head[0] == 0xff && head[1] == 0xd8 && head[2] == 0xff) {
#ifdef HAVE_JPEG
		FILE *f = lseek(fd, 0, SEEK_SET) == 0 ? fdopen(fd, "rb") : NULL;
		if (!f) {
			snprintf(err, err_len, "%s", strerror(errno));
			close(fd);
			return NULL;
		}
		cairo_surface_t *s = load_jpeg(f, max_side, px, err, err_len);
		fclose(f);
		return s;
#else
		snprintf(err, err_len, "a JPEG file, and this VisiWM was built "
			"without JPEG support; use a PNG");
		close(fd);
		return NULL;
#endif
	}
	if (got == 3 && head[0] == 0x89 && head[1] == 'P' && head[2] == 'N' &&
			lseek(fd, 0, SEEK_SET) == 0) {
		return png_load_fd(fd, max_side, err, err_len);
	}
	close(fd);
	snprintf(err, err_len, "not a PNG%s file", image_has_jpeg() ?
		" or JPEG" : "");
	return NULL;
}

cairo_surface_t *image_load_fd(int fd, int max_side, char *err,
		size_t err_len) {
	return load_fd(fd, max_side, 0, err, err_len);
}

cairo_surface_t *image_thumb_fd(int fd, int max_side, int px, char *err,
		size_t err_len) {
	cairo_surface_t *s = load_fd(fd, max_side, px, err, err_len);
	if (!s) {
		return NULL;
	}
	int w = cairo_image_surface_get_width(s);
	int h = cairo_image_surface_get_height(s);
	double fit = (double)px / (w > h ? w : h);
	if (fit >= 1) {
		return s;
	}
	int tw = (int)(w * fit + 0.5), th = (int)(h * fit + 0.5);
	tw = tw < 1 ? 1 : tw;
	th = th < 1 ? 1 : th;
	cairo_surface_t *out =
		cairo_image_surface_create(CAIRO_FORMAT_ARGB32, tw, th);
	cairo_t *cr = cairo_create(out);
	cairo_scale(cr, (double)tw / w, (double)th / h);
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	/* No fading into nothing at the edges. */
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_paint(cr);
	bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	if (!ok) {
		snprintf(err, err_len, "not enough memory to shrink it");
		cairo_surface_destroy(out);
		return NULL;
	}
	return out;
}
