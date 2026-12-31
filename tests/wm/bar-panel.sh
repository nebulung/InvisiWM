# SPDX-License-Identifier: GPL-2.0-or-later
# The systembar's settings, with a real pointer and keys. Exits 1 if a check
# fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
CONF=$XDG_CONFIG_HOME/test.conf; echo 'General { Theme = "gunmetal" }' >"$CONF"  # the sizes below are its
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .3; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
items() { sed -n 's/^Bar { Items = "\(.*\)" }$/\1/p' "$XDG_CONFIG_HOME/visiwm/bar-choices.conf" 2>/dev/null; }
panel() { ctl layers | grep -c "visiwm-bar-panel.*mapped"; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
mkdir -p "$XDG_CONFIG_HOME/visiwm"
echo 'Bar { Items = "Start Workspaces Tasks Clock" }' >"$XDG_CONFIG_HOME/visiwm/bar.conf"
$B/visiwm-bar >$R/bar 2>&1 & sleep 1
bar=$(ctl layers | awk -F'\t' '$1 == "visiwm-bar" { print $3 }')
read -r w h x y <<<"$(echo "$bar" | tr 'x+' '  ')"
ptr to 500,$((y+h/2)); shot bar
ptr click 3 key c; check "Configure... in its right-click menu opens it" "$(panel)" 1; shot panel
ptr key Delete; check "the start button taken off" "$(items)" "Workspaces Tasks Clock"
ptr key Right; check "and the workspaces moved right" "$(items)" "Tasks Workspaces Clock"
box=$(ctl layers | awk -F'\t' '$1 == "visiwm-bar-panel" { print $3 }')
read -r pw ph px py <<<"$(echo "$box" | tr 'x+' '  ')"
# The lines are 29 high in Gunmetal, and the first starts 48 down.
line() { echo $((px+90)),$((py+48+29*($1-1)+14)); }
ptr to "$(line 3)" down 1 to "$(line 1)" up 1
check "the clock dragged to the front" "$(items)" "Clock Tasks Workspaces"; shot dragged
ptr to $((px+pw-24)),$((py+48+29+14)) click 1
check "the windows taken off with their x" "$(items)" "Clock Workspaces"
ptr to "$(line 7)" click 1
check "a spacer put on" "$(items | wc -w)" 3; shot spacer
ptr to 500,100 click 1; check "a click outside closes it" "$(panel)" 0
ctl reload >/dev/null; sleep .4
ptr to 800,$((y+h/2)) click 3 key c key Up key Return
check "Reset goes back to bar.conf" "$(ls "$XDG_CONFIG_HOME/visiwm")" bar.conf
ptr key Escape; check "Esc closes it" "$(panel)" 0; shot reset
place() { ctl layers | awk -F'\t' -v n="$1" '$1 == n { print $3 }' | cut -d+ -f3; }
position() { sed -n 's/^Bar { Position = "\(.*\)" }$/\1/p' "$XDG_CONFIG_HOME/visiwm/bar-choices.conf" 2>/dev/null; }
ptr to 800,$((y+h/2)) click 3 key c key Up key Up key Up key Return
check "Position moves the bar to the top" "$(place visiwm-bar)" 0
check "with the panel under it" "$(($(place visiwm-bar-panel) >= h && $(place visiwm-bar-panel) < 100))" 1
check "and keeps only that" "$(position)/$(items)" "Top/"; shot top
ptr key Up key Return  # still open at Position
check "icons on the window buttons" "$(grep -c 'WindowButtons = "Icons"' "$XDG_CONFIG_HOME/visiwm/bar-choices.conf")" 1; shot icons
ctl reload >/dev/null; sleep .4
check "still there after a reload" "$(place visiwm-bar)" 0
ptr to 800,$((h/2)) click 3 key c key Up key Return key Escape
check "Reset moves it back" "$(place visiwm-bar)" "$y"
check "nothing went wrong" "$(cat $R/bar)" ""
finish; exit $bad
