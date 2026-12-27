// SPDX-License-Identifier: GPL-2.0-or-later
/* Fuzz targets for TrinityWM's parsers (§19): everything a config, theme,
 * menu, pipe menu or picture file can feed in. Each defines
 * LLVMFuzzerTestOneInput. Built with clang and -Dfuzz=libfuzzer they are
 * libFuzzer programs; otherwise driver.c runs them on files, which is how
 * the seed corpus runs as tests. */
#ifndef TRINITYWM_FUZZ_H
#define TRINITYWM_FUZZ_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* data as a C string, cut at its first NUL. Free it. */
static inline char *fuzz_string(const uint8_t *data, size_t size) {
	char *s = malloc(size + 1);
	if (s) {
		memcpy(s, data, size);
		s[size] = '\0';
	}
	return s;
}

static inline void fuzz_quiet(void *data, const char *name, int line,
		const char *msg) {
	(void)data, (void)name, (void)line, (void)msg;
}

/* Abort, so the fuzzer keeps the input, when a property fails. */
#define FUZZ_ASSERT(cond) do { if (!(cond)) { abort(); } } while (0)

#endif
