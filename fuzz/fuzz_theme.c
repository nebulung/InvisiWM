// SPDX-License-Identifier: GPL-2.0-or-later
#define _XOPEN_SOURCE 700
/* A theme.conf ("A malicious theme must not own the session"), loaded from
 * a folder of its own with the pictures it names missing. */
#include <stdio.h>
#include <unistd.h>
#include "fuzz.h"
#include "../src/theme.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	static char dir[64], path[96];
	if (!dir[0]) {
		snprintf(dir, sizeof(dir), "/tmp/trinitywm-fuzz-theme-XXXXXX");
		if (!mkdtemp(dir)) {
			return 0;
		}
		snprintf(path, sizeof(path), "%s/theme.conf", dir);
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		return 0;
	}
	fwrite(data, 1, size, f);
	fclose(f);
	struct theme *t = theme_load_dir(dir, fuzz_quiet, NULL);
	if (t) {
		theme_destroy(t);
	}
	return 0;
}
