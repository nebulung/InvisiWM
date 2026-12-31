# SPDX-License-Identifier: GPL-2.0-or-later
# The systembar's shortcuts, with a real pointer and keys. Exits 1 if a check
# fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
export XDG_DATA_HOME=$XDG_CONFIG_HOME/data XDG_DATA_DIRS=$XDG_CONFIG_HOME/none
mkdir -p "$XDG_DATA_HOME/applications" "$XDG_CONFIG_HOME/visiwm"
app() { printf '[Desktop Entry]\nType=Application\nName=%s\nExec=touch %s\n' "$2" "$XDG_CONFIG_HOME/ran-$3" >"$XDG_DATA_HOME/applications/$1.desktop"; }
app alpha Alpha a; app 'be ta;$(x)' Beta b; app gamma Gamma g
CONF=$XDG_CONFIG_HOME/test.conf; echo 'General { Theme = "nostromo" }' >"$CONF"  # the sizes below are its
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .3; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
pins() { tr '\n' '|' <"$XDG_CONFIG_HOME/visiwm/bar-shortcuts"; }
ran() { sleep .3; (cd "$XDG_CONFIG_HOME" && ls | sed -n 's/^ran-//p' | tr -d '\n'; rm -f ran-*); }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
echo 'Bar { Items = "Start Tasks Clock" }' >"$XDG_CONFIG_HOME/visiwm/bar.conf"
$B/visiwm-bar >$R/bar 2>&1 & sleep 1
box() { ctl layers | awk -F'\t' -v n="$1" '$1 == n { print $3 }' | tr 'x+' '  '; }
read -r w h x y <<<"$(box visiwm-bar)"
# Pinned with the keys: the Menu key asks, Up is its last line.
ctl action ShowStartMenu >/dev/null; sleep .5
ptr key Menu; shot ask; ptr key Up key Return
check "the first app pinned" "$(pins)" "alpha.desktop|"
check "which puts Shortcuts on the bar" "$(grep -c 'Start Shortcuts Tasks' "$XDG_CONFIG_HOME/visiwm/bar-choices.conf")" 1
ptr key Down key Menu key Up key Return key Down key Menu key Up key Return
check "and the others, whatever they are called" "$(pins)" 'alpha.desktop|be ta;$(x).desktop|gamma.desktop|'
ptr key Menu key Escape
check "Esc puts only the question away" "$(ctl layers | grep -c visiwm-start-menu)" 1
ptr key Escape
check "then the start menu" "$(ctl layers | grep -c visiwm-start-menu)" 0
shot bar
# Where they are: tried along the bar until each has run once.
find_app() { for at in $(seq 20 8 400); do ptr to $at,$((y+h/2)) click 1; r=$(ran); [ "$r" != "$1" ] || { echo $at; return; }; ptr key Escape; done; }
a=$(find_app a); b=$(find_app b)
check "a click starts them" "$([ -n "$a" ] && [ -n "$b" ] && [ "$b" -gt "$a" ] && echo yes)" yes
ptr to $b,$((y+h/2)) click 3; shot menu
check "its menu has its name" "$(ctl popups | grep -c Beta)" 1
ptr key l; sleep .3
check "Move left" "$(pins)" 'be ta;$(x).desktop|alpha.desktop|gamma.desktop|'
ptr to $a,$((y+h/2)) click 1; check "is shown at once" "$(ran)" b
ptr click 3 key o; check "Open in the menu" "$(ran)" b
ptr click 3 key u; sleep .3
check "Unpin" "$(pins)" 'alpha.desktop|gamma.desktop|'
rm "$XDG_DATA_HOME/applications/alpha.desktop"
ptr to $a,$((y+h/2)) click 1; check "one that is gone starts nothing" "$(ran)" ""
ptr to 600,100 to $a,$((y+h/2)) click 1; check "and makes way" "$(ran)" g
# With the pointer in the start menu.
ctl action ShowStartMenu >/dev/null; sleep .5
# In Nostromo the first app is 478 px above the bar's foot, and the
# question's last line 80 px below where it was asked.
ptr to 260,$((y+h-478)) click 3; shot ask-pointer
ptr to 340,$((y+h-398)) click 1
check "pinned with the pointer" "$(pins)" 'alpha.desktop|gamma.desktop|be ta;$(x).desktop|'
ptr to 260,$((y+h-478)) click 3 to 700,300 click 1
check "a click outside closes it all" "$(ctl layers | grep -c visiwm-start-menu)" 0
check "nothing went wrong" "$(cat $R/bar)" ""
finish; exit $bad
