# SPDX-License-Identifier: GPL-2.0-or-later
# Alt+Tab and Mod+N/P with real keys: minimized windows, Esc, icons, other
# workspaces, and windows that come and go meanwhile. Exits 1 if a check fails.
B=$1 N=$2; HERE=$(dirname "$0")
export XDG_CONFIG_HOME=$(mktemp -d); trap 'rm -r "$XDG_CONFIG_HOME"' EXIT  # not the user's settings
export XDG_DATA_HOME=$XDG_CONFIG_HOME/data XDG_DATA_DIRS=$XDG_CONFIG_HOME/none HOME=$XDG_CONFIG_HOME
mkdir -p "$XDG_DATA_HOME/applications" "$XDG_CONFIG_HOME/visiwm"
# Apps one and two have an icon; three has none, and there is none for any app.
python3 -c "import cairo,sys
s=cairo.ImageSurface(cairo.FORMAT_ARGB32,48,48); c=cairo.Context(s); c.set_source_rgb(1,0,0); c.arc(24,24,22,0,7); c.fill(); s.write_to_png(sys.argv[1])" "$XDG_CONFIG_HOME/red.png"
for a in one two; do printf '[Desktop Entry]\nType=Application\nName=%s\nExec=true\nIcon=%s\n' $a "$XDG_CONFIG_HOME/red.png" >"$XDG_DATA_HOME/applications/$a.desktop"; done
. "$HERE/nest.sh"
bad=0
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
# Windows, last used first: * focused, () minimized, @N on another workspace.
st() { ctl windows | tail -n +2 | awk -F'\t' '{w = match($4, /workspace=[0-9]+/) ? "@" substr($4, RSTART+10, RLENGTH-10) : ""; printf "%s%s%s%s%s", (NR>1?" ":""), $5, ($2=="focused"?"*":""), ($4 ~ /iconified/ ? "()":""), w}'; }
# The list: * the one picked, + with an icon.
list() { ctl popups | awk -F'\t' '$1=="cycle" && $2=="row" {printf "%s%s%s%s", (n++?" ":""), $4, ($3=="*"?"*":""), ($5=="icon"?"+":"")}'; }
k() { python3 "$HERE/xpointer.py" "$@"; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
k to 900,600 focus top  # so the real mouse, over Xephyr, takes no keys away
client one 3; echo map >&3; sleep .3; client two 4; echo map >&4; sleep .3; client three 5; echo map >&5; sleep .8
check start "$(st)" "three* two one"
k key Alt_L+Tab; check tap "$(st)" "two* three one"
k key Alt_L+Tab; check "and back" "$(st)" "three* two one"
k keydown Alt_L; k key Tab; k key Tab; shot held
check "held: only picked, with icons" "$(st) / $(list)" "three* two one / three two+ one*+"
k keyup Alt_L; check released "$(st) / $(list)" "one* three two / "
k keydown Alt_L; k key Tab; k key Tab; k key Escape
check "Esc goes back" "$(st) / $(list)" "one* three two / "
k key Tab; k keyup Alt_L; check "Alt still held, it starts again" "$(st)" "three* one two"
k keydown Alt_L; k key Down; check "an arrow alone does nothing" "$(list)" ""
k key Tab; k key Down; k key Down; k key Up; check "arrows step" "$(list)" "three one+ two*+"
k key Return; check "Return takes it" "$(st) / $(list)" "two* three one / "; k keyup Alt_L
echo min >&4; sleep .3; check "one minimized itself" "$(st)" "three* one two()"
k keydown Alt_L; k key Shift_L+Tab; check "backwards" "$(list)" "three one+ (two)*+"
k key Shift_L+Tab; check "still minimized once passed" "$(st)" "three* one two()"
k key Escape; k keyup Alt_L; check "Esc brings none back" "$(st)" "three* one two()"
k key Control_L+Alt_L+p; check "Ctrl+Alt+P brings it back" "$(st)" "two* three one"
# Windows that come and go while Alt is held.
k keydown Alt_L; k key Tab; client four 6; echo map >&6; sleep .5
check "a new one joins the list, and takes nothing" "$(st) / $(list)" "two* four three one / two+ four three* one+"
echo unmap >&5; sleep .3; check "the one picked closed: the next" "$(list)" "two+ four one*+"
echo min >&3; sleep .3; check "picked, it minimized itself" "$(list)" "two+ four (one)*+"
echo unmap >&4; sleep .3; check "the focused one closed" "$(st) / $(list)" "four one() / four (one)*+"
k key Escape; k keyup Alt_L; check "then Esc focuses another" "$(st)" "four* one()"
k keydown Alt_L; k key Tab; echo unmap >&3; sleep .2; echo unmap >&6; sleep .3
check "all closed" "$(st) / $(list)" " / "; k key Tab; k keyup Alt_L
echo map >&3; sleep .3; echo map >&4; sleep .3; echo map >&5; sleep .5; check "and opened" "$(st)" "three* two one"
# What a key does is done to the one picked.
k keydown Alt_L; k key Tab; ctl action Iconify >/dev/null; k keyup Alt_L; sleep .2
check "an action is for the one picked" "$(st)" "three* one two()"
k keydown Alt_L; k key Tab; ctl reload >/dev/null; sleep .3; k keyup Alt_L; check "a reload keeps it" "$(st)" "one* three two()"
# Other workspaces.
ctl action "SendToDesktop 2" >/dev/null; sleep .2
k keydown Alt_L; k key Tab; check "this workspace only" "$(list)" "three (two)*+"; k key Escape; k keyup Alt_L
ctl action 'SetOption CycleWorkspaces "yes"' >/dev/null; sleep .4; ctl action "ForEach title=three { Focus }" >/dev/null
k keydown Alt_L; k key Tab; shot workspaces
check "all of them" "$(list) / $(st)" "three one  [Workspace 2]*+ (two)+ / three* one@2 two()"
k key Escape; check "Esc stays here" "$(st)" "three* one@2 two()"
k key Tab; k keyup Alt_L; check "letting go goes there" "$(st)" "one* three@1 two()@1"
ctl action NextWindow >/dev/null; check "from visiwm-ctl, at once" "$(st)" "three* one@2 two()"
# More than fit.
i=10; while [ $i -lt 45 ]; do $B/test_client w$i < <(echo map; sleep 60) >/dev/null 2>&1 & i=$((i+1)); done; sleep 2.5
k keydown Alt_L; k $(for i in $(seq 20); do echo key Tab; done); sleep .3; shot long
check "a long list" "$(ctl popups | grep -c '^cycle.row')" 38; k key Escape; k keyup Alt_L
k keydown Alt_L key Tab; kill $W; wait $W; check "it quits with Alt held" $? 0
check "nothing went wrong" "$(grep -cE 'ERROR|runtime error' $R/log)" 0
finish; exit $bad
