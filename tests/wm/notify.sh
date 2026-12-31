# SPDX-License-Identifier: GPL-2.0-or-later
# Notifications, with a real pointer and keys: they pop up, answer to clicks,
# wait while the pointer is on them, and are kept in the bell's list. Exits 1
# if a check fails. SHOT=PREFIX saves pictures, THEME=NAME picks the theme.
B=$1 N=$2; HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'kill $APP $DBUS 2>/dev/null; rm -r "$T"' EXIT
export XDG_CONFIG_HOME=$T/config; mkdir -p "$XDG_CONFIG_HOME/visiwm"
cat >"$T/bus.conf" <<X
<busconfig><type>session</type><listen>unix:path=$T/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
X
dbus-daemon --config-file="$T/bus.conf" --nofork --nopidfile & DBUS=$!
export DBUS_SESSION_BUS_ADDRESS=unix:path=$T/bus DBUS_SYSTEM_BUS_ADDRESS=unix:path=$T/none
for i in $(seq 50); do [ -S "$T/bus" ] && break; sleep .1; done
echo 'Bar { Items = "Spacer Tray" } Notifications { Seconds = "6" }' >"$XDG_CONFIG_HOME/visiwm/bar.conf"
[ -z "$THEME" ] || echo "General { Theme = \"$THEME\" }" >"$XDG_CONFIG_HOME/visiwm/visiwm.conf"
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .4; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
until_ok() { for i in $(seq 90); do [ "$(eval "$2")" = "$3" ] && break; sleep .1; done; check "$1" "$(eval "$2")" "$3"; }
boxes() { ctl layers | awk -F'\t' -v n="$1" '$1 == n && $4 == "mapped" { print $3 }'; }
up() { boxes visiwm-notification | wc -l; }
list() { boxes visiwm-notifications | wc -l; }
said() { grep -c "^$1\$" $T/said; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$1.png"; }
at() { boxes $1 | sed -n ${2:-1}p | tr 'x+' '  '; }
$B/visiwm-bar >$R/bar 2>&1 & sleep 1
mkfifo $T/in; python3 "$HERE/notify.py" <$T/in >$T/said 2>&1 & APP=$!
exec 9>$T/in
app() { echo "$*" >&9; sleep .5; }
ptr to 20,20
app 'send "Lunch on Friday?" app=Mail "body=Hi! Some of us are going to the <b>new</b> place by the river." "actions=default:Open,r:Reply,m:Mark as read" image=3080c0'
until_ok "one pops up" up 1
read -r w h x y <<<"$(at visiwm-notification)"
read -r bw bh bx by <<<"$(at visiwm-bar)"
check "in the top right corner" "$((x+w > bw-30 && x+w < bw && y < 30))" 1
app 'send Second "body=Another one" urgency=0'; app 'send "Battery low" urgency=2 app=Battery'
until_ok "three at once" up 3; shot three
ptr to $((x+w/2)),$((y+20)); shot hover; sleep 6.5
check "they wait under the pointer" "$(up)" 3
ptr to 20,20; until_ok "and go but for the critical one" up 1; shot critical
check "nothing is closed yet" "$(grep -c closed $T/said)" 0
read -r w h x y <<<"$(at visiwm-notification)"
ptr to $((x+w/2)),$((y+h/2)) click 3; until_ok "a right click dismisses" 'said "closed 3 2"' 1
client one 7; echo map >&7; sleep .4; client two 8; echo map >&8; sleep .4
app 'send Again actions=default:Open,r:Reply'
read -r w h x y <<<"$(at visiwm-notification)"
ptr to $((x+w/2)),$((y+h-20)) click 1
until_ok "its button tells the app" 'said "action 4 r"' 1
check "with leave to come to the front" "$(said 'token 4 .*')" 1
focus() { ctl windows | awk -F'\t' '/focused/ { print $NF }'; }
check "the app is behind" "$(focus)" two
echo "activate $(sed -n 's/^token 4 //p' $T/said)" >&7; until_ok "and it uses that" focus one
check "and closes it" "$(said 'closed 4 2')" 1
ptr to $((bw-18)),$((by+bh/2)); shot bell; ptr click 1
until_ok "the bell opens the list" list 1; shot list
read -r w h x y <<<"$(at visiwm-notifications)"
check "on the bar" $((y+h)) $by
ptr key Down key Down; shot keys; ptr key Return
until_ok "Enter on the older one opens it" 'said "action 1 default"' 1
until_ok "and the list goes" list 0
app 'send Later'; ctl action ShowNotifications >/dev/null
until_ok "the list again" list 1
until_ok "it isn't popped up as well" up 0
ptr key d; app 'send Quiet'; app 'send Loud urgency=2'; ptr key Escape
until_ok "closed" list 0
check "do not disturb: nothing popped up" "$(up)" 0
app 'send Quieter'; check "nor now" "$(up)" 0
app 'send Louder urgency=2'; until_ok "but a critical one" up 1; shot quiet
check "it is kept" "$(grep -c DoNotDisturb $XDG_CONFIG_HOME/visiwm/bar-choices.conf)" 1
ptr to $((bw-18)),$((by+bh/2)) click 3; sleep .3; shot menu
check "the bell's menu" "$(ctl popups | awk -F'\t' '$1 == "menu" && $3 != "box" && $3 != "title" { print $5 }' | tr '\n' ,)" "Notifications...,Do not disturb,Clear all,,Configure systembar...,"
ctl menukey Escape >/dev/null
ctl action ToggleDoNotDisturb >/dev/null; ctl action ClearNotifications >/dev/null
until_ok "all cleared" up 0
until_ok "and closed" 'grep -c "closed .* 2" $T/said' 9
app 'send Gone'; exec 9>&-; sleep .5
check "it stays when its app goes" "$(up)" 1
check "nothing went wrong" "$(cat $R/bar)" ""
finish; exit $bad
