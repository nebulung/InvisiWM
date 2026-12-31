// SPDX-License-Identifier: GPL-2.0-or-later
#define _GNU_SOURCE /* memfd_create, prlimit, file seals */
#include "decode.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "png.h"

extern char **environ;

/* Memory for the program besides the picture: its libraries, and what the
 * decoders need. */
#define DECODE_SPARE_MEMORY (256l << 20)

#if defined(__SANITIZE_ADDRESS__)
#define HAVE_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAVE_ASAN 1
#endif
#endif

struct decode_job {
	pid_t pid;
	int fd;          /* its answer */
	int pixels;      /* the memory it writes to */
	int max_side;
	const char *program;
	struct decode_reply reply;
	size_t got;
	bool done;
};

int64_t decode_now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Where a program is: what the variable env says, for tests; or next to this
 * one, as in the build folder; or where it's installed. */
const char *helper_program(const char *name, const char *var,
		const char *installed, char *buf, size_t size) {
	const char *env = getenv(var);
	if (env && env[0]) {
		return env;
	}
	char self[4096];
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n > 0) {
		self[n] = '\0';
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = '\0';
			int len = snprintf(buf, size, "%s/%s", self, name);
			if (len > 0 && (size_t)len < size && access(buf, X_OK) == 0) {
				return buf;
			}
		}
	}
	return installed;
}

int helper_memory(const char *name) {
	return memfd_create(name, MFD_CLOEXEC);
}

static bool limit(pid_t pid, int what, rlim_t most) {
	struct rlimit l = { .rlim_cur = most, .rlim_max = most };
	return prlimit(pid, what, &l, NULL) == 0;
}

/* Set from here, so they hold whatever the program does. */
static bool set_limits(pid_t pid, int max_side, int cpu_seconds) {
	rlim_t picture = (rlim_t)max_side * (rlim_t)max_side * 4;
	/* SIGXCPU first, which says why, then SIGKILL. */
	struct rlimit cpu = { .rlim_cur = (rlim_t)cpu_seconds,
		.rlim_max = (rlim_t)cpu_seconds + 1 };
#ifndef HAVE_ASAN /* it reserves terabytes of addresses */
	/* The picture as decoded, as ARGB32, and in the shared memory. */
	if (!limit(pid, RLIMIT_AS, 3 * picture + DECODE_SPARE_MEMORY)) {
		return false;
	}
	/* No crash dumps. AddressSanitizer sees to that itself as the program
	 * starts, and stops if the hard limit drops while it does. */
	if (!limit(pid, RLIMIT_CORE, 0)) {
		return false;
	}
#endif
	return limit(pid, RLIMIT_FSIZE, picture) &&
		prlimit(pid, RLIMIT_CPU, &cpu, NULL) == 0;
}

/* fd, or a copy above the numbers the program gets its files as. */
static int out_of_the_way(int fd) {
	if (fd < 0 || fd > DECODE_PIXELS_FD) {
		return fd;
	}
	int up = fcntl(fd, F_DUPFD_CLOEXEC, DECODE_PIXELS_FD + 1);
	close(fd);
	return up;
}

static int run(pid_t *pid, char *const argv[], int file, int answer,
		int pixels) {
	char buf[4200];
	const char *path = strcmp(argv[0], "visiwm-icon") == 0 ?
		helper_program(argv[0], "VISIWM_ICON", VISIWM_INSTALLED_ICON, buf,
			sizeof(buf)) :
		helper_program(argv[0], "VISIWM_DECODE", VISIWM_INSTALLED_DECODE, buf,
			sizeof(buf));
	posix_spawn_file_actions_t files;
	posix_spawnattr_t attr;
	int e = posix_spawn_file_actions_init(&files);
	if (e) {
		return e;
	}
	e = posix_spawnattr_init(&attr);
	if (e) {
		posix_spawn_file_actions_destroy(&files);
		return e;
	}
	/* Signals as a new program expects them: the event loop blocks some. */
	sigset_t none, all;
	sigemptyset(&none);
	sigfillset(&all);
	if (!(e = posix_spawn_file_actions_adddup2(&files, file, 0)) &&
			!(e = posix_spawn_file_actions_adddup2(&files, answer, 1)) &&
			!(e = posix_spawn_file_actions_adddup2(&files, pixels,
				DECODE_PIXELS_FD)) &&
			!(e = posix_spawnattr_setsigmask(&attr, &none)) &&
			!(e = posix_spawnattr_setsigdefault(&attr, &all)) &&
			!(e = posix_spawnattr_setflags(&attr,
				POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF))) {
		e = posix_spawn(pid, path, &files, &attr, argv, environ);
	}
	posix_spawnattr_destroy(&attr);
	posix_spawn_file_actions_destroy(&files);
	return e;
}

