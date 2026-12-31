// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * VisiWM. Keyboards: bindings, key chains and switching terminals.
 *
 * Split from visiwm.c, which was adapted from tinywl (wlroots 0.17.1).
 * See LICENSE.
 *
 * tinywl's notice, which applies to the code taken from it:
 *
 * Copyright (c) 2017, 2018 Drew DeVault
 * Copyright (c) 2014 Jari Vetoniemi
 * Copyright (c) 2023 The wlroots contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#define _POSIX_C_SOURCE 200809L
#include <string.h>
#include <wlr/backend/x11.h>
#include <xcb/xcb.h>
#include "screenshot.h"
#include "server.h"

static void keyboard_handle_modifiers(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a modifier key, such as shift or alt, is
	 * pressed. We simply communicate this to the client. */
	struct visiwm_keyboard *keyboard =
		wl_container_of(listener, keyboard, modifiers);
	/*
	 * A seat can only have one keyboard, but this is a limitation of the
	 * Wayland protocol - not wlroots. We assign all connected keyboards to the
	 * same seat. You can swap out the underlying wlr_keyboard like this and
	 * wlr_seat handles this transparently.
	 */
	wlr_seat_set_keyboard(keyboard->server->seat, keyboard->wlr_keyboard);
	/* Send modifiers to the client. */
	wlr_seat_keyboard_notify_modifiers(keyboard->server->seat,
		&keyboard->wlr_keyboard->modifiers);
	if (keyboard->server->cycle.active &&
			!(keyboard_mods(keyboard->server) & keyboard->server->cycle.mods)) {
		cycle_end(keyboard->server);
	}
}

/* The key for this keycode inside chain (-1: the top), as an index into
 * settings.keys, or -1. Looked up by the key's unshifted symbol first, so
 * Mod+Shift+E matches although Shift turns e into E, then by the symbol the
 * key produces now. */
static int find_key(struct visiwm_keyboard *keyboard, uint32_t keycode,
		int chain) {
	struct visiwm_server *server = keyboard->server;
	struct xkb_state *state = keyboard->wlr_keyboard->xkb_state;
	uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
	const xkb_keysym_t *syms;
	int nsyms = xkb_keymap_key_get_syms_by_level(
		keyboard->wlr_keyboard->keymap, keycode,
		xkb_state_key_get_layout(state, keycode), 0, &syms);
	for (int i = 0; i < nsyms; i++) {
		int k = settings_find_key(&server->settings, chain, mods, syms[i]);
		if (k >= 0) {
			return k;
		}
	}
	nsyms = xkb_state_key_get_syms(state, keycode, &syms);
	for (int i = 0; i < nsyms; i++) {
		int k = settings_find_key(&server->settings, chain, mods, syms[i]);
		if (k >= 0) {
			return k;
		}
	}
	return -1;
}

bool is_modifier_key(struct visiwm_keyboard *keyboard,
		uint32_t keycode) {
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state,
		keycode, &syms);
	for (int i = 0; i < nsyms; i++) {
		if ((syms[i] >= XKB_KEY_Shift_L && syms[i] <= XKB_KEY_Hyper_R) ||
				(syms[i] >= XKB_KEY_ISO_Lock &&
				 syms[i] <= XKB_KEY_ISO_Last_Group_Lock) ||
				syms[i] == XKB_KEY_Mode_switch ||
				syms[i] == XKB_KEY_Num_Lock) {
			return true;
		}
	}
	return false;
}

/* The keys typed so far in the chain, such as "C-x r". */
static void chain_text(struct visiwm_server *server, char *buf,
		size_t size) {
	int path[16];
	int n = 0;
	for (int k = server->chain; k >= 0 && n < 16;
			k = server->settings.keys[k].parent) {
		path[n++] = k;
	}
	buf[0] = '\0';
	size_t len = 0;
	while (n-- > 0 && len + 1 < size) {
		char key[64];
		const struct key_binding *b = &server->settings.keys[path[n]];
		settings_key_str(b->mods, b->sym, key, sizeof(key));
		len += snprintf(buf + len, size - len, "%s%s", len ? " " : "", key);
		if (len >= size) {
			break;
		}
	}
}

