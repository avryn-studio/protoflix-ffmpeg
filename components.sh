# The parts of FFmpeg ProtoFlix builds, and nothing else (step I of PLAN.md).
# Sourced by build.sh. Fewer parts is less code facing hostile files and the
# network, and a smaller program. Kept here:
#   - what the server asks for (encoders, muxers, filters, protocols), as
#     listed from its code on 2026-11-13, and what its tests and our benches
#     use;
#   - what a media library may hold, to read it: the containers of the
#     server's own list for older FFmpeg (platform/mediaexec/input.go), and the
#     codecs those carry, old ones included (AVI, RealMedia, WMV);
#   - every parser, bitstream filter and hardware decoder: small, and FFmpeg
#     inserts them by itself.
#   - the wider set of 2026-11-30 (owner's choice: play what a library may
#     hold, harden rather than remove): TV recordings (WTV, TiVo, MythTV, PVA,
#     DTS and AC-3 in WAV), DSD in DFF, MiniDisc and Sony ATRAC, TAK, Shorten,
#     old QuickTime and AVI codecs, captures (Fraps, Lagarith, MagicYUV,
#     TechSmith, CineForm), RealMedia HD, Bink and Smacker, old phone voice
#     codecs. The old and risky decoders are fuzzed (fuzz/decoders.sh) and run
#     confined like every decoder.
# Left out: decoders and demuxers of game assets, old computers and formats
# no library holds (README, « Plus de formats lus »); anything that needs a
# library we do not ship (tracker music, Audible, DVD menus, DASH);
# network protocols other than live TV's;
# capture devices (lavfi is one only by name: the test pictures of the
# server's startup tests).
#
# Names may be patterns (pcm_*). configure warns on a name that matches
# nothing: build.sh stops then.

FF_DEMUXERS="matroska mov avi mpegts mpegtsraw mpegps mpegvideo asf flv ogg nut mxf dv rm ivf obu av1 \
h264 hevc vvc m4v vc1 mp3 flac wav w64 aac ac3 eac3 dts dtshd truehd mlp aiff ape wv dsf tta mpc mpc8 amr \
amrnb amrwb au caf xwma tak shorten iff wsd oma aea vqf qcp loas spdif \
wtv ty nuv pva dhav nsv ivr bink smacker \
image2 image_jpeg_pipe image_png_pipe image_webp_pipe image_bmp_pipe image_tiff_pipe image_gif_pipe gif \
srt ass webvtt microdvd subviewer subviewer1 sami mpl2 pjs realtext stl jacosub vplayer lrc sup vobsub scc \
aqtitle mpsub mcc \
hls rtsp sdp rtp rawvideo ffmetadata yuv4mpegpipe concat"

FF_DECODERS="h264 hevc vvc av1 libdav1d vp3 vp5 vp6 vp6a vp6f vp8 vp9 theora \
mpeg1video mpeg2video mpeg4 msmpeg4v1 msmpeg4v2 msmpeg4v3 wmv1 wmv2 wmv3 wmv3image vc1 vc1image \
h261 h263 h263i h263p flv rv10 rv20 rv30 rv40 rv60 svq1 svq3 cinepak indeo2 indeo3 indeo4 indeo5 msvideo1 msrle qtrle \
mjpeg mjpegb sp5x amv prores dnxhd dvvideo ffv1 ffvhuff huffyuv utvideo rawvideo v210 apv cfhd aic dirac cavs \
rpza smc eightbps qdraw truemotion1 truemotion2 tscc tscc2 fraps lagarith magicyuv zmbv flashsv flashsv2 \
mss1 mss2 nuv bink smacker \
png apng gif bmp tiff webp jpeg2000 jpegls targa \
*_v4l2m2m av1_bigocean wrapped_avframe \
aac aac_fixed aac_latm ac3 ac3_fixed eac3 dca truehd mlp flac alac mp1 mp1float mp2 mp2float mp3 mp3float \
mp3adu mp3adufloat mp3on4 mp3on4float opus vorbis wmav1 wmav2 wmapro wmalossless wmavoice ape wavpack tta \
dsd_lsbf dsd_msbf dsd_lsbf_planar dsd_msbf_planar amrnb amrwb cook ra_144 ra_288 ralf atrac3 atrac3p \
mpc7 mpc8 qdm2 nellymoser sipr gsm gsm_ms adpcm_g722 g723_1 adpcm_g726 g729 shorten tak als s302m speex \
atrac1 atrac3al atrac3pal dst qcelp evrc dvaudio mace3 mace6 qdmc imc iac truespeech twinvq adpcm_g726le \
binkaudio_dct binkaudio_rdft smackaud adpcm_ima_amv adpcm_ima_dk3 adpcm_ima_dk4 \
adpcm_ms adpcm_ima_wav adpcm_ima_qt adpcm_swf pcm_* \
subrip srt ass ssa webvtt movtext dvdsub pgssub dvbsub microdvd subviewer subviewer1 \
sami mpl2 pjs realtext stl jacosub vplayer text ccaption xsub"

