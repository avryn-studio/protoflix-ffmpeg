import { parseFragments, parseInit } from './mp4.js'

const out = document.getElementById('out')
const log = (...a) => {
  out.textContent += a.join(' ') + '\n'
  out.scrollTop = out.scrollHeight
}
window.__lab = { results: [] }

async function load(name) {
  const buf = await (await fetch('media/' + name)).arrayBuffer()
  const track = parseInit(buf)
  const samples = parseFragments(buf, track)
  return { track, samples }
}

async function config(track, hw = 'prefer-hardware') {
  const c = { codec: track.codec, description: track.description, codedWidth: track.width, codedHeight: track.height, hardwareAcceleration: hw }
  const s = await VideoDecoder.isConfigSupported(c)
  return { c, supported: s.supported }
}

// Every frame as fast as the decoder gives them, closed at once.
async function bench(name, hw) {
  const { track, samples } = await load(name)
  const { c, supported } = await config(track, hw)
  log(`${name} : ${track.entry} ${track.codec} ${track.width}x${track.height}, ${samples.length} images, ${hw} : ${supported ? 'pris en charge' : 'REFUSÉ'}`)
  if (!supported) return
  let frames = 0, first = null
  const t0 = performance.now()
  const dec = new VideoDecoder({
    output(f) {
      if (!first) first = { format: f.format, colorSpace: f.colorSpace.toJSON(), coded: `${f.codedWidth}x${f.codedHeight}`, display: `${f.displayWidth}x${f.displayHeight}`, ms: performance.now() - t0 }
      frames++
      f.close()
    },
    error(e) { log('erreur : ' + e.message) },
  })
  dec.configure(c)
  for (const s of samples) {
    while (dec.decodeQueueSize > 8) await new Promise((r) => dec.addEventListener('dequeue', r, { once: true }))
    dec.decode(new EncodedVideoChunk({ type: s.key ? 'key' : 'delta', timestamp: s.ts, duration: s.dur, data: s.data }))
  }
  await dec.flush()
  const ms = performance.now() - t0
  const seconds = samples.reduce((a, s) => a + s.dur, 0) / 1e6
  const r = { name, hw, frames, ms: Math.round(ms), fps: Math.round(frames / (ms / 1000)), realtime: +(seconds / (ms / 1000)).toFixed(2), first }
  window.__lab.results.push(r)
  log(`  ${frames} images en ${r.ms} ms : ${r.fps} i/s, ${r.realtime}x le temps réel ; première image après ${Math.round(first.ms)} ms`)
  log(`  format ${first.format}, codé ${first.coded}, affiché ${first.display}, couleurs ${JSON.stringify(first.colorSpace)}`)
  dec.close()
}

document.getElementById('bench').onclick = async () => {
  const name = document.getElementById('file').value
  for (const hw of ['prefer-hardware', 'prefer-software']) {
    try {
      await bench(name, hw)
    } catch (e) {
      log('erreur : ' + e.message)
    }
  }
}

window.__lab.bench = bench
log(`WebCodecs : ${'VideoDecoder' in window ? 'oui' : 'NON'} ; WebGPU : ${navigator.gpu ? 'oui' : 'NON'} ; ${navigator.userAgent}`)