/* The keys typed so far, at the top left of the first screen, as in
 * Openbox. */
static void show_chain_popup(struct visiwm_server *server) {
	char text[256];
	chain_text(server, text, sizeof(text));
	struct wlr_box area = {0};
	if (!wl_list_empty(&server->outputs)) {
		struct visiwm_output *output =
			wl_container_of(server->outputs.prev, output, link);
		wlr_output_layout_get_box(server->output_layout,
			output->wlr_output, &area);
	}
	popup_show(server->chain_popup, server->theme, text, frame_scale(server),
		area.x + 10, area.y + 10);
	server->chain_popup_shown = true;
}

int chain_popup_timeout(void *data) {
	struct visiwm_server *server = data;
	if (server->chain >= 0) {
		show_chain_popup(server);
	}
	return 0;
}

/* After ChainPopupDelay in a chain, show the keys typed so far. */
static void chain_popup_update(struct visiwm_server *server) {
	if (!server->chain_popup || !server->chain_popup_timer) {
		return;
	}
	int delay = server->settings.chain_popup_delay;
	if (server->chain < 0 || delay < 0) {
		wl_event_source_timer_update(server->chain_popup_timer, 0);
		popup_hide(server->chain_popup);
		server->chain_popup_shown = false;
	} else if (server->chain_popup_shown || delay == 0) {
		show_chain_popup(server);
	} else {
		wl_event_source_timer_update(server->chain_popup_timer, delay);
	}
}

static void set_chain(struct visiwm_server *server, int chain) {
	server->chain = chain;
	if (server->chain_timer) {
		wl_event_source_timer_update(server->chain_timer,
			chain >= 0 && !server->settings.keys[chain].chroot ?
			server->settings.chain_timeout : 0);
	}
	chain_popup_update(server);
}

/* Leave the chain being typed: up to the nearest chroot if break_chroots
 * is 0, past that many chroots if more, or all the way if -1. Adapted from
 * keyboard_reset_chains() in Openbox's keyboard.c,
 * Copyright (c) 2003-2007 Dana Jansens, GPL-2.0-or-later. */
void reset_chains(struct visiwm_server *server, int break_chroots) {
	int p = server->chain;
	for (; p >= 0; p = server->settings.keys[p].parent) {
		if (server->settings.keys[p].chroot) {
			if (break_chroots == 0) {
				break;
			}
			if (break_chroots > 0) {
				break_chroots--;
			}
		}
	}
	set_chain(server, p);
}

int chain_timeout(void *data) {
	reset_chains(data, 0);
	return 0;
}

/* Whether the focused app holds every key, through
 * keyboard-shortcuts-inhibit. Focusing another window gives them back. */
static bool shortcuts_inhibited(struct visiwm_server *server) {
	struct wlr_surface *focused = server->seat->keyboard_state.focused_surface;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *inhibitor;
	wl_list_for_each(inhibitor, &server->inhibit_mgr->inhibitors, link) {
		if (inhibitor->active && inhibitor->seat == server->seat &&
				inhibitor->surface == focused) {
			return true;
		}
	}
	return false;
}

void handle_new_inhibitor(struct wl_listener *listener, void *data) {
	wlr_keyboard_shortcuts_inhibitor_v1_activate(data);
}

/* Ctrl+Alt+F1 to F12: switch to that virtual terminal. Without a session,
 * nested or headless, there is none to switch and the key is like any other. */
static bool switch_vt(struct visiwm_keyboard *keyboard, uint32_t keycode) {
	struct wlr_session *session = keyboard->server->session;
	if (!session) {
		return false;
	}
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state,
		keycode, &syms);
	for (int i = 0; i < nsyms; i++) {
		if (syms[i] >= XKB_KEY_XF86Switch_VT_1 &&
				syms[i] <= XKB_KEY_XF86Switch_VT_12) {
			unsigned vt = syms[i] - XKB_KEY_XF86Switch_VT_1 + 1;
			if (!wlr_session_change_vt(session, vt)) {
				wlr_log(WLR_ERROR, "Can't switch to VT %u", vt);
			}
			return true;
		}
	}
	return false;
}

