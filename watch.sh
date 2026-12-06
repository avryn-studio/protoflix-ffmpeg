#!/bin/sh
# The security watch of ProtoFlix's FFmpeg (step I of PLAN.md, ADR 0041: a
# fix within 7 days). Says what is newer than what the release carries:
#   - FFmpeg: a point release of the same branch (9.0.x), one its release
#     branch is preparing, or a newer branch;
#   - dav1d, chromaprint: a newer release;
#   - x264: new commits on its stable branch;
#   - Intel's VA driver and what goes with it (ADR 0054);
#   - for the decoders the Android apps carry (apps/ffmpeg-audio, ADR 0042):
#     Media3, whose FFmpeg extension is built and shipped, and the NDK that
#     compiles them (a point release of the same NDK, or a newer one);
#   - the Debian 12 libraries next to the program (BUNDLED.txt): a newer
#     version in Debian, security updates included. Needs apt, on Debian 12,
#     with bookworm-security in its sources (a bare chroot lacks it);
#     skipped, with a note, on another system.
#
#   sh watch.sh [BUNDLED.txt of the release]
#
# Prints one line per thing to look at, nothing when all is current; exits 1
# when something is newer, so that a scheduled run can raise it, and 2 when
# a source could not be read: a watch that cannot see must not pass for one
# that saw nothing (deploy/systemd/protoflix-ffmpeg-watch.timer runs it
# daily, audit V1 12.3).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
APPS=$HERE/../../apps/ffmpeg-audio/build.sh
# Kept apart: the loops below reuse the positional parameters (set --), which
# made the Debian check read a repository name instead of this file.
BUNDLED=${1:-}
pin() { sed -n "s/^$1=//p" "${2:-$HERE/build.sh}" | head -1; }
FFMPEG=$(pin VERSION)
# A branch head is pinned as <next point release>-dev-<commit> (build.sh):
# it counts as that release, and is replaced as soon as the release is out.
case $FFMPEG in *-dev-*) dev=${FFMPEG%%-dev-*} ;; *) dev="" ;; esac
ours=${dev:-$FFMPEG}
DAV1D=$(pin DAV1D)
X264=$(pin X264)
get() { curl -fsSL --retry 3 --connect-timeout 30 "$1"; }
newer=0
blind=0
say() { echo "$*"; newer=1; }
# A source that gave nothing: said on stderr, and the run fails (exit 2).
unread() { echo "lecture impossible : $*" >&2; blind=1; }

# FFmpeg: the release listing, newest of the same major.minor, and any newer.
branch=${ours%.*}
latest=$(get https://ffmpeg.org/releases/ | grep -oE "ffmpeg-[0-9]+\.[0-9]+(\.[0-9]+)?\.tar\.xz\"" |
	sed 's/^ffmpeg-//; s/\.tar\.xz"$//' | sort -uV)
[ -n "$latest" ] || unread "les versions de FFmpeg (ffmpeg.org/releases)"
point=$(echo "$latest" | grep -E "^$(echo "$branch" | sed 's/\./\\./')(\.|$)" | tail -1)
if [ -n "$dev" ]; then
	[ -n "$point" ] && [ "$(printf '%s\n%s\n' "$dev" "$point" | sort -V | tail -1)" = "$point" ] &&
		say "FFmpeg $point est sorti (nous : la tête de release/$branch, $FFMPEG) : reprendre l'archive signée"
elif [ -n "$point" ] && [ "$point" != "$ours" ] &&
	[ "$(printf '%s\n%s\n' "$ours" "$point" | sort -V | tail -1)" = "$point" ]; then
	say "FFmpeg $point est sorti (nous : $FFMPEG) : version corrective de la même branche, à prendre"
fi
# The release branch announces its next point release (RELEASE) days before
# the archive: its fixes are then known and can be prepared (9.0.3 on
# 2026-11-27, with a thousand fixes since 9.0.2).
next=$(get "https://raw.githubusercontent.com/FFmpeg/FFmpeg/release/$branch/RELEASE" 2>/dev/null | head -1 || true)
[ -n "$next" ] && [ "$next" != "$ours" ] && [ "$next" != "$point" ] &&
	[ "$(printf '%s\n%s\n' "$ours" "$next" | sort -V | tail -1)" = "$next" ] &&
	say "FFmpeg $next en préparation sur release/$branch (nous : $FFMPEG) : préparer les correctifs, l'archive suivra"
top=$(echo "$latest" | tail -1)
[ "$(printf '%s\n%s\n' "$ours" "$top" | sort -V | tail -1)" != "$ours" ] && [ "$top" != "$point" ] &&
	say "FFmpeg $top existe (nous : $FFMPEG) : nouvelle branche, à évaluer"

# dav1d: the newest folder of the download site.
d=$(get https://downloads.videolan.org/pub/videolan/dav1d/ | grep -oE 'href="[0-9]+\.[0-9]+\.[0-9]+/"' |
	sed 's/href="//; s/\/"//' | sort -V | tail -1)
[ -n "$d" ] || unread "les versions de dav1d"
[ -n "$d" ] && [ "$d" != "$DAV1D" ] && say "dav1d $d est sorti (nous : $DAV1D)"

