// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for blur's pixel work: the box blur and finding glass. */
#include "../src/blur_math.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

static void test_flat_stays_flat(void) {
	/* An even colour blurs to itself, edges included: nothing dark
	 * creeps in from outside. */
	enum { W = 13, H = 7 };
	uint32_t px[W * H];
	for (int i = 0; i < W * H; i++) {
		px[i] = 0xff336699;
	}
	blur_pixels(px, W, H, W * 4, 3);
	int same = 1;
	for (int i = 0; i < W * H; i++) {
		same &= px[i] == 0xff336699;
	}
	CHECK(same);
}

static void test_spreads_and_keeps_total(void) {
	/* One white pixel in black spreads out, keeps its middle brightest
	 * and loses (almost) nothing of its total. */
	enum { W = 41, H = 41 };
	uint32_t *px = calloc(W * H, 4);
	for (int i = 0; i < W * H; i++) {
		px[i] = 0xff000000;
	}
	px[20 * W + 20] = 0xffffffff;
	blur_pixels(px, W, H, W * 4, 2);
	unsigned mid = px[20 * W + 20] & 0xff;
	unsigned near = px[20 * W + 22] & 0xff;
	unsigned far = px[20 * W + 39] & 0xff;
	CHECK(mid > 0 && mid < 255);
	CHECK(near > 0 && near <= mid);
	CHECK(far == 0);
	long total = 0;
	for (int i = 0; i < W * H; i++) {
		total += px[i] & 0xff;
		CHECK((px[i] >> 24) == 0xff);
	}
	CHECK(total > 200 && total < 320);
	/* Symmetric: the same both ways. */
	CHECK(px[20 * W + 18] == px[20 * W + 22]);
	CHECK(px[18 * W + 20] == px[22 * W + 20]);
	free(px);
}

static void test_radius_zero(void) {
	uint32_t px[4] = {1, 2, 3, 4};
	blur_pixels(px, 2, 2, 8, 0);
	CHECK(px[0] == 1 && px[3] == 4);
}

static void test_glass_region(void) {
	/* 20x10: clear, then opaque, then glass in a band down the middle
	 * (x 8..11), with a clear notch at its top. */
	enum { W = 20, H = 10 };
	uint32_t px[W * H];
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			uint32_t a = x < 4 ? 0 : (x >= 8 && x < 12) ? 0xb0 : 0xff;
			if (y == 0 && x == 8) {
				a = 0;
			}
			px[y * W + x] = a << 24;
		}
	}
	pixman_region32_t r;
	blur_glass_region(&r, (const uint8_t *)px, W, H, W * 4, 1, 1);
	pixman_box32_t *e = pixman_region32_extents(&r);
	CHECK(e->x1 == 8 && e->x2 == 12 && e->y1 == 0 && e->y2 == 10);
	CHECK(!pixman_region32_contains_point(&r, 8, 0, NULL));
	CHECK(pixman_region32_contains_point(&r, 9, 0, NULL));
	CHECK(pixman_region32_contains_point(&r, 8, 1, NULL));
	CHECK(!pixman_region32_contains_point(&r, 3, 5, NULL));
	CHECK(!pixman_region32_contains_point(&r, 14, 5, NULL));
	pixman_region32_fini(&r);
	/* Glass fainter than asked for is left out. */
	blur_glass_region(&r, (const uint8_t *)px, W, H, W * 4, 0xc0, 1);
	CHECK(!pixman_region32_not_empty(&r));
	pixman_region32_fini(&r);

	/* In blocks of 4 the notch fills and the band rounds out to whole
	 * blocks. */
	blur_glass_region(&r, (const uint8_t *)px, W, H, W * 4, 1, 4);
	CHECK(pixman_region32_contains_point(&r, 8, 0, NULL));
	CHECK(pixman_region32_n_rects(&r) == 1);
	pixman_region32_fini(&r);
}

static void test_glass_region_max(void) {
	/* A checkerboard of glass and clear is many rectangles; asked for few,
	 * the blocks grow until it is one. */
	enum { W = 64, H = 64 };
	uint32_t *px = calloc(W * H, 4);
	for (int y = 0; y < H; y++) {
		for (int x = 0; x < W; x++) {
			px[y * W + x] = ((x + y) & 1) ? 0x80000000 : 0;
		}
	}
	pixman_region32_t r;
	blur_glass_region(&r, (const uint8_t *)px, W, H, W * 4, 1, 1);
	CHECK(pixman_region32_n_rects(&r) > 96);
	pixman_region32_fini(&r);
	blur_glass_region_max(&r, (const uint8_t *)px, W, H, W * 4, 1, 96);
	CHECK(pixman_region32_n_rects(&r) <= 96);
	CHECK(pixman_region32_contains_point(&r, 0, 0, NULL));
	pixman_region32_fini(&r);
	/* All clear: nothing. */
	memset(px, 0, W * H * 4);
	blur_glass_region_max(&r, (const uint8_t *)px, W, H, W * 4, 1, 96);
	CHECK(!pixman_region32_not_empty(&r));
	pixman_region32_fini(&r);
	free(px);
}

int main(void) {
	test_flat_stays_flat();
	test_spreads_and_keeps_total();
	test_radius_zero();
	test_glass_region();
	test_glass_region_max();
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
