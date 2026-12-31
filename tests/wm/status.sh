# SPDX-License-Identifier: GPL-2.0-or-later
# The volume, network and battery panels and their menus, with a real pointer
# and keys, and a made-up sound server, NetworkManager and battery. Exits 1 if
# a check fails. PART is volume, network or battery; without it all three run,
# at once, on the displays N to N+2.
B=$1 N=$2 PART=$3; HERE=$(cd "$(dirname "$0")" && pwd)
if [ -z "$PART" ]; then
	pids=; bad=0
	for p in volume network battery; do bash "$0" "$B" $N $p & pids="$pids $!"; N=$((N+1)); done
	for p in $pids; do wait $p || bad=1; done
	exit $bad
fi
T=$(mktemp -d); trap 'kill $NM $DBUS $PLAYER 2>/dev/null; rm -r "$T"' EXIT
export XDG_CONFIG_HOME=$T/config FAKE_PACTL=$T/sound VISIWM_POWER_SUPPLY=$T/power
mkdir -p "$XDG_CONFIG_HOME/visiwm" "$FAKE_PACTL" "$T/bin" "$T/power/BAT0"
ln -s "$HERE/fake-pactl" "$T/bin/pactl"; export PATH=$T/bin:$PATH
bat() { echo "$2" >"$T/power/BAT0/$1"; }
bat type Battery; bat capacity 50; bat status Discharging; bat energy_full 40000000; bat power_now 10000000
cat >"$T/bus.conf" <<X
<busconfig><type>system</type><listen>unix:path=$T/bus</listen><auth>EXTERNAL</auth>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
X
dbus-daemon --config-file="$T/bus.conf" --nofork --nopidfile & DBUS=$!
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$T/bus; export DBUS_SESSION_BUS_ADDRESS=$DBUS_SYSTEM_BUS_ADDRESS
for i in $(seq 50); do [ -S "$T/bus" ] && break; sleep .1; done
python3 "$HERE/fake-nm.py" >"$T/nm" 2>&1 & NM=$!
for i in $(seq 50); do grep -q ready "$T/nm" && break; sleep .1; done
echo 'Bar { Items = "Spacer Tray" StatusText = "yes" NetworkSettings = "" } Notifications { Enabled = "no" }' >"$XDG_CONFIG_HOME/visiwm/bar.conf"
. "$HERE/nest.sh"
bad=0
ptr() { python3 "$HERE/xpointer.py" "$@"; sleep .4; }
check() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: want \"$3\", got \"$2\""; bad=1; fi; }
until_ok() { for i in $(seq 40); do [ "$(eval "$2")" = "$3" ] && break; sleep .1; done; check "$1" "$(eval "$2")" "$3"; }
box() { ctl layers | awk -F'\t' -v n="$1" '$1 == n && $4 == "mapped" { print $3 }'; }
open() { box visiwm-status | wc -l; }
rows() { ctl popups | awk -F'\t' '$1 == "menu" && $3 != "box" && $3 != "title" { print $5 }'; }
pick() { for i in $(seq 12); do ctl popups | grep -qF "	*	$1" && break; ctl menukey Down >/dev/null; done; ctl menukey Return >/dev/null; }
shot() { [ -z "$SHOT" ] || grim "$SHOT-$PART-$1.png"; }
vol() { cat "$FAKE_PACTL/volume"; }
$B/visiwm-bar >$R/bar 2>&1 & sleep 1.5
read -r w h x y <<<"$(box visiwm-bar | tr 'x+' '  ')"
mid=$((y+h/2)); shot bar
# From the right: the battery, the volume and the network.
bx=$((w-30)) vx=$((w-95)) nx=$((w-117))
if [ $PART = volume ]; then
ptr to $vx,$mid click 4; until_ok "the wheel on the icon is louder" vol 45
ptr click 5; until_ok "and quieter" vol 40
ptr click 2; until_ok "the middle button mutes" 'cat $FAKE_PACTL/mute' yes
ptr click 2; until_ok "and unmutes" 'cat $FAKE_PACTL/mute' no
ptr click 1; until_ok "a click opens the volume panel" open 1
read -r pw ph px py <<<"$(box visiwm-status | tr 'x+' '  ')"; shot volume
check "it stands on the bar" $((py+ph)) "$y"
sy=$((py+55))
ptr to $((px+pw/2)),$sy down 1 to $((px+pw+40)),$sy; until_ok "the slider dragged past its end" vol 100
ptr to $((px+pw/2)),$sy up 1; sleep .3; v=$(vol); check "and back to its middle ($v)" $((v > 35 && v < 65)) 1
before=$(vol); ptr to $((px+pw/2)),$sy click 4; until_ok "the wheel works in it" vol $((before+5))
ptr to $((px+pw/2)),$((py+ph-75)) click 1; shot sink; until_ok "a click picks the other output" 'cat $FAKE_PACTL/sink' phones
ptr key m; until_ok "m mutes" 'cat $FAKE_PACTL/mute' yes
ptr key Right; until_ok "louder unmutes" 'cat $FAKE_PACTL/mute' no
ptr key Escape; until_ok "Esc closes it" open 0
ptr to $vx,$mid click 3; until_ok "the volume's menu" 'rows | tr "\n" ,' "Mute,Volume...,Play through,Fake Speakers,Fake Headphones,,Sound settings...,Configure systembar...,"
pick Mute; until_ok "whose first line mutes" 'cat $FAKE_PACTL/mute' yes
# A player: its row is under the slider's.
sleep 100 | python3 -u "$HERE/mpris-player.py" radio >"$T/player" & PLAYER=$!
until_ok "a player starts" 'head -1 $T/player' ready
ptr to $vx,$mid click 1; until_ok "the panel opens again" open 1; sleep .6
read -r pw ph px py <<<"$(box visiwm-status | tr 'x+' '  ')"; shot player
ptr key space; until_ok "the space bar pauses" 'tail -1 $T/player' PlayPause; sleep .3; shot paused
ptr key Down key Down key Right key Return; until_ok "the keys reach the next song" 'tail -1 $T/player' Next; sleep .3; shot next
ptr to $((px+26)),$((py+88)) click 1; until_ok "a click goes back" 'tail -1 $T/player' Previous
kill $PLAYER
elif [ $PART = network ]; then
ptr to $nx,$mid click 1; until_ok "a click opens the network panel" open 1; sleep .6; shot network
until_ok "it looks for networks" 'grep -c scan $T/nm' 1
# Wired, Wi-Fi, Home, Cafe, Locked
ptr key Down key Down key Down key Down key Down key Return; shot password
ptr key w key r key o key n key g key Return; sleep .3
check "a password too short isn't tried" "$(grep -c add $T/nm)" 0
ptr key p key a key s key s key Return; until_ok "the password goes to NetworkManager" 'grep add $T/nm' "add Locked wpa-psk wrongpass"
until_ok "a wrong one isn't kept" 'grep delete $T/nm' "delete Locked"; sleep .6; shot wrong
ptr key Escape; until_ok "Esc closes it" open 0
ctl action ShowNetwork >/dev/null; until_ok "ShowNetwork opens it" open 1; sleep .6
# Nothing is joined now: Wired, Wi-Fi, Home (saved), Cafe, Locked
ptr key Down key Down key Down key Down key Return; until_ok "an open network takes no password" 'grep "add Cafe" $T/nm' "add Cafe - -"
sleep 1.2; shot cafe
ptr key Escape
ptr to $nx,$mid click 3; until_ok "a right click opens the network's menu" 'rows | head -3 | tr "\n" ,' "Networks...,Wi-Fi,Disconnect Cafe,"; shot menu
pick "Disconnect Cafe"
until_ok "whose line disconnects" 'grep deactivate $T/nm' "deactivate Cafe"
else
ptr to $bx,$mid click 3; until_ok "the battery's menu" 'rows | head -2 | tr "\n" ,' "2 h 0 min left,Battery...,"; ctl menukey Escape >/dev/null
ptr click 1; until_ok "a click opens the battery panel" open 1; shot battery
ptr click 1; until_ok "and another closes it" open 0
fi
check "$PART: nothing went wrong" "$(cat $R/bar)" ""
finish; exit $bad
