#!/bin/sh
# Makes the FFmpeg that ships inside every ProtoFlix release (ADR 0041): the
# build of build.sh, with the libraries it was linked to, in one folder that
# runs on any Linux with this glibc or newer.
#
#   DESTDIR=<root> sh build.sh <work> /opt/ffmpeg     (on the oldest base, Debian 12)
#   sh bundle.sh <root>/opt/ffmpeg <output folder>
#
# The output holds bin/ffmpeg, bin/ffprobe, lib/ and BUNDLED.txt. The programs
# find lib/ by their own place ($ORIGIN), wherever the folder is put.
#
# Some libraries stay the system's, on purpose:
#   - glibc, libstdc++, libgcc_s, libatomic: the system's are always as new;
#   - libva, libva-drm, libdrm: the VA drivers of the machine (Intel, AMD) are
#     built against them, and a bundled libva did not suit them (a static
#     FFmpeg crashed with Debian 12's drivers, 2026-11-09);
#   - zlib, expat: Mesa's VA driver loads them too, and must get the system's;
#   - OpenSSL (libssl, libcrypto): on every Linux ProtoFlix runs on, and its
#     security updates then come with the distribution's.
#
# Except on x86-64, where build.sh builds Intel's VA driver (ADR 0054): with
# VA_DEPS set to its deps folder (<work>/deps), libva and libva-drm come from
# there, with gmmlib and lib/dri/iHD_drv_video.so. AMD's driver stays the
# system's: the server names both folders (LIBVA_DRIVERS_PATH).
set -eu
SRC=${1:?usage: bundle.sh <installed ffmpeg prefix> <out>}
OUT=${2:?usage: bundle.sh <installed ffmpeg prefix> <out>}
# CROSS: built for another architecture (build.sh): its programs do not run
# here, its libraries are found by their ELF headers in the triplet's folders.
CROSS=${CROSS:-}
SYSTEM='^(linux-vdso|ld-linux|libc\.so|libm\.so|libmvec|libpthread|libdl\.so|librt\.so|libresolv|libstdc\+\+|libgcc_s|libatomic|libva\.so|libva-drm|libdrm\.so|libz\.so|libexpat|libssl\.so|libcrypto\.so)'
command -v patchelf >/dev/null || { echo "patchelf est nécessaire" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/bin" "$OUT/lib"
OUT=$(cd "$OUT" && pwd)
cp "$SRC/bin/ffmpeg" "$SRC/bin/ffprobe" "$OUT/bin/"
# Every library the programs reach (ldd follows them all), minus the system's.
if [ -z "$CROSS" ]; then
	for f in "$OUT/bin/ffmpeg" "$OUT/bin/ffprobe"; do ldd "$f"; done | awk '/=> \//{print $1" "$3}' | sort -u |
		while read -r name path; do
			echo "$name" | grep -Eq "$SYSTEM" && continue
			cp -L "$path" "$OUT/lib/$name" # the file itself: a release holds no links
		done
else
	# What ldd does, by hand: each NEEDED entry, found in the triplet's
	# folders, and the entries of what was found, until none is new.
	todo="$OUT/bin/ffmpeg $OUT/bin/ffprobe"
	while [ -n "$todo" ]; do
		next=""
		for f in $todo; do
			for name in $("$CROSS-readelf" -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
				echo "$name" | grep -Eq "$SYSTEM" && continue
				[ -f "$OUT/lib/$name" ] && continue
				path=""
				for dir in "/lib/$CROSS" "/usr/lib/$CROSS"; do
					[ -e "$dir/$name" ] && { path="$dir/$name"; break; }
				done
				[ -n "$path" ] || { echo "$name introuvable pour $CROSS" >&2; exit 1; }
				cp -L "$path" "$OUT/lib/$name"
				next="$next $OUT/lib/$name"
			done
		done
		todo=$next
	done
fi
VA_DEPS=${VA_DEPS:-}
if [ -n "$VA_DEPS" ] && [ -f "$VA_DEPS/lib/dri/iHD_drv_video.so" ]; then
	for name in libva.so.2 libva-drm.so.2 libigdgmm.so.12 libvpl.so.2 libmfx-gen.so.1.2; do
		cp -L "$VA_DEPS/lib/$name" "$OUT/lib/$name"
	done
	mkdir -p "$OUT/lib/dri"
	cp -L "$VA_DEPS/lib/dri/iHD_drv_video.so" "$OUT/lib/dri/"
	patchelf --set-rpath '$ORIGIN/..' "$OUT/lib/dri/iHD_drv_video.so"
	# Built with its symbols: 580 MB for the driver alone, 45 MB without.
	strip --strip-unneeded "$OUT/lib/dri/iHD_drv_video.so" "$OUT/lib/libva.so.2" "$OUT/lib/libva-drm.so.2" "$OUT/lib/libigdgmm.so.12" "$OUT/lib/libvpl.so.2" "$OUT/lib/libmfx-gen.so.1.2"
fi
for f in "$OUT/lib"/*; do [ -f "$f" ] && patchelf --set-rpath '$ORIGIN' "$f"; done
for f in "$OUT/bin"/*; do patchelf --set-rpath '$ORIGIN/../lib' "$f"; done
chmod 755 "$OUT/bin"/* && find "$OUT/lib" -type f -exec chmod 644 {} + && find "$OUT/lib" -type d -exec chmod 755 {} +

if [ -n "$CROSS" ]; then
	# Not run here: checked on the target (the server's own startup tests).
	{
		echo "FFmpeg: $(strings "$OUT/bin/ffmpeg" | grep -m1 -oE "^[0-9]+\.[0-9]+(\.[0-9]+)?(-dev-[0-9a-f]+)?-protoflix") for $CROSS"
		echo "Built on: $(. /etc/os-release && echo "$PRETTY_NAME"), cross-compiled; glibc of the target $(dpkg-query -W -f='${Version}' "libc6:${CROSS%%-*}" 2>/dev/null || dpkg-query -W -f='${Version}' libc6:arm64)"
		echo "Libraries (Debian packages, sources with: apt-get source <package>=<version>):"
		for f in "$OUT/lib"/*; do
			for dir in "/lib/$CROSS" "/usr/lib/$CROSS"; do
				[ -e "$dir/$(basename "$f")" ] && { dpkg -S "$(readlink -f "$dir/$(basename "$f")")" 2>/dev/null | sed 's/: .*//' | head -1; break; }
			done
		done | sort -u | while read -r p; do echo "  $p $(dpkg-query -W -f='${Version}' "$p")"; done
	} >"$OUT/BUNDLED.txt"
	du -sh "$OUT" | cut -f1
	exit 0
fi
# Proof that nothing comes from the build system any more: run with the lib
# folder hidden from the usual places, and look where each library resolves.
if ldd "$OUT/bin/ffmpeg" | awk '/=> \//{print $1" "$3}' | grep -Ev "$SYSTEM" | grep -v " $OUT/bin/../lib/"; then
	echo "des bibliothèques viennent encore du système de construction" >&2
	exit 1
fi
# Intel's driver and QSV's runtime are opened at run time (dlopen): their own
# libraries are checked too, each must be ours or the system's.
for f in "$OUT/lib/dri/iHD_drv_video.so" "$OUT/lib/libmfx-gen.so.1.2"; do
	[ -f "$f" ] || continue
	if ldd "$f" | awk '/=> \//{print $1" "$3}' | grep -Ev "$SYSTEM" | grep -v " $OUT/lib/" | grep -v " $OUT/lib/dri/../"; then
		echo "$(basename "$f") prend des bibliothèques du système de construction" >&2
		exit 1
	fi
	if ldd "$f" | grep -q "not found"; then
		echo "$(basename "$f") : bibliothèques introuvables : $(ldd "$f" | grep "not found" | tr -s ' \n' ' ')" >&2
		exit 1
	fi
done
"$OUT/bin/ffmpeg" -hide_banner -version | head -1
"$OUT/bin/ffmpeg" -hide_banner -filters 2>/dev/null | grep -q " tonemap_protoflix " || { echo "tonemap_protoflix absent" >&2; exit 1; }

# What came from where, for the licences and the sources to publish.
{
	echo "FFmpeg: $("$OUT/bin/ffmpeg" -hide_banner -version | head -1)"
	echo "Built on: $(. /etc/os-release && echo "$PRETTY_NAME"), glibc $(ldd --version | head -1 | awk '{print $NF}')"
	echo "Libraries (Debian packages, sources with: apt-get source <package>=<version>):"
	for f in "$OUT/lib"/*; do
		name=$(basename "$f")
		lib=$(ldconfig -p | awk -v n="$name" '$1==n{print $NF; exit}')
		[ -n "$lib" ] && dpkg -S "$(readlink -f "$lib")" 2>/dev/null | sed "s/: .*//" | head -1
	done | sort -u | while read -r p; do echo "  $p $(dpkg-query -W -f='${Version}' "$p")"; done
	if [ -d "$OUT/lib/dri" ]; then
		echo "Built here from their sources (ADR 0054, archives with the FFmpeg sources):"
		# libva's pkg-config gives the VA-API version, gmmlib's its library's:
		# the releases themselves are in build.sh (LIBVA, GMMLIB).
		echo "  libva for VA-API $(PKG_CONFIG_PATH=$VA_DEPS/lib/pkgconfig pkg-config --modversion libva | cut -d. -f1-2)"
		echo "  gmmlib (libigdgmm $(PKG_CONFIG_PATH=$VA_DEPS/lib/pkgconfig pkg-config --modversion igdgmm))"
		echo "  libvpl (oneVPL) $(PKG_CONFIG_PATH=$VA_DEPS/lib/pkgconfig pkg-config --modversion vpl), runtime libmfx-gen"
		echo "  intel-media-driver $(strings "$OUT/lib/dri/iHD_drv_video.so" | grep -m1 -oE "Intel iHD driver[^-]*- [0-9][0-9.]*" | awk '{print $NF}')"
	fi
} >"$OUT/BUNDLED.txt"
du -sh "$OUT" | cut -f1
