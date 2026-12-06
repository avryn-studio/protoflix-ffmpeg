#!/bin/sh
# Runs watch.sh for the daily timer (deploy/systemd/protoflix-ffmpeg-watch.*)
# and keeps what it said in a small JSON file, for the mail sent on failure
# and for the status page of the site (pfclub, PFCLUB_FFMPEG_WATCH).
#
#   sh watch-run.sh STATE_FILE [BUNDLED.txt]
#
# Exits as watch.sh does: 0 all current, 1 something newer, 2 a source could
# not be read; the unit then fails, and OnFailure= sends the mail.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
STATE=$1
shift
OUT=$(sh "$HERE/watch.sh" "$@" 2>&1)
CODE=$?
# JSON by hand: the lines are the watch's own French sentences; quotes and
# backslashes are escaped, control characters dropped.
LINES=$(printf '%s\n' "$OUT" | sed '/^$/d' | tr -d '\000-\011\013-\037' |
	sed 's/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$/"/' | paste -sd, -)
TMP=$STATE.tmp
printf '{"checked":"%s","code":%d,"lines":[%s]}\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$CODE" "$LINES" > "$TMP" &&
	chmod 0644 "$TMP" && mv -f "$TMP" "$STATE"
printf '%s\n' "$OUT"
exit $CODE
