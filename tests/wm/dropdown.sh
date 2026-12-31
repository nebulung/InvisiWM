# SPDX-License-Identifier: GPL-2.0-or-later
# Drop-down apps with real keys and a pointer: bash dropdown.sh BUILD DISPLAY
# Nested, Mod is Ctrl+Alt. SHOT=PREFIX saves pictures.
B=$1 N=$2; HERE=$(cd "$(dirname "$0")" && pwd); CONF=$(mktemp "${TMPDIR:-/tmp}/visiwm-dropdown.XXXX")
export XDG_CONFIG_HOME=$(mktemp -d "${TMPDIR:-/tmp}/visiwm-dropdown.XXXX") HOME=$XDG_CONFIG_HOME
echo 'Mouse { Frame { Enter { Any = "Focus" } } }' >$CONF
. "$HERE/nest.sh"
xd() { python3 "$HERE/xpointer.py" "$@"; }
bad=0
want() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: '$2', wanted '$3'"; bad=1; fi; }
shot() { [ -n "$SHOT" ] && grim "$SHOT-$1.png" || true; }
state() { ctl windows | grep -P "\t$1\t" | cut -f2,4 | grep -o 'focused\|iconified' | paste -sd' '; }
wait_state() { for i in $(seq 60); do [ "$(state $1)" = "$2" ] && break; sleep .05; done; }
xd to 550,100 focus top
xd key Control_L+Alt_L+grave; wait_state foot focused; want "the key starts the terminal" "$(state foot)" focused
sleep .4; shot shown
xd key Control_L+Alt_L+grave; sleep .05; xd to 556,106; sleep .5
want "hidden, though the pointer moves over it" "$(state foot)" iconified
xd key Control_L+Alt_L+grave; wait_state foot focused; want "and back" "$(state foot)" focused
xd key Control_L+Alt_L+grave; sleep .3
# Its key is picked by pressing it: named as Keys names it, not as it types.
ctl action "ShowDropDownDialog terminal Key" >/dev/null; sleep .2; shot key
xd key 5; sleep .1; want "a plain key is refused" "$(ctl popups | grep -c 'Hold Super')" 1
xd key Control_L+Alt_L+Shift_L+5; sleep .5
want "the key is kept" "$(grep -o 'Key = .*"' $XDG_CONFIG_HOME/visiwm/choices.conf)" 'Key = "Ctrl+Alt+Shift+5"'
xd key Control_L+Alt_L+Shift_L+5; wait_state foot focused; want "and works" "$(state foot)" focused
xd key Control_L+Alt_L+Shift_L+5; sleep .3
xd key Control_L+Alt_L+grave; sleep .3; want "the old one doesn't" "$(state foot)" iconified
finish; rm -rf $CONF $XDG_CONFIG_HOME; exit $bad
