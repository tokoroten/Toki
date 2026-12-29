// The WebAssembly build against toki-batch: the same answers and node counts.
// Usage: node tests/tsume/test_wasm.mjs build/wasm/toki.js TOKI-BATCH [FIGURES.jsonl [COUNT]]
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const [js, exe, figures = fileURLToPath(new URL('cases.jsonl', import.meta.url)), count = 1e9] = process.argv.slice(2);
const toki = await createRequire(import.meta.url)(resolve(js))();
const lines = readFileSync(figures, 'utf8').trim().split('\n').slice(0, Number(count));
const tsume = { rulef: 'tsume', post: 'MinLength', nodes: 300000 };
const kinds = [{ nodes: 100000 }, { nodes: 20000, multipv: 'all' }, { ...tsume, region: true, replies: true }, { ...tsume, graph: true },
  { ...tsume, screen: true }, { ...tsume, nodes: 20000, yozume: true, inert: true, ufzRoute: true }, { nodes: 100000, ufz: 'allow' },
  { nodes: 20000, checkDepth: 63, checkLine: true }, { rulef: 'nonsense' }];
const questions = lines.flatMap((x, i) => kinds.map((k, n) => JSON.stringify({ id: `${i}/${n}`, sfen: JSON.parse(x).sfen, ...k })));
let start = performance.now();
const native = spawnSync(resolve(exe), ['toki-batch', 'hash=64'], { input: questions.join('\n') + '\n', maxBuffer: 1 << 30, windowsHide: true });
const seconds = [(performance.now() - start) / 1000];
const want = native.stdout.toString().trim().split('\n');
start = performance.now();
const got = questions.map((q) => toki.ccall('tsume_ask', 'string', ['string', 'number'], [q, 64]));
seconds.push((performance.now() - start) / 1000);
const plain = (text) => JSON.stringify({ ...JSON.parse(text), ms: 0, engineId: '' });
const wrong = questions.filter((_, i) => plain(want[i]) !== plain(got[i]));
console.log(`${wrong.length ? 'FAIL' : 'ok  '} wasm: ${questions.length} questions, ${wrong.length} differ, ` +
  `native ${seconds[0].toFixed(1)} s, wasm ${seconds[1].toFixed(1)} s`, ...wrong.slice(0, 3));
process.exit(wrong.length ? 1 : 0);
