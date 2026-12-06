// A minimal fragmented MP4 reader: the video track's decoder configuration
// and its samples, as FFmpeg's HLS fMP4 and -movflags frag_keyframe write
// them. No dependency.

function boxes(dv, start, end) {
  const out = []
  let p = start
  while (p + 8 <= end) {
    let size = dv.getUint32(p)
    const type = String.fromCharCode(dv.getUint8(p + 4), dv.getUint8(p + 5), dv.getUint8(p + 6), dv.getUint8(p + 7))
    let hdr = 8
    if (size === 1) {
      size = Number(dv.getBigUint64(p + 8))
      hdr = 16
    } else if (size === 0) size = end - p
    if (size < hdr || p + size > end) break
    out.push({ type, start: p, end: p + size, body: p + hdr })
    p += size
  }
  return out
}

const find = (list, type) => list.find((b) => b.type === type)
const child = (dv, box, type, skip = 0) => find(boxes(dv, box.body + skip, box.end), type)

function reverseBits32(v) {
  let r = 0
  for (let i = 0; i < 32; i++) {
    r = (r << 1) | (v & 1)
    v >>>= 1
  }
  return r >>> 0
}

// RFC 6381 codec string from an hvcC box.
function hevcCodec(dv, p, prefix) {
  const b1 = dv.getUint8(p + 1)
  const space = b1 >> 6, tier = (b1 >> 5) & 1, profile = b1 & 31
  const compat = reverseBits32(dv.getUint32(p + 2))
  const cons = []
  for (let i = 0; i < 6; i++) cons.push(dv.getUint8(p + 6 + i))
  while (cons.length && cons[cons.length - 1] === 0) cons.pop()
  const level = dv.getUint8(p + 12)
  let s = `${prefix}.${['', 'A', 'B', 'C'][space]}${profile}.${compat.toString(16)}.${tier ? 'H' : 'L'}${level}`
  for (const c of cons) s += '.' + c.toString(16).toUpperCase()
  return s
}

export function parseInit(buf) {
  const dv = new DataView(buf)
  const top = boxes(dv, 0, buf.byteLength)
  const moov = find(top, 'moov')
  if (!moov) throw new Error('no moov')
  const trex = {}
  const mvex = child(dv, moov, 'mvex')
  if (mvex) for (const b of boxes(dv, mvex.body, mvex.end)) if (b.type === 'trex') {
    trex[dv.getUint32(b.body + 4)] = { dur: dv.getUint32(b.body + 12), size: dv.getUint32(b.body + 16), flags: dv.getUint32(b.body + 20) }
  }
  for (const trak of boxes(dv, moov.body, moov.end).filter((b) => b.type === 'trak')) {
    const tkhd = child(dv, trak, 'tkhd')
    const id = dv.getUint32(tkhd.body + (dv.getUint8(tkhd.body) === 1 ? 20 : 12))
    const mdia = child(dv, trak, 'mdia')
    const hdlr = child(dv, mdia, 'hdlr')
    const handler = String.fromCharCode(...new Uint8Array(buf, hdlr.body + 8, 4))
    if (handler !== 'vide') continue
    const mdhd = child(dv, mdia, 'mdhd')
    const timescale = dv.getUint32(mdhd.body + (dv.getUint8(mdhd.body) === 1 ? 20 : 12))
    const stsd = child(dv, child(dv, child(dv, mdia, 'minf'), 'stbl'), 'stsd')
    const entry = boxes(dv, stsd.body + 8, stsd.end)[0]
    const width = dv.getUint16(entry.body + 24), height = dv.getUint16(entry.body + 26)
    const kids = boxes(dv, entry.body + 78, entry.end)
    const hvcC = find(kids, 'hvcC')
    if (!hvcC) throw new Error(`no hvcC in ${entry.type}`)
    const dv5 = ['dvh1', 'dvhe'].includes(entry.type) || !!find(kids, 'dvcC') || !!find(kids, 'dvvC')
    return {
      id, timescale, width, height, entry: entry.type, dolbyVision: dv5,
      codec: hevcCodec(dv, hvcC.body, 'hvc1'),
      description: new Uint8Array(buf.slice(hvcC.body, hvcC.end)),
      trex: trex[id] || { dur: 0, size: 0, flags: 0 },
      initEnd: moov.end,
    }
  }
  throw new Error('no video track')
}

// Every sample of the track, in decode order: { data, ts (µs), dur (µs), key }.
export function parseFragments(buf, track) {
  const dv = new DataView(buf)
  const out = []
  const us = 1e6 / track.timescale
  for (const moof of boxes(dv, 0, buf.byteLength).filter((b) => b.type === 'moof')) {
    for (const traf of boxes(dv, moof.body, moof.end).filter((b) => b.type === 'traf')) {
      const tfhd = child(dv, traf, 'tfhd')
      const tf = dv.getUint32(tfhd.body) & 0xffffff
      if (dv.getUint32(tfhd.body + 4) !== track.id) continue
      let q = tfhd.body + 8
      let base = moof.start
      if (tf & 0x1) { base = Number(dv.getBigUint64(q)); q += 8 }
      if (tf & 0x2) q += 4
      let dDur = track.trex.dur, dSize = track.trex.size, dFlags = track.trex.flags
      if (tf & 0x8) { dDur = dv.getUint32(q); q += 4 }
      if (tf & 0x10) { dSize = dv.getUint32(q); q += 4 }
      if (tf & 0x20) { dFlags = dv.getUint32(q); q += 4 }
      const tfdt = child(dv, traf, 'tfdt')
      let t = tfdt ? (dv.getUint8(tfdt.body) === 1 ? Number(dv.getBigUint64(tfdt.body + 4)) : dv.getUint32(tfdt.body + 4)) : 0
      for (const trun of boxes(dv, traf.body, traf.end).filter((b) => b.type === 'trun')) {
        const v = dv.getUint8(trun.body), fl = dv.getUint32(trun.body) & 0xffffff
        const n = dv.getUint32(trun.body + 4)
        let r = trun.body + 8
        let off = base
        if (fl & 0x1) { off = base + dv.getInt32(r); r += 4 }
        let first = null
        if (fl & 0x4) { first = dv.getUint32(r); r += 4 }
        for (let i = 0; i < n; i++) {
          let dur = dDur, size = dSize, flags = i === 0 && first !== null ? first : dFlags, cto = 0
          if (fl & 0x100) { dur = dv.getUint32(r); r += 4 }
          if (fl & 0x200) { size = dv.getUint32(r); r += 4 }
          if (fl & 0x400) { flags = dv.getUint32(r); r += 4 }
          if (fl & 0x800) { cto = v ? dv.getInt32(r) : dv.getUint32(r); r += 4 }
          out.push({ data: new Uint8Array(buf, off, size), ts: Math.round((t + cto) * us), dur: Math.round(dur * us), key: !(flags & 0x10000) })
          off += size
          t += dur
        }
      }
    }
  }
  return out
}
