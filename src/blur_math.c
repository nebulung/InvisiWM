// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdlib.h>
#include <string.h>
#include "blur_math.h"

/* One box pass of radius r along n pixels, each step apart. */
static void box(uint32_t *p, int n, int step, int r, uint32_t *tmp) {
	for (int i = 0; i < n; i++) {
		tmp[i] = p[i * step];
	}
	uint32_t sum[4] = {0};
	uint32_t div = 2 * (uint32_t)r + 1;
	for (int i = -r; i <= r; i++) {
		uint32_t v = tmp[i < 0 ? 0 : i >= n ? n - 1 : i];
		for (int c = 0; c < 4; c++) {
			sum[c] += (v >> (8 * c)) & 0xff;
		}
	}
	for (int i = 0; i < n; i++) {
		uint32_t out = 0;
		for (int c = 0; c < 4; c++) {
			out |= ((sum[c] + div / 2) / div) << (8 * c);
		}
		p[i * step] = out;
		uint32_t add = tmp[i + r + 1 >= n ? n - 1 : i + r + 1];
		uint32_t sub = tmp[i - r < 0 ? 0 : i - r];
		for (int c = 0; c < 4; c++) {
			sum[c] += ((add >> (8 * c)) & 0xff) - ((sub >> (8 * c)) & 0xff);
		}
	}
}

void blur_pixels(uint32_t *px, int w, int h, int stride, int r) {
	if (r < 1 || w < 1 || h < 1) {
		return;
	}
	int row = stride / 4;
	uint32_t *tmp = malloc(sizeof(*tmp) * (size_t)(w > h ? w : h));
	if (!tmp) {
		return;
	}
	for (int pass = 0; pass < 3; pass++) {
		for (int y = 0; y < h; y++) {
			box(px + (size_t)y * row, w, 1, r, tmp);
		}
		for (int x = 0; x < w; x++) {
			box(px + x, h, row, r, tmp);
		}
	}
	free(tmp);
}

void blur_glass_region(pixman_region32_t *out, const uint8_t *data, int w,
		int h, int stride, int min_alpha, int block) {
	pixman_region32_init(out);
	uint32_t lo = min_alpha < 1 ? 1 : (uint32_t)min_alpha;
	if (block < 1) {
		block = 1;
	}
	int bw = (w + block - 1) / block;
	size_t cap = 64, n = 0;
	pixman_box32_t *boxes = malloc(sizeof(*boxes) * cap);
	unsigned char *hit = malloc((size_t)bw + 1);
	if (!boxes || !hit) {
		free(boxes);
		free(hit);
		return;
	}
	for (int y0 = 0; y0 < h; y0 += block) {
		int y1 = y0 + block > h ? h : y0 + block;
		memset(hit, 0, (size_t)bw + 1);
		for (int y = y0; y < y1; y++) {
			const uint32_t *p = (const uint32_t *)(data + (size_t)y * stride);
			for (int x = 0; x < w; x++) {
				uint32_t a = p[x] >> 24;
				if (a >= lo && a < 255) {
					hit[x / block] = 1;
				}
			}
		}
		for (int bx = 0; bx < bw;) {
			if (!hit[bx]) {
				bx++;
				continue;
			}
			int start = bx;
			while (bx < bw && hit[bx]) {
				bx++;
			}
			if (n == cap) {
				cap *= 2;
				pixman_box32_t *b = realloc(boxes, sizeof(*boxes) * cap);
				if (!b) {
					break;
				}
				boxes = b;
			}
			int x1 = bx * block > w ? w : bx * block;
			boxes[n++] = (pixman_box32_t){start * block, y0, x1, y1};
		}
	}
	pixman_region32_fini(out);
	pixman_region32_init_rects(out, boxes, (int)n);
	free(boxes);
	free(hit);
}

void blur_glass_region_max(pixman_region32_t *out, const uint8_t *data,
		int w, int h, int stride, int min_alpha, int max_rects) {
	for (int block = 1;; block *= 2) {
		blur_glass_region(out, data, w, h, stride, min_alpha, block);
		if (block >= 16 || pixman_region32_n_rects(out) <= max_rects) {
			return;
		}
		pixman_region32_fini(out);
	}
}
