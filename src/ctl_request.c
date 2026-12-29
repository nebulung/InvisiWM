// SPDX-License-Identifier: GPL-2.0-or-later
#include "ctl_request.h"

#include <string.h>

enum ctl_request_state ctl_request_check(char *buf, size_t len, bool ended,
		const char **err) {
	char *nl = memchr(buf, '\n', len);
	if (memchr(buf, '\0', nl ? (size_t)(nl - buf) : len)) {
		*err = "a request can't hold a NUL byte";
		return CTL_REQUEST_BAD;
	}
	if (nl) {
		*nl = '\0';
		return CTL_REQUEST_READY;
	}
	if (len >= CTL_MAX_REQUEST) {
		*err = "request too long";
		return CTL_REQUEST_BAD;
	}
	if (ended) {
		*err = "the request has no newline at its end";
		return CTL_REQUEST_BAD;
	}
	return CTL_REQUEST_MORE;
}