FF_ENCODERS="libx264 libx265 aac h264_vaapi hevc_vaapi h264_v4l2m2m hevc_v4l2m2m \
h264_nvenc hevc_nvenc h264_nvenc11 hevc_nvenc11 h264_vulkan hevc_vulkan h264_qsv hevc_qsv h264_amf \
webvtt subrip srt ass ssa movtext dvdsub mjpeg png wrapped_avframe rawvideo ffv1 flac ac3 \
pcm_s16le pcm_s24le pcm_f32le libmp3lame libvorbis"

FF_MUXERS="hls mp4 mov ipod matroska webm mpegts null webvtt srt ass framecrc framemd5 image2 image2pipe \
chromaprint mp3 flac ogg rawvideo nut yuv4mpegpipe adts"

FF_FILTERS="null anull copy format aformat setparams setpts asetpts \
settb asettb setsar setdar split asplit trim atrim fps loop tile select aselect \
ass subtitles scale zscale crop pad transpose hflip vflip rotate overlay yadif bwdif tinterlace fieldorder \
tonemap lut3d tonemap_protoflix scale_g2d \
hwupload hwdownload hwmap overlay_cuda overlay_vaapi overlay_vulkan scale_vaapi procamp_vaapi tonemap_vaapi deinterlace_vaapi scale_cuda tonemap_protoflix_cuda \
scale_vulkan tonemap_protoflix_vulkan \
aresample alimiter volume pan amix silencedetect astats ebur128 \
showinfo signalstats metadata ametadata psnr ssim vstack hstack extractplanes lut \
testsrc2 color sine aevalsrc anullsrc concat"

# https and tls: live TV channels served over https (OpenSSL, build.sh).
FF_PROTOCOLS="file pipe fd http https tls tcp udp rtp crypto"

# The hardware decoders are all built, but for Vulkan's that are compute
# shaders, not the card's video block: formats of studios (APV, DPX, FFV1,
# ProRes), whose shaders Debian 12's glslang does not compile.
FF_NO_HWACCELS="apv_vulkan dpx_vulkan ffv1_vulkan prores_vulkan prores_raw_vulkan"

# configure's options, one per component.
ff_components() {
	set -f # pcm_*, *_v4l2m2m: patterns for configure, not for the shell
	printf -- '--disable-everything --enable-parsers --enable-bsfs --enable-hwaccels --enable-indev=lavfi'
	for n in $FF_NO_HWACCELS; do printf -- ' --disable-hwaccel=%s' "$n"; done
	for n in $FF_DEMUXERS; do printf -- ' --enable-demuxer=%s' "$n"; done
	for n in $FF_DECODERS; do printf -- ' --enable-decoder=%s' "$n"; done
	for n in $FF_ENCODERS; do printf -- ' --enable-encoder=%s' "$n"; done
	for n in $FF_MUXERS; do printf -- ' --enable-muxer=%s' "$n"; done
	for n in $FF_FILTERS; do printf -- ' --enable-filter=%s' "$n"; done
	for n in $FF_PROTOCOLS; do printf -- ' --enable-protocol=%s' "$n"; done
	set +f
}

# ff_check_filters <config.mak> [names not expected here]: every filter of
# FF_FILTERS is really in the build. configure drops one whose library or
# system is missing without a word, and the server would only find out when
# it asks for it. That the list holds what the server asks for is checked by
# the server's TestEngineFilters.
ff_check_filters() {
	_missing=""
	for n in $FF_FILTERS; do
		case " ${2:-} " in *" $n "*) continue ;; esac
		grep -q "^CONFIG_$(printf %s "$n" | tr 'a-z' 'A-Z')_FILTER=yes" "$1" || _missing="$_missing $n"
	done
	[ -z "$_missing" ] || { echo "filtres non activés :$_missing" >&2; return 1; }
}
