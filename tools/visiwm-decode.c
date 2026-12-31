// SPDX-License-Identifier: GPL-2.0-or-later
/* Decodes one picture for VisiWM, so that a hostile or broken file can't
 * crash or stall the compositor. src/decode.h says how it is run. VisiWM
 * limits its memory and CPU time, and kills it if it takes too long. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <unistd.h>
#include "../src/image.h"
#include "../src/png.h"
#include "decode_reply.h"

int main(int argc, char *argv[]) {
	int max_side = argc == 3 ? atoi(argv[2]) : 0;
	if (max_side < 1 || isatty(1)) {
		fprintf(stderr, "visiwm-decode is run by VisiWM, to read pictures\n");
		return 2;
	}
	/* Not to outlive VisiWM, and never to gain rights. */
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	char err[200] = "";
	return decode_answer(strcmp(argv[1], "png") == 0 ?
		png_load_fd(0, max_side, err, sizeof(err)) :
		image_load_fd(0, max_side, err, sizeof(err)), err);
}
