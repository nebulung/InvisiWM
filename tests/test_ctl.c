// SPDX-License-Identifier: GPL-2.0-or-later
/* Tests for the control socket: what a client can't be made to do from
 * outside, such as reading a long reply slowly. */
#define _GNU_SOURCE
#include "../src/ctl.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define LONG_REPLY (3 * 1024 * 1024)

static void answer(void *data, const char *request, struct ctl_reply *reply) {
	(*(int *)data)++;
	if (strcmp(request, "long") == 0) {
		char line[1025];
		memset(line, 'x', sizeof(line) - 1);
		line[sizeof(line) - 1] = '\0';
		for (int i = 0; i < LONG_REPLY / 1024; i++) {
			ctl_printf(reply, "%s", line);
		}
	} else if (strcmp(request, "watch") == 0) {
		reply->watch = true;
	}
}

static int dial(const struct ctl *ctl, const char *request) {
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", ctl_path(ctl));
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	CHECK(fd >= 0);
	CHECK(connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	CHECK(send(fd, request, strlen(request), MSG_NOSIGNAL) ==
		(ssize_t)strlen(request));
	return fd;
}

static void turn(struct wl_event_loop *loop, int times) {
	for (int i = 0; i < times; i++) {
		wl_event_loop_dispatch(loop, 0);
	}
}

static double now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Read until the connection closes, turning the loop. How much came. */
static size_t drain(struct wl_event_loop *loop, int fd) {
	static char buf[65536];
	size_t got = 0;
	/* 5 s of trying: if the whole machine stops for a while, as a virtual
	 * one may, that counts for little. */
	double left = 5, last = now();
	while (left > 0) {
		double t = now();
		left -= t - last < 0.05 ? t - last : 0.05;
		last = t;
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n == 0) {
			return got;
		}
		if (n > 0) {
			got += n;
		} else if (errno != EAGAIN) {
			break;
		}
		wl_event_loop_dispatch(loop, 0);
	}
	CHECK(!"the connection closed");
	return got;
}

static void test_slow_reader(struct wl_event_loop *loop, struct ctl *ctl) {
	int slow = dial(ctl, "long\n");
	turn(loop, 5);
	/* It isn't reading, and others are answered all the same. */
	int other = dial(ctl, "help\n");
	CHECK(drain(loop, other) == 3);
	CHECK(drain(loop, slow) == LONG_REPLY);
	close(other);
	close(slow);
	/* One that leaves in the middle. */
	slow = dial(ctl, "long\n");
	turn(loop, 5);
	close(slow);
	turn(loop, 5);
}

/* The compositor hangs for longer than a client may take: a request that was
 * waiting all along is still answered. */
static void test_we_hung(struct wl_event_loop *loop, struct ctl *ctl) {
	int fd = dial(ctl, "he");
	turn(loop, 3);
	CHECK(send(fd, "lp\n", 3, MSG_NOSIGNAL) == 3);
	sleep(6);
	CHECK(drain(loop, fd) == 3);
	close(fd);
}

/* With no file descriptors left the loop must rest, not spin. */
static void test_no_fds(struct wl_event_loop *loop, struct ctl *ctl) {
	int fd = dial(ctl, "help\n");
	int next = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	close(next);
	struct rlimit old, none;
	CHECK(getrlimit(RLIMIT_NOFILE, &old) == 0);
	none = old;
	none.rlim_cur = next;
	CHECK(setrlimit(RLIMIT_NOFILE, &none) == 0);
	int turns = 0;
	for (double end = now() + 0.3; now() < end; turns++) {
		wl_event_loop_dispatch(loop, 50);
	}
	CHECK(turns < 50);
	CHECK(setrlimit(RLIMIT_NOFILE, &old) == 0);
	/* It waited, and is answered once there is room again. */
	CHECK(drain(loop, fd) == 3);
	close(fd);
}

int main(void) {
	char dir[] = "/tmp/trinitywm-test-ctl.XXXXXX";
	if (!mkdtemp(dir)) {
		perror(dir);
		return 1;
	}
	setenv("XDG_RUNTIME_DIR", dir, 1);
	struct wl_event_loop *loop = wl_event_loop_create();
	int asked = 0;
	struct ctl *ctl = ctl_create(loop, "test", answer, &asked);
	if (!ctl) {
		rmdir(dir);
		return 1;
	}
	test_slow_reader(loop, ctl);
	test_no_fds(loop, ctl);
	test_we_hung(loop, ctl);
	/* Gone with every kind of client still there: nothing leaks. */
	int before = asked;
	int half = dial(ctl, "hel"), watching = dial(ctl, "watch\n"),
		slow = dial(ctl, "long\n");
	turn(loop, 10);
	CHECK(asked == before + 2);
	CHECK(ctl_broadcast(ctl, "changed\n"));
	ctl_destroy(ctl);
	close(half);
	close(watching);
	close(slow);
	wl_event_loop_destroy(loop);
	CHECK(rmdir(dir) == 0); /* the socket's file is gone */
	return failures ? 1 : 0;
}
