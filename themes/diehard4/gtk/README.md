# DieHard4 for GTK apps

`DieHard4` is the GTK 2, 3 and 4 part of Nebulung's DieHard4 for Cinnamon,
unchanged but for `index.theme`. Copyright 2026 Nebulung, GPL-3.0; see
`DieHard4/COPYING`. The Cinnamon and Metacity parts are left out: InvisiWM
draws those from `theme.conf`.

InvisiWM switches GTK apps to it when DieHard4 is chosen, and gives your own
GTK theme back afterwards (`GtkThemes = "no"` in invisiwm.conf stops that).
A DieHard4 already in `~/.local/share/themes` is used as it is.

New GNOME apps use libadwaita, which ignores GTK themes. For their colours,
copy `DieHard4/gtk-4.0/gtk.css` to `~/.config/gtk-4.0/gtk.css` (look first:
you may have a file there already).
