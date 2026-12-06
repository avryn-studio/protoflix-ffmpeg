// Chrome's own HDR10 to SDR (what WebGPU and <video> get) against
// tonemap_protoflix's, on the first keyframe, at full size.
import { parseFragments, parseInit } from './mp4.js'

const shader = `
@group(0) @binding(0) var t: texture_external;
@group(0) @binding(1) var smp: sampler;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
  let p = array(vec2f(-1, -1), vec2f(3, -1), vec2f(-1, 3));
  return vec4f(p[i], 0, 1);
}
@fragment fn fs(@builtin(position) pos: vec4f) -> @location(0) vec4f {
  let size = vec2f(textureDimensions(t));
  return vec4f(textureSampleBaseClampToEdge(t, smp, pos.xy / size).rgb, 1);
}`

async function chromeFrame(name) {
  const buf = await (await fetch('media/' + name)).arrayBuffer()
  const track = parseInit(buf)
  const sample = parseFragments(buf, track).find((s) => s.key)
  const frame = await new Promise((resolve, reject) => {
    const d = new VideoDecoder({ output: resolve, error: reject })
    d.configure({ codec: track.codec, description: track.description })
    d.decode(new EncodedVideoChunk({ type: 'key', timestamp: 0, data: sample.data }))
    d.flush().catch(reject)
  })
  const w = frame.displayWidth, h = frame.displayHeight
  const device = await (await navigator.gpu.requestAdapter()).requestDevice()
  const target = device.createTexture({ size: [w, h], format: 'rgba8unorm', usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC })
  const module = device.createShaderModule({ code: shader })
  const pipeline = device.createRenderPipeline({ layout: 'auto', vertex: { module, entryPoint: 'vs' }, fragment: { module, entryPoint: 'fs', targets: [{ format: 'rgba8unorm' }] } })
  const bind = device.createBindGroup({
    layout: pipeline.getBindGroupLayout(0),
    entries: [{ binding: 0, resource: device.importExternalTexture({ source: frame }) }, { binding: 1, resource: device.createSampler() }],
  })
  const enc = device.createCommandEncoder()
  const pass = enc.beginRenderPass({ colorAttachments: [{ view: target.createView(), loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 1] }] })
  pass.setPipeline(pipeline)
  pass.setBindGroup(0, bind)
  pass.draw(3)
  pass.end()
  const bpr = Math.ceil((w * 4) / 256) * 256
  const read = device.createBuffer({ size: bpr * h, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  enc.copyTextureToBuffer({ texture: target }, { buffer: read, bytesPerRow: bpr }, [w, h])
  device.queue.submit([enc.finish()])
  await read.mapAsync(GPUMapMode.READ)
  const src = new Uint8Array(read.getMappedRange())
  const px = new Uint8ClampedArray(w * h * 4)
  for (let y = 0; y < h; y++) px.set(src.subarray(y * bpr, y * bpr + w * 4), y * w * 4)
  frame.close()
  return { w, h, px }
}

async function pngPixels(url, w, h) {
  const bmp = await createImageBitmap(await (await fetch(url)).blob())
  const c = new OffscreenCanvas(w, h)
  const g = c.getContext('2d')
  g.drawImage(bmp, 0, 0)
  return g.getImageData(0, 0, w, h).data
}

function stats(a, b, w, h) {
  let se = 0, la = 0, lb = 0, n = 0
  const luma = (p, i) => 0.2126 * p[i] + 0.7152 * p[i + 1] + 0.0722 * p[i + 2]
  for (let i = 0; i < w * h * 4; i += 4) {
    for (let k = 0; k < 3; k++) se += (a[i + k] - b[i + k]) ** 2
    la += luma(a, i)
    lb += luma(b, i)
    n++
  }
  const mse = se / (n * 3)
  return { psnr: +(10 * Math.log10(255 * 255 / mse)).toFixed(2), lumaChrome: +(la / n).toFixed(1), lumaProtoFlix: +(lb / n).toFixed(1) }
}

// Side by side, the left half of each, for the eye.
function show(canvas, a, b, w, h) {
  const s = 960 / w
  const ch = Math.round(h * s)
  canvas.width = 1920
  canvas.height = ch
  const g = canvas.getContext('2d')
  for (const [px, x] of [[a, 0], [b, 960]]) {
    const c = new OffscreenCanvas(w, h)
    c.getContext('2d').putImageData(new ImageData(px instanceof Uint8ClampedArray ? px : new Uint8ClampedArray(px), w, h), 0, 0)
    g.drawImage(c, 0, 0, w, h, x, 0, 960, ch)
  }
  g.fillStyle = '#ff0'
  g.font = '24px sans-serif'
  g.fillText('Chrome', 10, 30)
  g.fillText('ProtoFlix (tonemap_protoflix)', 970, 30)
}

export async function compare(name) {
  const c = await chromeFrame(name)
  const p = await pngPixels('media/' + name.replace('.mp4', '-pf.png'), c.w, c.h)
  show(document.getElementById('cv'), c.px, p, c.w, c.h)
  return { name, size: `${c.w}x${c.h}`, ...stats(c.px, p, c.w, c.h) }
}
