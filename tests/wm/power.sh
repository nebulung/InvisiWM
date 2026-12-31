# SPDX-License-Identifier: GPL-2.0-or-later
# The start menu's Power button, with a real pointer: it opens the Power menu
# clear of the pointer, so that a double click chooses nothing. The menu here
# only touches files. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
mkdir -p "$XDG_CONFIG_HOME/visiwm"
{
	echo 'Power { Title = "Power"'
	for i in 1 2 3 4 5; do echo "Entry = \"Line $i\" Actions = \"Exec touch $XDG_CONFIG_HOME/ran-$i\""; done
	echo '}'
} >"$XDG_CONFIG_HOME/visiwm/menu.conf"
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .3; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
ran() { sleep .3; (cd "$XDG_CONFIG_HOME" && ls | sed -n 's/^ran-//p' | tr -d '\n'; rm -f ran-*); }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
title() { ctl popups | awk -F'\t' '$1 == "menu" && $3 == "title" { print $4 }'; }
startmenu() { ctl layers | awk -F'\t' '$1 == "visiwm-start-menu" { print $3 }' | tr 'x+' '  '; }
menubox() { ctl popups | awk -F'\t' '$1 == "menu" && $3 == "box" { print $4 }' | tr 'x+' '  '; }
$B/visiwm-bar >$R/bar 2>&1 & sleep 1
open() { ptr to 500,100; ctl action ShowStartMenu >/dev/null; sleep .5; read -r w h x y <<<"$(startmenu)"; px=$((x+285)) py=$((y+h-26)); }
open; shot start
ptr to $px,$py click 1; shot menu
check "Power opens its menu" "$(title)" Power
check "and closes the start menu" "$(startmenu)" ""
read -r w h x y <<<"$(menubox)"
check "which is clear of the pointer" "$([ $px -lt $x ] || [ $px -ge $((x+w)) ] || [ $py -lt $y ] || [ $py -ge $((y+h)) ] && echo yes)" yes
check "and on the screen" "$([ $x -ge 0 ] && [ $y -ge 0 ] && echo yes)" yes
ptr to $((x+w/2)),$((y+h-22)) click 1
check "a click on its last line runs that" "$(ran)" 5
open; ptr to $px,$py click 1 click 1
check "a double click on Power chooses nothing" "$(ran)/$(title)" "/"
finish
exit $bad
