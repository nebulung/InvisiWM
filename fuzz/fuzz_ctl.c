// SPDX-License-Identifier: GPL-2.0-or-later
/* Requests to the control socket, arriving in pieces: the first byte says
 * how big. However it is cut, the same line must come out, whole. */
#include "fuzz.h"
#include "../src/ctl_request.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size < 1) {
		return 0;
	}
	size_t step = (size_t)data[0] + 1;
	data++, size--;
	char *buf = malloc(CTL_MAX_REQUEST);
	if (!buf) {
		return 0;
	}
	size_t len = 0;
	enum ctl_request_state state = CTL_REQUEST_MORE;
	const char *err = NULL;
	while (state == CTL_REQUEST_MORE) {
		size_t n = size - len < step ? size - len : step;
		if (n > CTL_MAX_REQUEST - len) {
			n = CTL_MAX_REQUEST - len;
		}
		memcpy(buf + len, data + len, n);
		len += n;
		state = ctl_request_check(buf, len, n == 0, &err);
		FUZZ_ASSERT(n > 0 || state != CTL_REQUEST_MORE);
	}
	if (state == CTL_REQUEST_READY) {
		size_t line = strlen(buf);
		FUZZ_ASSERT(line < len && data[line] == '\n');
		FUZZ_ASSERT(memcmp(buf, data, line) == 0);
	} else {
		FUZZ_ASSERT(err != NULL);
	}
	free(buf);
	return 0;
}
