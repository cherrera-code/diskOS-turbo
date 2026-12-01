#!/bin/sh
# On-device check of the cover/lyrics overlay. Changes the queue (restore it after).
# Usage: lyricsui.sh SYNCED_URI PLAIN_URI NO_LYRICS_URI [OUT] [SHOT_URI...]
M="mpc -h /run/mpd.sock"
SYNCED=$1
PLAIN=$2
NONE=$3
OUT=${4:-/dev/stdout}
shift 4
ui() { discfw ui "$@" > /dev/null; sleep 0.8; }
field() { discfw ui state | tr ' ' '\n' | sed -n "s/^$1=//p"; }
esc() { printf '%s' "$1" | sed 's/%/%25/g; s/ /%20/g'; }
log() { echo "$*" >> "$OUT"; }
check() { [ "$2" = "$3" ] && log "PASS $1" || log "FAIL $1: got '$2', want '$3'"; }
play() {
	$M -q stop
	$M -q clear
	$M -q add "$1"
	$M -q play
	i=0
	want=$(esc "$1")
	while [ "$(field lyrics)" = -2 ] || [ "$(field uri)" != "$want" ]; do
		sleep 0.2
		i=$((i + 1))
		[ $i -le 50 ] || break
	done
}
cpu() { top -b -n 2 -d "$1" | grep -E "/usr/bin/discui$" | tail -1; }

: > "$OUT"
discfw screen on > /dev/null
discfw screen unlock > /dev/null
sleep 0.5
ui goto nowplaying
play "$SYNCED"
sleep 2
ui tap 180 150
check "tap on the cover opens the overlay" "$(field modal)" 1
[ "$(field cvpage)" = 1 ] || ui swipe 300 180 60 180 300
check "swipe shows the lyrics page" "$(field cvpage)" 1
sleep 2
l1=$(field lyrline)
discfw ui shot /tmp/shot_synced.png > /dev/null
log "CPU discui while following (5 s): $(cpu 5)"
l2=$(field lyrline)
log "INFO highlighted line $l1 -> $l2, elapsed $(field elapsed) ms"
[ "$l2" -gt "$l1" ] 2> /dev/null && log "PASS current line follows playback" || log "FAIL current line follows playback: $l1 -> $l2"
ui swipe 180 5 180 200 300
check "shade blocked over the overlay" "$(field shade) $(field modal)" "0 1"
e0=$(field elapsed)
ui hold 180 180 900
sleep 1
e1=$(field elapsed)
log "INFO hold on the centre line: elapsed $e0 -> $e1 ms"
discfw screen off > /dev/null
sleep 2
log "CPU discui with the screen off (5 s): $(cpu 5)"
discfw screen on > /dev/null
discfw screen unlock > /dev/null
sleep 1
check "overlay survives screen off/on" "$(field modal) $(field cvpage)" "1 1"
play "$PLAIN"
sleep 1
check "next song keeps the lyrics page" "$(field cvpage) $(field synced)" "1 0"
discfw ui shot /tmp/shot_plain.png > /dev/null
play "$NONE"
sleep 1
check "song without lyrics shows the cover" "$(field cvpage) $(field modal)" "0 1"
ui swipe 300 180 60 180 300
check "no swipe without lyrics" "$(field cvpage)" 0
ui tap 180 180
check "tap closes" "$(field modal)" 0
n=0
for u in "$@"; do
	n=$((n + 1))
	play "$u"
	ui tap 180 150
	[ "$(field cvpage)" = 1 ] || ui swipe 300 180 60 180 300
	discfw ui shot "/tmp/shot_$n.png" > /dev/null
	log "INFO shot $n: $(field lyrsrc) $(field lyrcs) page $(field cvpage)"
	discfw ui back > /dev/null
	sleep 0.5
done
check "back closes" "$(field modal)" 0
echo DONE >> "$OUT"
