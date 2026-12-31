// SPDX-License-Identifier: GPL-2.0-or-later
/* Writes a screenshot for VisiWM, so that a big picture or a slow disk never
 * holds up the desktop (src/screenshot.c runs it):
 *
 *   visiwm-shot write W H save|copy|both FOLDER
 *     Standard input is a file of W by H pixels, as Cairo's RGB24. Saves
 *     them as a PNG in FOLDER ("": Screenshots in the user's Pictures),
 *     puts the PNG in file 3 for the clipboard, or both. Answers on standard
 *     output, a line each: "copied", "saved PATH", "error WHY". Then a
 *     notification says so.
 *   visiwm-shot send
 *     Writes the file that is standard input, from its start, to standard
 *     output: the clipboard, pasted.
 */
#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool write_all(int fd, const void *data, size_t len) {
	const char *p = data;
	while (len) {
		ssize_t n = write(fd, p, len);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			return false;
		}
		p += n;
		len -= (size_t)n;
	}
	return true;
}

/* Never read(): other pastes share the file's position. */
static bool send_file(int from, int to) {
	char buf[65536];
	off_t at = 0;
	for (;;) {
		ssize_t n = pread(from, buf, sizeof(buf), at);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			return n == 0;
		}
		if (!write_all(to, buf, (size_t)n)) {
			return false;
		}
		at += n;
	}
}

static cairo_status_t to_array(void *data, const unsigned char *bytes,
		unsigned int len) {
	g_byte_array_append(data, bytes, len);
	return CAIRO_STATUS_SUCCESS;
}

static char *folder_path(const char *folder) {
	if (strncmp(folder, "~/", 2) == 0) {
		return g_build_filename(g_get_home_dir(), folder + 2, NULL);
	}
	if (folder[0] == '/') {
		return g_strdup(folder);
	}
	if (folder[0]) {
		return g_build_filename(g_get_home_dir(), folder, NULL);
	}
	const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
	return pictures ? g_build_filename(pictures, "Screenshots", NULL) :
		g_build_filename(g_get_home_dir(), "Pictures", "Screenshots", NULL);
}

/* Save png under a new name in folder. The path, or NULL with why. */
static char *save(const GByteArray *png, const char *folder, char **why) {
	if (g_mkdir_with_parents(folder, 0755) != 0) {
		*why = g_strdup_printf("can't make %s: %s", folder,
			strerror(errno));
		return NULL;
	}
	time_t now = time(NULL);
	struct tm tm;
	char when[64];
	localtime_r(&now, &tm);
	strftime(when, sizeof(when), "%Y-%m-%d %H.%M.%S", &tm);
	char *path = NULL;
	int fd = -1;
	for (int i = 1; i < 1000 && fd < 0; i++) {
		char number[16] = "";
		if (i > 1) {
			snprintf(number, sizeof(number), " (%d)", i);
		}
		g_free(path);
		path = g_strdup_printf("%s/Screenshot %s%s.png", folder, when,
			number);
		/* Never over another file. */
		fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd < 0 && errno != EEXIST) {
			break;
		}
	}
	if (fd < 0) {
		*why = g_strdup_printf("can't write %s: %s", path, strerror(errno));
		g_free(path);
		return NULL;
	}
	bool ok = write_all(fd, png->data, png->len);
	int e = errno;
	if (close(fd) != 0 && ok) {
		ok = false;
		e = errno;
	}
	if (!ok) {
		*why = g_strdup_printf("can't write %s: %s", path, strerror(e));
		unlink(path);
		g_free(path);
		return NULL;
	}
	return path;
}

