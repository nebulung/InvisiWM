// SPDX-License-Identifier: GPL-2.0-or-later
/* The overview's layout: everything inside its panel, nothing on top of
 * another, shapes kept. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../src/overview_layout.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed (%s)\n", __FILE__, __LINE__, \
		#cond, what); failures++; } } while (0)

static bool holds(struct ov_box a, struct ov_box b) {
	return b.x >= a.x && b.y >= a.y && b.x + b.width <= a.x + a.width &&
		b.y + b.height <= a.y + a.height;
}

static bool apart(struct ov_box a, struct ov_box b) {
	return a.x + a.width <= b.x || b.x + b.width <= a.x ||
		a.y + a.height <= b.y || b.y + b.height <= a.y;
}

static void run(const char *what, struct ov_box area, struct ov_window *w,
		int n, int count, int current, bool roomy) {
	struct ov_metrics m = {.area = area, .spacing = 10, .left = 8, .top = 6,
		.right = 8, .bottom = 8, .title = 24, .item_left = 6, .item_top = 6,
		.item_right = 6, .item_bottom = 6, .label = 20};
	struct ov_workspace ws[64];
	overview_layout(&m, w, n, ws, count, current);
	int big = 0;
	for (int i = 0; i < count; i++) {
		big += !ws[i].small;
		CHECK(ws[i].box.width > 0 && ws[i].box.height > 0);
		if (roomy) {
			CHECK(holds(area, ws[i].box) && holds(ws[i].box, ws[i].title));
			for (int j = 0; j < i; j++) {
				CHECK(apart(ws[i].box, ws[j].box));
			}
		}
	}
	CHECK(big >= 1);
	for (int i = 0; i < n; i++) {
		CHECK(w[i].thumb.width >= 1 && w[i].thumb.height >= 1);
		CHECK(w[i].thumb.width <= w[i].width &&
			w[i].thumb.height <= w[i].height);
		if (!roomy) {
			continue;
		}
		CHECK(!ws[w[i].workspace].small);
		CHECK(holds(ws[w[i].workspace].box, w[i].item));
		CHECK(apart(ws[w[i].workspace].title, w[i].item));
		CHECK(holds(w[i].item, w[i].thumb));
		CHECK(fabs((double)w[i].thumb.width / w[i].width -
			(double)w[i].thumb.height / w[i].height) < 0.02);
		for (int j = 0; j < i; j++) {
			CHECK(apart(w[i].item, w[j].item));
		}
	}
}

int main(void) {
	struct ov_box screen = {20, 60, 1880, 980};
	run("no windows", screen, NULL, 0, 4, 2, true);
	run("one workspace, no windows", screen, NULL, 0, 1, 0, true);
	struct ov_window one[] = {{.width = 800, .height = 600, .workspace = 1}};
	run("one window", screen, one, 1, 4, 0, true);
	struct ov_window small[] = {{.width = 60, .height = 30}};
	run("a tiny one stays its size", screen, small, 1, 1, 0, true);
	const char *what = "a tiny one stays its size";
	CHECK(small[0].thumb.width == 60 && small[0].thumb.height == 30);

	srand(1);
	for (int round = 0; round < 300; round++) {
		struct ov_window w[24];
		int n = 1 + rand() % 24, count = 1 + rand() % 9;
		for (int i = 0; i < n; i++) {
			w[i] = (struct ov_window){.width = 200 + rand() % 1700,
				.height = 150 + rand() % 900, .workspace = rand() % count};
		}
		run("at random", screen, w, n, count, rand() % count, true);
		/* No room at all: nothing sensible to show, but no harm. */
		run("no room", (struct ov_box){0, 0, 40, 30}, w, n, count, 0, false);
	}
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
