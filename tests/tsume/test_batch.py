"""Checks of toki-batch. Usage: python tests/tsume/test_batch.py BINARY [JOBS] [FIGURES.jsonl [NODES]]

Without FIGURES: the positions of cases.jsonl (TSUME's own machine-made figures. "none" is the shortest mate with
every reply counted, confirmed by KomoringHeights, null for no mate; "toki" is the length under Toki's own rule)
and the malformed questions below. About half a minute.
With FIGURES ({"id", "sfen"} per line): the same properties on those positions. There the shortest length found first
is taken as the length, so compare it with another solver (compare_kh.py)."""
import json
import os
import subprocess
import sys
import tempfile

import batchlib as B

HERE = os.path.dirname(os.path.abspath(__file__))
EXE = os.path.abspath(sys.argv[1])
JOBS = int(sys.argv[2]) if len(sys.argv) > 2 else 4
FIXED = len(sys.argv) < 4
NODES = int(sys.argv[4]) if len(sys.argv) > 4 else 20_000_000
DECIDED = ('mate', 'nomate', 'notWithin')
MATE1 = '8k/9/7G1/9/9/9/9/9/9 b G 1'
MATE5 = '7pk/9/6S2/7N1/9/9/9/9/9 b BP2rb4g3s3n4l16p 1'
failures = 0


def check(name, bad, count):
    global failures
    failures += bool(bad)
    print(f'{"FAIL" if bad else "ok  "} {name}: {count} checked' + (f', {len(bad)} wrong, first {bad[:3]}' if bad else ''),
          flush=True)


def ask(questions, args=f'hash=64 nodes={NODES}', jobs=JOBS):
    return B.ask(EXE, questions, args, jobs)


def length(a):
    return a['mateLen'] if a['verdict'] == 'mate' and a['mateLenMinimal'] else None


def turned(sfen):
    """The same position with the colours exchanged."""
    board, side, hands, *rest = sfen.split()
    back = ''
    for c in reversed(board):
        back = back[:-1] + '+' + back[-1] if c == '+' else back + c
    return ' '.join([back.swapcase(), 'w' if side == 'b' else 'b', hands.swapcase(), *rest])


def turned_move(m):
    f = lambda s: str(10 - int(s[0])) + chr(ord('a') + ord('i') - ord(s[1]))
    return m[:2] + f(m[2:]) if m[1] == '*' else f(m[:2]) + f(m[2:4]) + m[4:]


def entries(a):
    return {e['move']: (k, e) for k in ('mates', 'refuted', 'notWithin', 'unknown', 'errors') for e in a.get(k, ())}


