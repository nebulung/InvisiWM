# SPDX-License-Identifier: GPL-2.0-or-later
# The wallpaper browser with a real mouse and keyboard: folders, places, the
# scrollbar, typed names and paths, and picking. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export HOME=$(mktemp -d); trap 'rm -r "$HOME"' EXIT  # not the user's settings
export XDG_CONFIG_HOME=$HOME/.config; P=$HOME/pics
mkdir -p "$XDG_CONFIG_HOME/visiwm" "$P/deep/er" "$P/Bob's \"\$HOME\" {art}" "$P/many"
python3 - "$P" <<'PY'
import cairo, sys, colorsys, shutil
p = sys.argv[1]
def pic(name, w, h, hue):
    s = cairo.ImageSurface(cairo.FORMAT_RGB24, w, h); c = cairo.Context(s)
    g = cairo.LinearGradient(0, 0, w, h)
    g.add_color_stop_rgb(0, *colorsys.hsv_to_rgb(hue, .8, .9))
    g.add_color_stop_rgb(1, *colorsys.hsv_to_rgb(hue + .2, .9, .2))
    c.set_source(g); c.paint(); c.set_source_rgba(1, 1, 1, .7)
    c.arc(w * .7, h * .4, h * .15, 0, 7); c.fill(); s.write_to_png(p + "/" + name)
for i, (n, w, h) in enumerate([("dawn.png", 1920, 1080), ("dusk.png", 1280, 1024), ("tall.png", 600, 1200), ("tiny.png", 20, 20), (".secret.png", 64, 64)]):
    pic(n, w, h, i / 5)
pic("Bob's \"$HOME\" {art}/it's; $5 \\ 100% #1.png", 320, 200, .5)
pic("deep/er/far.png", 320, 200, .1)
for i in range(1, 61):
    pic("many/%d.png" % i, 160, 90, i / 60)
open(p + "/broken.png", "w").write("no picture"); open(p + "/notes.txt", "w").write("x")
PY
mkdir "$XDG_CONFIG_HOME/visiwm/themes"; cp -r "$HERE/../themes/smoke" "$XDG_CONFIG_HOME/visiwm/themes/"
printf 'General { Theme = "%s" }\nWallpaper { Image = "%s" }\n' "${THEME:-smoke}" "$P/dawn.png" >"$XDG_CONFIG_HOME/visiwm/visiwm.conf"
. "$HERE/nest.sh"
bad=0
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
k() { python3 "$HERE/xpointer.py" "$@"; }
d() { ctl popups | awk -F'\t' '$1=="dialog"'; }
folder() { d | awk -F'\t' '$2=="folder" {print $3}'; }
# The tiles on show: * the one picked, / a folder, ! one that failed, = in use.
tiles() { d | awk -F'\t' '$2=="tile" {printf "%s%s%s%s%s%s", (n++?" ":""), ($4=="up"?"..":$5), ($4=="folder"?"/":""), ($3=="*"?"*":""), ($6=="failed"?"!":""), ($8=="current"?"=":"")}'; }
image() { ctl wallpapers | sed -n 's/.*image=//p'; }
settle() { for i in $(seq 60); do ctl popups | grep -qE '	(reading|waiting)' || break; sleep .1; done; }
# The middle of a line that holds $1.
mid() { d | grep -F "$1" | head -1 | sed -E 's/.*	(-?[0-9]+),(-?[0-9]+) ([0-9]+)x([0-9]+).*/\1 \2 \3 \4/' | { read x y w h; echo $((x+w/2)),$((y+h/2)); }; }
click() { k to $(mid "$1") click 1; settle; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
open() { ctl action ShowWallpaperBrowser >/dev/null; settle; }
k to 1090,790 focus top; sleep .5
MON=$(ctl wallpapers | sed -n '2s/ .*//p')
open; shot open
check "opens where the picture is, picked out" "$(folder) $(tiles)" "$P .. Bob's \"\$HOME\" {art}/ deep/ many/ broken.png! dawn.png*= dusk.png tall.png tiny.png"
k to $(mid dusk.png); shot hover
check "under the pointer, its name" "$(d | awk -F'\t' '$2=="note" {print $3}')" "dusk.png"
click broken.png; check "one that can't be read isn't taken" "$(image)" "$P/dawn.png"
click deep; check "a click opens a folder" "$(tiles)" ".. er/"
click "	up	"; check "and up again, picked out" "$(tiles | tr ' ' '\n' | grep '\*')" "deep/*"
click dusk.png; sleep .8
check "a click takes a picture" "$(image) $(d)" "$P/dusk.png "
open; click "Bob's"; click "it's"; sleep .8
check "whatever its name" "$(image)" "$P/Bob's \"\$HOME\" {art}/it's; \$5 \\ 100% #1.png"
ctl reload >/dev/null; sleep .5; check "kept over a reload" "$(image)" "$P/Bob's \"\$HOME\" {art}/it's; \$5 \\ 100% #1.png"
# The many: wheel, thumb, track.
open; click "	up	"; click many; shot many
first() { d | awk -F'\t' '$2=="tile" {print $5; exit}'; }
scroll() { d | awk -F'\t' '$2=="scroll" {print $3}'; }
k to $(mid 5.png) click 5 click 5; settle; check "the wheel" "$(scroll | cut -d' ' -f1)" 2; shot scrolled
at=$(mid "	scroll	"); k to $at down 1 to ${at%,*},790 up 1; settle
check "the thumb, dragged to the end" "$(scroll | awk '{print $1==$3}')$(tiles | grep -o '60.png')" "160.png"
k to 550,300; check "let go, it stays" "$(scroll | awk '{print $1==$3}')" 1
click slideshow; sleep .8; check "a slideshow of the folder" "$(ctl wallpapers | grep -c "slideshow=$P/many")" 1
# Keys.
open; k key Home key Return; settle; k key d key u; check "typed: part of a name" "$(tiles)" "dusk.png*"
k key Return; sleep .8; check "Return takes it" "$(image)" "$P/dusk.png"
open; ctl type "~/pics/de" >/dev/null; settle; check "a path: names that start so" "$(tiles)" "deep/*"
k key Return; settle; ctl type "nothing" >/dev/null; check "opened; no match" "$(folder) $(tiles)" "$P/deep "; shot none
k key Escape; check "Esc closes" "$(d)" ""
open; k key Tab key Down key Up key Return; settle; check "Tab: the places" "$(folder)" "$HOME"
k key Alt_L+Up; settle; check "Alt+Up" "$(folder)" "$(dirname "$HOME")"
k to 5,5 click 1; check "a click outside closes" "$(d)" ""
check "the picture stayed" "$(image)" "$P/dusk.png"
# Closed, or VisiWM ended, while it reads.
for i in 1 2 3 4 5; do ctl action ShowWallpaperBrowser >/dev/null; ctl menukey Escape >/dev/null; done
ctl action ShowWallpaperBrowser >/dev/null; ctl type "$P/many/" >/dev/null
finish >$R/end; cat $R/end; grep -q "compositor exit 0" $R/end && ! grep -qE "ERROR: Addr|runtime error" $R/end || bad=1
exit $bad
