// SPDX-License-Identifier: GPL-2.0-or-later
/* An icon theme's index.theme. */
#include "fuzz.h"
#include "../bar/icons.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	struct icon_index index;
	icon_index_parse(&index, (const char *)data, size);
	for (size_t i = 0; i < index.len; i++) {
		FUZZ_ASSERT(index.dirs[i].path && index.dirs[i].path[0] != '/' &&
			!strstr(index.dirs[i].path, "..") && index.dirs[i].size > 0);
	}
	icon_index_finish(&index);
	return 0;
}