/* Kill the program, if it still runs, and collect it. */
static int reap(pid_t pid) {
	int status = 0;
	kill(pid, SIGKILL);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	return status;
}

/* Run argv with file as its input; file is closed. The answer is at most
 * max_side pixels wide or tall, and what it decodes at most file_side. */
static struct decode_job *start(char *const argv[], int file, int max_side,
		int file_side, int cpu_seconds, char *err, size_t err_len) {
	struct decode_job *job = calloc(1, sizeof(*job));
	int answer[2] = {-1, -1};
	int pixels = -1;
	file = out_of_the_way(file);
	if (!job || file < 0 || pipe2(answer, O_CLOEXEC) != 0) {
		goto failed;
	}
	answer[1] = out_of_the_way(answer[1]);
	pixels = out_of_the_way(memfd_create("visiwm-picture",
		MFD_CLOEXEC | MFD_ALLOW_SEALING));
	if (answer[1] < 0 || pixels < 0 ||
			fcntl(answer[0], F_SETFL, O_NONBLOCK) != 0) {
		goto failed;
	}
	errno = run(&job->pid, argv, file, answer[1], pixels);
	if (errno) {
		goto failed;
	}
	if (!set_limits(job->pid, file_side, cpu_seconds)) {
		int e = errno;
		reap(job->pid);
		errno = e;
		goto failed;
	}
	close(file);
	close(answer[1]);
	job->fd = answer[0];
	job->pixels = pixels;
	job->max_side = max_side;
	job->program = strcmp(argv[0], "visiwm-icon") == 0 ? "visiwm-icon" :
		"visiwm-decode";
	return job;

failed:
	snprintf(err, err_len, "can't run %s: %s", argv[0], strerror(errno));
	int fds[] = {file, answer[0], answer[1], pixels};
	for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); i++) {
		if (fds[i] >= 0) {
			close(fds[i]);
		}
	}
	free(job);
	return NULL;
}

struct decode_job *decode_start(const char *path, enum decode_kind kind,
		int max_side, int cpu_seconds, char *err, size_t err_len) {
	int file = picture_open(path, err, err_len);
	if (file < 0) {
		return NULL;
	}
	char side[16];
	snprintf(side, sizeof(side), "%d", max_side);
	char *argv[] = {"visiwm-decode", kind == DECODE_PNG ? "png" : "any",
		side, NULL};
	return start(argv, file, max_side, max_side, cpu_seconds, err, err_len);
}

struct decode_job *decode_start_thumb(const char *path, int max_side, int px,
		int cpu_seconds, char *err, size_t err_len) {
	int file = picture_open(path, err, err_len);
	if (file < 0) {
		return NULL;
	}
	char side[16], to[16];
	snprintf(side, sizeof(side), "%d", max_side);
	snprintf(to, sizeof(to), "%d", px);
	char *argv[] = {"visiwm-decode", "thumb", side, to, NULL};
	return start(argv, file, px, max_side, cpu_seconds, err, err_len);
}

struct decode_job *decode_start_icon(const char *app_id, int px,
		int cpu_seconds, char *err, size_t err_len) {
	char side[16];
	snprintf(side, sizeof(side), "%d", px);
	char *argv[] = {"visiwm-icon", side, (char *)app_id, NULL};
	return start(argv, open("/dev/null", O_RDONLY | O_CLOEXEC), px,
		px, cpu_seconds, err, err_len);
}

int decode_fd(const struct decode_job *job) {
	return job->fd;
}

