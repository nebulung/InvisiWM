# SPDX-License-Identifier: GPL-2.0-or-later
# Menus pinned with a real pointer: dragged by the title, torn off, used,
# scrolled over, closed. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
CONF=$XDG_CONFIG_HOME/test.conf; echo 'General { Theme = "nostromo" }' >"$CONF"  # the sizes below are its
. "$HERE/nest.sh"
# Lines are 27 high in Nostromo, under 12 of padding and the title: the first
# line's middle is 52 down.
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .2; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
pins() { ctl popups | awk -F'\t' '$1 == "pinned" && $3 == "menu" { printf "%s ", $4 }'; }
open() { ctl popups | grep -c "^menu.*box"; }
# The open menu's box at level $1, or the pinned one called $1, as: x y w h
box() { ctl popups | awk -F'\t' -v l="$1" '$1 == "menu" && $3 == "box" && $2 == l { print $4 }
	$1 == "pinned" && $3 == "menu" && $4 == l { print $5 }' | sed 's/\([0-9]*\)x\([0-9]*\)+\([-0-9]*\)+\([-0-9]*\)/\3 \4 \1 \2/'; }
client one 3; echo map >&3; sleep .4
ptr to 300,200; ctl action "ShowMenu Settings" >/dev/null; sleep .2
read -r x y w h <<<"$(box 1)"
ptr to $((x+20)),$((y+12)) click 1
check "a click on the title doesn't pin" "$(pins)/$(open)" "/1"
ptr down 1 to $((x+320)),$((y+112)) up 1
check "dragged by the title: pinned" "$(pins)/$(open)" "Settings /0"
check "where it was dropped" "$(box Settings)" "$((x+300)) $((y+100)) $w $h"
[ -n "$SHOT" ] && grim "$SHOT-pinned.png"
read -r x y w h <<<"$(box Settings)"
ptr to $((x+30)),$((y+52))
check "the pointer over it opens nothing" "$(open)" 0
ptr click 1
check "a click on a line opens its submenu" "$(open)" 2
[ -n "$SHOT" ] && grim "$SHOT-submenu.png"
read -r sx sy sw sh <<<"$(box 2)"
ptr to $((sx+20)),$((sy+12)) down 1 to $((sx-300)),$((sy+100)) up 1
check "the submenu torn off, its parent kept" "$(ctl popups | grep -c 'pinned.*menu	')" 2
ptr to $((x+30)),$((y+52)) click 1; ptr to 20,500 click 1
check "a click outside closes only the submenu" "$(open)/$(ctl popups | grep -c 'pinned.*menu	')" "0/2"
n=$(grep -c "ptr button" $R/one.out)
read -r ow oh ox oy <<<"$(ctl windows | grep one | cut -f3 | sed 's/[^0-9-]\+/ /g')"
ptr to $((x+20)),$((y+12)) down 1 to $((ox+40)),$((oy+30)) up 1 click 3
check "over a window, which sees none of its clicks" "$(($(grep -c "ptr button" $R/one.out)-n))" 0
check "a right click on the title closed it" "$(ctl popups | grep -c 'pinned.*menu	')" 1
ptr to $((ox+41)),$((oy+31)) click 1
check "and the window has the pointer again" "$(($(grep -c "ptr button" $R/one.out)-n))" 2
echo quit >&3; sleep .3; finish; exit $bad
