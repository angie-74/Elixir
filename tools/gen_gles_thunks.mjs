import { readFileSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'

const root = process.argv[2] ?? join(process.env.ELIXIR_NDK, 'toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/include')
const types = {
  void: 'void', float: 'float', GLint64: 'int64_t', GLint64EXT: 'int64_t', GLuint64: 'uint64_t', GLuint64EXT: 'uint64_t',
  GLuint: 'unsigned', GLbitfield: 'unsigned', GLenum: 'unsigned', GLboolean: 'uint8_t', GLubyte: 'uint8_t', GLchar: 'char',
  GLint: 'int', GLsizei: 'int', GLfloat: 'float', GLdouble: 'double', GLclampf: 'float', GLsync: 'void*',
  GLeglClientBufferEXT: 'void*', GLeglImageOES: 'void*', GLintptr: 'intptr_t', GLsizeiptr: 'intptr_t',
  EGLBoolean: 'unsigned', EGLenum: 'unsigned', EGLint: 'int', EGLAttrib: 'intptr_t', EGLAttribKHR: 'intptr_t',
  EGLnsecsANDROID: 'int64_t', EGLNativeFileDescriptorKHR: 'int'
}
const special = new Set('eglGetDisplay eglGetError eglGetProcAddress eglCreateWindowSurface eglInitialize eglTerminate eglMakeCurrent eglCreateContext eglDestroyContext eglSwapBuffers eglSwapInterval eglQueryString'.split(' '))
function abi(type) {
  if (type.includes('*') || type.includes('[')) return type.startsWith('const ') ? 'const void*' : 'void*'
  if (types[type]) return types[type]
  if (/^EGL(Time|uint64)/.test(type)) return 'uint64_t'
  if (/^EGL(Display|Surface|Sync|Context|Config|ClientBuffer|Image|NativeDisplayType|Device|Object|Label|Output|Stream)/.test(type)) return 'void*'
  throw Error(type)
}
for (const [api, files] of [['gles', ['GLES3/gl32.h', 'GLES2/gl2ext.h']], ['egl', ['EGL/egl.h', 'EGL/eglext.h']]]) {
  const entries = new Map()
  for (const file of files) {
    const ext = file.endsWith('ext.h')
    for (const line of readFileSync(join(root, file), 'utf8').split(/\r?\n/)) {
      if (!/^(GL_APICALL|EGLAPI) /.test(line)) continue
      const [, result, name, args] = line.match(/^\S+ (.+?)\s*(?:GL_APIENTRY|EGLAPIENTRY) (\w+)\s*\((.*)\);/) ?? []
      if (!name) throw Error(line)
      if (special.has(name)) {
        entries.set(name, 'MANUAL(' + name + ')')
        continue
      }
      if (/PROC|FuncANDROID|Pixmap|NativeWindow|HardwareBuffer|eglCreatePlatform|eglGetPlatform|DeviceAttrib|FileDescriptor|eglGetNativeClient|Win32|eglQueryStreamConsumer|eglQuerySurfacePointer|glGetPointerv/.test(line)) continue
      const params = args === 'void' ? [] : args.split(',').map(p => abi(p.trim().replace(/\w+$/, '').trim()))
      entries.set(name, 'ENTRY(' + [name, ext ? 'false' : 'true', abi(result), ...params].join(', ') + ')')
    }
  }
  writeFileSync('src/android/' + api + '_entries.inc', [...entries.keys()].sort().map(k => entries.get(k)).join('\n') + '\n')
  console.log(api, entries.size)
}