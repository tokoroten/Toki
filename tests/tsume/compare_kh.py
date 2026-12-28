"""Compare toki-batch (rulef none) with KomoringHeights' tsume-batch (rulef 0).

Usage: python tests/tsume/compare_kh.py TOKI KH FIGURES.jsonl OUTDIR [JOBS [NODES]]
FIGURES has {"id", "sfen"} per line. Four parts, all with the same budget for both engines (NODES a question,
NODES/100 a child in the lists; a node is not the same amount of work in the two):
  verdict   post=None
  length    post=MinLength
  lists     multipv=all without a bound, with maxlen = the length, and at attack nodes along the line (with "moves")
  lines     every position on Toki's line: the same legal moves from both, and KH accepts the last one as mate
Every disagreement is printed. Answers stay in OUTDIR."""
import collections
import json
import statistics
import sys

import batchlib as B

toki, kh, figures, out = sys.argv[1:5]
jobs = int(sys.argv[5]) if len(sys.argv) > 5 else 4
nodes = int(sys.argv[6]) if len(sys.argv) > 6 else 20_000_000
rows = [json.loads(x) for x in open(figures, encoding='utf-8')]
DECIDED = ('mate', 'nomate', 'notWithin')
disagreements = 0


def both(name, questions, budget=nodes):
    questions = [dict(q, rulef=0) for q in questions]
    a, b = (B.ask(exe, questions, f'hash=256 nodes={budget}', jobs, f'{out}/{name}-{which}.jsonl', 600)
            for exe, which in ((toki, 'toki'), (kh, 'kh')))
    for who, x in ('toki', a), ('kh', b):
        w = sorted(r['wall'] for r in x)
        print(f'  {who:4} {dict(collections.Counter(r["verdict"] for r in x))} seconds: median {statistics.median(w):.4f}, '
              f'p90 {w[len(w) * 9 // 10]:.4f}, max {w[-1]:.1f}, sum {sum(w):.0f}')
    return questions, a, b


def report(name, count, wrong, note=''):
    global disagreements
    disagreements += len(wrong)
    print(f'{name}: {count} compared, {len(wrong)} disagree {note}', flush=True)
    for w in wrong[:20]:
        print('   ', json.dumps(w))


q, a, b = both('verdict', [{'id': r['id'], 'sfen': r['sfen']} for r in rows])
pairs = [(q, x, y) for q, x, y in zip(q, a, b) if x['verdict'] in DECIDED and y['verdict'] in DECIDED]
report('verdict', len(pairs), [(q, x['verdict'], y['verdict']) for q, x, y in pairs if x['verdict'] != y['verdict']])

q, a, b = both('length', [{'id': r['id'], 'sfen': r['sfen'], 'post': 'MinLength'} for r in rows])
pairs = [(q, x, y) for q, x, y in zip(q, a, b) if x['verdict'] in DECIDED and y['verdict'] in DECIDED]
wrong = [(q, x['verdict'], y['verdict']) for q, x, y in pairs if x['verdict'] != y['verdict']]
exact = [(q, x['mateLen'], y['mateLen']) for q, x, y in pairs if x.get('mateLenMinimal') and y.get('mateLenMinimal')]
report('length', len(exact), wrong + [e for e in exact if e[1] != e[2]],
       f'(mates without a proved shortest length: toki {sum(x["verdict"] == "mate" and not x["mateLenMinimal"] for x in a)}, '
       f'kh {sum(x["verdict"] == "mate" and not x.get("mateLenMinimal") for x in b)})')
lines = [(q['sfen'], x['pv'], x['mateLen']) for q, x in zip(q, a) if x.get('mateLenMinimal')]

deep = [{'sfen': s, 'moves': pv[:n], 'multipv': 'all'} for k, (s, pv, m) in enumerate(lines)
        for n in range(2, len(pv), 2) if (k + n // 2) % 5 == 0]
for name, questions in (('list', [{'id': r['id'], 'sfen': r['sfen'], 'multipv': 'all'} for r in rows]),
                        ('list-maxlen', [{'sfen': s, 'multipv': 'all', 'maxlen': m} for s, pv, m in lines]),
                        ('list-line', deep)):
    q, a, b = both(name, questions, nodes // 100)
    count, open_, wrong = 0, collections.Counter(), []
    for q, x, y in zip(q, a, b):
        x, y = ({e['move']: k for k in ('mates', 'refuted', 'notWithin', 'unknown', 'errors') for e in r.get(k, ())}
                if 'checks' in r else None for r in (x, y))
        if x is None or y is None or set(x) != set(y):
            wrong.append((q, 'checks', x, y))
            continue
        for m in x:
            if 'unknown' in (x[m], y[m]):
                open_[f'{x[m]}/{y[m]}'] += 1
                continue
            count += 1
            if x[m] != y[m]:
                wrong.append((q, m, x[m], y[m]))
    report(name, count, wrong, f'(open toki/kh: {dict(open_)})')

questions = [{'sfen': s, 'moves': pv[:n], 'listMoves': True, 'nodes': 10} for s, pv, m in lines for n in range(len(pv) + 1)]
q, a, b = both('line', questions)
report('lines', len(q), [(q, x.get('rootMoves'), y.get('rootMoves')) for q, x, y in zip(q, a, b)
                         if x.get('rootMoves') != y.get('rootMoves') or x.get('rootSfen') != y.get('rootSfen') or
                         not y.get('rootMoves') and not (y['verdict'] == 'mate' and y['mateLen'] == 0)])
print('disagreements', disagreements)
sys.exit(bool(disagreements))
