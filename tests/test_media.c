// SPDX-License-Identifier: GPL-2.0-or-later
/* What players say of themselves over MPRIS, and which of them is shown. */
#include <stdio.h>
#include <string.h>
#include "../bar/media.h"

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
	failures++; } } while (0)

static bool parse(const char *text, struct media_player *out) {
	GError *error = NULL;
	GVariant *v = g_variant_parse(G_VARIANT_TYPE_VARDICT, text, NULL, NULL,
		&error);
	if (!v) {
		fprintf(stderr, "%s: %s\n", text, error->message);
		failures++;
		return false;
	}
	g_variant_ref_sink(v);
	memset(out, 0, sizeof(*out));
	bool any = media_parse(v, out);
	g_variant_unref(v);
	return any;
}

static void test_parse(void) {
	struct media_player p;
	CHECK(parse("{'PlaybackStatus': <'Playing'>, 'CanGoNext': <true>, "
		"'Metadata': <{'xesam:title': <'  A\\nsong '>, "
		"'xesam:artist': <['One', 'Two']>}>}", &p));
	CHECK(p.playing && !p.stopped && strcmp(p.title, "A song") == 0 &&
		strcmp(p.artist, "One") == 0);
	CHECK(p.can[MEDIA_PLAY] && p.can[MEDIA_NEXT] && !p.can[MEDIA_PREVIOUS]);
	/* Nothing to show. */
	CHECK(!parse("{}", &p));
	CHECK(!parse("{'PlaybackStatus': <'Stopped'>, 'Metadata': <{'a': <1>}>}",
		&p));
	/* The wrong types are as nothing. */
	CHECK(parse("{'PlaybackStatus': <'Paused'>, 'CanGoNext': <'yes'>, "
		"'CanPlay': <false>, 'Metadata': <{'xesam:title': <3>, "
		"'xesam:artist': <'One'>}>}", &p));
	CHECK(!p.playing && !p.title[0] && !p.artist[0] && !p.can[MEDIA_PLAY] &&
		!p.can[MEDIA_NEXT]);
	CHECK(parse("{'PlaybackStatus': <'Paused'>, 'Metadata': <7>}", &p));
	CHECK(parse("{'PlaybackStatus': <'Paused'>, 'Metadata': "
		"<{'xesam:artist': <@as []>}>}", &p) && !p.artist[0]);
	CHECK(parse("{'PlaybackStatus': <'Playing'>, 'CanControl': <false>, "
		"'CanGoNext': <true>}", &p) && !p.can[MEDIA_PLAY] &&
		!p.can[MEDIA_NEXT]);
	/* No title: the file's name. */
	CHECK(parse("{'PlaybackStatus': <'Playing'>, 'Metadata': "
		"<{'xesam:url': <'file:///m/A%20song.ogg'>}>}", &p) &&
		strcmp(p.title, "A song.ogg") == 0);
	CHECK(parse("{'PlaybackStatus': <'Playing'>, 'Metadata': "
		"<{'xesam:url': <'file:///m/%ff%fe'>}>}", &p) && !p.title[0]);
	/* A long one is cut between letters. */
	GString *s = g_string_new("{'PlaybackStatus': <'Playing'>, 'Metadata': "
		"<{'xesam:title': <'x");
	for (int i = 0; i < 500; i++) {
		g_string_append(s, "\u00e9");
	}
	g_string_append(s, "'>}>}");
	CHECK(parse(s->str, &p) && strlen(p.title) > 200 &&
		g_utf8_validate(p.title, -1, NULL));
	g_string_free(s, TRUE);
}

static void test_pick(void) {
	CHECK(!media_pick(NULL, 0));
	struct media_player p[4] = {
		{.stopped = true, .turn = 9}, {.turn = 3}, {.turn = 5}, {.turn = 1}};
	CHECK(media_pick(p, 1) == &p[0]);
	CHECK(media_pick(p, 4) == &p[2]);
	p[3].playing = true;
	CHECK(media_pick(p, 4) == &p[3]);
	p[1].playing = true;
	CHECK(media_pick(p, 4) == &p[1]);
}

int main(void) {
	test_parse();
	test_pick();
	if (failures) {
		fprintf(stderr, "%d failures\n", failures);
		return 1;
	}
	printf("media tests passed\n");
	return 0;
}
