// SPDX-License-Identifier: GPL-2.0-or-later
/* trinitywm.conf: keys, mouse, rules, placement, workspaces, wallpapers. */
#include "fuzz.h"
#include "../src/conf.h"
#include "../src/settings.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	char *text = fuzz_string(data, size);
	if (!text) {
		return 0;
	}
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	conf_add_string(&conf, text, "fuzz", fuzz_quiet, NULL);
	for (int nested = 0; nested < 2; nested++) {
		struct settings s;
		settings_load(&s, &conf, nested, "fuzz", fuzz_quiet, NULL);
		settings_finish(&s);
	}
	conf_finish(&conf);
	free(text);
	return 0;
}