def properties(rows):
    sfens = [r['sfen'] for r in rows]
    base = {}
    for rule in ('none', 'toki'):
        base[rule] = a = ask([{'sfen': s, 'rulef': rule, 'post': 'MinLength'} for s in sfens])
        if FIXED:
            check(f'{rule}: verdict and shortest length', [r['id'] for r, x in zip(rows, a)
                  if x['verdict'] != ('mate' if r[rule] else 'nomate') or length(x) != r[rule]], len(a))
        check(f'{rule}: every shortest mate has a line', [r['id'] for r, x in zip(rows, a)
              if x['verdict'] == 'mate' and not (x['pvComplete'] and x['mateLenMinimal'] and len(x['pv']) == x['mateLen'])
              and 'lineReason' not in x or x['verdict'] == 'error'], len(a))
        again = ask([{'sfen': s, 'rulef': rule, 'post': 'MinLength'} for s in reversed(sfens)], jobs=1 if FIXED else JOBS)
        check(f'{rule}: reversed order gives the same answers and nodes',
              [r['id'] for r, x, y in zip(rows, a, reversed(again)) if B.strip(x) != B.strip(y)], len(a))
        for name, move in ('mirrored', B.mirror_sfen), ('colours exchanged', turned):
            other = ask([{'sfen': move(s), 'rulef': rule, 'post': 'MinLength'} for s in sfens])
            both = [(r, x, y) for r, x, y in zip(rows, a, other) if x['verdict'] in DECIDED and y['verdict'] in DECIDED]
            wrong = [r['id'] for r, x, y in both if x['verdict'] != y['verdict'] or
                     (length(x) and length(y) and length(x) != length(y))]
            if move is turned:  # the engine sees the very same position
                wrong += [r['id'] for r, x, y in zip(rows, a, other) if x['nodes'] != y['nodes'] or
                          x.get('pv') != (y.get('pv') and [turned_move(m) for m in y['pv']])]
            check(f'{rule}: {name}', wrong, len(both))
        known = [(r, length(x)) for r, x in zip(rows, a) if length(x)]
        questions, wanted = [], []
        for r, m in known:
            for bound in {m + 1, m, m - 1, m - 2, 0}:
                if bound >= 0:
                    questions.append({'sfen': r['sfen'], 'rulef': rule, 'maxlen': bound})
                    wanted.append('mate' if bound >= m else 'notWithin')
        got = ask(questions)
        check(f'{rule}: maxlen around the length', [q for q, w, x in zip(questions, wanted, got)
              if x['verdict'] != w and x['verdict'] != 'unknown' or
              (x['verdict'] == 'mate' and x['pvComplete'] and x['mateLen'] > q['maxlen'])], len(got))
        for post in ('None', 'MinLength'):
            for budget in (100, 1000, 10000):
                small = ask([{'sfen': s, 'rulef': rule, 'nodes': budget, 'post': post} for s in sfens])
                small += ask([{'sfen': r['sfen'], 'rulef': rule, 'nodes': budget, 'post': post, 'maxlen': m - 2}
                              for r, m in known if m > 2])
                truth = [(x['verdict'], length(x)) for x in a] + [('notWithin', None)] * (len(small) - len(a))
                wrong = [(x['id'], budget) for x, (v, m) in zip(small, truth) if x['verdict'] == 'error' or
                         (x['verdict'] in DECIDED and v in DECIDED and x['verdict'] != v) or
                         (length(x) and m and length(x) != m) or
                         (x['verdict'] == 'unknown') != ('reason' in x) or x['nodes'] > 2 * budget]
                check(f'{rule}: {post} at {budget} nodes ({sum(x["verdict"] == "unknown" for x in small)} unknown)',
                      wrong, len(small))
    listing(rows, base['none'])
    kept(sfens)


def listing(rows, base):
    """multipv: every entry is a plain question on the position after the check."""
    budget = 200_000
    questions = [{'sfen': r['sfen'], 'multipv': 'all', 'nodes': budget, **extra} for r, x in zip(rows, base)
                 for extra in [{}, {'post': 'MinLength'}] + ([{'maxlen': length(x)}] if length(x) else [])]
    lists = ask(questions)
    flips = ask([dict(q, sfen=B.mirror_sfen(q['sfen'])) for q in questions])
    roots = ask([{'sfen': q['sfen'], 'listMoves': True, 'nodes': 1} for q in questions])
    single, origin, wrong = [], [], []
    for q, a, flip, root in zip(questions, lists, flips, roots):
        e = entries(a)
        if sorted(e) != root['rootMoves'] or a['checks'] != len(e):
            wrong.append((q, 'moves'))
        mirrored = {B.mirror_move(m): k for m, (k, _) in entries(flip).items()}
        if any(mirrored[m] != k and 'unknown' not in (k, mirrored[m]) for m, (k, _) in e.items()):
            wrong.append((q, 'mirror'))
        for m, (kind, entry) in e.items():
            one = {k: v for k, v in q.items() if k != 'multipv'}
            one['moves'] = [m]
            if 'maxlen' in one:
                one['maxlen'] -= 1
            single.append(one)
            origin.append((kind, entry))
    answers = ask(single)
    kinds = {'mate': 'mates', 'nomate': 'refuted', 'notWithin': 'notWithin', 'unknown': 'unknown', 'error': 'errors'}
    for q, a, (kind, e) in zip(single, answers, origin):
        if kinds[a['verdict']] != kind or a['nodes'] != e.get('nodes', a['nodes']):
            wrong.append((q, kind, a['verdict']))
        elif kind == 'mates' and (e['pv'][1:] != a['pv'] or e['lenMinimal'] != a['mateLenMinimal'] or
                                  e['pvComplete'] != a['pvComplete'] or
                                  (a['pvComplete'] and e['mateLen'] != a['mateLen'] + 1)):
            wrong.append((q, e, a))
    check('multipv: moves, mirror, and each entry as a question of its own', wrong, len(single))


