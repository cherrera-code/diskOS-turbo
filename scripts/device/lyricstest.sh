#!/bin/sh
# On-device lyrics check: plays each listed song and prints what discui found. Leaves the queue changed (restore it).
# Usage: lyricstest.sh LIST [OUT] (one URI per line: card-relative path, or file:///abs/path)
M="mpc -h /run/mpd.sock"
OUT=${2:-/dev/stdout}
field() { discfw ui state | tr ' ' '\n' | sed -n "s/^$1=//p"; }
esc() { printf '%s' "$1" | sed 's/%/%25/g; s/ /%20/g'; }
: > "$OUT"
while IFS= read -r uri; do
	[ -n "$uri" ] || continue
	pidof mpd > /dev/null || { echo "MPD_DOWN" >> "$OUT"; break; }
	$M -q stop
	$M -q clear
	if ! $M -q add "$uri" 2> /dev/null; then
		printf 'MISSING\t%s\n' "$uri" >> "$OUT"
		continue
	fi
	$M -q play
	i=0
	want=$(esc "$uri")
	while [ "$(field lyrics)" = -2 ] || [ "$(field uri)" != "$want" ]; do
		sleep 0.2
		i=$((i + 1))
		[ $i -le 50 ] || break
	done
	s=$(discfw ui state | tr ' ' '\n')
	g() { printf '%s\n' "$s" | sed -n "s/^$1=//p"; }
	first=$(discfw ui lyrics | sed -n '2s/^= [0-9]*\t//p' | wc -c)
	printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$(g lyrics)" "$(g synced)" "$(g lyrsrc)" "$(g lyrcs)" "$(g lyrms)" "$first" "$uri" >> "$OUT"
done < "$1"
echo DONE >> "$OUT"
