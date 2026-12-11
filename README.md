<h1 align="center">ProtoFlix FFmpeg</h1>

<p align="center">
  The FFmpeg build shipped with <a href="https://protoflix.club/en/">ProtoFlix</a>, the self-hosted media server: a pinned FFmpeg release plus a small set of our own changes.<br>
  <a href="https://github.com/avryn-studio/protoflix"><b>Main repository</b></a> ·
  <a href="https://protoflix.club/en/bench/">Benchmarks</a> ·
  <a href="#en-français">Français</a>
</p>

---

This repository is a **read-only mirror** of [`engine/ffmpeg/`](https://github.com/avryn-studio/protoflix/tree/main/engine/ffmpeg) in the ProtoFlix repository, published on its own so FFmpeg users and developers can find, build and reuse these changes. Issues and pull requests go to the [main repository](https://github.com/avryn-studio/protoflix).

## What is in it

| Path | What it does |
|---|---|
| `build.sh` | Builds FFmpeg 9.1 (archive checked by hash and signature) with our filters and patches, plus chromaprint, dav1d and x264 built statically. The version reports itself as `9.1-protoflix`. |
| `components.sh` | The only parts of FFmpeg that are built: what the server asks for, and what reads a library of films, shows and music. |
| `bundle.sh` | Turns that build into the folder shipped in ProtoFlix releases, with its libraries beside it. |
| `filters/` | `tonemap_protoflix`: HDR10 (and Dolby Vision profile 8) to SDR BT.709 in one pass, on the CPU, in CUDA and in Vulkan. |
| `codecs/` | A faster AAC encoder path: the nmr trellis in vectors (SSE2, AVX2, NEON) and band costs without writes. Same output, byte for byte. |
| `patches/` | The changes to FFmpeg itself, one per file (details below). |
| `fuzz/` | Fuzzing of our code under AddressSanitizer. |
| `bench/` | The measurement scripts behind the published figures. |
| `watch*.sh` | Watching for new FFmpeg, dav1d and x264 releases. |

**Patches, by family:**

- `0001`, `0017`, `0018`: register the `tonemap_protoflix` filters. `0002`: `tonemap_vaapi` accepts HDR10 without mastering metadata.
- `0003`–`0014`: Google Tensor (gs101, Pixel 6): V4L2 MFC codecs (10-bit, line pitch, timestamps, end of stream, HDR10 metadata), the `scale_g2d` filter and the `av1_bigocean` AV1 decoder. They build on any Linux and only act where the chip is.
- `0015`, `0080`, `0090`: precise seeking without decoding unreferenced pictures, an adjustable frame queue, resolution switches mid-stream. `0102`, `0103`: a spare process that keeps the Nvidia card open so a seek starts sooner, and a quality switch with its own filter graph.
- `0020`, `0091`: HLS (unbounded `hls_init_time`, a new fMP4 init segment when the encoder changes).
- `0021`–`0035`, `0106`, `0107`: the AAC encoder (nmr coder) on several threads and in vectors, with identical output. `0081`: faster DTS decoding on ARM64, with identical output.
- `0040`–`0050`: HEVC decoding (default weights, prefetched references, fewer `memset`, x86 IDCT from upstream, 10-bit NEON motion compensation).
- `0060`–`0064`: robustness fixes found by fuzzing, and upstream fixes after 9.1.
- `0019`, `0024`, `0070`, `0092`–`0100`: Vulkan, VAAPI interop, zscale, NVDEC, `scale_cuda` and NVENC for older drivers. `0105`: the Vulkan decoder only holds the pictures the stream needs.
- `0101`: V4L2 memory-to-memory buffers (cache hints).

The French notes in [`README.fr.md`](README.fr.md) record every change and every measurement, with its conditions.

## Building

On the distribution it is for (Debian 12 for ProtoFlix releases), with the build dependencies listed at the top of `build.sh`:

```sh
sh build.sh
```

## Licence

FFmpeg is licensed under the **GNU LGPL 2.1 or later** ([`COPYING.LGPLv2.1`](COPYING.LGPLv2.1)). Our patches, filters and codec files follow FFmpeg's licence: each source file carries its notice. The build produced by `build.sh` enables x264 and `--enable-version3`, so **that binary is under the GNU GPL version 3** ([`COPYING.GPLv3`](COPYING.GPLv3)).

Made by [AVRYN](https://avryn.studio), an independent studio in France, largely with Claude, Anthropic's AI model, as a development tool. The rest of ProtoFlix is under the AGPL-3.0 in the [main repository](https://github.com/avryn-studio/protoflix).

---

## En français

Le FFmpeg livré avec [ProtoFlix](https://protoflix.club) : une version officielle figée, plus nos modifications (filtre de tons HDR `tonemap_protoflix`, encodeur AAC plus rapide au même octet près, puce Tensor du Pixel 6, décodage HEVC, NVDEC, Vulkan, correctifs trouvés par fuzzing). Ce dépôt est un miroir en lecture seule de `engine/ffmpeg/` : les tickets et les propositions vont au [dépôt principal](https://github.com/avryn-studio/protoflix). Licence de FFmpeg (LGPL 2.1 ou plus) ; la construction livrée, avec x264, est sous GPL 3. Le détail de chaque modification et de chaque mesure est dans [`README.fr.md`](README.fr.md).
