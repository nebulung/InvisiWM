// SPDX-License-Identifier: GPL-2.0-or-later
/* The theme's colours and padding for terminals, and the font from the
 * settings, handed to foot in a file it includes. */
#ifndef VISIWM_TERMINAL_H
#define VISIWM_TERMINAL_H

struct theme;

/* Have terminals opened from now on use theme's look, or their own if
 * theme is NULL, and this font (as foot.ini has it), or their own if font is
 * NULL. The first call also sets XDG_CONFIG_DIRS, so make it before
 * starting any program. */
void terminal_apply(const struct theme *theme, const char *font);

#endif
