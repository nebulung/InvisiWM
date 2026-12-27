// SPDX-License-Identifier: GPL-2.0-or-later
/* Action lists, in every place they are written. Whatever parses must
 * print back to text that parses to the same text again. */
#include <stdio.h>
#include "fuzz.h"
#include "../src/action.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	char *text = fuzz_string(data, size);
	if (!text) {
		return 0;
	}
	static const unsigned places[] = {ACTION_IN_KEY, ACTION_IN_MOUSE,
		ACTION_IN_MENU, ACTION_IN_CTL};
	for (size_t p = 0; p < sizeof(places) / sizeof(places[0]); p++) {
		struct action_list list;
		char err[200];
		if (!action_list_parse(&list, text, places[p], err, sizeof(err))) {
			continue;
		}
		static char once[1 << 16], twice[1 << 16];
		action_list_str(&list, once, sizeof(once));
		action_list_finish(&list);
		if (strlen(once) + 1 >= sizeof(once)) {
			continue;  /* cut short: nothing to compare */
		}
		struct action_list again;
		FUZZ_ASSERT(action_list_parse(&again, once, places[p], err,
			sizeof(err)));
		action_list_str(&again, twice, sizeof(twice));
		action_list_finish(&again);
		FUZZ_ASSERT(strcmp(once, twice) == 0);
	}
	free(text);
	return 0;
}
