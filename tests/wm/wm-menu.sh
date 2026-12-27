# SPDX-License-Identifier: GPL-2.0-or-later
# Milestone 7: TrinityWM's own menus, driven by the pointer and keys.
B=$1 N=$2; . "$(dirname "$0")/nest.sh"
m() { ctl popups | grep '^menu' | cut -f2- | tr '\t' ' ' | paste -sd'|' -; }
st() { ctl windows | tail -n +2 | awk -F'\t' '{printf "%s%s[%s] ", $5, ($2=="focused"?"*":""), $4}'; echo; }
xdotool mousemove 500 400; sleep .3; xdotool mousemove 900 600; sleep .3
client one 3; echo map >&3; sleep .4
xdotool mousemove 1010 690; sleep .3; xdotool click 3; sleep .3; echo "right click near the corner: $(m)"; import -window root $R/root.png
xdotool mousemove 960 686; sleep .3; echo "hover: $(m)"
xdotool mousemove 20 20 click 1; sleep .3; echo "click outside (want none, one unchanged): $(m) / $(st)"
xdotool mousemove 600 500 mousedown 3; sleep .2; xdotool mousemove 640 535; sleep .2; echo "held, dragged: $(m)"; xdotool mouseup 3; sleep .3; echo "let go on a line (want it run, menu gone): $(m)"
ctl windows | sed -n 2p | cut -f3; x=$(ctl windows | sed -n 2p | cut -f3 | sed 's/.*+\([0-9]*\)+\([0-9]*\)/\1/'); y=$(ctl windows | sed -n 2p | cut -f3 | sed 's/.*+\([0-9]*\)+\([0-9]*\)/\2/')
xdotool mousemove $((x + 60)) $((y - 12)) click 3; sleep .3; echo "titlebar right click: $(m)"; import -window root $R/window.png
xdotool key Down Down; sleep .2; echo "Down Down: $(m)"; xdotool key Escape; sleep .2; echo "Esc: $(m)"
ctl action "ShowMenu Root" >/dev/null; sleep .2; xdotool key Down Right; sleep .3; echo "Down Right: $(m)"; import -window root $R/sub.png
xdotool key Escape Escape; sleep .2; echo "Esc Esc: $(m)"
finish