def kept(sfens):
    """keepTable changes the work, never a decided answer."""
    chain = [{'sfen': s, **extra} for s in sfens for extra in
             ({}, {'post': 'MinLength', 'keepTable': True}, {'multipv': 'all', 'nodes': 200_000, 'keepTable': True},
              {'maxlen': 5, 'keepTable': True}, {'post': 'MinLength', 'keepTable': True, 'rulef': 'toki'},
              {'maxlen': 9, 'post': 'MinLength', 'keepTable': True}, {'post': 'MinLength', 'keepTable': True})]
    a = ask(chain, jobs=1)
    b = ask([{k: v for k, v in q.items() if k != 'keepTable'} for q in chain])
    wrong = []
    for q, x, y in zip(chain, a, b):
        if x['verdict'] in DECIDED and y['verdict'] in DECIDED and x['verdict'] != y['verdict'] or x['verdict'] == 'error':
            wrong.append((q, x['verdict'], y['verdict']))
        if 'multipv' in q:
            s, t = entries(x), entries(y)
            if any(s[m][0] != t[m][0] and 'unknown' not in (s[m][0], t[m][0]) for m in t):
                wrong.append((q, 'list'))
        elif length(x) and length(y) and length(x) != length(y):
            wrong.append((q, length(x), length(y)))
    used = sum(x.get('tableKept', False) for x in a)
    check(f'keepTable: same decided answers ({used} reused, nodes {sum(x["nodes"] for x in a)} instead of '
          f'{sum(x["nodes"] for x in b)})', wrong or ([] if used else ['never reused']), len(chain))
    if FIXED:
        again = ask(chain, jobs=1)
        check('keepTable: the same batch twice', [q for q, x, y in zip(chain, a, again) if B.strip(x) != B.strip(y)], len(chain))


# Lengths under the TSUME rule with and without Toki's exception for short recaptures.
RECAPTURE = [('9/9/4+R1+B2/6S2/9/6kg1/9/6S2/6r2 b b3g2s4n4l18p 1', 9, 11),
             ('9/9/9/9/9/9/1R1GS1+S2/4k4/6+p+L1 b r2b3g2s4n3l17p 1', 13, 15),
             ('9/9/9/9/6g2/5Bg2/5RS1S/4RG3/5S1k1 b bgs4n4l18p 1', 15, 17)]


