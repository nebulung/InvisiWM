# SPDX-License-Identifier: GPL-2.0-or-later
# The calendar, with a real pointer and keys. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .3; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
box() { ctl layers | awk -F'\t' -v n="$1" '$1 == n && $4 == "mapped" { print $3 }'; }
open() { box invisiwm-calendar | wc -l; }
pic() { grim -g "$px,$py ${pw}x$ph" - | md5sum; }  # what the calendar looks like
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
mkdir -p "$XDG_CONFIG_HOME/invisiwm"
echo 'Calendar { Time = "" Date = "%B" }' >"$XDG_CONFIG_HOME/invisiwm/bar.conf"  # nothing that ticks
$B/invisiwm-bar >$R/bar 2>&1 & sleep 1
read -r w h x y <<<"$(box invisiwm-bar | tr 'x+' '  ')"
ptr to $((w-30)),$((y+h/2)) click 1; check "a click on the clock opens it" "$(open)" 1
read -r pw ph px py <<<"$(box invisiwm-calendar | tr 'x+' '  ')"
check "it stands on the bar" $((py+ph)) "$y"
check "and doesn't leave the monitor" $((px+pw <= w && px+pw > w-60)) 1
ptr to 200,200; first=$(pic); shot open
ptr key Next; next=$(pic); check "Page Down shows another month" "$([ "$first" != "$next" ] && echo yes)" yes
ptr key Home; check "Home comes back" "$(pic)" "$first"
ptr key BackSpace; shot months; ptr key BackSpace; shot years
check "the year's months, then years" "$([ "$(pic)" != "$first" ] && echo yes)" yes
ptr key Home; check "Home comes back from there" "$(pic)" "$first"
ptr to $((px+pw/2)),$((py+ph/2)) click 5; ptr to 200,200
check "the wheel turns the month" "$([ "$(pic)" != "$first" ] && echo yes)" yes
ptr to $((px+pw/2)),$((py+22)) click 1; check "a click on the date stays open" "$(open)" 1
ptr key Escape; check "Esc closes it" "$(open)" 0
ptr to $((w-30)),$((y+h/2)) click 1; check "it opens again" "$(open)" 1
ptr click 1; check "and the clock closes it" "$(open)" 0
ctl action ShowCalendar >/dev/null; sleep .4; check "ShowCalendar opens it" "$(open)" 1
ptr to 200,200 click 1; check "a click outside closes it" "$(open)" 0
check "nothing went wrong" "$(cat $R/bar)" ""
finish; exit $bad