static void notify(const char *title, const char *body, const char *image) {
	GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	if (!bus) {
		return;
	}
	GVariantBuilder hints;
	g_variant_builder_init(&hints, G_VARIANT_TYPE("a{sv}"));
	if (image) {
		g_variant_builder_add(&hints, "{sv}", "image-path",
			g_variant_new_string(image));
	}
	/* The body may be markup, and a folder's name may hold a <. */
	char *safe = g_markup_escape_text(body, -1);
	GVariant *r = g_dbus_connection_call_sync(bus,
		"org.freedesktop.Notifications", "/org/freedesktop/Notifications",
		"org.freedesktop.Notifications", "Notify",
		g_variant_new("(susssasa{sv}i)", "Screenshot", 0,
			image ? "" : "camera-photo", title, safe, NULL, &hints, -1),
		NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
	if (r) {
		g_variant_unref(r);
	}
	g_free(safe);
	g_object_unref(bus);
}

static int write_shot(int w, int h, const char *how, const char *folder) {
	bool saves = strcmp(how, "copy") != 0, copies = strcmp(how, "save") != 0;
	size_t len = (size_t)w * (size_t)h * 4;
	struct stat st;
	void *map = MAP_FAILED;
	if (fstat(0, &st) == 0 && st.st_size == (off_t)len) {
		map = mmap(NULL, len, PROT_READ, MAP_PRIVATE, 0, 0);
	}
	GByteArray *png = g_byte_array_new();
	char *why = NULL, *path = NULL;
	bool copied = false;
	if (map == MAP_FAILED) {
		why = g_strdup("the picture didn't arrive");
	} else {
		cairo_surface_t *s = cairo_image_surface_create_for_data(map,
			CAIRO_FORMAT_RGB24, w, h, w * 4);
		cairo_status_t status =
			cairo_surface_write_to_png_stream(s, to_array, png);
		cairo_surface_destroy(s);
		munmap(map, len);
		if (status != CAIRO_STATUS_SUCCESS) {
			why = g_strdup(cairo_status_to_string(status));
		}
	}
	if (!why && copies) {
		copied = write_all(3, png->data, png->len);
		if (copied) {
			write_all(1, "copied\n", 7);
		} else {
			why = g_strdup_printf("can't copy it: %s", strerror(errno));
		}
	}
	if (png->len && saves && (copied || !why)) {
		char *dir = folder_path(folder);
		path = save(png, dir, &why);
		g_free(dir);
	}
	g_byte_array_unref(png);
	if (path) {
		char *line = g_strdup_printf("saved %s\n", path);
		write_all(1, line, strlen(line));
		g_free(line);
	}
	if (why) {
		char *line = g_strdup_printf("error %s\n", why);
		write_all(1, line, strlen(line));
		g_free(line);
	}
	/* That was all of the answer: VisiWM doesn't wait for the rest. */
	int null = open("/dev/null", O_WRONLY | O_CLOEXEC);
	if (null >= 0) {
		dup2(null, 1);
	}
	if (why) {
		notify(copied ? "Screenshot copied, but not saved" :
			"The screenshot failed", why, NULL);
	} else {
		const char *home = g_get_home_dir();
		size_t n = strlen(home);
		char *at = path && strncmp(path, home, n) == 0 && path[n] == '/' ?
			g_strconcat("~", path + n, NULL) : g_strdup(path);
		notify(path && copied ? "Screenshot saved and copied" :
			path ? "Screenshot saved" : "Screenshot copied",
			at ? at : "Paste it where you like.", path);
		g_free(at);
	}
	int status = why ? 1 : 0;
	g_free(path);
	g_free(why);
	return status;
}

int main(int argc, char *argv[]) {
	if (argc == 2 && strcmp(argv[1], "send") == 0 && !isatty(1)) {
		return send_file(0, 1) ? 0 : 1;
	}
	int w = argc == 6 ? atoi(argv[2]) : 0, h = argc == 6 ? atoi(argv[3]) : 0;
	if (w < 1 || h < 1 || w > 32767 || h > 32767 ||
			strcmp(argv[1], "write") != 0 || isatty(1)) {
		fprintf(stderr, "visiwm-shot is run by VisiWM, to write "
			"screenshots\n");
		return 2;
	}
	return write_shot(w, h, argv[4], argv[5]);
}
