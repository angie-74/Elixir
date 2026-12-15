import argparse
import pathlib
import struct
import subprocess
import tempfile


def compile_module(glslc, src, name):
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / 'shader.spv'
        subprocess.run([glslc, '--target-env=vulkan1.0', '-O', src, '-o', path], check=True)
        code = path.read_bytes()
    if len(code) % 4 or code[:4] != b'\x03\x02\x23\x07':
        raise ValueError('Invalid SPIR-V')
    words = struct.unpack(f'<{len(code) // 4}I', code)
    lines = [f'constexpr std::uint32_t {name}[] = {{']
    for i in range(0, len(words), 8):
        lines.append('    ' + ', '.join(f'0x{word:08x}' for word in words[i:i + 8]) + ',')
    return '\n'.join(lines + ['};', ''])


def main():
    cli = argparse.ArgumentParser()
    cli.add_argument('--glslc', default='glslc')
    cli.add_argument('--check', action='store_true')
    args = cli.parse_args()
    root = pathlib.Path(__file__).resolve().parents[1] / 'src' / 'graphics' / 'vulkan'
    target = root / 'generated' / 'etc2_gpu.inc'
    code = compile_module(args.glslc, root / 'texture' / 'etc2_decode.comp', 'kDecode')
    code += compile_module(args.glslc, root / 'texture' / 'etc2_bc_encode.comp', 'kEncode')
    if args.check:
        if target.read_text(encoding='utf-8') != code:
            raise SystemExit('Regenerate ' + str(target))
    else:
        target.write_bytes(code.encode('utf-8'))


if __name__ == '__main__':
    main()
