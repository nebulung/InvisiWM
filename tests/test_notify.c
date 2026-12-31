// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pango/pango.h>
#include "../bar/notify.h"
#include "../bar/notify_view.h"

static int failures;
#define CHECK(x) do { if (!(x)) { \
	printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static struct theme *t;

static uint32_t send_full(uint32_t replaces, const char *title,
		const char *body, const char *actions, int urgency, bool transient,
		int expire) {
	GVariantBuilder a, h;
	g_variant_builder_init(&a, G_VARIANT_TYPE("as"));
	char **words = g_strsplit(actions, ",", -1);
	for (int i = 0; words[i]; i++) {
		g_variant_builder_add(&a, "s", words[i]);
	}
	g_strfreev(words);
	g_variant_builder_init(&h, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&h, "{sv}", "urgency",
		g_variant_new_byte((guchar)urgency));
	g_variant_builder_add(&h, "{sv}", "transient",
		g_variant_new_boolean(transient));
	GVariant *v = g_variant_ref_sink(g_variant_new("(susssasa{sv}i)", "App",
		replaces, "", title, body, &a, &h, expire));
	uint32_t id = notify_add(NULL, v);
	g_variant_unref(v);
	return id;
}

static uint32_t post(const char *title) {
	return send_full(0, title, "", "", NOTIFY_NORMAL, false, -1);
}

static void markup(const char *in, const char *want) {
	char *got = notify_markup(in, 2000);
	if (strcmp(got, want) != 0) {
		printf("\"%s\" became \"%s\", not \"%s\"\n", in, got, want);
		failures++;
	}
	CHECK(pango_parse_markup(got, -1, 0, NULL, NULL, NULL, NULL));
	g_free(got);
}

static void test_text(void) {
	markup("plain", "plain");
	markup("a <b>b</b> <i>c</i>", "a <b>b</b> <i>c</i>");
	markup("<a href=\"x>y\">link</a>", "<u>link</u>");
	markup("<b>open", "<b>open</b>");
	markup("<b><i>crossed</b></i>", "<b><i>crossed</i></b>");
	markup("</b>stray", "stray");
	markup("<img src='x' alt='y'/>gone<span size='900000'>!</span>", "gone!");
	markup("1 < 2 && 3 > 2", "1 &lt; 2 &amp;&amp; 3 &gt; 2");
	markup("&amp; &lt;b&gt; &#39; &#x41; &nbsp; &#0;",
		"&amp; &lt;b&gt; &#39; &#x41; &amp;nbsp; &amp;#0;");
	markup("one<br/>two\nthree\a", "one\ntwo\nthree");
	markup("<b", "&lt;b");
	markup("\xff", "\xef\xbf\xbd");
	/* Cut between characters. */
	char *s = notify_plain("ab\xc3\xa9", 3);
	CHECK(strcmp(s, "ab") == 0);
	g_free(s);
	s = notify_plain(" one\ntwo ", 100);
	CHECK(strcmp(s, "one two") == 0);
	g_free(s);
	/* Whatever comes, it is markup Pango takes. */
	static const char bits[] = "<>/&;#xbiu a\"'=\xc3\xa9\n";
	srand(1);
	for (int i = 0; i < 20000; i++) {
		char in[40];
		int n = rand() % (int)(sizeof(in) - 1);
		for (int k = 0; k < n; k++) {
			in[k] = bits[rand() % (int)(sizeof(bits) - 1)];
		}
		in[n] = '\0';
		s = notify_markup(in, (size_t)(rand() % 40));
		if (!pango_parse_markup(s, -1, 0, NULL, NULL, NULL, NULL)) {
			printf("not markup: %s\n", s);
			failures++;
		}
		g_free(s);
	}
}

static cairo_surface_t *image(int w, int h, int stride, bool alpha, int bits,
		int channels, size_t size) {
	guint8 *b = g_malloc0(size + 1);
	b[0] = 255;
	b[3] = 128;
	GVariant *v = g_variant_ref_sink(g_variant_new("(iiibii@ay)", w, h,
		stride, alpha, bits, channels, g_variant_new_fixed_array(
		G_VARIANT_TYPE_BYTE, b, size, 1)));
	g_free(b);
	cairo_surface_t *s = notify_image(v);
	g_variant_unref(v);
	return s;
}