def region(rows):
    """rulef tsume: the main-line region against one question for each of its positions."""
    rule = {'rulef': 'tsume', 'shortRecapture': False}
    a = ask([{'sfen': r['sfen'], 'post': 'MinLength', 'region': True, 'replies': True, **rule} for r in rows])
    plain = ask([{'sfen': r['sfen'], 'post': 'MinLength', **rule} for r in rows])
    check('tsume: the region leaves the length alone', [r['id'] for r, x, y in zip(rows, a, plain)
          if (x['verdict'], length(x)) != (y['verdict'], length(y)) or x['verdict'] == 'error'], len(rows))
    nodes, wrong = [], []
    for r, x in zip(rows, a):
        if x['verdict'] != 'mate' or 'region' not in x:
            wrong += [r['id']] * (x['verdict'] == 'mate')
            continue
        at, tree = 0, x['region']
        for m in x['line']:
            to = dict(tree[at]['moves'])
            if m not in to or tree[to[m]]['clean'] != tree[at]['clean'] or not tree[to[m]]['main']:
                wrong.append((r['id'], m))
                break
            last, at = tree[at], to[m]
        if tree[at]['plies'] or len(x['line']) != x['mateLen']:
            wrong.append((r['id'], 'end'))
        if [[m, tree[t]['hand']] for m, t in last['moves']] != x['finalMates']:
            wrong.append((r['id'], 'final mates'))
        nodes += [n for n in tree if n['plies']][:40]
    check('tsume: the main line runs through the region', wrong, len(rows))
    got = ask([{'sfen': n['pos'] + ' 1', **rule,
                **({'multipv': 'all', 'maxlen': n['plies']} if n['or'] else {'post': 'MinLength', 'replies': True})} for n in nodes])
    wrong = []
    for n, x in zip(nodes, got):
        moves = sorted(m for m, _ in n['moves'])
        if x['verdict'] == 'unknown' or x.get('unknown'):
            continue
        if n['or']:
            wrong += [(n['pos'], x)] * (moves != sorted(e['move'] for e in x['mates']))
        else:
            wrong += [(n['pos'], x)] * ((moves, n['plies'], sorted(n['futile'])) != (sorted(x['longest']), x['mateLen'], sorted(x['futile'])))
    check('tsume: every position of the region as a question of its own', wrong, len(nodes))
    lengths = ask([{'sfen': s, 'rulef': 'tsume', 'post': 'MinLength', 'shortRecapture': on} for s, *_ in RECAPTURE for on in (True, False)])
    check('tsume: shortRecapture', [x for x, w in zip(lengths, [w for _, on, off in RECAPTURE for w in (on, off)])
          if length(x) != w], len(lengths))


def tree(rows):
    """graph: the solution tree against the region and against one question per refutation."""
    rule = {'rulef': 'tsume', 'shortRecapture': False}
    a = ask([{'sfen': r['sfen'], 'post': 'MinLength', 'region': True, 'graph': True, **rule} for r in rows])
    small = ask([{'sfen': r['sfen'], 'post': 'MinLength', 'graph': True, **rule} for r in rows])
    wrong, questions, wanted, trees = [], [], [], 0
    for r, x, y in zip(rows, a, small):
        if x['verdict'] != 'mate' or 'solution' not in x:
            wrong += [(r['id'], x.get('graphError'))] * (x.get('graphError') != ('noMate' if x['verdict'] == 'nomate' else 'budget'))
            continue
        trees += 1
        nodes, left = x['solution']['graph']['nodes'], {'n0': x['mateLen']}
        same = {n['pos']: sorted(m for m, _ in n['moves']) for n in x['region']}
        if (y.get('line'), y.get('solution', {}).get('graph')) != (x['line'], x['solution']['graph']) or not x['solution']['defenseCoverageVerified']:
            wrong.append((r['id'], 'alone'))
        for name, n in nodes.items():
            pos, moves = n['sfen'][:-2], n['moves']
            if n['side'] == 'attack' and pos in same and same[pos] != [m['usi'] for m in moves if m.get('next')]:
                wrong.append((r['id'], pos))
            for m in moves:
                if 'next' in m:
                    left[m['next']] = left[name] - 1
                    if nodes[m['next']]['distance'] != m['distance'] - 1:
                        wrong.append((r['id'], pos, m))
                elif len(questions) < 4000 and left[name] > 2:
                    # Against the reply played, no mate sooner than claimed.
                    if m['outcome'] == 'MATE':
                        questions.append({'sfen': n['sfen'], 'moves': [m['usi'], m['refutation']], 'post': 'MinLength', **rule})
                        wanted.append(m['distance'] - 2)
                    else:
                        questions.append({'sfen': n['sfen'], 'moves': [m['usi'], m['refutation']], 'maxlen': left[name] - 2, **rule})
                        wanted.append(None)
    got = ask(questions)
    wrong += [(q, w, x['verdict']) for q, w, x in zip(questions, wanted, got) if x['verdict'] != 'unknown' and
              (x['verdict'] != 'notWithin' if w is None else length(x) != w)]
    check(f'graph: {trees} trees, their replies to {len(questions)} wrong checks', wrong, len(rows))


