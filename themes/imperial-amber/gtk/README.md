# Imperial Amber for GTK apps

`Imperial-Amber` is a GTK 3 and GTK 4 theme in the same colours. InvisiWM
switches GTK apps to it when Imperial Amber is chosen, and gives your own GTK
theme back afterwards (`GtkThemes = "no"` in invisiwm.conf stops that).

To use it in another desktop, installing InvisiWM puts it in `share/themes`.
Without installing, from this folder:

    mkdir -p ~/.local/share/themes
    cp -r Imperial-Amber ~/.local/share/themes/

Then choose it, and restart the apps:

    gsettings set org.gnome.desktop.interface gtk-theme Imperial-Amber
    gsettings set org.gnome.desktop.interface color-scheme prefer-dark

If `gsettings` has no such setting, put this in
`~/.config/gtk-3.0/settings.ini` and `~/.config/gtk-4.0/settings.ini`:

    [Settings]
    gtk-theme-name=Imperial-Amber

New GNOME apps use libadwaita, which ignores GTK themes. For their colours,
copy `Imperial-Amber/gtk-4.0/libadwaita.css` to `~/.config/gtk-4.0/gtk.css`
(look first: you may have a file there already).
