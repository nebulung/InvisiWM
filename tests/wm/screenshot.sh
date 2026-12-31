# SPDX-License-Identifier: GPL-2.0-or-later
# Screenshots with a real pointer and keyboard: picking an area or a window,
# cancelling, the Print keys, and pasting. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export HOME=$(mktemp -d); trap 'rm -r "$HOME"' EXIT; export XDG_CONFIG_HOME=$HOME/config  # not the user's settings
unset DBUS_SESSION_BUS_ADDRESS
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .3; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
says() { ctl popups | awk -F'\t' '$1 == "screenshot" { print $3 }'; }
# The sizes of the pictures saved since the last time.
new() {
	# What was taken has been logged as saved; or nothing comes in a second.
	for i in $(seq 40); do n=$(grep -c 'Screenshot saved' $R/log); [ $n -gt $(cat $R/seen 2>/dev/null || echo 0) ] && break; [ "$1" = none ] && [ $i -gt 10 ] && break; sleep .1; done
	echo $n >$R/seen
	for f in "$HOME/Pictures/Screenshots/"*.png; do [ -f "$f" ] && file "$f" | sed 's/.*data, \([0-9]*\) x \([0-9]*\),.*/\1x\2/'; done | paste -sd' '; rm -rf "$HOME/Pictures"; }
screen=$(python3 -c "from Xlib import display; g=display.Display().screen().root.query_tree().children[-1].get_geometry(); print('%dx%d' % (g.width, g.height))")
client one 7; echo map >&7; sleep .5
ptr focus top to 900,700
ptr key Shift_L+Print; shot hint
check "Shift+Print asks for an area" "$(says | cut -c1-9)" "Drag over"
ptr to 100,100 down 1 to 400,300; shot drag
check "a drag shows its size" "$(says)" "300 × 200"
ptr up 1
check "and takes that" "$(new)/$(says)" "300x200/"
echo pasteimage >&7; sleep .5
check "an app can paste it" "$(grep -c '^image png [0-9]\{3,\}' $R/one.out)" 1
echo pasteimage >&7; echo pasteimage >&7; sleep .5
check "and again, the same" "$(grep '^image png' $R/one.out | sort | uniq | wc -l)" 1
ptr key Shift_L+Print to 90,90 down 1 key Escape up 1
check "Esc cancels a drag" "$(new none)/$(says)" "/"
ptr key Shift_L+Print click 3
check "and so does a right click" "$(new none)/$(says)/$(ctl popups | grep -c '^menu')" "//0"
read -r w h x y <<<"$(ctl windows | sed -n 2p | cut -f3 | tr 'x+' '  ')"
ptr to $((x+20)),$((y+20)); before=$(grep -c 'ptr button' $R/one.out)
ptr key Shift_L+Print; shot window; ptr click 1; got=$(new)
check "a click takes the window, frame and all" "$([ ${got%x*} -ge $w ] && [ ${got#*x} -gt $h ] && echo yes)" yes
check "which never sees the click" "$(grep -c 'ptr button' $R/one.out)" $before
ptr click 1
check "but does the next one" "$(grep -c 'ptr button' $R/one.out)" $((before+2))
ptr key Alt_L+Print
check "Alt+Print takes the same window" "$(new)" "$got"
ptr key Print
check "Print takes the monitor" "$(new)" "$screen"
exec 7>&-
finish
exit $bad
