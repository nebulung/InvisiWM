# SPDX-License-Identifier: GPL-2.0-or-later
# The overview, and the preview over a systembar button, with real keys and a
# pointer: bash overview.sh BUILD DISPLAY
# Nested, Mod is Ctrl+Alt. SHOT=PREFIX saves pictures.
B=$1 N=$2; HERE=$(cd "$(dirname "$0")" && pwd); CONF=$(mktemp "${TMPDIR:-/tmp}/visiwm-overview.XXXX")
export XDG_CONFIG_HOME=$(mktemp -d "${TMPDIR:-/tmp}/visiwm-overview.XXXX") HOME=$XDG_CONFIG_HOME
echo "$EXTRA" >$CONF
. "$HERE/nest.sh"
xd() { python3 "$HERE/xpointer.py" "$@"; }
bad=0
want() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: '$2', wanted '$3'"; bad=1; fi; }
shot() { [ -n "$SHOT" ] && { sleep .2; grim "$SHOT-$1.png"; } || true; }
until_is() { for i in $(seq 40); do [ "$(eval "$1")" = "$2" ] && break; sleep .05; done; }
focused() { ctl windows | grep focused | cut -f1; }
shown() { ctl popups | grep -c "$1"; }
where() { ctl windows | grep -P "^$1\t" | grep -o 'workspace=[0-9]*'; }
# The middle of the overview's window with this id, or workspace N.
mid() { sed 's/[x+]/ /g' | awk '{print int($3+$1/2)","int($4+$2/2)}'; }
win() { ctl popups | awk -F'\t' -v i=$1 '$2=="window" && $6==i {print $5}' | mid; }
ws() { ctl popups | awk -F'\t' -v i=$1 '$2=="workspace" && $4==i {print $5}' | mid; }
client one 7; echo map >&7; client two 8; echo map >&8; client three 9; echo map >&9
until_is 'ctl windows | grep -c two\\\|one\\\|three' 3; sleep .3
ids=($(ctl windows | tail -n +2 | cut -f1 | sort -n))
xd to 700,700 focus top
xd key Control_L+Alt_L+Tab; until_is 'shown window' 3; want "the key opens it" "$(shown window)" 3; shot open
xd key Control_L+Alt_L+Tab; until_is 'shown window' 0; want "and closes it" "$(shown window)" 0
xd key Control_L+Alt_L+Tab; until_is 'shown window' 3
xd to $(win ${ids[0]}) click 1; until_is focused ${ids[0]}
want "a click goes to a window" "$(focused) $(shown window)" "${ids[0]} 0"
xd key Control_L+Alt_L+Tab; until_is 'shown window' 3; to=$(ws 3)
xd to $(win ${ids[1]}) down 1 to 400,300 to $to; shot drag; xd up 1; until_is "where ${ids[1]}" workspace=3
want "a drag takes one to another workspace" "$(where ${ids[1]}) $(shown window)" "workspace=3 3"; shot dropped
xd to $(win ${ids[0]}) down 1 to 400,300 key Escape; sleep .1; xd up 1; sleep .2
want "Escape gives up a drag" "$(where ${ids[0]}) $(shown window)" " 3"
xd to $(win ${ids[2]}) click 2; until_is 'shown window' 2
want "a middle click closes one" "$(ctl windows | grep -c three) $(shown window)" "0 2"
xd to $(ws 4) click 1; until_is 'ctl windows | grep -c workspace=4' 0; sleep .2
want "a click on a workspace goes there" "$(where ${ids[0]}) $(shown window)" "workspace=1 0"
ctl action "GoToDesktop 1" >/dev/null
xd key Control_L+Alt_L+Tab; until_is 'shown window' 2; xd key Escape; until_is 'shown window' 0
want "Escape closes it" "$(shown window)" 0
# The systembar's buttons.
if [ -x $B/visiwm-bar ]; then
	$B/visiwm-bar >$R/bar 2>&1 & BAR=$!; sleep 1.5
	y=$(($(ctl layers | awk -F'\t' '$1 == "visiwm-bar" { print $3 }' | cut -d+ -f3) + 24))
	for x in $(seq 60 60 660); do xd to $x,$y; sleep .5; [ "$(shown preview)" = 1 ] && break; done
	want "a window's button shows it" "$(shown preview)" 1; shot preview
	xd to $x,300; until_is 'shown preview' 0; want "and leaving it hides it" "$(shown preview)" 0
	xd to $x,$y; until_is 'shown preview' 1; xd click 3; until_is 'shown preview' 0
	want "a click hides it" "$(shown preview)" 0; xd key Escape
	xd to $x,300; sleep .1; xd to $x,$y; until_is 'shown preview' 1; echo unmap >&7; echo unmap >&8; until_is 'shown preview' 0
	want "it goes with its window" "$(shown preview)" 0
	kill $BAR
fi
finish; rm -rf $CONF $XDG_CONFIG_HOME; exit $bad
