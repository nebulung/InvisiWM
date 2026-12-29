// SPDX-License-Identifier: GPL-2.0-or-later
/* The control socket that trinitywm-ctl talks to.
 *
 * A client connects, sends one request line, and reads the reply until the
 * socket closes. The reply's first line is "ok" or "error: why"; more lines
 * may follow. The socket lives in $XDG_RUNTIME_DIR, which only the user can
 * open, and TRINITYWM_SOCK names it for programs TrinityWM starts.
 *
 * Every client is treated as hostile: another user's is refused, a request
 * runs only if it arrived whole (ctl_request.h), and there is a limit on how
 * many connect and how long each may take.
 */
#ifndef TRINITYWM_CTL_H
#define TRINITYWM_CTL_H

#include <stdbool.h>
#include <stddef.h>
#include <wayland-server-core.h>

struct ctl;

struct ctl_reply {
	char *text;
	size_t len, size;
	/* Set by the handler: after the reply the connection stays open, and
	 * gets each line ctl_broadcast sends until the client hangs up. */
	bool watch;
};

void ctl_printf(struct ctl_reply *reply, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

/* Called with each request line, without its newline. */
typedef void (*ctl_handler)(void *data, const char *request,
	struct ctl_reply *reply);

/* Listen on $XDG_RUNTIME_DIR/trinitywm.<name>.sock, where name is the
 * Wayland socket's name. NULL if it can't. */
struct ctl *ctl_create(struct wl_event_loop *loop, const char *name,
	ctl_handler handler, void *data);
const char *ctl_path(const struct ctl *ctl);
/* Send line (with its newline) to every watching client. One whose socket
 * is full is dropped rather than stalling the compositor. False if none
 * got it. */
bool ctl_broadcast(struct ctl *ctl, const char *line);
void ctl_destroy(struct ctl *ctl);

#endif