static void test_images(void) {
	cairo_surface_t *s = image(2, 2, 8, true, 8, 4, 16);
	CHECK(s && cairo_image_surface_get_width(s) == 2);
	if (s) {
		CHECK(*(uint32_t *)(void *)cairo_image_surface_get_data(s) ==
			0x80800000u);
		cairo_surface_destroy(s);
	}
	/* The last line may stop short of the stride. */
	s = image(2, 2, 8, false, 8, 3, 14);
	CHECK(s);
	cairo_surface_destroy(s);
	CHECK(!image(2, 2, 8, true, 8, 4, 15));
	CHECK(!image(2, 2, 4, true, 8, 4, 16));
	CHECK(!image(-1, 2, 8, true, 8, 4, 16));
	CHECK(!image(2, 0, 8, true, 8, 4, 16));
	CHECK(!image(2, 2, 8, true, 16, 4, 16));
	CHECK(!image(2, 2, 8, true, 8, 3, 16));
	CHECK(!image(2000000000, 2000000000, 2000000000, true, 8, 4, 16));
	CHECK(!image(1, 2, -8, true, 8, 4, 16));
	CHECK(!notify_image(NULL));
}

static void test_kept(void) {
	struct notify_settings set = {.seconds = 6, .most = 2};
	notify_set(&set);
	uint32_t a = post("a"), b = post("b");
	CHECK(a && b && a != b && notify_count() == 2 && notify_unseen() == 2);
	CHECK(strcmp(notify_at(0)->title, "b") == 0);
	CHECK(notify_find(a)->live && notify_find(b)->live);
	/* The oldest makes way; a critical one doesn't. */
	uint32_t c = send_full(0, "c", "", "", NOTIFY_CRITICAL, false, -1);
	CHECK(!notify_find(a)->live && notify_find(b)->live);
	uint32_t d = post("d");
	CHECK(!notify_find(b)->live && notify_find(c)->live &&
		notify_find(d)->live);
	/* Time passes, but not under the pointer. */
	notify_hold(true);
	notify_pass(10000);
	CHECK(notify_find(d)->live);
	notify_hold(false);
	notify_pass(5000);
	CHECK(notify_find(d)->live);
	notify_pass(1000);
	CHECK(!notify_find(d)->live && notify_find(c)->live);
	CHECK(notify_count() == 4);
	/* One that takes another's place keeps its number and is news. */
	CHECK(send_full(a, "a2", "", "", NOTIFY_LOW, false, -1) == a);
	CHECK(notify_count() == 4 && notify_at(0)->id == a &&
		strcmp(notify_at(0)->title, "a2") == 0 && notify_at(0)->live);
	/* A number nobody has is not one to go by. */
	CHECK(send_full(9999, "e", "", "", NOTIFY_LOW, false, -1) != 9999);
	/* Transient: not kept. */
	uint32_t e = send_full(0, "t", "", "", NOTIFY_NORMAL, true, 500);
	CHECK(notify_find(e)->live);
	notify_pass(500);
	CHECK(!notify_find(e));
	/* Do not disturb. */
	set.quiet = true;
	notify_set(&set);
	CHECK(!notify_find(a)->live && notify_find(c)->live);
	e = post("quiet");
	CHECK(notify_find(e) && !notify_find(e)->live);
	int n = notify_count();
	send_full(0, "t", "", "", NOTIFY_NORMAL, true, -1);
	CHECK(notify_count() == n);
	set.quiet = false;
	notify_set(&set);
	notify_all_seen();
	CHECK(notify_unseen() == 0 && !notify_find(c)->live);
	notify_dismiss(e);
	CHECK(!notify_find(e) && notify_count() == n - 1);
	notify_act(c, "default", "token");
	CHECK(!notify_find(c));
	for (int i = 0; i < 3 * NOTIFY_MAX; i++) {
		post("many");
	}
	CHECK(notify_count() == NOTIFY_MAX);
	notify_dismiss_all();
	CHECK(notify_count() == 0);
}

static void test_card(void) {
	uint32_t id = send_full(0, "A title", "Some words", "default,Open,r,Reply,"
		"x,Close,y", NOTIFY_NORMAL, false, -1);
	const struct notice *n = notify_find(id);
	CHECK(n->can_open && n->nactions == 2);
	struct notice_card c;
	notice_card_layout(&c, n, t, true, 0, 0, 360, NULL);
	CHECK(c.nactions == 2 && c.box.w == 360 && c.action[1].y + c.action[1].h <
		c.box.h && c.title.h > 0 && c.body.y >= c.title.y + c.title.h);
	struct notice_hit hit = notice_card_hit(&c, c.close.x + 2, c.close.y + 2);
	CHECK(hit.part == NOTICE_CLOSE && hit.id == id);
	hit = notice_card_hit(&c, c.action[1].x + 2, c.action[1].y + 2);
	CHECK(hit.part == NOTICE_ACTION && hit.index == 1);
	CHECK(notice_card_hit(&c, 3, 3).part == NOTICE_CARD);
	CHECK(notice_card_hit(&c, 361, 3).part == NOTICE_NONE);
	/* However long the text, the card has an end. */
	char *lots = g_strnfill(1900, 'w'), *lines = g_strnfill(1900, '\n');
	lines[1899] = lots[900] = 'x';
	id = send_full(0, lots, lots, "", NOTIFY_NORMAL, false, -1);
	notice_card_layout(&c, notify_find(id), t, true, 0, 0, 360, NULL);
	int h = c.box.h;
	CHECK(h > 100 && h < 300);
	id = send_full(0, "x", "a\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\nb", "",
		NOTIFY_NORMAL, false, -1);
	notice_card_layout(&c, notify_find(id), t, true, 0, 0, 360, NULL);
	CHECK(c.box.h < 300);
	/* None at all, in no room at all. */
	id = send_full(0, "", "", "", NOTIFY_NORMAL, false, -1);
	notice_card_layout(&c, notify_find(id), t, true, 0, 0, 1, NULL);
	CHECK(c.box.h > 0);
	g_free(lots);
	g_free(lines);
	notify_dismiss_all();
}

