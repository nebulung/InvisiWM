// SPDX-License-Identifier: GPL-2.0-or-later
#include "overview_layout.h"

#define STRIP_WIDTH 220 /* the widest an empty workspace's panel gets */
#define LABEL_WIDTH 140 /* room a window's title gets if there is any */

static int at_least(int v, int least) {
	return v < least ? least : v;
}

/* The picture's size for a window in room for item, its padding and title
 * included. */
static void fit(const struct ov_metrics *m, const struct ov_window *w,
		int item_w, int item_h, int *width, int *height) {
	int rw = at_least(item_w - m->item_left - m->item_right, 1);
	int rh = at_least(item_h - m->item_top - m->item_bottom - m->label, 1);
	double sx = (double)rw / at_least(w->width, 1);
	double sy = (double)rh / at_least(w->height, 1);
	double s = sx < sy ? sx : sy;
	s = s > 1 ? 1 : s;
	*width = at_least((int)(w->width * s), 1);
	*height = at_least((int)(w->height * s), 1);
}

static struct ov_box inside(const struct ov_metrics *m, struct ov_box b) {
	return (struct ov_box){b.x + m->left, b.y + m->top + m->title,
		at_least(b.width - m->left - m->right, 1),
		at_least(b.height - m->top - m->bottom - m->title, 1)};
}

/* Place the windows of workspace ws in cols columns of room b; with place
 * false, only say how large their pictures are together. */
static double arrange(const struct ov_metrics *m, struct ov_window *w, int n,
		int ws, struct ov_box b, int count, int cols, bool place) {
	int rows = (count + cols - 1) / cols;
	int cw = at_least((b.width - (cols - 1) * m->spacing) / cols, 1);
	int ch = at_least((b.height - (rows - 1) * m->spacing) / rows, 1);
	double sum = 0;
	int k = 0;
	for (int i = 0; i < n; i++) {
		if (w[i].workspace != ws) {
			continue;
		}
		int tw, th;
		fit(m, &w[i], cw, ch, &tw, &th);
		sum += (double)tw * th;
		if (place) {
			int row = k / cols, col = k % cols;
			int in_row = row == rows - 1 ? count - row * cols : cols;
			int used = in_row * cw + (in_row - 1) * m->spacing;
			int x = b.x + (b.width - used) / 2 + col * (cw + m->spacing);
			int y = b.y + row * (ch + m->spacing);
			int iw = tw + m->item_left + m->item_right;
			int least = cw < LABEL_WIDTH ? cw : LABEL_WIDTH;
			iw = m->label && iw < least ? least : iw;
			int ih = th + m->item_top + m->item_bottom + m->label;
			w[i].item = (struct ov_box){x + (cw - iw) / 2, y + (ch - ih) / 2,
				iw, ih};
			w[i].thumb = (struct ov_box){x + (cw - tw) / 2,
				w[i].item.y + m->item_top, tw, th};
		}
		k++;
	}
	return sum;
}

static int best_columns(const struct ov_metrics *m, struct ov_window *w,
		int n, int ws, struct ov_box b, int count, double *size) {
	int best = 1;
	*size = -1;
	for (int cols = 1; cols <= count; cols++) {
		double s = arrange(m, w, n, ws, b, count, cols, false);
		if (s > *size) {
			*size = s;
			best = cols;
		}
	}
	return best;
}

/* The i-th of k panels in cols columns of area. */
static struct ov_box panel(const struct ov_metrics *m, struct ov_box area,
		int k, int cols, int i) {
	int rows = (k + cols - 1) / cols, row = i / cols;
	int in_row = row == rows - 1 ? k - row * cols : cols;
	int w = at_least((area.width - (in_row - 1) * m->spacing) / in_row, 1);
	int h = at_least((area.height - (rows - 1) * m->spacing) / rows, 1);
	return (struct ov_box){area.x + (i % cols) * (w + m->spacing),
		area.y + row * (h + m->spacing), w, h};
}

void overview_layout(const struct ov_metrics *m, struct ov_window *w, int n,
		struct ov_workspace *ws, int count, int current) {
	int big = 0;
	for (int i = 0; i < count; i++) {
		int on = 0;
		for (int j = 0; j < n; j++) {
			on += w[j].workspace == i;
		}
		ws[i].small = on == 0 && (n > 0 || i != current);
		big += !ws[i].small;
	}
	struct ov_box area = m->area;
	int empty = count - big;
	if (empty > 0) {
		int h = m->top + m->title + m->bottom;
		int cw = (area.width - (empty - 1) * m->spacing) / empty;
		cw = cw > STRIP_WIDTH ? STRIP_WIDTH : at_least(cw, 1);
		int x = area.x + (area.width - empty * cw -
			(empty - 1) * m->spacing) / 2;
		for (int i = 0; i < count; i++) {
			if (ws[i].small) {
				ws[i].box = (struct ov_box){x,
					area.y + area.height - h, cw, h};
				x += cw + m->spacing;
			}
		}
		area.height = at_least(area.height - h - m->spacing, 1);
	}
	/* As many columns of panels as show the windows largest. */
	int cols = 1;
	double most = -1;
	for (int c = 1; c <= big; c++) {
		double sum = 0;
		int i = 0;
		for (int s = 0; s < count; s++) {
			if (ws[s].small) {
				continue;
			}
			int on = 0;
			for (int j = 0; j < n; j++) {
				on += w[j].workspace == s;
			}
			double size = 0;
			if (on) {
				best_columns(m, w, n, s, inside(m, panel(m, area, big, c,
					i)), on, &size);
			}
			sum += size;
			i++;
		}
		if (sum > most) {
			most = sum;
			cols = c;
		}
	}
	int i = 0;
	for (int s = 0; s < count; s++) {
		if (!ws[s].small) {
			ws[s].box = panel(m, area, big, cols, i++);
			struct ov_box in = inside(m, ws[s].box);
			int on = 0;
			for (int j = 0; j < n; j++) {
				on += w[j].workspace == s;
			}
			if (on) {
				double size;
				int c = best_columns(m, w, n, s, in, on, &size);
				arrange(m, w, n, s, in, on, c, true);
			}
		}
		ws[s].title = (struct ov_box){ws[s].box.x + m->left,
			ws[s].box.y + m->top,
			at_least(ws[s].box.width - m->left - m->right, 1), m->title};
	}
}
