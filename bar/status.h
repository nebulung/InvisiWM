// SPDX-License-Identifier: GPL-2.0-or-later
/* The systembar's own status icons: the volume, the network and the
 * battery. No other program draws them, so they show without any tray app.
 *
 *   Volume   from pactl, which talks to PulseAudio or PipeWire; "pactl
 *            subscribe" says when it changes
 *   Network  from NetworkManager on the system bus, which says when it
 *            changes; without it, from /sys/class/net
 *   Battery  from /sys/class/power_supply, read every few seconds
 *
 * Each runs in GLib's default main context, as the tray does, and is left
 * out of the bar while it can't be read (no battery, no pactl). */
#ifndef INVISIWM_STATUS_H
#define INVISIWM_STATUS_H

#include <stdbool.h>
#include <stddef.h>

enum status_kind { STATUS_VOLUME, STATUS_NETWORK, STATUS_BATTERY, STATUS_KINDS };

#define STATUS_NAMES 4

void status_start(void (*changed)(void));

bool status_present(enum status_kind kind);
/* Icon names to look for, best first, as the freedesktop icon names go. */
const char *const *status_icons(enum status_kind kind);
/* The volume or the battery's charge, in percent; -1 for the network or
 * when it isn't known. */
int status_percent(enum status_kind kind);
/* A few words saying what it is, such as "Volume 40%" or "Wired". */
const char *status_text(enum status_kind kind);

void status_volume_step(int delta);  /* in percent, kept to 0..100 */
void status_volume_mute(void);       /* or unmute */

/* What the readings turn into, for tests. names: STATUS_NAMES of size
 * each; the unused ones are "". */
#define STATUS_NAME_SIZE 64
int status_parse_volume(const char *pactl_output);  /* -1 if none */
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
