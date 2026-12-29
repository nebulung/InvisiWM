// SPDX-License-Identifier: GPL-2.0-or-later
/* Reading a request from the control socket. Kept apart from ctl.c, with no
 * Wayland in it, so tests and the fuzzer can feed it anything. */
#ifndef TRINITYWM_CTL_REQUEST_H
#define TRINITYWM_CTL_REQUEST_H

#include <stdbool.h>
#include <stddef.h>

/* The longest request line, with its newline. */
#define CTL_MAX_REQUEST 4096

enum ctl_request_state {
	CTL_REQUEST_MORE,  /* no whole line yet */
	CTL_REQUEST_READY, /* buf holds the line, NUL-terminated */
	CTL_REQUEST_BAD,   /* refuse it, as *err says */
};

/* Look at the len bytes read so far into buf, which has room for
 * CTL_MAX_REQUEST. ended: the sender will send no more. Only a whole line
 * is ever ready: running the first part of one could do something its sender
 * never asked for. */
enum ctl_request_state ctl_request_check(char *buf, size_t len, bool ended,
	const char **err);

#endif
