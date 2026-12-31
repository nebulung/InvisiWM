// SPDX-License-Identifier: GPL-2.0-or-later
/* The tray's and the status icons' parts that need no bus: pixmaps, the
 * menu text an app's menu becomes, and the icon names. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../bar/status.h"
#include "../bar/tray.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); \
	failures++; } } while (0)

static GVariant *pixmap(int w, int h, guint8 a, guint8 r, size_t len) {
	guint8 *data = g_malloc(len);
	for (size_t i = 0; i + 3 < len; i += 4) {
		data[i] = a;
		data[i + 1] = r;
		data[i + 2] = 0;
		data[i + 3] = 0;
	}
	GVariant *bytes = g_variant_new_from_data(G_VARIANT_TYPE("ay"), data, len,
		true, g_free, data);
	return g_variant_new("(ii@ay)", w, h, bytes);
}

static void test_pixmaps(void) {
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("a(iiay)"));
	g_variant_builder_add_value(&b, pixmap(16, 16, 255, 255, 16 * 16 * 4));
	g_variant_builder_add_value(&b, pixmap(32, 32, 128, 255, 32 * 32 * 4));
	g_variant_builder_add_value(&b, pixmap(64, 64, 255, 255, 10)); /* short */
	g_variant_builder_add_value(&b, pixmap(-1, 4, 255, 255, 0));
	GVariant *all = g_variant_ref_sink(g_variant_builder_end(&b));
	cairo_surface_t *s = tray_pixmap(all, 24);
	CHECK(s && cairo_image_surface_get_width(s) == 32);
	if (s) {
		/* Half see-through red, premultiplied. */
		uint32_t p = *(uint32_t *)cairo_image_surface_get_data(s);
		CHECK(p >> 24 == 128 && ((p >> 16) & 0xff) == 128 &&
			(p & 0xffff) == 0);
		cairo_surface_destroy(s);
	}
	s = tray_pixmap(all, 8);
	CHECK(s && cairo_image_surface_get_width(s) == 16);
	cairo_surface_destroy(s);
	s = tray_pixmap(all, 100);   /* none so big: the biggest good one */
	CHECK(s && cairo_image_surface_get_width(s) == 32);
	cairo_surface_destroy(s);
	g_variant_unref(all);
	CHECK(tray_pixmap(NULL, 16) == NULL);
	GVariant *wrong = g_variant_ref_sink(g_variant_new_string("x"));
	CHECK(tray_pixmap(wrong, 16) == NULL);
	g_variant_unref(wrong);
}

static GVariant *node(int id, GVariant *props, GVariant *children) {
	return g_variant_new("(i@a{sv}@av)", id, props, children);
}

static GVariant *props(const char *label, const char *more_key,
		GVariant *more) {
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("a{sv}"));
	if (label) {
		g_variant_builder_add(&b, "{sv}", "label",
			g_variant_new_string(label));
	}
	if (more_key) {
		g_variant_builder_add(&b, "{sv}", more_key, more);
	}
	return g_variant_builder_end(&b);
}

static GVariant *none(void) {
	return g_variant_new_array(G_VARIANT_TYPE_VARIANT, NULL, 0);
}

static void test_menu_text(void) {
	GVariant *kids[] = {
		g_variant_new_variant(node(2, props(NULL, "type",
			g_variant_new_string("separator")), none())),
		g_variant_new_variant(node(1, props("A \"b\" \\ $c\nd", NULL, NULL),
			none())),
		g_variant_new_variant(node(3, props("Gone", "visible",
			g_variant_new_boolean(false)), none())),
		g_variant_new_variant(node(4, props(NULL, "type",
			g_variant_new_string("separator")), none())),
		g_variant_new_variant(node(5, props(NULL, "type",
			g_variant_new_string("separator")), none())),
		g_variant_new_variant(node(6, props("Sub", "children-display",
			g_variant_new_string("submenu")), none())),
		g_variant_new_variant(node(7, props("Off", "enabled",
			g_variant_new_boolean(false)), none())),
		g_variant_new_variant(g_variant_new_string("nonsense")),
		g_variant_new_variant(node(8, props(NULL, "type",
			g_variant_new_string("separator")), none())),
	};
	GVariant *root = g_variant_ref_sink(node(0, props(NULL, NULL, NULL),
		g_variant_new_array(G_VARIANT_TYPE_VARIANT, kids, 9)));
	char *text = tray_menu_text(root, "'/x/bar'", ":1.5", "/M");
	const char *want =
		"Entry = \"A \\\"b\\\" \\\\ \\$c d\" Actions = \"Execute '/x/bar' "
		"--tray-event :1.5 /M 1\"\n"
		"Separator = \"\"\n"
		"Pipe = \"Sub\" Command = \"'/x/bar' --tray-menu :1.5 /M 6\"\n"
		"Separator = \"Off\"\n";
	CHECK(strcmp(text, want) == 0);
	if (strcmp(text, want) != 0) {
		fprintf(stderr, "got:\n%s", text);
	}
	g_free(text);
	g_variant_unref(root);
	text = tray_menu_text(NULL, "x", "a.b", "/");
	CHECK(strcmp(text, "Separator = \"No menu\"\n") == 0);
	g_free(text);
}

