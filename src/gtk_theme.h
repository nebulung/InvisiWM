// SPDX-License-Identifier: GPL-2.0-or-later
/* The GTK theme a VisiWM theme brings along, handed to GTK apps through
 * GNOME's settings by a helper script, visiwm-gtk-theme. */
#ifndef VISIWM_GTK_THEME_H
#define VISIWM_GTK_THEME_H

struct theme;

/* Have GTK apps use theme's GTK theme, or the user's own if it has none (or
 * theme is NULL). Runs in the background, and only if it differs from what
 * was last asked for. */
void gtk_theme_apply(const struct theme *theme);

/* Give the user's own GTK theme back, as VisiWM exits. Waits for it, but
 * not for long. */
void gtk_theme_restore(void);

#endif
