import { createHash } from 'node:crypto'
import { readFileSync, writeFileSync, mkdirSync, existsSync, renameSync } from 'node:fs'
import { join } from 'node:path'
import { deflateSync } from 'node:zlib'
import { execFileSync } from 'node:child_process'

const [cmake, archives, output, notice] = process.argv.slice(2)
const sha = data => createHash('sha256').update(data).digest('hex')
async function archive(group, url, digest, entries) {
  const dir = join(archives, group)
  const dest = join(output, group)
  const path = join(dir, url.split('/').pop())
  mkdirSync(dir, { recursive: true })
  mkdirSync(dest, { recursive: true })
  if (!existsSync(path) || sha(readFileSync(path)) !== digest) {
    const result = await fetch(url, { signal: AbortSignal.timeout(300000) })
    if (!result.ok) throw Error(url + ' returned ' + result.status)
    const bytes = Buffer.from(await result.arrayBuffer())
    if (sha(bytes) !== digest) throw Error('Unexpected archive digest for ' + url)
    writeFileSync(path + '.partial', bytes)
    renameSync(path + '.partial', path)
  }
  execFileSync(cmake, ['-E', 'tar', 'xf', path, ...Object.values(entries)], { cwd: dest, stdio: 'inherit' })
  for (const [id, file] of Object.entries(entries)) pack(id, join(dest, file))
}

function pack(id, file) {
  const bytes = readFileSync(file)
  if (!bytes.length || bytes.length > 32 * 1024 * 1024) throw Error('Invalid resource size for ' + file)
  const header = Buffer.alloc(36)
  header.writeUInt32LE(bytes.length)
  createHash('sha256').update(bytes).digest().copy(header, 4)
  writeFileSync(join(output, id + '.bin'), Buffer.concat([header, deflateSync(bytes, { level: 7 })]))
}

await archive('angle', 'https://github.com/electron/electron/releases/download/v43.9.2/electron-v43.9.2-win32-x64.zip',
  'fbb58f5b5d0d013079875225d875444ae0909d90218f7a394b3a4bb40e2ade2b', {
    150: 'libEGL.dll', 151: 'libGLESv2.dll', 152: 'vulkan-1.dll', 153: 'LICENSE', 154: 'LICENSES.chromium.html'
  })
await archive('mesa', 'https://github.com/pal1000/mesa-dist-win/releases/download/26.3.1/mesa3d-26.3.1-release-msvc.7z',
  '64e84cf13d67dd354640bf443ed0445e6a83afd06a5729f0750b3744d633b3f1', {
    155: 'x64/vulkan_dzn.dll', 156: 'x64/dzn_icd.x86_64.json'
  })
pack(157, notice)
