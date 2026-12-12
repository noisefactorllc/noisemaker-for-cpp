// Render the frozen Newton inputs with the authenticated rolling CPU factory.
// The native test checks the archived edition against its original pixels.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { importCpu, sha256 } from '../../tools/dsl/corpus_authority.mjs'

const source = readFileSync(new URL('../../docs/port-engineering/newton-parity/newton-oracles.json', import.meta.url))
assert.equal(sha256(source), '983b57f9a93445706aefe5ce5054d26e39c2d0d9ef608ea1bbee29a8209c313b')
const { render_cases: cases, program_key: key } = JSON.parse(source)
const { root, catalog } = await importCpu(process.env.NOISEMAKER_CPU_ROOT)
const load = file => import(pathToFileURL(path.join(root, 'src', file)))
const { bindCanonicalKernel } = await load('csl/glsl-kernel.js')
const { runPass } = await load('runtime/pass-runner.js')
const { Surface } = await load('runtime/surface.js')
const factory = catalog.canonicalKernelFactories[key]
assert.equal(catalog.kernelFactories.get(key), factory)
assert.equal(Object.hasOwn(catalog.canonicalAdapterFactories, key), false)
assert.equal(factory.name, 'canonicalFactory272')

const lines = [
  '// Current CPU Newton authority 7716c01b087f53bbeb119b35036cad54cbbb181a.',
  `// Factory SHA-256 ${sha256(factory.toString())}.`,
  '#pragma once', '#include <array>', '#include <cstdint>', '#include <span>', '#include <string_view>',
  'namespace newton_current_oracle {',
]

function writeArray(type, name, data) {
  lines.push(`inline constexpr std::array<std::${type}, ${data.length}> ${name}{{`)
  for (let i = 0; i < data.length; i += 8) {
    const row = data.slice(i, i + 8).map(value => `${value}U`).join(', ')
    lines.push('  ' + row + (i + 8 < data.length ? ',' : ''))
  }
  lines.push('}};')
}

for (const [i, { width, height, time, bindings }] of cases.entries()) {
  const uniforms = Object.fromEntries(Object.entries(bindings).map(([name, value]) =>
    [name, Array.isArray(value) ? new Float32Array(value) : Math.fround(value)]))
  const kernel = bindCanonicalKernel(factory, {
    width, height, time, seed: 0, uniforms, textures: {},
    tileOffset: uniforms.tileOffset, fullResolution: uniforms.fullResolution,
  })
  const destination = new Surface(width, height)
  runPass({ kernel, destination, time, seed: 0, tileRows: 1 })
  const { buffer, byteOffset, length } = destination.data
  const words = new Uint32Array(buffer, byteOffset, length)
  writeArray('uint32_t', `kCase${i}F32`, Array.from(words, x => '0x' + x.toString(16).padStart(8, '0')))
  writeArray('uint8_t', `kCase${i}Rgba8`, Array.from(destination.toRgba8()))
}

lines.push('struct Pixels { std::string_view name; std::span<const std::uint32_t> expected; std::span<const std::uint8_t> rgba8; };',
  `inline constexpr std::array<Pixels, ${cases.length}> kCases{{`)
for (const [i, { name }] of cases.entries()) {
  lines.push(`  Pixels{"${name}", kCase${i}F32, kCase${i}Rgba8},`)
}
lines.push('}};', '}  // namespace newton_current_oracle', '')
process.stdout.write(lines.join('\n'))