def inputs():
    good = json.dumps({'id': 'x', 'sfen': MATE1})
    q = lambda **kw: json.dumps({'id': 7, 'sfen': MATE1, **kw})
    errors = {
        '{"id":7,"sfen":"8k': None, '[]': None, 'null': None, '{"id":7,"id":8}': None, '{"id":[1],"sfen":"x"}': None,
        '{"id":7}': 'no sfen', '{"id":01,"sfen":"x"}': None, good + good: None,
        q(sfen=''): 'bad sfen', q(sfen='9/9/9/9/9/9/9/9/9 b G 1'): 'bad sfen', q(sfen='8k/9/9/9/9/9/9/9 b G 1'): 'bad sfen',
        q(sfen='8k/9/7G1/9/9/9/8P/8P/9 b G 1'): 'bad sfen', q(sfen='P7k/9/7G1/9/9/9/9/9/9 b G 1'): 'bad sfen',
        q(sfen='8k/9/7G1/9/9/9/9/9/9 b 4G 1'): 'bad sfen', q(sfen='8k/8G/9/9/9/9/9/9/9 b G 1'): 'bad sfen',
        q(sfen='8k/9/7G1/9/9/9/9/9/9 w G 1'): 'not in check',
        q(moves=['1a1b']): 'illegal move', q(moves=['G*1a']): 'illegal move', q(moves=['zz']): 'illegal move',
        q(moves='G*1b'): 'bad moves', q(moves=[1]): None,
        # Mate by a pawn drop is not a legal move.
        q(sfen='7lk/7l1/7G1/9/9/9/9/9/9 b P 1', moves=['P*1b']): 'illegal move',
        q(rulef=1): 'not supported', q(rulef=2): 'not supported', q(rulef='classical'): 'not supported', q(rulef=None): 'bad rulef',
        q(ufz='allow'): 'not supported', q(ufz=True): 'not supported', q(graph=True): 'graph needs',
        q(pv='canonical'): 'unknown field', q(multipv=2): 'not supported', q(post='UpperBound'): 'not supported',
        q(shortRecapture=False): None, q(rulef='tsume', shortRecapture=1): None,
        q(region=True): 'region needs', q(region=True, post='MinLength', multipv='all'): 'region needs',
        q(replies=True): 'replies', q(regionMax=0): 'bad regionMax', q(threads=2): 'unknown field', q(nodes=-1): 'bad nodes', q(nodes=1.5): 'bad nodes', q(nodes='9'): 'bad nodes',
        q(nodes=2**64): 'bad nodes', q(maxlen=4096): 'bad maxlen', q(keepTable=1): 'bad keepTable',
        q(multipv='all', maxlen=0): 'at least 1', q(multipv='all', moves=['G*1b']): 'attacker to move',
    }
    lines = [x for bad in errors for x in (bad, good)]
    answers = B.raw(EXE, lines)
    wrong = [] if len(answers) == len(lines) else ['number of answers']
    for (line, text), a, after in zip(errors.items(), answers[::2], answers[1::2]):
        if a['verdict'] != 'error' or (text and text not in a['error']) or (text and a['id'] != 7):
            wrong.append((line, a))
        if after['verdict'] != 'mate' or after['id'] != 'x':
            wrong.append(('after', line, after))
    check('malformed questions are errors and the next one is answered', wrong, len(errors))

    fine = [
        ({'moves': ['G*1b']}, {'verdict': 'mate', 'mateLen': 0, 'pv': [], 'mateLenMinimal': True, 'rootOr': False}),
        ({'moves': ['G*1b'], 'maxlen': 0}, {'verdict': 'mate', 'mateLen': 0}),
        ({'maxlen': 0}, {'verdict': 'notWithin'}),
        ({'rulef': 0, 'ufz': 'forbid', 'graph': False}, {'verdict': 'mate', 'mateLen': 1, 'ruleF': 'none', 'engine': 'toki'}),
        ({'nodes': 1, 'listMoves': True}, {'rootMoves': ['2c1b', '2c2b', 'G*1b', 'G*2a', 'G*2b']}),
        ({'sfen': MATE5, 'nodes': 1}, {'verdict': 'unknown', 'reason': 'nodes', 'nodes': 1}),
        ({'sfen': '8k/9/9/9/9/9/9/9/4P4 b - 1'}, {'verdict': 'nomate'}),
        ({'sfen': '8k/9/9/9/9/9/9/9/4P4 b - 1', 'multipv': 'all'}, {'verdict': 'nomate', 'checks': 0}),
        ({'sfen': MATE5, 'rulef': 'tsume', 'post': 'MinLength', 'region': True, 'regionMax': 1},
         {'verdict': 'mate', 'mateLen': 5, 'mateLenMinimal': True, 'regionReason': 'wide region'}),
        # Both kings. A black king in check defends, as KomoringHeights reads it.
        ({'sfen': '8k/9/7G1/9/9/9/9/9/K8 b G 1'}, {'verdict': 'mate', 'mateLen': 1, 'rootOr': True}),
        ({'sfen': '8k/9/7G1/9/9/9/9/8r/8K b G 1', 'listMoves': True},
         {'verdict': 'nomate', 'rootOr': False, 'rootMoves': ['1i1h', '1i2i']}),
        ({'sfen': '9/9/9/9/9/9/1g7/9/K8 w g 1'}, {'verdict': 'mate', 'pv': ['G*9h'], 'rootOr': True,
                                                  'rootSfen': '9/9/9/9/9/9/1g7/9/K8 w g 1'}),
        # The only mate here would be the pawn drop.
        ({'sfen': '7lk/7l1/7G1/9/9/9/9/9/9 b P 1', 'listMoves': True, 'nodes': 100000}, {'rootMoves': ['2c1b', '2c2b']}),
    ]
    answers = B.raw(EXE, [json.dumps({'id': None, 'sfen': MATE1, **a}) for a, _ in fine])
    check('small questions', [(q, a) for (q, w), a in zip(fine, answers) if any(a.get(k) != v for k, v in w.items())],
          len(fine))

    with tempfile.TemporaryDirectory() as d:
        source, target = os.path.join(d, 'q'), os.path.join(d, 'a')
        with open(source, 'w', newline='\r\n') as f:
            f.write(json.dumps({'id': 1, 'sfen': MATE5, 'post': 'MinLength'}) + '\n\n' + good + '\nend\n' + good + '\n')
        p = subprocess.run([EXE, 'toki-batch', 'hash=8', 'nodes=0', 'rulef=toki', 'in=' + source, 'out=' + target],
                           capture_output=True, creationflags=B.FLAGS)
        got = [json.loads(x) for x in open(target, encoding='utf-8')]
        wrong = [] if p.returncode == 0 and [a['mateLen'] for a in got] == [5, 1] and got[0]['ruleF'] == 'toki' else [got]
        for bad in ('foo=1', 'hash=0', 'hash=x', 'rulef=1', 'threads=2', 'nodes', 'in=' + os.path.join(d, 'none')):
            p = subprocess.run([EXE, bad], capture_output=True, stdin=subprocess.DEVNULL, creationflags=B.FLAGS)
            if p.returncode != 2 or p.stdout or b'error' not in p.stderr:
                wrong.append(bad)
        check('arguments and files', wrong, 8)


if FIXED:
    inputs()
path = os.path.join(HERE, 'cases.jsonl') if FIXED else sys.argv[3]
figures = [json.loads(x) for x in open(path, encoding='utf-8')]
properties(figures)
region(figures)
tree(figures)
print('FAILED' if failures else 'all passed')
sys.exit(bool(failures))
