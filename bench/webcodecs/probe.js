// What does WebGPU see of a decoded 10-bit frame? The first keyframe, decoded
// by the card and imported as an external texture, drawn 1:1 into an
// rgba32float target and read back, against the same frame decoded in
// software, whose planes copyTo gives exactly.
import { parseFragments, parseInit } from './mp4.js'

async function firstFrame(track, sample, hw, colorSpace) {
  return new Promise((resolve, reject) => {
    const dec = new VideoDecoder({ output: (f) => resolve(f), error: reject })
    const c = { codec: track.codec, description: track.description, hardwareAcceleration: hw }
    if (colorSpace) c.colorSpace = colorSpace
    dec.configure(c)
    dec.decode(new EncodedVideoChunk({ type: 'key', timestamp: 0, data: sample.data }))
    dec.flush().catch(reject)
  })
}

const shader = `
@group(0) @binding(0) var t: texture_external;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
  let p = array(vec2f(-1, -1), vec2f(3, -1), vec2f(-1, 3));
  return vec4f(p[i], 0, 1);
}
@fragment fn fs(@builtin(position) pos: vec4f) -> @location(0) vec4f {
  let size = vec2f(textureDimensions(t));
  // The probed square, pixel for pixel, from (X, Y) of the frame.
  let uv = (vec2f(PX, PY) + floor(pos.xy) + 0.5) / size;
  return textureSampleBaseClampToEdge(t, smp, uv);
}
@group(0) @binding(1) var smp: sampler;
`

export async function probe(name, colorSpace, x = 1800, y = 700, n = 8) {
  const buf = await (await fetch('media/' + name)).arrayBuffer()
  const track = parseInit(buf)
  const sample = parseFragments(buf, track).find((s) => s.key)
  // Ground truth: FFmpeg on this PC decoded the same keyframe (yuv420p10le, display size).
  const yuv = new Uint16Array(await (await fetch("media/" + name.replace(".mp4", ".yuv"))).arrayBuffer())
  const W = track.width, H = track.height, fmt = "yuv420p10le"
  const truth = []
  for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) {
    const X = x + i, Y = y + j
    truth.push([yuv[Y * W + X], yuv[W * H + (Y >> 1) * (W / 2) + (X >> 1)], yuv[W * H * 5 / 4 + (Y >> 1) * (W / 2) + (X >> 1)]])
  }
  // The card's frame, through WebGPU.
  const hw = await firstFrame(track, sample, 'prefer-hardware', colorSpace)
  const adapter = await navigator.gpu.requestAdapter()
  const device = await adapter.requestDevice()
  const target = device.createTexture({ size: [n, n], format: 'rgba32float', usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC })
  const module = device.createShaderModule({ code: shader.replace("PX", x.toFixed(1)).replace("PY", y.toFixed(1)) })
  const pipeline = device.createRenderPipeline({
    layout: 'auto',
    vertex: { module, entryPoint: 'vs' },
    fragment: { module, entryPoint: 'fs', targets: [{ format: 'rgba32float' }] },
  })
  const ext = device.importExternalTexture({ source: hw })
  const bind = device.createBindGroup({
    layout: pipeline.getBindGroupLayout(0),
    entries: [{ binding: 0, resource: ext }, { binding: 1, resource: device.createSampler({ magFilter: 'nearest', minFilter: 'nearest' }) }],
  })
  const enc = device.createCommandEncoder()
  const pass = enc.beginRenderPass({ colorAttachments: [{ view: target.createView(), loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 0] }] })
  pass.setPipeline(pipeline)
  pass.setBindGroup(0, bind)
  pass.draw(3)
  pass.end()
  const read = device.createBuffer({ size: n * 256, usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ })
  enc.copyTextureToBuffer({ texture: target }, { buffer: read, bytesPerRow: 256 }, [n, n])
  device.queue.submit([enc.finish()])
  await read.mapAsync(GPUMapMode.READ)
  const f = new Float32Array(read.getMappedRange().slice(0))
  const seen = []
  for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) seen.push([...f.slice(j * 64 + i * 4, j * 64 + i * 4 + 3)].map((v) => +v.toFixed(5)))
  const hwSpace = hw.colorSpace.toJSON()
  hw.close()
  return { fmt, hwSpace, truth: truth.slice(0, 6), seen: seen.slice(0, 6), all: { truth, seen } }
}
window.__probe = probe