# Intel's VA driver, gmmlib, libva, libvpl and the QSV runtime (ADR 0054):
# their newest GitHub releases (gmmlib publishes tags only).
latest_tag() { get "https://api.github.com/repos/$1/$2" | grep -oE "\"$3\": *\"[^\"]*\"" | head -1 | sed 's/.*: *"//; s/"$//'; }
# Chromaprint (built here, statically) too.
for r in "intel/media-driver releases/latest tag_name intel-media- IHD" "intel/gmmlib tags name intel-gmmlib- GMMLIB" \
	"intel/libva releases/latest tag_name - LIBVA" "intel/libvpl releases/latest tag_name v VPL" \
	"intel/vpl-gpu-rt releases/latest tag_name intel-onevpl- VPLRT" \
	"acoustid/chromaprint releases/latest tag_name v CHROMAPRINT"; do
	set -- $r
	prefix=$4
	[ "$prefix" = - ] && prefix=""
	want=$(pin "$5")
	v=$(latest_tag "$1" "$2" "$3" || true)
	v=${v#"$prefix"}
	[ -n "$v" ] || { unread "la dernière version de $1"; continue; }
	[ "$v" != "$want" ] && say "$1 $v est sorti (nous : $want)"
done

# Media3 (the apps' FFmpeg extension, apps/ffmpeg-audio/build.sh): its newest
# release, release candidates left out (GitHub does not mark them: 1.12.0-rc01
# was its "latest" on 2026-11-30).
if [ -f "$APPS" ]; then
	want=$(pin MEDIA3_VERSION "$APPS")
	v=$(get "https://api.github.com/repos/androidx/media/releases?per_page=50" 2>/dev/null |
		grep -oE '"tag_name": *"[0-9]+\.[0-9]+\.[0-9]+"' | sed 's/.*"\([0-9.]*\)"$/\1/' | sort -uV | tail -1 || true)
	[ -n "$v" ] || unread "les versions de Media3 (github.com/androidx/media)"
	[ -n "$v" ] && [ "$v" != "$want" ] && [ "$(printf '%s\n%s\n' "$want" "$v" | sort -V | tail -1)" = "$v" ] &&
		say "Media3 $v est sorti (nous : $want)"
fi

# The NDK: its GitHub releases (r27c...), betas left out. A point release of
# ours (r27d) is to take; a newer NDK is to evaluate.
if [ -f "$APPS" ]; then
	ndk=$(pin NDK "$APPS")
	ndk=${ndk#android-ndk-}
	tags=$(get "https://api.github.com/repos/android/ndk/releases?per_page=50" 2>/dev/null |
		grep -oE '"tag_name": *"r[0-9]+[a-z]?"' | sed 's/.*"\(r[0-9]*[a-z]*\)"$/\1/' | sort -uV || true)
	if [ -z "$tags" ]; then
		unread "les versions du NDK (github.com/android/ndk)"
	else
		major=$(echo "$ndk" | sed 's/[a-z]*$//')
		same=$(echo "$tags" | grep -E "^$major[a-z]?$" | tail -1 || true)
		top=$(echo "$tags" | tail -1)
		[ -n "$same" ] && [ "$same" != "$ndk" ] &&
			[ "$(printf '%s\n%s\n' "$ndk" "$same" | sort -V | tail -1)" = "$same" ] &&
			say "NDK $same est sorti (nous : $ndk) : version corrective, à prendre"
		[ "$top" != "$same" ] && [ "$(printf '%s\n%s\n' "$ndk" "$top" | sort -V | tail -1)" = "$top" ] &&
			say "NDK $top existe (nous : $ndk) : nouvelle version, à évaluer"
	fi
else
	unread "$APPS (où Media3 et le NDK sont épinglés)"
fi

# x264: the head of its stable branch.
h=$(get "https://code.videolan.org/api/v4/projects/videolan%2Fx264/repository/branches/stable" |
	grep -oE '"id":"[0-9a-f]{40}"' | head -1 | sed 's/"id":"//; s/"//')
[ -n "$h" ] || unread "la branche stable d'x264"
[ -n "$h" ] && [ "$h" != "$X264" ] && say "x264 : la branche stable est à $h (nous : $X264)"

# Debian libraries: the version carried against apt's candidate.
if [ -n "$BUNDLED" ] && ! grep -qs '^VERSION_CODENAME=bookworm' /etc/os-release; then
	echo "bibliothèques jointes non vérifiées : il faut l'apt de Debian 12" >&2
elif [ -n "$BUNDLED" ] && command -v apt-cache >/dev/null; then
	libs=$(sed -n 's/^  \([^ ]*\) \(.*\)$/\1 \2/p' "$BUNDLED" | while read -r p v; do
		c=$(apt-cache policy "$p" 2>/dev/null | sed -n 's/^ *Candidate: //p')
		if [ -n "$c" ] && [ "$c" != "(none)" ] && dpkg --compare-versions "$c" gt "$v"; then
			echo "$p $c dans Debian (nous : $v)"
		fi
	done)
	[ -n "$libs" ] && say "$libs"
fi
[ $blind = 1 ] && exit 2
exit $newer