static void test_names(void) {
	CHECK(tray_safe_bus("org.kde.StatusNotifierItem-12-1"));
	CHECK(tray_safe_bus(":1.42"));
	CHECK(!tray_safe_bus("a.b; rm -rf ~"));
	CHECK(!tray_safe_bus("a.b'c"));
	CHECK(!tray_safe_bus(NULL));
	CHECK(tray_safe_path("/org/ayatana/NotificationItem/x_1"));
	CHECK(!tray_safe_path("/a b"));
	CHECK(!tray_safe_path("relative"));
}

static void test_status(void) {
	char n[STATUS_NAMES][STATUS_NAME_SIZE];
	CHECK(status_parse_volume("Volume: front-left: 26214 /  40% / -23.88 dB,"
		"   front-right: 26214 /  41% / -23.88 dB") == 40);
	CHECK(status_parse_volume("Volume: 0 /   0% / -inf dB") == 0);
	CHECK(status_parse_volume("Connection failure") == -1);
	CHECK(status_parse_volume(NULL) == -1);
	struct status_sink sinks[2];
	const char *list = "Sink #1\n\tState: RUNNING\n\tName: a.one\n"
		"\tDescription: First: one\n\tMute: no\n\nSink #2\n\tName: b\n"
		"\tProperties:\n\t\tName: not this\nSink #3\n\tName: c\n";
	CHECK(status_parse_sinks(list, "b", sinks, 2) == 2);
	CHECK(strcmp(sinks[0].name, "a.one") == 0 && !sinks[0].current &&
		strcmp(sinks[0].label, "First: one") == 0);
	CHECK(strcmp(sinks[1].name, "b") == 0 && sinks[1].current &&
		strcmp(sinks[1].label, "b") == 0);
	CHECK(status_parse_sinks(NULL, NULL, sinks, 2) == 0);
	status_volume_names(40, false, n);
	CHECK(strcmp(n[0], "audio-volume-medium-symbolic") == 0);
	status_volume_names(80, true, n);
	CHECK(strcmp(n[0], "audio-volume-muted-symbolic") == 0);
	status_battery_names(47, false, false, n);
	CHECK(strcmp(n[0], "battery-level-50-symbolic") == 0 &&
		strcmp(n[1], "battery-good-symbolic") == 0);
	status_battery_names(12, true, false, n);
	CHECK(strcmp(n[0], "battery-level-10-charging-symbolic") == 0 &&
		strcmp(n[1], "battery-caution-charging-symbolic") == 0);
	status_battery_names(100, false, true, n);
	CHECK(strcmp(n[0], "battery-level-100-charged-symbolic") == 0);
	status_network_names("802-3-ethernet", 70, -1, n);
	CHECK(strcmp(n[0], "network-wired-symbolic") == 0);
	status_network_names("802-11-wireless", 70, 65, n);
	CHECK(strcmp(n[0], "network-wireless-signal-good-symbolic") == 0);
	status_network_names("802-11-wireless", 70, -1, n);
	CHECK(strcmp(n[0], "network-wireless-symbolic") == 0);
	status_network_names("", 20, -1, n);
	CHECK(strcmp(n[0], "network-offline-symbolic") == 0);
	status_network_names("802-11-wireless", 40, -1, n);
	CHECK(strcmp(n[0], "network-wireless-acquiring-symbolic") == 0);
	status_network_names("vpn", 70, -1, n);
	CHECK(strcmp(n[0], "network-vpn-symbolic") == 0);
}

int main(void) {
	test_pixmaps();
	test_menu_text();
	test_names();
	test_status();
	if (failures) {
		fprintf(stderr, "%d failed\n", failures);
		return 1;
	}
	return 0;
}
