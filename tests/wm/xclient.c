// SPDX-License-Identifier: GPL-2.0-or-later
/* An X11 test client for test_wm.py: an override-redirect window (like a
 * menu or tooltip), or with "managed" an ordinary one. It maps on start,
 * unmaps on "unmap", and quits at the end of its input. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xcb/xcb.h>

int main(int argc, char **argv) {
	int override = argc < 2 || strcmp(argv[1], "managed") != 0;
	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) {
		return 3;
	}
	xcb_screen_t *s = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
	xcb_window_t w = xcb_generate_id(c);
	uint32_t values[] = { s->white_pixel, (uint32_t)override };
	xcb_create_window(c, XCB_COPY_FROM_PARENT, w, s->root, 50, 60, 100, 80,
		0, XCB_WINDOW_CLASS_INPUT_OUTPUT, s->root_visual,
		XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, values);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_NAME,
		XCB_ATOM_STRING, 8, 7, "xclient");
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_CLASS,
		XCB_ATOM_STRING, 8, 16, "xclient\0XClient");
	xcb_map_window(c, w);
	xcb_flush(c);
	printf("mapped\n");
	fflush(stdout);
	char line[64];
	while (fgets(line, sizeof(line), stdin)) {
		if (strncmp(line, "unmap", 5) == 0) {
			xcb_unmap_window(c, w);
		} else if (strncmp(line, "map", 3) == 0) {
			xcb_map_window(c, w);
		}
		free(xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL));
		printf("did %s", line);
		fflush(stdout);
	}
	xcb_disconnect(c);
	return 0;
}
