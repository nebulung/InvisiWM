// SPDX-License-Identifier: GPL-2.0-or-later
/* visiwm-ctl: send one request to a running VisiWM and print the
 * reply. Exits 1 if the reply is an error, 2 if VisiWM can't be reached.
 */
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static const char usage[] =
	"Usage: visiwm-ctl REQUEST...\n"
	"\n"
	"  action \"LIST\"   run actions on the focused window, such as\n"
	"                  visiwm-ctl action \"Raise; Execute foot\"\n"
	"  windows         list the windows: id, focused, size and place,\n"
	"                  states, app id, title. A window on a workspace\n"
	"                  not shown has the state workspace=N\n"
	"  workspaces      list the workspaces: number, shown, name\n"
	"  layers          layer-shell surfaces: namespace, layer, box, state\n"
	"  popups          what each shown popup holds, a part a line\n"
	"  monitors        each monitor's place, resolution and scale\n"
	"  wallpapers      what each monitor shows as its wallpaper\n"
	"  glass           blur behind glass: on or off, then each glass\n"
	"                  picture's place, size and backdrop pieces\n"
	"  lockscreen      settings for swaylock in the theme's look\n"
	"  session         lock state, who has the keyboard, idle inhibited\n"
	"  reload          read the settings and theme again\n"
	"  help            list the requests VisiWM knows\n"
	"\n"
	"The socket is $VISIWM_SOCK, else the one for $WAYLAND_DISPLAY,\n"
	"else the only visiwm.*.sock in $XDG_RUNTIME_DIR.\n";

/* Find the socket. Returns false with a message printed if it can't. */
static bool find_socket(char *path, size_t size) {
	const char *env = getenv("VISIWM_SOCK");
	if (env && env[0]) {
		snprintf(path, size, "%s", env);
		return true;
	}
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (!dir || !dir[0]) {
		fprintf(stderr, "visiwm-ctl: XDG_RUNTIME_DIR is not set\n");
		return false;
	}
	const char *display = getenv("WAYLAND_DISPLAY");
	if (display && display[0] && !strchr(display, '/')) {
		snprintf(path, size, "%s/visiwm.%s.sock", dir, display);
		if (access(path, F_OK) == 0) {
			return true;
		}
	}
	const char *start = "visiwm.", *end = ".sock";
	size_t start_len = strlen(start), end_len = strlen(end);
	DIR *d = opendir(dir);
	int found = 0;
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) != NULL) {
			size_t len = strlen(e->d_name);
			if (len > start_len + end_len &&
					strncmp(e->d_name, start, start_len) == 0 &&
					strcmp(e->d_name + len - end_len, end) == 0) {
				if (found++ == 0) {
					snprintf(path, size, "%s/%s", dir, e->d_name);
				}
			}
		}
		closedir(d);
	}
	if (found == 1) {
		return true;
	}
	fprintf(stderr, found ? "visiwm-ctl: several VisiWMs are "
		"running; set VISIWM_SOCK\n" : "visiwm-ctl: VisiWM is "
		"not running\n");
	return false;
}

int main(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "-h") == 0 ||
			strcmp(argv[1], "--help") == 0) {
		fputs(usage, argc < 2 ? stderr : stdout);
		return argc < 2 ? 2 : 0;
	}
	char request[4096];
	size_t len = 0;
	for (int i = 1; i < argc; i++) {
		int n = snprintf(request + len, sizeof(request) - len, "%s%s",
			i > 1 ? " " : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(request) - len - 1) {
			fprintf(stderr, "visiwm-ctl: request too long\n");
			return 2;
		}
		len += n;
	}
	if (strchr(request, '\n')) {
		fprintf(stderr, "visiwm-ctl: a request is one line\n");
		return 2;
	}
	request[len++] = '\n';

	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	if (!find_socket(addr.sun_path, sizeof(addr.sun_path))) {
		return 2;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("visiwm-ctl: can't connect");
		return 2;
	}
	if (write(fd, request, len) != (ssize_t)len) {
		perror("visiwm-ctl: can't send");
		return 2;
	}
	char reply[4096];
	ssize_t n;
	bool first = true, error = false;
	while ((n = read(fd, reply, sizeof(reply))) > 0) {
		if (first) {
			error = n >= 6 && strncmp(reply, "error:", 6) == 0;
			first = false;
		}
		fwrite(reply, 1, n, stdout);
	}
	close(fd);
	if (first) {
		fprintf(stderr, "visiwm-ctl: no reply\n");
		return 2;
	}
	return error ? 1 : 0;
}
