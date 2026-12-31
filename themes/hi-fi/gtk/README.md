# Hi-Fi for GTK apps

`Hi-Fi` is a GTK 3 and GTK 4 theme in the same colours. VisiWM
switches GTK apps to it when Hi-Fi is chosen, and gives your own GTK
theme back afterwards (`GtkThemes = "no"` in visiwm.conf stops that).

To use it in another desktop, installing VisiWM puts it in `share/themes`.
Without installing, from this folder:

    mkdir -p ~/.local/share/themes
    cp -r Hi-Fi ~/.local/share/themes/

Then choose it, and restart the apps:

    gsettings set org.gnome.desktop.interface gtk-theme Hi-Fi
    gsettings set org.gnome.desktop.interface color-scheme prefer-dark

If `gsettings` has no such setting, put this in
`~/.config/gtk-3.0/settings.ini` and `~/.config/gtk-4.0/settings.ini`:

    [Settings]
    gtk-theme-name=Hi-Fi

New GNOME apps use libadwaita, which ignores GTK themes. For their colours,
copy `Hi-Fi/gtk-4.0/libadwaita.css` to `~/.config/gtk-4.0/gtk.css`
(look first: you may have a file there already).
