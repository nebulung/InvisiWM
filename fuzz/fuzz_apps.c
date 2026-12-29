// SPDX-License-Identifier: GPL-2.0-or-later
/* .desktop files, which any package can install. */
#include "fuzz.h"
#include "../src/apps.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	struct app app;
	if (app_parse(&app, (const char *)data, size, "fuzz.desktop",
			"/fuzz/fuzz.desktop", "sr_YU.UTF-8@Latn", "TrinityWM:Test")) {
		FUZZ_ASSERT(app.name && app.name[0] && app.exec);
		char **argv = app_argv(&app);
		FUZZ_ASSERT(argv && argv[0] && argv[0][0]);
		app_argv_free(argv);
		app_finish(&app);
	}
	return 0;
}