/* Enter the chain k, or run key k's actions. */
static void use_key(struct visiwm_server *server, int k) {
	const struct settings *s = &server->settings;
	if (s->keys[k].chain) {
		set_chain(server, k);
		return;
	}
	reset_chains(server, 0);
	run_actions(server, &s->keys[k].actions, cycle_view(server), -1);
}

/* A key was pressed. Returns true if VisiWM used it. */
static bool handle_key_press(struct visiwm_keyboard *keyboard,
		uint32_t keycode) {
	struct visiwm_server *server = keyboard->server;
	const struct settings *s = &server->settings;
	/* First, so that no grab, chain or app can lock you in. */
	if (switch_vt(keyboard, keycode)) {
		return true;
	}
	if (server->menu) {
		/* Modifiers still reach the app, so it never thinks one held. */
		if (is_modifier_key(keyboard, keycode)) {
			/* A tap of a bound modifier closes the menu, as it would
			 * open one. */
			int k = find_key(keyboard, keycode, server->chain);
			if (k >= 0) {
				server->tap_keycode = keycode;
				server->tap_key = k;
			}
			return false;
		}
		return menu_key(server, xkb_state_key_get_one_sym(
			keyboard->wlr_keyboard->xkb_state, keycode),
			wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) &
			WLR_MODIFIER_CTRL);
	}
	if (server->dialog) {
		if (is_modifier_key(keyboard, keycode)) {
			int k = find_key(keyboard, keycode, server->chain);
			if (k >= 0) {
				server->tap_keycode = keycode;
				server->tap_key = k;
			}
			return false;
		}
		xkb_keysym_t sym = xkb_state_key_get_one_sym(
			keyboard->wlr_keyboard->xkb_state, keycode);
		bool combo = dialog_wants_combo(server);
		if (combo) {
			/* As Keys names it: Shift+1, not exclam. */
			const xkb_keysym_t *syms;
			if (xkb_keymap_key_get_syms_by_level(
					keyboard->wlr_keyboard->keymap, keycode,
					xkb_state_key_get_layout(
						keyboard->wlr_keyboard->xkb_state, keycode), 0,
					&syms) > 0) {
				sym = syms[0];
			}
		}
		dialog_key(server, sym,
			wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
		if (server->dialog && !combo && sym != XKB_KEY_Return &&
				sym != XKB_KEY_KP_Enter && sym != XKB_KEY_Escape) {
			start_repeat(keyboard, keycode); /* held, it types on */
		}
		return true;
	}
	if (server->overview) {
		int k = find_key(keyboard, keycode, server->chain);
		if (is_modifier_key(keyboard, keycode)) {
			if (k >= 0) {
				server->tap_keycode = keycode;
				server->tap_key = k;
			}
			return false;
		}
		/* The key that opened it closes it again. */
		const struct action_list *does = k >= 0 ?
			&server->settings.keys[k].actions : NULL;
		if (does && !server->settings.keys[k].chain && does->len == 1 &&
				does->v[0].type == ACTION_TOGGLEOVERVIEW) {
			overview_close(server);
			return true;
		}
		xkb_keysym_t sym = xkb_state_key_get_one_sym(
			keyboard->wlr_keyboard->xkb_state, keycode);
		overview_key(server, sym,
			wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
		if (server->overview && sym != XKB_KEY_Delete &&
				sym != XKB_KEY_KP_Delete && sym != XKB_KEY_Escape) {
			start_repeat(keyboard, keycode);
		}
		return true;
	}
	if (screenshot_picking(server)) {
		return !is_modifier_key(keyboard, keycode) &&
			screenshot_key(server, xkb_state_key_get_one_sym(
				keyboard->wlr_keyboard->xkb_state, keycode));
	}
	if (server->cycle.active && cycle_key(server, xkb_state_key_get_one_sym(
			keyboard->wlr_keyboard->xkb_state, keycode))) {
		return true;
	}
	if (grab_key(keyboard, keycode)) {
		return true;
	}
	if (server->chain < 0 && !server->cycle.active && shortcuts_inhibited(server)) {
		return false;
	}
	if (server->chain >= 0) {
		/* The quit key leaves every chain. */
		uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) &
			SETTINGS_MOD_MASK;
		const xkb_keysym_t *syms;
		int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state,
			keycode, &syms);
		for (int i = 0; i < nsyms; i++) {
			if (mods == s->chain_quit_mods &&
					xkb_keysym_to_lower(syms[i]) == s->chain_quit_sym) {
				reset_chains(server, -1);
				return true;
			}
		}
	}
	int k = find_key(keyboard, keycode, server->chain);
	if (k >= 0 && is_modifier_key(keyboard, keycode)) {
		/* A modifier bound alone runs when it is let go, and only if no
		 * other key or button came first; the app sees it as usual. */
		server->tap_keycode = keycode;
		server->tap_key = k;
		return false;
	}
	if (k < 0) {
		if (server->chain < 0 || is_modifier_key(keyboard, keycode)) {
			return false;
		}
		/* Another key leaves a chain, but not a chroot. Either way the
		 * app doesn't get it. */
		if (!s->keys[server->chain].chroot) {
			reset_chains(server, 0);
		}
		return true;
	}
	use_key(server, k);
	return true;
}

