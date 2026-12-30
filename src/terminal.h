// SPDX-License-Identifier: GPL-2.0-or-later
/* The theme's colours and padding for terminals, handed to foot in a file it
 * includes. */
#ifndef INVISIWM_TERMINAL_H
#define INVISIWM_TERMINAL_H

struct theme;

/* Have terminals opened from now on use theme's look, or their own if
 * theme is NULL. The first call also sets XDG_CONFIG_DIRS, so make it before
 * starting any program. */
void terminal_apply(const struct theme *theme);

#endif
