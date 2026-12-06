// What we expect Chrome to give for BT.2020 PQ limited-range codes: PQ to
// nits, over 203 (BT.2408's reference white), BT.2020 to BT.709 primaries,
// then the sRGB curve, extended past 1.
export function pqToNits(e) {
  const m1 = 2610 / 16384, m2 = 2523 / 4096 * 128, c1 = 3424 / 4096, c2 = 2413 / 4096 * 32, c3 = 2392 / 4096 * 32
  const p = Math.pow(Math.max(e, 0), 1 / m2)
  return 10000 * Math.pow(Math.max(p - c1, 0) / (c2 - c3 * p), 1 / m1)
}
const srgb = (v) => Math.sign(v) * (Math.abs(v) <= 0.0031308 ? 12.92 * Math.abs(v) : 1.055 * Math.pow(Math.abs(v), 1 / 2.4) - 0.055)
export function chrome(yc, cbc, crc, white = 203) {
  const y = (yc - 64) / 876, cb = (cbc - 512) / 896, cr = (crc - 512) / 896
  const r = y + 1.4746 * cr, g = y - 0.164553 * cb - 0.571353 * cr, b = y + 1.8814 * cb
  const [R, G, B] = [r, g, b].map((v) => pqToNits(v) / white)
  return [1.660491 * R - 0.587641 * G - 0.07285 * B, -0.12455 * R + 1.1329 * G - 0.008349 * B, -0.018151 * R - 0.100579 * G + 1.11873 * B].map(srgb)
}

// A frame tagged BT.709 SDR (as Chrome tags Dolby Vision 5): back from what
// WebGPU gives to the stream's own 10-bit codes, if Chrome only applies the
// BT.709 matrix, limited range, with the sRGB curve (or none).
const unsrgb = (v) => (v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4))
export function codesFrom709(rgb, curve) {
  let [r, g, b] = rgb
  if (curve === 'srgb-to-bt709') {
    // linear from sRGB, then BT.709's own OETF
    const oetf = (L) => (L < 0.018 ? 4.5 * L : 1.099 * Math.pow(L, 0.45) - 0.099)
    ;[r, g, b] = [r, g, b].map((v) => oetf(unsrgb(v)))
  }
  const y = 0.2126 * r + 0.7152 * g + 0.0722 * b
  const cb = (b - y) / 1.8556, cr = (r - y) / 1.5748
  return [y * 876 + 64, cb * 896 + 512, cr * 896 + 512]
}
