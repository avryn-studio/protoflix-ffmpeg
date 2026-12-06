#!/bin/sh
# Mails what the FFmpeg watch found (protoflix-ffmpeg-watch-mail.service, run
# on the watch's failure): its lines, read back from its state file.
#
#   WATCH_MAIL_TO=address sh watch-mail.sh STATE_FILE
set -eu
STATE=$1
: "${WATCH_MAIL_TO:?WATCH_MAIL_TO is not set}"
case $WATCH_MAIL_TO in *[!A-Za-z0-9.@+_-]*) echo "watch-mail: odd address" >&2; exit 1 ;; esac
# The lines of the JSON array, unescaped (watch-run.sh escapes \ and ").
lines=$(sed -n 's/.*"lines":\[\(.*\)\]}.*/\1/p' "$STATE" | sed 's/","/\n/g; s/^"//; s/"$//; s/\\"/"/g; s/\\\\/\\/g')
code=$(sed -n 's/.*"code":\([0-9]*\).*/\1/p' "$STATE")
case $code in
1) subject="Veille FFmpeg : une nouvelle version à prendre" ;;
2) subject="Veille FFmpeg : une source n'a pas pu être lue" ;;
*) subject="Veille FFmpeg : échec ($code)" ;;
esac
{
	printf 'To: %s\n' "$WATCH_MAIL_TO"
	printf 'Subject: =?utf-8?B?%s?=\n' "$(printf '[ProtoFlix] %s' "$subject" | base64 | tr -d '\n')"
	printf 'MIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\nContent-Transfer-Encoding: 8bit\n\n'
	echo "La veille quotidienne de FFmpeg (ADR 0041 : une correction sous 7 jours) a trouvé :"
	echo
	printf '%s\n' "$lines"
	echo
	echo "Détail : journalctl -u protoflix-ffmpeg-watch, sur le serveur OVH."
} | /usr/sbin/sendmail -t
