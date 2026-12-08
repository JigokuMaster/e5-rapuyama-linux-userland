#!/bin/sh
# The E5 session: the task daemon, then the launcher (restarted if it dies).
# init.sh runs:  sh /sd/system/session/start-session.sh
# Exit status 0 of the launcher (Power > Exit) ends the session.
# env: MENU_KEY    trigger key of the task list (56)
#      TASKD_OPTS  other e5-taskd options (default -g: park the console)

SD=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
mkdir -p "$SD/data"
cd "$SD/data" || exit 1
export PATH="$SD/system/bin:$PATH"

# Linux 6.7+ without SMP lets the per-CPU page cache grow to 1/8 of the RAM (about 22 MB here).
# Freed memory then hides in it and "free" looks lower than it is. 1/128 keeps about 1.7 MB.
# Found by fluffleswaffles.
echo 128 > /proc/sys/vm/percpu_pagelist_high_fraction 2>/dev/null
export HOME="$SD/data" TERM=linux

# the user's files on the card: kmaps/*.kmap for e5-keymap, data/ for settings
# (themes, fonts and wallpapers are in menu/ and system/share/)
export E5_ROOT="$SD"
export LVLAYOUT_DIR="$SD/kmaps"
export LVLAYOUT_STATE="$SD/data/kmap.current"

# patched SDL 1.2: framebuffer without a tty, keys from /dev/input, apps stop
# themselves when switched away
export SDL_VIDEODRIVER=fbcon
export SDL_FBDEV=/dev/fb0
export SDL_INPUT_LINUXEV=1
export SDL_NOMOUSE=1
export SDL_FBCON_SHADOW=1
export SDL_FBCON_SUSPEND=1
export SDL_FBCON_NOTTY=1

vt=$(cat /sys/class/tty/tty0/active 2>/dev/null)
[ -c "/dev/$vt" ] || vt=tty1
LOG=/tmp/e5-session.log                     # in RAM; e5-taskd appends app output here too
: > "$LOG"

# the layout chosen in e5-keymap
command -v e5-keymap > /dev/null && e5-keymap --apply >> "$LOG" 2>&1

# Wi-Fi: stay off if switched off, else connect the network saved on the card (or only
# apply the power save choice)
if [ -e /sys/class/net/wlan0 ]; then
	if [ -f "$SD/data/wifi-off" ]; then
		wifi off >> "$LOG" 2>&1
	elif [ -f "$SD/data/wpa_supplicant.conf" ]; then
		wifi on >> "$LOG" 2>&1 &
	elif [ -f "$SD/data/wifi-powersave" ]; then
		wifi powersave "$(cat "$SD/data/wifi-powersave")" >> "$LOG" 2>&1
	fi
fi

e5-taskd -k "${MENU_KEY:-56}" -c "$HOME/e5-taskd.conf" ${TASKD_OPTS--g} >> "$LOG" 2>&1 &
taskd=$!

# give up after 5 quick failures in a row
quick=0
while :; do
	t=$(cut -d. -f1 /proc/uptime)
	e5-launcher -r "$SD/menu" < "/dev/$vt" >> "$LOG" 2>&1
	rc=$?
	echo "e5-launcher exit $rc" >> "$LOG"
	[ "$rc" -eq 0 ] && break
	if [ $(( $(cut -d. -f1 /proc/uptime) - t )) -lt 5 ]; then quick=$((quick + 1)); else quick=0; fi
	if [ "$quick" -ge 5 ]; then
		echo "5 quick failures, giving up (see $LOG)"
		break
	fi
	sleep 1
done

kill "$taskd" 2>/dev/null           # gives the console back
wait "$taskd" 2>/dev/null
