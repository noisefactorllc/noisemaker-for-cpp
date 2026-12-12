import {authenticateCpuRoot} from '../../../tools/dsl/corpus_authority.mjs';
import {readFile} from 'node:fs/promises';
import {createHash} from 'node:crypto';
import {resolve} from 'node:path';
import {pathToFileURL} from 'node:url';

const sourceHashes = {
  'src/effects/cpu/mesh-render.js': '39da314998f7e51c5bb30b1b703c6e07b9e613a2dd4fdbec9ce002dddf9d1442',
  'src/runtime/external-input.js': '705f8f27b29e6ddc2334eb1e9af6ad57004063d848ea3bee9356626218c12757',
  'src/effects/cpu/points-deposit.js': 'a07907611bd7b8e4656d3fec4f092ec1f00aa79c985e82479a75d1234df19fad',
  'src/runtime/camera-contract.js': '39fa0cfb10a1802314582e48d545b76eff4a8416fdbd77c9bbbdad1606f63832',
  'src/runtime/view-context.js': '44f4526ef0e78149ca410a47a87a9880e0958b1242fd2e9c61cc7fb1c5a10147',
  'src/runtime/surface.js': '0cd69c920a710f636a5208e05b49633fc2747cdc2f5fc61113433ceb9ec8ba59',
};
const [cpuRoot, casesPath] = process.argv.slice(2);
if (!cpuRoot || !casesPath) throw new Error('usage: reference.mjs CPU_ROOT CASES_JSON');
const modules = {};
for (const [path, hash] of Object.entries(sourceHashes)) {
  const bytes = await readFile(resolve(cpuRoot, path));
  if (createHash('sha256').update(bytes).digest('hex') !== hash) throw new Error(`CPU source hash mismatch: ${path}`);
  modules[path] = bytes;
}
authenticateCpuRoot(cpuRoot);
// mesh-render.js imports ../../runtime/external-input.js, so each module
// loads from the authenticated root once every file in the closure matched.
for (const path of Object.keys(modules)) {
  modules[path] = await import(pathToFileURL(resolve(cpuRoot, path)).href);
}
const {meshRenderTrianglesAdapter} = modules['src/effects/cpu/mesh-render.js'];
const {Surface} = modules['src/runtime/surface.js'];
const {ProgramCamera} = modules['src/runtime/camera-contract.js'];
const {ViewContext} = modules['src/runtime/view-context.js'];

function defaultView(width, height) {
  const view = new ViewContext(new ProgramCamera());
  view.latch(width, height);
  const raw = view.writeGlobals({}, 'webgl2');
  return Object.fromEntries(Object.entries(raw).map(([key, value]) =>
    [key, Array.isArray(value) ? new Float32Array(value) : Math.fround(value)]));
}

const cases = JSON.parse(await readFile(casesPath, 'utf8'));
const results = cases.map(test => {
  const destination = new Surface(test.width, test.height);
  destination.clear(test.clear);
  const positions = new Float32Array(test.positions);
  const normalData = new Float32Array(test.normals);
  const meshData = {positionData: positions, normalData, texWidth: test.tex_width, texHeight: test.tex_height};
  const bindings = {...test.bindings};
  if (test.uniforms.meshOffset !== undefined) {
    bindings.viewGlobals = defaultView(test.width, test.height);
  }
  const {pixels} = meshRenderTrianglesAdapter({uniforms: test.uniforms, bindings,
    pass: test.pass ?? {count: 'input'},
    inputs: test.inputs ?? {meshPositions: {width: test.tex_width, height: test.tex_height}},
    destination, externalInputs: {meshData}});
  return {name: test.name, pixels, words: Array.from(new Uint32Array(destination.data.buffer)), rgba8: Array.from(destination.toRgba8())};
});
console.log(JSON.stringify({cpu_revision: '38b5fe1070c2dac2f33094c434f36f75656838fc', source_hashes: sourceHashes, results}));
