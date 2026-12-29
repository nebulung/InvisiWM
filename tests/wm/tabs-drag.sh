# SPDX-License-Identifier: GPL-2.0-or-later
# G4: dragging a tab with the middle button and letting it go. Exits 1 if any
# line says FAIL.
B=$1 N=$2; . "$(dirname "$0")/nest.sh"
bad=0
want() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want $2, got $3"; bad=1; fi; }
# field TITLE N: 2 focus, 3 size and position, 4 states
field() { ctl windows | awk -F'\t' -v t=$1 -v n=$2 '$6 == t { print $n }'; }
at() { field $1 3 | tr 'x+' '  '; } # width height x y, without the frame
# title TITLE PERCENT: a point that far along its titlebar
title() { set -- $(at $1) $2; echo $(($3 + $1 * $5 / 100)) $(($4 - 8)); }
middle() { set -- $(at $1); echo $(($3 + $1 / 2)) $(($4 + $2 / 2)); }
states() { for w in "$@"; do echo -n "$(field $w 4) "; done; }
shown() { ctl windows | awk -F'\t' '$2 == "focused" { print $6 }'; }
m() { xdotool "$@"; sleep .15; }
# drag X Y X Y [BUTTON]
drag() { m mousemove $1 $2; m mousedown ${5:-2}; m mousemove $((($1 + $3) / 2)) $((($2 + $4) / 2)); m mousemove $3 $4; m mouseup ${5:-2}; }
client one 3; echo map >&3; sleep .3; client two 4; echo map >&4; sleep .3
client three 5; echo map >&5; sleep .3; ctl windows | cut -f2-6

m mousemove $(title one 40); m click 2
want "a middle click alone joins nothing" "- - " "$(states one two)"
drag $(title one 40) $(title two 40)
want "one dropped on two's titlebar: tabs, one shown" "tabbed tabbed,hiddentab " "$(states one two)"
want "one has the focus" one "$(shown)"
want "one took two's place" "$(field two 3)" "$(field one 3)"
drag $(title three 40) $(middle one)
want "three dropped inside one's window: tabs" "tabbed,hiddentab tabbed,hiddentab tabbed " "$(states one two three)"
drag $(title three 80) 600 700
want "three dropped on the desktop: on its own" "tabbed tabbed,hiddentab - " "$(states one two three | sed 's/tabbed,hiddentab tabbed /tabbed tabbed,hiddentab /')"
want "three has the focus" three "$(shown)"
set -- $(at three); want "three is under the pointer" yes "$([ $3 -le 600 ] && [ $(($3 + $1)) -ge 600 ] && [ $4 -ge 690 ] && [ $4 -le 730 ] && echo yes || echo "$*")"

# Which tab is first shows in which one a click on that half gives.
half() { m mousemove $(title one $1); m click 1; sleep .5; shown; }
first=$(half 20); second=$(half 70); echo "      tabs in order: $first $second"
want "a click on each half shows a different tab" yes "$([ "$first" != "$second" ] && echo yes || echo no)"
drag $(title one 20) $(title one 70)
want "the first tab dropped on the second: swapped" "$second $first" "$(half 20) $(half 70)"

before=$(field three 3); drag $(title three 40) 200 640 1
want "a left drag still moves a window" moved "$([ "$before" != "$(field three 3)" ] && echo moved)"
m mousemove $(title three 40); m mousedown 2; m mousemove $(title one 40); echo quit >&5; sleep .3; m mouseup 2
want "an app that quits while dragged: the tabs are left alone" "" "$(states one two | tr ' ' '\n' | grep -v tabbed)"
m mousemove $(title one 20); m mousedown 2; m mousemove 600 700; echo quit >&3; sleep .3; m mouseup 2
want "a tab that quits while dragged: the other stays" "- " "$(states two)"
m mousemove $(middle two); m click 1; m key a
want "the pointer and keyboard still work" 1 "$(grep -c '^key 30 1' $R/two.out)"
finish; exit $bad