static void draw(const struct notice_list *l) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		l->width, l->height);
	cairo_t *cr = cairo_create(s);
	notice_list_paint(l, cr, 1);
	CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

static void test_list(void) {
	struct notice_list *l = calloc(1, sizeof(*l));
	notice_list_open(l);
	notice_list_layout(l, t, 0);
	draw(l);
	CHECK(l->ncards == 0 && l->clear.w == 0 && l->height < 200);
	CHECK(notice_list_hit(l, l->quiet.x + 5, l->quiet.y + 5).part ==
		NOTICE_QUIET);
	notice_list_key(l, NOTICE_KEY_DOWN);
	CHECK(l->hover.part == NOTICE_QUIET);
	notice_list_key(l, NOTICE_KEY_PAGE_DOWN);
	notice_list_key(l, NOTICE_KEY_END);
	CHECK(l->hover.part == NOTICE_QUIET);
	uint32_t ids[20];
	for (int i = 0; i < 20; i++) {
		ids[i] = send_full(0, "One of them", "With words", i ? "" : "k,Do",
			NOTIFY_NORMAL, false, -1);
	}
	notice_list_open(l);
	notice_list_layout(l, t, 400);
	draw(l);
	CHECK(l->height <= 400 && l->bar.w > 0 && l->content > l->list.h);
	CHECK(notice_list_hit(l, l->clear.x + 3, l->clear.y + 3).part ==
		NOTICE_CLEAR);
	CHECK(notice_list_hit(l, l->list.x + 20, l->list.y + 4).id == ids[19]);
	CHECK(notice_list_wheel(l, 30) && !notice_list_wheel(l, 0));
	CHECK(notice_list_wheel(l, 100000) &&
		l->scroll == l->content - l->list.h);
	/* The keys: the newest first, and what is chosen is in sight. */
	notice_list_key(l, NOTICE_KEY_DOWN);
	CHECK(l->hover.id == ids[19] && l->scroll == 0);
	notice_list_key(l, NOTICE_KEY_PAGE_DOWN);
	CHECK(l->hover.id != ids[19] && l->hover.id > ids[0]);
	notice_list_key(l, NOTICE_KEY_END);
	CHECK(l->hover.id == ids[0] && l->scroll == l->content - l->list.h);
	notice_list_key(l, NOTICE_KEY_RIGHT);
	CHECK(l->hover.part == NOTICE_ACTION);
	notice_list_key(l, NOTICE_KEY_RIGHT);
	notice_list_key(l, NOTICE_KEY_RIGHT);
	CHECK(l->hover.part == NOTICE_CLOSE);
	draw(l);
	notice_list_going(l, ids[0]);
	notify_dismiss(ids[0]);
	notice_list_layout(l, t, 400);
	CHECK(l->hover.id == ids[1] && l->hover.part == NOTICE_CARD);
	/* The scrollbar follows the pointer, past its ends too. */
	l->dragging = true;
	notice_list_motion(l, l->bar.x, -50);
	CHECK(l->scroll == 0);
	notice_list_motion(l, l->bar.x, 5000);
	CHECK(l->scroll == l->content - l->list.h);
	CHECK(notice_list_leave(l) && !l->dragging);
	notify_dismiss_all();
	notice_list_layout(l, t, 400);
	CHECK(l->scroll == 0);
	draw(l);
	free(l);
}

int main(void) {
	t = theme_builtin();
	test_text();
	test_images();
	test_kept();
	test_card();
	test_list();
	notify_forget();
	theme_destroy(t);
	if (failures) {
		printf("%d failed\n", failures);
	}
	return failures != 0;
}
