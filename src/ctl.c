// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE
#include "ctl.h"
#include "ctl_request.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <wlr/util/log.h>

/* Connections open at once, the watching ones too. */
#define MAX_CLIENTS 32
/* How long a client may take to send its request, and again to read the
 * reply, in ms. */
#define CLIENT_TIMEOUT 5000
/* And then once more, in ms: see client_timeout. */
#define CLIENT_GRACE 100
/* How long to leave new connections waiting when one can't be accepted, such
 * as with no file descriptors left, in ms. */
#define ACCEPT_PAUSE 1000

struct ctl {
	struct wl_event_loop *loop;
	struct wl_event_source *source;
	struct wl_event_source *resume; /* the timer that ends an ACCEPT_PAUSE */
	int fd;
	char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
	ctl_handler handler;
	void *data;
	struct wl_list clients; /* ctl_client.link */
	int nclients;
};

struct ctl_client {
	struct ctl *ctl;
	struct wl_event_source *source;
	struct wl_event_source *timer; /* NULL once watching */
	int fd;
	char buf[CTL_MAX_REQUEST];
	size_t len;
	struct ctl_reply reply; /* what is left to send starts at sent */
	size_t sent;
	bool answered; /* the request is done; only the reply is left */
	bool watching;
	bool late; /* in its CLIENT_GRACE */
	struct wl_list link; /* ctl.clients */
};

void ctl_printf(struct ctl_reply *reply, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	if (reply->len + n + 1 > reply->size) {
		size_t size = (reply->len + n + 1) * 2;
		char *text = realloc(reply->text, size);
		if (text == NULL) {
			return;
		}
		reply->text = text;
		reply->size = size;
	}
	va_start(ap, fmt);
	vsnprintf(reply->text + reply->len, n + 1, fmt, ap);
	va_end(ap);
	reply->len += n;
}

static void client_close(struct ctl_client *client) {
	wl_list_remove(&client->link);
	client->ctl->nclients--;
	if (client->source) {
		wl_event_source_remove(client->source);
	}
	if (client->timer) {
		wl_event_source_remove(client->timer);
	}
	close(client->fd);
	free(client->reply.text);
	free(client);
}

/* Send what the socket takes now, and the rest when it takes more, so a slow
 * reader neither stalls the compositor nor loses the end of a long reply. */
static void client_send(struct ctl_client *client) {
	while (client->sent < client->reply.len) {
		ssize_t n = send(client->fd, client->reply.text + client->sent,
			client->reply.len - client->sent, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			wl_event_source_fd_update(client->source, WL_EVENT_WRITABLE);
			return;
		}
		if (n <= 0) {
			client_close(client);
			return;
		}
		client->sent += n;
	}
	if (!client->reply.watch) {
		client_close(client);
		return;
	}
	client->watching = true;
	wl_event_source_remove(client->timer);
	client->timer = NULL;
	wl_event_source_fd_update(client->source, WL_EVENT_READABLE);
}

/* Answer the request in buf, or refuse it as err says. */
static void client_answer(struct ctl_client *client, const char *err) {
	client->answered = true;
	client->late = false;
	if (err) {
		ctl_printf(&client->reply, "error: %s\n", err);
	} else {
		client->ctl->handler(client->ctl->data, client->buf, &client->reply);
		if (client->reply.len == 0) {
			ctl_printf(&client->reply, "ok\n");
		}
	}
	wl_event_source_timer_update(client->timer, CLIENT_TIMEOUT);
	client_send(client);
}

static int client_timeout(void *data) {
	struct ctl_client *client = data;
	if (!client->late) {
		/* If it was us that hung, its request may have been here all along:
		 * timers run before sockets are read. */
		client->late = true;
		wl_event_source_timer_update(client->timer, CLIENT_GRACE);
		return 0;
	}
	wlr_log(WLR_INFO, "Closed a trinitywm-ctl connection that did nothing for "
		"%d ms", CLIENT_TIMEOUT);
	client_close(client);
	return 0;
}

static int client_ready(int fd, uint32_t mask, void *data) {
	struct ctl_client *client = data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		client_close(client);
		return 0;
	}
	if (client->watching) {
		/* It only listens: anything it says is ignored, until it goes. */
		char junk[256];
		ssize_t n = read(fd, junk, sizeof(junk));
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
			client_close(client);
		}
		return 0;
	}
	if (client->answered) {
		client_send(client);
		return 0;
	}
	ssize_t n = read(fd, client->buf + client->len,
		sizeof(client->buf) - client->len);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		return 0;
	}
	if (n < 0 || (n == 0 && client->len == 0)) {
		client_close(client);
		return 0;
	}
	client->len += n;
	const char *err = NULL;
	switch (ctl_request_check(client->buf, client->len, n == 0, &err)) {
	case CTL_REQUEST_MORE:
		break;
	case CTL_REQUEST_READY:
	case CTL_REQUEST_BAD:
		client_answer(client, err);
		break;
	}
	return 0;
}

/* The socket's file is ours alone and so is its folder, normally. This holds
 * even where they aren't. */
static bool same_user(int fd) {
	struct ucred peer;
	socklen_t len = sizeof(peer);
	return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) == 0 &&
		len == sizeof(peer) && peer.uid == geteuid();
}

