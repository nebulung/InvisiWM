// SPDX-License-Identifier: GPL-2.0-or-later
/* Menus: a pipe menu's output, the most hostile text TrinityWM reads, and
 * menu.conf. */
#include "fuzz.h"
#include "../src/conf.h"
#include "../src/menu.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	struct menu m;
	menu_parse_pipe(&m, (const char *)data, size, "fuzz", fuzz_quiet, NULL);
	menu_finish(&m);

	char *text = fuzz_string(data, size);
	if (!text) {
		return 0;
	}
	struct conf conf;
	conf_init(&conf);
	conf.untrusted = true;
	conf_add_string(&conf, text, "fuzz", fuzz_quiet, NULL);
	struct menu_set set;
	menu_set_load(&set, &conf, fuzz_quiet, NULL);
	menu_set_finish(&set);
	conf_finish(&conf);
	int mn;
	free(menu_label(text, &mn));
	free(text);
	return 0;
}
