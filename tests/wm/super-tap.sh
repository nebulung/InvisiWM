# SPDX-License-Identifier: GPL-2.0-or-later
# Milestone 7: a tap of Super alone opens the root menu; Super with
# anything else does not.
B=$1 N=$2; . "$(dirname "$0")/nest.sh"
m() { ctl popups | grep -c '^menu'; }
xdotool mousemove 500 400; sleep .3
xdotool key Super_L; sleep .3; echo "tap Super_L (want rows): $(m)"; import -window root $R/tap.png
xdotool key Escape; sleep .2; echo "Esc (want 0): $(m)"
# By name, xdotool picks a keycode that is not Super_R in TrinityWM's keymap.
xdotool keydown 134; sleep .1; xdotool keyup 134; sleep .3; echo "tap Super_R (want rows): $(m)"; xdotool key Escape; sleep .2
xdotool key super+x; sleep .3; echo "Super+x (want 0): $(m)"
xdotool keydown Super_L click 1; sleep .1; xdotool keyup Super_L; sleep .3; echo "Super+click (want 0): $(m)"
xdotool keydown Super_L; sleep .1; xdotool keydown Shift_L keyup Shift_L keyup Super_L; sleep .3; echo "Super+Shift (want 0): $(m)"
xdotool key Super_L; sleep .3; echo "tap again (want rows): $(m)"
xdotool key Super_L; sleep .3; echo "tap with menu open (want 0): $(m)"
xdotool key Super_L; sleep .3; echo "tap again (want rows): $(m)"
xdotool keydown Super_L; sleep .1; xdotool key Down; xdotool keyup Super_L; sleep .3; echo "Super+Down with menu open (want rows): $(m)"
finish