/* Nested in an X server, a key let go while another of its windows has the
 * keyboard is never reported, so an Alt+Tab away would leave Alt held here,
 * and a drag of a titlebar would be an Alt+drag. The server knows. */
void host_keys_init(struct visiwm_server *server) {
	/* Now, because $DISPLAY is VisiWM's own XWayland later on. */
	if (server->session || !getenv("DISPLAY")) {
		return;
	}
	server->host_x = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(server->host_x)) {
		host_keys_finish(server);
	}
}

void host_keys_finish(struct visiwm_server *server) {
	if (server->host_x) {
		xcb_disconnect(server->host_x);
		server->host_x = NULL;
	}
}

/* Let go of the keys that the X server says nobody holds. */
void host_keys_check(struct visiwm_server *server) {
	struct wlr_keyboard *k = wlr_seat_get_keyboard(server->seat);
	if (!server->host_x || !k || k->num_keycodes == 0 ||
			!wlr_input_device_is_x11(&k->base)) {
		return;
	}
	xcb_query_keymap_reply_t *held = xcb_query_keymap_reply(server->host_x,
		xcb_query_keymap(server->host_x), NULL);
	if (!held) {
		return;
	}
	uint32_t keys[WLR_KEYBOARD_KEYS_CAP];
	size_t n = k->num_keycodes;
	memcpy(keys, k->keycodes, n * sizeof(keys[0]));
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	for (size_t i = 0; i < n; i++) {
		uint32_t code = keys[i] + 8;
		if (code < 256 && !(held->keys[code / 8] & 1 << code % 8)) {
			struct wlr_keyboard_key_event up = {
				.time_msec = now.tv_sec * 1000 + now.tv_nsec / 1000000,
				.keycode = keys[i],
				.update_state = true,
				.state = WL_KEYBOARD_KEY_STATE_RELEASED,
			};
			wlr_keyboard_notify_key(k, &up);
		}
	}
	free(held);
}

/* A bound modifier was let go with nothing pressed while it was held. */
static void handle_tap(struct visiwm_server *server) {
	int k = server->tap_key;
	server->tap_keycode = 0;
	if (server->menu) {
		menu_close(server);
		return;
	}
	if (server->dialog) {
		dialog_close(server);
		return;
	}
	if (server->overview) {
		overview_close(server);
		return;
	}
	if (server->cursor_mode != TINYWL_CURSOR_PASSTHROUGH ||
			(server->chain < 0 && shortcuts_inhibited(server))) {
		return;
	}
	use_key(server, k);
}

