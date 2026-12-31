// SPDX-License-Identifier: GPL-2.0-or-later
/* Stands in for visiwm-decode in test_decode.c, and misbehaves as the
 * environment's DECODE_HELPER says. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#include "../src/decode.h"

static void answer(int w, int h, const char *err) {
	struct decode_reply r = { .magic = DECODE_MAGIC, .w = w, .h = h };
	memcpy(r.err, err, strlen(err));
	if (write(1, &r, sizeof(r)) != sizeof(r)) {
		_exit(1);
	}
}

int main(void) {
	prctl(PR_SET_PDEATHSIG, SIGKILL); /* should the test be killed */
	const char *how = getenv("DECODE_HELPER");
	how = how ? how : "";
	if (strcmp(how, "hang") == 0) {
		pause();
	} else if (strcmp(how, "spin") == 0) {
		for (volatile unsigned n = 0;; n++) {
		}
	} else if (strcmp(how, "limits") == 0) {
		usleep(100000);
		struct rlimit cpu, core;
		getrlimit(RLIMIT_CPU, &cpu);
		getrlimit(RLIMIT_CORE, &core);
		rlim_t most = core.rlim_max;
#ifdef __SANITIZE_ADDRESS__
		/* The sanitizer's own; see set_limits(). It sets 1, which also keeps
		 * the kernel from piping a dump to a program. */
		most = core.rlim_cur == 1 ? 0 : core.rlim_cur;
#endif
		char err[80];
		snprintf(err, sizeof(err), "cpu %lu core %lu",
			(unsigned long)cpu.rlim_cur, (unsigned long)most);
		answer(0, 0, err);
	} else if (strcmp(how, "crash") == 0) {
		signal(SIGSEGV, SIG_DFL);
		raise(SIGSEGV);
	} else if (strcmp(how, "eat") == 0) {
		/* Memory without end; says how much it got, in MiB. */
		usleep(100000);
		int mib = 0;
		while (mib < 4096 && mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE,
				MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != MAP_FAILED) {
			mib++;
		}
		char err[40];
		snprintf(err, sizeof(err), "%s", mib < 4096 ? "stopped" : "ate it all");
		answer(0, 0, err);
	} else if (strcmp(how, "big-file") == 0) {
		usleep(100000);
		signal(SIGXFSZ, SIG_IGN);
		answer(0, 0, ftruncate(DECODE_PIXELS_FD, 1 << 30) ? "stopped" :
			"no limit");
	} else if (strcmp(how, "part") == 0) {
		if (write(1, "LXD", 3) != 3) {
			return 1;
		}
	} else if (strcmp(how, "junk") == 0) {
		char junk[4096];
		memset(junk, 'x', sizeof(junk));
		while (write(1, junk, sizeof(junk)) > 0) {
		}
	} else if (strcmp(how, "no-pixels") == 0) {
		answer(50, 50, "");
	} else if (strcmp(how, "short") == 0) {
		if (ftruncate(DECODE_PIXELS_FD, 50 * 49 * 4) == 0) {
			answer(50, 50, "");
		}
	} else if (strcmp(how, "too-big") == 0) {
		if (ftruncate(DECODE_PIXELS_FD, 101 * 4) == 0) {
			answer(101, 1, "");
		}
	} else if (strcmp(how, "negative") == 0) {
		if (ftruncate(DECODE_PIXELS_FD, 4) == 0) {
			answer(-1, -1, "");
		}
	} else if (strcmp(how, "still-writing") == 0) {
		/* A child keeps the pixels mapped after this program is gone. */
		if (ftruncate(DECODE_PIXELS_FD, 10 * 10 * 4) != 0) {
			return 1;
		}
		void *map = mmap(NULL, 400, PROT_READ | PROT_WRITE, MAP_SHARED,
			DECODE_PIXELS_FD, 0);
		if (map == MAP_FAILED) {
			return 1;
		}
		if (fork() == 0) {
			close(1);
			sleep(2);
			_exit(0);
		}
		answer(10, 10, "");
	} else if (strcmp(how, "rude") == 0) {
		char err[sizeof(((struct decode_reply *)0)->err) + 1];
		memset(err, 'e', sizeof(err));
		err[0] = '\n';
		err[1] = '\033';
		err[sizeof(err) - 1] = '\0';
		answer(0, 0, err);
	}
	return 0;
}
