// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's own status icons: the volume, the network, the battery and
 * the bell of the notifications. No other program draws them, so they show without any tray app.
 *
 *   Volume   from pactl, which talks to PulseAudio or PipeWire; "pactl
 *            subscribe" says when it changes
 *   Network  from NetworkManager on the system bus, which says when it
 *            changes; without it, from /sys/class/net
 *   Battery  from /sys/class/power_supply, read every few seconds
 *   Notices  the bell: the bar says itself (notify.h)
 *
 * Each runs in GLib's default main context, as the tray does, and is left
 * out of the bar while it can't be read (no battery, no pactl). */
#ifndef VISIWM_STATUS_H
#define VISIWM_STATUS_H

#include <stdbool.h>
#include <stddef.h>

enum status_kind {
	STATUS_VOLUME, STATUS_NETWORK, STATUS_BATTERY, STATUS_NOTICES,
	STATUS_KINDS,
};

#define STATUS_NAMES 4

void status_start(void (*changed)(void));

bool status_present(enum status_kind kind);
/* Icon names to look for, best first, as the freedesktop icon names go. */
const char *const *status_icons(enum status_kind kind);
/* The volume or the battery's charge, in percent; -1 for the others or
 * when it isn't known. */
int status_percent(enum status_kind kind);
/* A few words saying what it is, such as "Volume 40%" or "Wired". */
const char *status_text(enum status_kind kind);

void status_volume_step(int delta);  /* in percent, kept to 0..100 */
/* Louder than it was also unmutes. As often as one likes: pactl is run once
 * at a time, with the latest. */
void status_volume_set(int percent);
void status_volume_mute(void);       /* or unmute */
bool status_volume_muted(void);

/* Where sound can come out. */
#define STATUS_SINKS 12
struct status_sink {
	char name[256];          /* pactl's */
	char label[128];         /* for people */
	bool current;
};
/* Keep the list fresh from now on, or stop; changed is called with news. */
void status_sinks_watch(bool on);
int status_sinks(const struct status_sink **sinks);
void status_sink_use(const char *name);

/* The bell: whether it is there, how many notifications are new, and whether
 * they are kept from popping up. */
void status_bell_set(bool present, int unseen, bool quiet);
int status_bell_unseen(void);
bool status_bell_quiet(void);

/* Minutes until the battery is empty, or while it charges until it is full;
 * -1 if that isn't known. */
int status_battery_minutes(void);
bool status_battery_charging(void);

/* For a helper that prints a menu and ends: read kind now, and wait for it.
 * Not the network, which is network.h's. */
void status_read_now(enum status_kind kind);

/* What the readings turn into, for tests. names: STATUS_NAMES of size
 * each; the unused ones are "". */
#define STATUS_NAME_SIZE 64
int status_parse_volume(const char *pactl_output);  /* -1 if none */
/* "pactl list sinks" in English; returns how many. current: the default. */
int status_parse_sinks(const char *pactl_output, const char *current,
	struct status_sink *sinks, int max);
void status_volume_names(int percent, bool muted,
	char names[STATUS_NAMES][STATUS_NAME_SIZE]);
/* charging: plugged in and filling; full: plugged in and done. */
void status_battery_names(int percent, bool charging, bool full,
	char names[STATUS_NAMES][STATUS_NAME_SIZE]);
/* type: NetworkManager's PrimaryConnectionType, or "" for none; state: its
 * State; strength: a wireless network's, 0..100, or -1. */
void status_network_names(const char *type, unsigned state, int strength,
	char names[STATUS_NAMES][STATUS_NAME_SIZE]);

#endif
