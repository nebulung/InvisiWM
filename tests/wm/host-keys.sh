# SPDX-License-Identifier: GPL-2.0-or-later
# A key pressed in VisiWM's window and let go in another, as in an Alt+Tab
# away, isn't held any more: a titlebar still drags. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0"); . "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .2; }
place() { ctl windows | grep -oE '[0-9]+x[0-9]+[+][0-9]+[+][0-9]+'; }
drag() { # NAME yes|no: whether the window should move
	local was; was=$(place); read -r w h x y <<<"$(echo "$was" | tr 'x+' '  ')"
	ptr to $((x+w/2)),$((y-10)) down 1 to $((x+w/2+40)),$((y+20)) up 1
	local moved=yes; [ "$was" = "$(place)" ] && moved=no
	if [ $moved = "$2" ]; then echo "ok    $1"; else echo "FAIL  $1: $was, then $(place)"; bad=1; fi
}
client one 3; echo map >&3; sleep .5
drag "a plain drag" yes
for key in Alt_L Control_L Shift_L Super_L; do
	ptr focus top keydown $key focus away keyup $key focus top
	drag "after $key was let go elsewhere" yes
done
ptr focus top keydown Control_L; drag "Ctrl really held: no plain drag" no; ptr keyup Control_L
ptr focus top keydown Control_L+Alt_L; drag "Ctrl+Alt really held, which is Mod when nested: its own drag" yes; ptr keyup Control_L+Alt_L
finish; exit $bad
