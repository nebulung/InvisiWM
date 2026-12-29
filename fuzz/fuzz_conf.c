// SPDX-License-Identifier: GPL-2.0-or-later
/* The config parser, as a pipe menu's output reaches it: hostile, no
 * INCLUDE, no environment. */
#include "fuzz.h"
#include "../src/conf.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	char *text = fuzz_string(data, size);
	if (!text) {
		return 0;
	}
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	conf_add_string(&conf, text, "fuzz", fuzz_quiet, NULL);
	/* Each look-up reads every entry: enough of them, not all. */
	for (size_t i = 0; i < conf.len && i < 20; i++) {
		FUZZ_ASSERT(conf.entries[i].section && conf.entries[i].key &&
			conf.entries[i].value);
		conf_get(&conf, conf.entries[i].section, conf.entries[i].key);
		conf_has_section(&conf, conf.entries[i].section);
	}
	conf_finish(&conf);
	free(text);
	return 0;
}
