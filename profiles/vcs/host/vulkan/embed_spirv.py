"""Compile the Vulkan GE and present shaders to SPIR-V and write vulkan/ge_spv.hpp.

Same output as embed_spirv.cmake (kept from lcs-recomp), but uses glslc, which ships with the Android NDK
(ndk/<ver>/shader-tools/<host>/glslc), so no Vulkan SDK is needed.

    python embed_spirv.py <glslc> <shader-dir> <out ge_spv.hpp>
"""
import struct
import subprocess
import sys
from pathlib import Path

SHADERS = [
    ('ge.vert', 'kVulkanGeVertexSpirv'),
    ('ge.frag', 'kVulkanGeFragmentSpirv'),
    ('present.vert', 'kVulkanPresentVertexSpirv'),
    ('present.frag', 'kVulkanPresentFragmentSpirv'),
]


def words(spv: bytes) -> str:
    if not spv or len(spv) % 4:
        raise SystemExit('not a sequence of SPIR-V words')
    values = struct.unpack('<%dI' % (len(spv) // 4), spv)
    rows = []
    for i in range(0, len(values), 8):
        rows.append(''.join('    0x%08xu,' % v for v in values[i:i + 8]))
    return '\n'.join(rows) + '\n'


def main() -> int:
    glslc, shader_dir, out = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    out.parent.mkdir(parents=True, exist_ok=True)
    parts = ['#pragma once\n#include <cstdint>\n'
             '// Generated from the Vulkan shaders by vulkan/embed_spirv.py.\nnamespace vcs {\n']
    for source, name in SHADERS:
        spv_path = out.parent / (source + '.spv')
        subprocess.run([glslc, '--target-env=vulkan1.0', '-o', str(spv_path), str(shader_dir / source)],
                       check=True)
        parts.append('inline constexpr std::uint32_t %s[] = {\n%s};\n' % (name, words(spv_path.read_bytes())))
    parts.append('}\n')
    text = ''.join(parts)
    if not out.exists() or out.read_text(encoding='utf-8') != text:
        out.write_text(text, encoding='utf-8')
    return 0


if __name__ == '__main__':
    sys.exit(main())