bool decode_read(struct decode_job *job) {
	while (!job->done) {
		ssize_t n = read(job->fd, (char *)&job->reply + job->got,
			sizeof(job->reply) - job->got);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && errno == EAGAIN) {
			return false;
		}
		if (n > 0) {
			job->got += (size_t)n;
		}
		job->done = n <= 0 || job->got == sizeof(job->reply);
	}
	return true;
}

struct mapping {
	void *data;
	size_t len;
};

static void unmap(void *data) {
	struct mapping *m = data;
	munmap(m->data, m->len);
	free(m);
}

/* The pixels, once the program is gone, as a surface that holds them. */
static cairo_surface_t *take_pixels(const struct decode_job *job) {
	size_t w = (size_t)job->reply.w, h = (size_t)job->reply.h;
	size_t len = w * h * 4;
	/* Sealed first: nothing may cut the memory short under us, or still
	 * write to it. The seal on writing fails if anything has it mapped. */
	struct stat st;
	if (fcntl(job->pixels, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW |
			F_SEAL_WRITE | F_SEAL_SEAL) != 0 ||
			fstat(job->pixels, &st) != 0 || st.st_size != (off_t)len) {
		return NULL;
	}
	/* Private, so drawing on the surface is safe, if odd. */
	void *map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE,
		job->pixels, 0);
	if (map == MAP_FAILED) {
		return NULL;
	}
	cairo_surface_t *s = cairo_image_surface_create_for_data(map,
		CAIRO_FORMAT_ARGB32, (int)w, (int)h, (int)w * 4);
	struct mapping *m = malloc(sizeof(*m));
	static const cairo_user_data_key_t key;
	if (m) {
		*m = (struct mapping){ map, len };
	}
	if (!m || cairo_surface_status(s) != CAIRO_STATUS_SUCCESS ||
			cairo_surface_set_user_data(s, &key, m, unmap) !=
			CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		munmap(map, len);
		free(m);
		return NULL;
	}
	return s;
}

cairo_surface_t *decode_finish(struct decode_job *job, char *err,
		size_t err_len) {
	int status = reap(job->pid);
	cairo_surface_t *s = NULL;
	struct decode_reply *r = &job->reply;
	if (!job->done) {
		snprintf(err, err_len, "decoding it took too long");
	} else if (job->got < sizeof(*r)) {
		int sig = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
		if (sig == SIGXCPU) {
			snprintf(err, err_len, "decoding it took too long");
		} else if (sig && sig != SIGKILL) {
			snprintf(err, err_len, "it crashed %s (%s)",
				job->program, strsignal(sig));
		} else {
			snprintf(err, err_len, "%s gave no answer", job->program);
		}
	} else if (r->magic != DECODE_MAGIC) {
		snprintf(err, err_len, "%s gave a wrong answer", job->program);
	} else if (r->w == 0 && r->h == 0) {
		/* Into the log and no further, but kept to one line of text. */
		r->err[sizeof(r->err) - 1] = '\0';
		for (char *c = r->err; *c; c++) {
			if ((unsigned char)*c < 0x20 || *c == 0x7f) {
				*c = '?';
			}
		}
		snprintf(err, err_len, "%s", r->err);
	} else if (r->w < 1 || r->h < 1 || r->w > job->max_side ||
			r->h > job->max_side || !(s = take_pixels(job))) {
		snprintf(err, err_len, "%s gave a wrong answer", job->program);
	}
	close(job->fd);
	close(job->pixels);
	free(job);
	return s;
}

cairo_surface_t *decode_wait(const char *path, enum decode_kind kind,
		int max_side, int64_t deadline, char *err, size_t err_len) {
	int64_t left = deadline - decode_now();
	if (left <= 0) {
		snprintf(err, err_len, "no time left to decode it");
		return NULL;
	}
	struct decode_job *job = decode_start(path, kind, max_side,
		(int)(left / 1000) + 1, err, err_len);
	if (!job) {
		return NULL;
	}
	while (!decode_read(job) && (left = deadline - decode_now()) > 0) {
		struct pollfd p = { .fd = job->fd, .events = POLLIN };
		poll(&p, 1, (int)left);
	}
	return decode_finish(job, err, err_len);
}