static int ctl_resume(void *data) {
	struct ctl *ctl = data;
	wl_event_source_fd_update(ctl->source, WL_EVENT_READABLE);
	return 0;
}

static int ctl_acceptable(int fd, uint32_t mask, void *data) {
	struct ctl *ctl = data;
	int cfd = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (cfd < 0) {
		if (errno != EAGAIN && errno != EINTR && errno != ECONNABORTED) {
			/* The connection still waits, so the socket stays readable:
			 * without a pause this would run again at once, for ever. */
			wlr_log_errno(WLR_ERROR, "trinitywm-ctl can't connect");
			wl_event_source_fd_update(ctl->source, 0);
			wl_event_source_timer_update(ctl->resume, ACCEPT_PAUSE);
		}
		return 0;
	}
	if (!same_user(cfd)) {
		wlr_log(WLR_ERROR, "Refused another user on the control socket");
		close(cfd);
		return 0;
	}
	if (ctl->nclients >= MAX_CLIENTS) {
		static const char full[] = "error: too many connections\n";
		if (send(cfd, full, sizeof(full) - 1,
				MSG_DONTWAIT | MSG_NOSIGNAL) < 0) {
			wlr_log_errno(WLR_DEBUG, "trinitywm-ctl left");
		}
		close(cfd);
		return 0;
	}
	struct ctl_client *client = calloc(1, sizeof(*client));
	if (client == NULL) {
		close(cfd);
		return 0;
	}
	client->ctl = ctl;
	client->fd = cfd;
	wl_list_insert(&ctl->clients, &client->link);
	ctl->nclients++;
	client->source = wl_event_loop_add_fd(ctl->loop, cfd, WL_EVENT_READABLE,
		client_ready, client);
	client->timer = wl_event_loop_add_timer(ctl->loop, client_timeout,
		client);
	if (client->source == NULL || client->timer == NULL) {
		client_close(client);
		return 0;
	}
	wl_event_source_timer_update(client->timer, CLIENT_TIMEOUT);
	return 0;
}

struct ctl *ctl_create(struct wl_event_loop *loop, const char *name,
		ctl_handler handler, void *data) {
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (dir == NULL || dir[0] == '\0') {
		wlr_log(WLR_ERROR, "XDG_RUNTIME_DIR is not set; no trinitywm-ctl");
		return NULL;
	}
	struct ctl *ctl = calloc(1, sizeof(*ctl));
	if (ctl == NULL) {
		return NULL;
	}
	int n = snprintf(ctl->path, sizeof(ctl->path), "%s/trinitywm.%s.sock",
		dir, name);
	if (n < 0 || (size_t)n >= sizeof(ctl->path)) {
		wlr_log(WLR_ERROR, "Control socket path too long; no trinitywm-ctl");
		free(ctl);
		return NULL;
	}
	ctl->loop = loop;
	wl_list_init(&ctl->clients);
	ctl->handler = handler;
	ctl->data = data;
	ctl->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	memcpy(addr.sun_path, ctl->path, sizeof(addr.sun_path));
	/* The Wayland socket of the same name is ours, so any old file here was
	 * left by a TrinityWM that crashed. */
	unlink(ctl->path);
	mode_t old = umask(0077);
	bool ok = ctl->fd >= 0 &&
		bind(ctl->fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
		listen(ctl->fd, 8) == 0;
	umask(old);
	if (ok) {
		ctl->source = wl_event_loop_add_fd(loop, ctl->fd, WL_EVENT_READABLE,
			ctl_acceptable, ctl);
		ctl->resume = wl_event_loop_add_timer(loop, ctl_resume, ctl);
	}
	if (!ok || ctl->source == NULL || ctl->resume == NULL) {
		wlr_log_errno(WLR_ERROR, "Can't open %s; no trinitywm-ctl", ctl->path);
		if (ctl->source) {
			wl_event_source_remove(ctl->source);
		}
		if (ctl->resume) {
			wl_event_source_remove(ctl->resume);
		}
		if (ctl->fd >= 0) {
			close(ctl->fd);
		}
		free(ctl);
		return NULL;
	}
	return ctl;
}

const char *ctl_path(const struct ctl *ctl) {
	return ctl->path;
}

bool ctl_broadcast(struct ctl *ctl, const char *line) {
	bool sent = false;
	if (ctl == NULL) {
		return false;
	}
	size_t len = strlen(line);
	struct ctl_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &ctl->clients, link) {
		if (!client->watching) {
			continue;
		}
		ssize_t n = send(client->fd, line, len, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (n != (ssize_t)len) {
			client_close(client);
		} else {
			sent = true;
		}
	}
	return sent;
}

void ctl_destroy(struct ctl *ctl) {
	if (ctl == NULL) {
		return;
	}
	struct ctl_client *client, *tmp;
	wl_list_for_each_safe(client, tmp, &ctl->clients, link) {
		client_close(client);
	}
	wl_event_source_remove(ctl->source);
	wl_event_source_remove(ctl->resume);
	close(ctl->fd);
	unlink(ctl->path);
	free(ctl);
}
