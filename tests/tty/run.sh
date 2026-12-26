#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Helper for the TTY smoke test (docs/tty-test.md). Short commands, so there
# is little to type on a text terminal.
#
#   tests/tty/run.sh 1|2|3   start TrinityWM for that round (from the TTY)
#   tests/tty/run.sh de      switch the round 3 file to "de" and reload
#   tests/tty/run.sh us      switch it back to "us,de" and reload
#
# Every round quits by itself after MINUTES (default 10), so a frozen screen
# always comes back to the TTY prompt without SSH.

set -u
cd "$(dirname "$0")/../.." || exit 1
dir="$HOME/trinitywm-tty"
mkdir -p "$dir"
conf="$dir/round.conf"
minutes="${MINUTES:-10}"

reload() {
	sed -i "s/^\( *\)Layout = .*/\1Layout = \"$1\"/" "$conf"
	./build/trinitywm-ctl action "Reconfigure" && echo "Reloaded, Layout = $1"
}

case "${1:-}" in
1|2|3) ;;
de) reload de; exit ;;
us) reload us,de; exit ;;
*) sed -n '6,9p' "$0"; exit 1 ;;
esac

if [ -n "${WAYLAND_DISPLAY:-}${DISPLAY:-}" ]; then
	echo "This is a desktop session. Run it from a TTY (Ctrl+Alt+F3)." >&2
	exit 1
fi
if [ ! -x build/trinitywm ]; then
	echo "build/trinitywm is missing. Build it in Cinnamon first." >&2
	exit 1
fi

cp config/trinitywm.conf "$conf"
case "$1" in
2)	# A key chain to switch in the middle of: Ctrl+X, then B.
	sed -i 's/^\( *\)Mod+Return  = "Terminal"/&\n\1C-x { b = "Raise" }/' "$conf" ;;
3)	# Two layouts, Alt+Shift switches between them.
	sed -i -e 's/^\( *\)# Layout = .*/\1Layout = "us,de"/' \
	       -e 's/^\( *\)# Options = .*/\1Options = "grp:alt_shift_toggle"/' "$conf" ;;
esac

log="$dir/round$1.log"
echo "Round $1. Quits by itself after $minutes minutes. Log: $log"
sleep 2
timeout -k 15 "${minutes}m" ./build/trinitywm -c "$conf" -s foot 2> "$log"
status=$?
echo
case $status in
0)   echo "Round $1: TrinityWM quit normally." ;;
124) echo "Round $1: the $minutes-minute limit ran out and stopped it." ;;
137) echo "Round $1: it didn't stop when asked, so it was killed." ;;
*)   echo "Round $1: TrinityWM stopped with code $status. See $log" ;;
esac
grep -ciE 'error|fail' "$log" | sed 's/^/Lines with error or fail in the log: /'
