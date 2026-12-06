// The WebCodecs prototype's files, on localhost: node serve.mjs [port]
import { createReadStream, mkdirSync, statSync, writeFileSync } from 'node:fs'
import { createServer } from 'node:http'
import { extname, join, normalize } from 'node:path'

const root = new URL('.', import.meta.url).pathname.replace(/^\/([A-Za-z]:)/, '$1')
const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.mp4': 'video/mp4', '.wgsl': 'text/plain' }
const port = Number(process.argv[2] || 8765)

createServer((req, res) => {
  // The page saves its comparisons here: PUT /out/<name>.
  if (req.method === 'PUT' && /^\/out\/[\w.-]+$/.test(req.url)) {
    const chunks = []
    req.on("data", (c) => chunks.push(c))
    req.on("end", () => { mkdirSync(join(root, "out"), { recursive: true }); writeFileSync(join(root, req.url), Buffer.concat(chunks)); res.writeHead(204).end() })
    return
  }
  const path = normalize(join(root, decodeURIComponent(new URL(req.url, 'http://x').pathname)))
  if (!path.startsWith(normalize(root))) return res.writeHead(403).end()
  let st
  try {
    st = statSync(path)
  } catch {
    return res.writeHead(404).end()
  }
  if (st.isDirectory()) return res.writeHead(404).end()
  const headers = { 'Content-Type': types[extname(path)] || 'application/octet-stream', 'Cache-Control': 'no-store', 'Accept-Ranges': 'bytes' }
  const m = /bytes=(\d+)-(\d*)/.exec(req.headers.range || '')
  if (m) {
    const start = Number(m[1]), end = m[2] ? Number(m[2]) : st.size - 1
    res.writeHead(206, { ...headers, 'Content-Range': `bytes ${start}-${end}/${st.size}`, 'Content-Length': end - start + 1 })
    return createReadStream(path, { start, end }).pipe(res)
  }
  res.writeHead(200, { ...headers, 'Content-Length': st.size })
  createReadStream(path).pipe(res)
}).listen(port, '127.0.0.1', () => console.log(`http://127.0.0.1:${port}/lab.html`))