static void keyboard_handle_key(
		struct wl_listener *listener, void *data) {
	/* This event is raised when a key is pressed or released. */
	struct visiwm_keyboard *keyboard =
		wl_container_of(listener, keyboard, key);
	struct visiwm_server *server = keyboard->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	/* Translate libinput keycode -> xkbcommon */
	uint32_t keycode = event->keycode + 8;
	idle_activity(server);
	if (session_locked(server)) {
		/* No binding runs; only the lock surfaces can have the keyboard. */
		server->nused_keys = 0;
		server->tap_keycode = 0;
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
				switch_vt(keyboard, keycode)) {
			return;
		}
		wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, event->time_msec,
			event->keycode, event->state);
		return;
	}
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		server->tap_keycode = 0; /* any key spoils a tap */
		if (handle_key_press(keyboard, keycode)) {
			if (server->nused_keys < sizeof(server->used_keys) /
					sizeof(server->used_keys[0])) {
				server->used_keys[server->nused_keys++] = keycode;
			}
			return;
		}
	} else {
		if (keycode == server->tap_keycode) {
			handle_tap(server);
		}
		if (keycode == server->repeat_keycode) {
			stop_repeat(server);
		}
		for (size_t i = 0; i < server->nused_keys; i++) {
			if (server->used_keys[i] == keycode) {
				server->used_keys[i] =
					server->used_keys[--server->nused_keys];
				return;
			}
		}
	}

	/* Otherwise, we pass it along to the client. */
	wlr_seat_set_keyboard(seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_key(seat, event->time_msec,
		event->keycode, event->state);
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	/* This event is raised by the keyboard base wlr_input_device to signal
	 * the destruction of the wlr_keyboard. It will no longer receive events
	 * and should be destroyed.
	 */
	struct visiwm_keyboard *keyboard =
		wl_container_of(listener, keyboard, destroy);
	if (keyboard->server->repeat_keyboard == keyboard) {
		stop_repeat(keyboard->server);
	}
	cycle_end(keyboard->server);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

/* Give a keyboard the layout and repeat from the settings. */
void configure_keyboard(struct visiwm_server *server,
		struct wlr_keyboard *keyboard) {
	const struct settings *s = &server->settings;
	/* Left alone if it is the same, as a new keymap goes back to the first
	 * of several layouts. */
	if (!keyboard->keymap ||
			!wlr_keyboard_keymaps_match(keyboard->keymap, s->keymap)) {
		uint32_t locked = keyboard->modifiers.locked;
		wlr_keyboard_set_keymap(keyboard, s->keymap);
		/* Caps Lock and Num Lock stay as they were. */
		wlr_keyboard_notify_modifiers(keyboard,
			keyboard->modifiers.depressed, 0, locked, 0);
	}
	wlr_keyboard_set_repeat_info(keyboard, s->repeat_rate, s->repeat_delay);
}

static void server_new_keyboard(struct visiwm_server *server,
		struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);

	struct visiwm_keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->server = server;
	keyboard->wlr_keyboard = wlr_keyboard;

	configure_keyboard(server, wlr_keyboard);

	/* Here we set up listeners for keyboard events. */
	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(server->seat, keyboard->wlr_keyboard);

	/* And add the keyboard to our list of keyboards */
	wl_list_insert(&server->keyboards, &keyboard->link);
}

static void server_new_pointer(struct visiwm_server *server,
		struct wlr_input_device *device) {
	/* We don't do anything special with pointers. All of our pointer handling
	 * is proxied through wlr_cursor. On another compositor, you might take this
	 * opportunity to do libinput configuration on the device to set
	 * acceleration, etc. */
	wlr_cursor_attach_input_device(server->cursor, device);
}

void server_new_input(struct wl_listener *listener, void *data) {
	/* This event is raised by the backend when a new input device becomes
	 * available. */
	struct visiwm_server *server =
		wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(server, device);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		server_new_pointer(server, device);
		break;
	default:
		break;
	}
	/* We need to let the wlr_seat know what our capabilities are, which is
	 * communiciated to the client. In TinyWL we always have a cursor, even if
	 * there are no pointer devices, so we always include that capability. */
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}
