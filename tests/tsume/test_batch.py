"""Checks of toki-batch. Usage: python tests/tsume/test_batch.py BINARY [JOBS] [FIGURES.jsonl [NODES]]

Without FIGURES: the positions of cases.jsonl (TSUME's own machine-made figures. "none" is the shortest mate with
every reply counted, confirmed by KomoringHeights, null for no mate; "toki" is the length under Toki's own rule)
and the malformed questions below. About half a minute.
With FIGURES ({"id", "sfen"} per line): the same properties on those positions. There the shortest length found first
is taken as the length, so compare it with another solver (compare_kh.py)."""
import json
import os
import random
import re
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
    for rule in ('none', 'tsume'):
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
              {'maxlen': 5, 'keepTable': True}, {'post': 'MinLength', 'keepTable': True, 'rulef': 'tsume'},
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


# Lengths under the TSUME rule. Toki's own, with its exception for short recaptures, are two plies shorter.
RECAPTURE = [('9/9/4+R1+B2/6S2/9/6kg1/9/6S2/6r2 b b3g2s4n4l18p 1', 11),
             ('9/9/9/9/9/9/1R1GS1+S2/4k4/6+p+L1 b r2b3g2s4n3l17p 1', 15),
             ('9/9/9/9/6g2/5Bg2/5RS1S/4RG3/5S1k1 b bgs4n4l18p 1', 17)]


def region(rows):
    """rulef tsume: the main-line region against one question for each of its positions."""
    rule = {'rulef': 'tsume'}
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
    lengths = ask([{'sfen': s, 'rulef': 'tsume', 'post': 'MinLength'} for s, _ in RECAPTURE])
    check('tsume: no exception for short recaptures', [x for x, (_, w) in zip(lengths, RECAPTURE) if length(x) != w], len(lengths))


def tree(rows):
    """graph: the solution tree against the region and against one question per refutation."""
    rule = {'rulef': 'tsume'}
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


# How wrong checks fail at any length. (sfen, node, check, result, reply, distance), None: not looked at.
ESCAPES = [
    # No mate within the length left after 9c6f+ and 2b6f+, whatever the reply, but 7f6f loses three plies later.
    ('9/7B1/Bp1s5/3l+n4/3k5/1Sg6/4+N4/4+R4/9 b r3g2s2n3l17p 1', 'n0', '9c6f+', 'escape', '6e7d', None),
    ('9/7B1/Bp1s5/3l+n4/3k5/1Sg6/4+N4/4+R4/9 b r3g2s2n3l17p 1', 'n0', '2b6f+', 'escape', '6e7d', None),
    # Mates in one where a wrong check mates as well, only later.
    ('+S8/9/kP7/9/2G6/3+B5/9/9/9 b 17p4l4n3s3gb2r 1', 'n0', '7e7d', 'mate', '9c9d', 3),
    ('5k3/3G1n1R1/9/9/9/9/9/9/9 b Sr2b3g3s3n4l18p 1', 'n0', '2b2a+', 'mate', 'B*3a', 3),
    ('9/9/9/9/4+R4/9/4+BPk2/5R1L1/9 b b4g4s4n3l17p 1', 'n0', '5e3e', 'mate', 'G*3f', 5),
    ('9/2R6/9/9/9/9/7+R1/1S1k5/4L4 b 18p3l4n3s4g2b 1', 'n0', '2g5g', 'mate', '6h6i', 3),
    # An escape only because a pawn drop may not mate: with ufz=allow 2h4f mates in five by P*2h.
    ('9/6S2/7G1/4ppk2/7p1/9/5P3/7+B1/5S2L b 2NP2rb3g2s2n3l13p 1', 'n0', 'N*2f', 'escape', '3d3e', None),
    # The owner's figure in the other orientation, where the tree's own reply 3f4f loses.
    ('9/1B7/5s1pB/4+nl3/5k3/6gS1/4+N4/4+R4/9 b r3g2s2n3l17p 1', 'n0', '1c4f+', 'escape', '4e3d', None),
    # Only a drop between saves the king.
    ('9/9/9/9/9/6+B2/4+B3R/6g2/7k1 b r3g4s4n4l18p 1', 'n0', '1g2g', 'escape', 'L*2h', None),
]


def escapes(rows):
    """escapes: every reply given against a question of its own, and nothing else changes."""
    rule = {'rulef': 'tsume', 'post': 'MinLength', 'graph': True}
    sfens = [r['sfen'] for r in rows] + ([x[0] for x in ESCAPES] if FIXED else [])
    names = [r['id'] for r in rows] + list(range(len(sfens) - len(rows)))
    budget = {'nodes': 20_000}
    plain = ask([{'sfen': s, **rule, **budget} for s in sfens])
    a = ask([{'sfen': s, **rule, 'escapes': True, **budget} for s in sfens])
    again = ask([{'sfen': s, **rule, 'escapes': True, **budget} for s in reversed(sfens)], jobs=1 if FIXED else JOBS)
    other = ask([{'sfen': B.mirror_sfen(s), **rule, 'escapes': True, **budget} for s in sfens])
    warm = ask([{'sfen': s, **rule, 'escapes': True, 'hasYozume': True, 'ufzRoute': True, 'inert': True, **budget} for s in sfens]) if FIXED else a
    tiny = ask([{'sfen': s, **rule, 'escapes': True, 'nodes': 2_000} for s in sfens])
    wrong, questions, wanted, count, turned_other = [], [], [], {'escape': 0, 'mate': 0, 'open': 0}, 0
    for i, (s, x, y, z, m, w, t) in enumerate(zip(sfens, plain, a, reversed(again), other, warm, tiny)):
        if B.strip(y) != B.strip(z):
            wrong.append((names[i], 'order'))
        if 'solution' not in x:
            wrong += [(names[i], 'no tree')] * ('solution' in y)
            continue
        e = y['solution'].pop('escapes')
        if B.strip(x) != {k: v for k, v in B.strip(y).items() if not k.startswith('escape')}:
            wrong.append((names[i], 'another answer changed'))
        graph = x['solution']['graph']['nodes']
        if {(n, c) for n, v in e['nodes'].items() for c in v} != {(n, c['usi']) for n, v in graph.items() if v['side'] == 'attack'
                                                                    for c in v['moves'] if 'next' not in c}:
            wrong.append((names[i], 'not every wrong check'))
        given = [v for n in e['nodes'].values() for v in n.values()]
        if any(e[k] != sum(v['result'] == k for v in given) for k in count) or e['complete'] != (not e['open']):
            wrong.append((names[i], 'counts'))
        inside = [graph[n]['distance'] for n, v in e['nodes'].items() for d in v.values() if d.get('main')]
        if (e['yozume'], e['finalDetour']) != (sum(p >= 3 for p in inside), inside.count(1)):
            wrong.append((names[i], 'mates in the region'))
        # The same results by other routes, wherever both are decided.
        for z in (w, t):
            if 'solution' not in z:
                continue
            for n, v in z['solution']['escapes']['nodes'].items():
                for c, d in v.items():
                    mine = e['nodes'].get(n, {}).get(c)
                    if mine and 'open' not in (mine['result'], d['result']) and mine['result'] != d['result']:
                        wrong.append((names[i], n, c, mine, d))
        if 'solution' in m:
            back = {}
            for n, v in m['solution']['escapes']['nodes'].items():
                pos = B.mirror_sfen(m['solution']['graph']['nodes'][n]['sfen'])
                for c, d in v.items():
                    back.setdefault((pos, B.mirror_move(c)), []).append(d)
            for n, v in e['nodes'].items():
                for c, d in v.items():
                    for f in back.get((graph[n]['sfen'], c), [None]):
                        if f is None or 'open' in (d['result'], f['result']):
                            wrong += [(names[i], n, c, 'mirrored: missing')] * (f is None)
                        elif d['result'] != f['result'] or d.get('distance', 0) != f.get('distance', 0) and 'distance' in d and 'distance' in f:
                            wrong.append((names[i], n, c, d, f))
                        elif d['reply'] != B.mirror_move(f['reply']):
                            turned_other += 1
        for n, v in e['nodes'].items():
            for c, d in v.items():
                count[d['result']] += 1
                q = {'sfen': graph[n]['sfen'], 'nodes': 200_000}
                if d['result'] == 'escape':
                    questions.append({**q, 'moves': [c, d['reply']], 'listMoves': True})
                    wanted.append(('nomate', d['checks']))
                elif d['result'] == 'mate' and 'distance' in d:
                    questions += [{**q, 'moves': line, 'post': 'MinLength', 'rulef': 'tsume'} for line in ([c], [c, d['reply']])]
                    wanted += [('mate', d['distance'] - 1), ('mate', d['distance'] - 2)]
        if FIXED and i >= len(rows):
            _, n, c, result, reply, distance = ESCAPES[i - len(rows)]
            d = e['nodes'][n][c] if n else {}
            if (d.get('result'), d.get('reply'), d.get('distance')) != (result, reply, distance):
                wrong.append((names[i], c, d))
    if not FIXED and len(questions) > 20000:
        questions, wanted = questions[:20000], wanted[:20000]
    for q, (verdict, n), x in zip(questions, wanted, ask(questions)):
        if x['verdict'] != 'unknown' and (x['verdict'] != verdict or (len(x['rootMoves']) if verdict == 'nomate' else length(x)) != n):
            wrong.append((q, verdict, n, x['verdict']))
    # A length left open: each check has its own bound and the tree's reply. And no limit at all.
    for x in tiny:
        for n, v in x.get('solution', {}).get('escapes', {}).get('nodes', {}).items():
            old = {m['usi']: m for m in x['solution']['graph']['nodes'][n]['moves']}
            wrong += [(x['id'], n, c, d) for c, d in v.items() if 'distanceOver' in d and (d['reply'] != old[c]['refutation'] or
                      d['distanceOver'] < x['solution']['graph']['nodes'][n]['distance'])]
    if FIXED:
        free = ask([{'sfen': x[0], **rule, 'nodes': 0, 'escapes': True} for x in ESCAPES[:4]])
        wrong += [('no limit', x) for x in free if not x['solution']['escapes']['complete']]
    check(f'escapes: {count}, {len(questions)} asked again, {turned_other} other replies in the mirror', wrong, len(sfens))


# Diagrams with men that take no part: (sfen, squares and men).
IDLE = [('4k4/9/4P4/9/9/9/9/9/8P b G2r2b3g4s4n4l16p 1', [('1i', 'bP')]),
        ('4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1', []),
        # The two of a pair, a man of either side, and a promoted one.
        ('4k4/9/4P4/9/9/9/p8/9/P6+n1 b G2r2b3g4s3n4l15p 1', [('9i', 'bP'), ('9g', 'wP'), ('2i', 'w+N')]),
        # Horses and dragons, of either side: the engine keeps them in one group with the kings.
        *[(f'4k4/9/4P4/9/9/9/9/9/8{p} b {h} 1', [('1i', ('b' if p.isupper() else 'w') + p.upper())])
          for p, h in (('+b', 'G2rb3g4s4n4l17p'), ('+B', 'G2rb3g4s4n4l17p'), ('+r', 'Gr2b3g4s4n4l17p'), ('+R', 'Gr2b3g4s4n4l17p'))],
        # The pawn far down the file keeps the attacker from another mate, P*5c.
        ('3lkl3/9/3+P5/9/9/9/9/9/4P4 b GP2r2b3g4s4n2l15p 1', None)]


# Routes to a mate that only the ban on mate by a pawn drop prevents:
# (sfen, plies, (length, ply, move, kind, on the main line, last move) or None).
ROUTES = [('7k1/6R2/6L2/8G/9/9/9/9/9 b Pr2b3g4s4n3l17p 1', 5, (3, 1, '3b3a+', 'kaihi', True, 'P*1c')),
          (MATE5, 5, (1, 1, 'P*1b', 'dakai', True, 'P*1b')),
          # No sooner than the solution, but only that ban keeps it from being another one.
          ('8l/7p1/6N2/6S1k/6G2/9/9/9/9 b GP2r2b2g3s3n3l16p 1', 5, (5, 1, 'G*2e', 'kaihi', True, 'P*1c')),
          # It leaves the main region off the displayed line.
          ('8k/6Ssg/8G/4+R4/9/9/9/9/9 b r2b2g2s4n4l18p 1', 11, (9, 5, 'G*2c', 'dakai', False, 'P*1b')),
          # Pawns in hand but no route.
          ('8l/6k2/9/4N1S2/9/9/9/9/9 b RPr2b4g3s3n3l17p 1', None, None), ('4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1', 1, None),
          ('9/9/9/9/8B/9/5R3/5g1+rS/5+pkSg b b2g2s4n4l17p 1', 9, None)]


def material():
    """The tables must not go on when the defender holds other men: his hand is not part of their keys."""
    rng = random.Random(5)
    chain = ['7lk/7p1/9/6R2/9/9/9/9/9 b p 1', '7lk/7p1/9/6R2/9/9/9/9/9 b - 1', '8k/6G2/9/9/9/9/9/9/9 b Lp 1',
             '8k/6G2/9/9/9/9/9/9/9 b L 1', '8k/6G2/9/9/9/9/9/9/9 b Rp 1', '8k/6G2/9/9/9/9/9/9/9 b R 1']
    chain = [{'sfen': s, **extra} for s in chain + chain[::-1] for extra in ({}, {'maxlen': 1}, {'maxlen': 3}, {'post': 'MinLength'})]
    for r in rows_small():
        board, side, hands, *_ = r.split()
        mine = re.sub(r'\d*[a-z]', '', hands)
        for h in rng.sample(('', 'p', '2p', 'l', 'n', 'g', 's', 'gp'), 4):
            chain.append({'sfen': f'{board} {side} {mine + h or "-"} 1', **rng.choice(({}, {'maxlen': 3}, {'post': 'MinLength'}))})
    kept = ask([{**q, 'keepTable': True} for q in chain], jobs=1)
    fresh = ask(chain)
    check('keepTable with other men in hand', [(q, x['verdict'], y['verdict']) for q, x, y in zip(chain, kept, fresh)
          if (x['verdict'], length(x)) != (y['verdict'], length(y)) and 'unknown' not in (x['verdict'], y['verdict'])], len(chain))


def two_kings():
    """With a king of the attacker's own, a mate by a pawn drop is legal for the defender, too, under ufz=allow. So "nomate"
    there says nothing about the real rules. The flaws are judged by the real rules."""
    board = '5k3/4p2PB/5NKlr/5LLLB/9/9/9/9/9 b p 1'
    base = {'sfen': board, 'listMoves': True}
    real, free, after, loose = ask([base, {**base, 'ufz': 'allow'}, {**base, 'moves': ['1b2c']}, {**base, 'moves': ['1b2c'], 'ufz': 'allow'}])
    wrong = [] if (real['verdict'], free['verdict'], after['verdict'], loose['verdict']) == ('mate', 'nomate') * 2 else [real, free]
    wrong += [(after, loose)] * ((after['rootMoves'], loose['rootMoves']) != (['1c2c'], ['1c2c', 'P*3b']))
    x, = ask([{'sfen': board, 'rulef': 'tsume', 'post': 'MinLength', 'region': True, 'yozume': True, 'hasYozume': True}])
    y, = ask([{'sfen': board, 'multipv': 'all'}])
    first = x['region'][0]
    listed = {m['move'] for m in x['yozume'][0]['mates']} | {m for m, _ in first['moves']}
    wrong += [x] * (x['hasYozume'] != 'yes' or listed != {m['move'] for m in y['mates']})
    check('two kings', wrong, 5)


def missing():
    """Men left out of the diagram are counted, and what depends on all of them is refused."""
    whole, bare = '9/9/5BNk1/5G3/6S2/9/9/9/7B1 b 2r3g3s3n4l18p 1', '9/9/5BNk1/5G3/6S2/9/9/9/7B1 b - 1'
    rule = {'rulef': 'tsume', 'post': 'MinLength'}
    a = ask([{'sfen': whole, **rule, 'inert': True}, {'sfen': bare}, {'sfen': bare, **rule, 'inert': True}, {'sfen': bare, **rule, 'screen': True},
             {'sfen': bare, 'multipv': 'all'}, {'sfen': bare, 'checkDepth': 9}, {'sfen': '8k/9/7G1/9/9/9/9/9/8K b G2r2b2g4s4n4l18p 1'}])
    wrong = [] if [x.get('menMissing') for x in a] == [None, 33, None, None, 33, 33, None] else [a]
    wrong += [a[0]] * (a[0]['inert'] != [{'square': '2i', 'piece': 'bB'}])
    wrong += [x for x in a[2:4] if x['verdict'] != 'error' or '33 missing' not in x['error']]
    check('men missing from the diagram', wrong, len(a))


def reasons():
    """What was left out says why."""
    wrong, all_ = [], {'yozume': True, 'hasYozume': True, 'inert': True, 'ufzRoute': True}
    names = {'yozume': 'yozumeReason', 'hasYozume': 'hasYozumeReason', 'inert': 'inertReason', 'ufzRoute': 'ufzRouteReason'}
    rule = {'rulef': 'tsume', 'post': 'MinLength'}
    # A gold is left over.
    x, y = ask([{'sfen': '4k4/9/4P4/9/9/9/9/9/9 b 2G2r2b2g4s4n4l17p 1', **rule, **all_, **extra} for extra in ({'screen': True}, {})])
    wrong += [x] * (x['flaw'] != 'amari' or any(k in x or x.get(r) != 'flawed' for k, r in names.items()))
    wrong += [y] * (any(k not in y or r in y for k, r in names.items()))
    for x in ask([{'sfen': r, **rule, **all_, 'screen': True, 'nodes': n} for r in rows_small() for n in (30, 3000)]):
        if x['verdict'] == 'mate':
            wrong += [(k, x) for k, r in names.items() if (k in x) == (x.get(r) in ('flawed', 'no region')) or k not in x and r not in x]
            wrong += [x] * ('flaw' not in x or 'regionReason' in x and x['flaw'] != 'open')
    check('reasons', wrong, 122)


def rows_small():
    return [r['sfen'] for r in figures[:60]]


def rules():
    """A surplus at a defence root, and answers without the nodes to know them."""
    wrong = []
    # The only reply, and the attacker is left with a gold.
    for extra in {'rulef': 'none'}, {'rulef': 'tsume'}:
        x, = ask([{'sfen': '7lk/7n1/7N1/8P/9/9/9/9/9 w 2G 1', 'post': 'MinLength', 'replies': True, **extra}])
        wrong += [(extra, x)] * (x['mateLen'] != 2 or x['longest'] != ['1a1b'])
        # The same in the region of a mate that leaves a piece, too.
        for x in ask([{'sfen': r, 'post': 'MinLength', 'region': True, 'replies': True, **extra} for r in rows_small()]):
            wrong += [(extra, x)] * (x['verdict'] == 'mate' and 'region' not in x or x['verdict'] == 'error')
    # "mate" of checkDepth is false only if that is proved.
    x = ask([{'sfen': '4k4/9/9/5N3/9/9/9/9/9 b G 1', 'checkDepth': 1, 'nodes': n} for n in range(1, 40)])
    seen = [y['mate'] for y in x]
    wrong += [seen] * (seen[0] is not None or seen[-1] is not True or False in seen)
    x, = ask([{'sfen': '1k1s5/9/9/R8/9/9/9/9/9 b - 1', 'checkDepth': 63}])
    wrong += [x] * (x['mate'] is not False or not x['exact'])
    # More nodes never turn an answer round.
    few = [(s, q) for s in rows_small()[:25] for q in ({}, {'post': 'MinLength', 'rulef': 'tsume', 'screen': True, 'yozume': True})]
    steps = [1, 2, 3, 5, 10, 20, 50, 100, 300, 1000, 10_000, 1_000_000]
    a = ask([{'sfen': s, 'nodes': n, **q} for s, q in few for n in steps])
    for i, (s, q) in enumerate(few):
        part = a[i * len(steps):(i + 1) * len(steps)]
        for key, open_ in ('verdict', 'unknown'), ('hasYozume', 'open'), ('flaw', 'open'):
            said = {x[key] for x in part if key in x} - {open_}
            if key == 'flaw':       # which flaw is certain first depends on the nodes, that there is one does not
                said = {x is not None for x in said}
            wrong += [(s, key, said)] * (len(said) > 1)
        for x in part:
            if x.get('yozumeComplete') and any(n['unknown'] for n in x['yozume']) or x.get('inertComplete') and x['inertUndecided']:
                wrong.append((s, 'complete', x))
    check('surplus, and few nodes', wrong, len(a))


def routes():
    rule = {'rulef': 'tsume', 'post': 'MinLength', 'ufzRoute': True}
    wrong = []
    for (sfen, plies, want), x in zip(ROUTES, ask([{'sfen': s, **rule} for s, _, _ in ROUTES])):
        t = x['ufzRoute']
        r = t['route']
        got = r and (r['length'], r['ply'], r['move'], r['kind'], 'path' not in r, r['pv'][-1])
        if got != want or t['has'] != bool(want) or not t['complete'] or plies and x['mateLen'] != plies:
            wrong.append((sfen, x['mateLen'], t))
    # Too few nodes for some question: open, and never a wrong answer.
    small = [(s, n) for s, _, _ in ROUTES for n in (3, 10, 20, 30, 40, 60, 100, 200, 300)]
    full = {s: x['ufzRoute'] for (s, _, _), x in zip(ROUTES, ask([{'sfen': s, **rule} for s, _, _ in ROUTES]))}
    kinds = set()
    for (s, n), x in zip(small, ask([{'sfen': s, **rule, 'nodes': n} for s, n in small])):
        if 'ufzRoute' in x:
            t = x['ufzRoute']
            kinds.add((t['has'], t['complete']))
            r, f = t['route'] or {}, full[s]['route'] or {}
            cut = 'endsPawnDropReason' in r
            same = {k: v for k, v in r.items() if k not in ('pv', 'endsPawnDrop', 'endsPawnDropReason')} == \
                {k: v for k, v in f.items() if k not in ('pv', 'endsPawnDrop')} if cut else t == full[s]
            if t['complete'] and not same or t['has'] is None and (t['complete'] or t['route']):
                wrong.append((s, n, t))
            # "false" is a claim about every line, null is not.
            if r and (r['endsPawnDrop'] is None) != cut or r and r['endsPawnDrop'] is not None and t['complete'] and \
                    r['endsPawnDrop'] != f['endsPawnDrop']:
                wrong.append((s, n, 'endsPawnDrop', r))
    if (None, False) not in kinds:
        wrong.append(('no open answer', kinds))
    check('ufzRoute: fixed figures, and with few nodes', wrong, len(ROUTES) + len(small))


def usi():
    """The notice of toki itself (PAWN_ROUTE_MODE), if it was built next to toki-batch."""
    exe = os.path.join(os.path.dirname(EXE), 'toki' + os.path.splitext(EXE)[1])
    if not os.path.exists(exe):
        return
    want = ['1手目 ▲３一飛成 なら3手目 ▲１三歩打 が打歩詰', '1手目 ▲１二歩打 が打歩詰', None, None, 'なし', 'なし']
    wrong = []
    for on in (False, True):
        lines = ['usi', f'setoption name PAWN_ROUTE_MODE value {str(on).lower()}', 'setoption name OPTIMAL_LIMIT value 99', 'isready']
        p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=B.FLAGS)
        for (sfen, _, _), text in zip(ROUTES, want):
            p.stdin.write(''.join(x + '\n' for x in [*lines, 'usinewgame', 'position sfen ' + sfen, 'go mate infinite']).encode())
            p.stdin.flush()
            lines, out = [], b''
            while not out.splitlines()[-1:] or not out.splitlines()[-1].startswith(b'checkmate'):
                out += p.stdout.readline()
            got = [x for code in ('utf-8', 'cp932') for x in out.decode(code, 'replace').splitlines() if '打歩詰の打開' in x]
            if len(got) != on or on and text and not got[0].endswith('打歩詰の打開' + ('' if text == 'なし' else '\u3000') + text):
                wrong.append((sfen, on, got))
        p.stdin.write(b'quit\n')
        p.stdin.close()
        p.wait()
    check('toki: PAWN_ROUTE_MODE', wrong, 2 * len(want))


def depths(rows):
    """checkDepth against its definition, with the moves of toki-batch but a search of our own that keeps nothing."""
    boards = ['1k1s5/9/9/R8/9/9/9/9/9 b - 1',       # the rook would go on for ever but for the repetition
              '4k4/9/9/9/9/9/9/9/4P4 b - 1', '7k1/9/9/9/9/9/9/9/1R7 b - 1', '9/9/4k4/9/9/9/9/9/9 b G 1', '7lk/7l1/7G1/9/9/9/9/9/9 b P 1',
              '4k4/9/4P4/9/9/9/9/9/9 b G 1', '9/9/5R3/6k2/9/9/9/9/9 b - 1'] + [
                  r['sfen'].split()[0] + ' b - 1' for r in rows if r['none'] and r['none'] <= 5]
    got = ask([{'sfen': s, 'checkDepth': 5, 'nodes': 2_000_000} for s in boards])
    # Every position up to three checks deep, level by level. The hands and the ply are part of rootSfen.
    # A number three stands for three or more.
    after, seen, level = {}, set(), [' '.join(s.split()[:3]) for s in boards]
    start = list(level)
    for depth in range(6):
        level = [s for s in dict.fromkeys(level) if s not in seen]
        seen.update(level)
        moves = [x.get('rootMoves') or [] for x in ask([{'sfen': s + ' 1', 'listMoves': True, 'nodes': 1} for s in level])]
        pairs = [(s, m) for s, ms in zip(level, moves) for m in ms]
        to = [' '.join(x['rootSfen'].split()[:3]) for x in ask([{'sfen': s + ' 1', 'moves': [m], 'nodes': 1} for s, m in pairs])]
        for s in level:
            after[s] = []
        for (s, m), t in zip(pairs, to):
            after[s].append((m, t))
        level = to if len(to) < 60_000 else []

    def attack(s, path, most):
        return max([0] + [1 + defend(t, path + [t], most - 1) for _, t in after[s] if t not in path]) if most else 0

    def defend(s, path, most):
        if not most:
            return 0
        return min([99] + [0 if t in path else attack(t, path + [t], most) for _, t in after[s]])
    wrong, count = [], 0
    for s, root, x in zip(boards, start, got):
        if any(t not in after for _, a in after[root] for _, t in after.get(a, [(0, None)])):
            continue
        count += 1
        want = min(3, attack(root, [root], 3))
        if x['verdict'] != 'checkDepth' or min(3, x['checks']) != want or x['checkPly'] != max(0, 2 * x['checks'] - 1) \
                or x['exact'] == (x['capped'] or x['budgetOut']) or x['capped'] != (x['checks'] == 3):
            wrong.append((s, want, x))
    check('checkDepth by its definition', wrong, count)


def flaws(rows):
    """yozume, ufzRoute and inert against questions of their own for each position of the region."""
    rule = {'rulef': 'tsume'}
    ask = lambda questions: B.ask(EXE, questions, 'hash=64 nodes=200000', JOBS)     # some of the other checks never end
    full = {'post': 'MinLength', 'region': True, 'yozume': True, 'ufzRoute': True, 'inert': True, **rule}
    a = ask([{'sfen': r['sfen'], **full} for r in rows])
    first = ask([{'sfen': r['sfen'], **full, 'firstFlaw': True} for r in rows])
    other = ask([{'sfen': turned(r['sfen']), **full} for r in rows])
    wrong, mates = [], [(r, x, y, z) for r, x, y, z in zip(rows, a, first, other) if 'region' in x]
    for r, x, y, z in mates:
        if sorted((turned_move(n['square'] * 2)[:2], n['piece'][0] == 'w', n['piece'][1:]) for n in z['inert']) != \
                sorted((n['square'], n['piece'][0] == 'b', n['piece'][1:]) for n in x['inert']):
            wrong += [(r['id'], 'inert, turned')] * (not x['inertUndecided'] and not z['inertUndecided'])
        routes = [t['route'] and (t['route']['length'], t['route']['ply']) for t in (x['ufzRoute'], z['ufzRoute']) if t['complete']]
        if len(set(routes)) > 1 or [n['plies'] for n in z['yozume']] != [n['plies'] for n in x['yozume']]:
            wrong.append((r['id'], 'turned'))
        if x.get('inertReason', 'nodes') != 'nodes':
            wrong.append((r['id'], x['inertReason']))
        found = any(n['mates'] for n in x['yozume'])
        if found and 'yozume' in y and not (any(n['mates'] for n in y['yozume']) and not y['yozumeVisited']):
            wrong.append((r['id'], 'firstFlaw'))
        if not found and 'yozume' in y and (y['yozume'], y['yozumeVisited']) != (x['yozume'], True):
            wrong.append((r['id'], 'firstFlaw without one'))
        for t in (x, y, z):
            if 'yozume' in t and t['yozumeComplete'] != (t['yozumeVisited'] and not any(n['unknown'] for n in t['yozume'])):
                wrong.append((r['id'], 'complete'))
        if [n['pos'] for n in x['region'] if n['or'] and n['main'] and n['plies'] >= 3] != [n['pos'] for n in x['yozume']]:
            wrong.append((r['id'], 'positions'))
    check('yozume, ufzRoute, inert: mirror and firstFlaw', wrong, len(mates))

    nodes = [(r['id'], n, dict(next(m['moves'] for m in x['region'] if m['pos'] == n['pos'] and m['plies'] == n['plies'])))
             for r, x, _, _ in mates for n in x['yozume'][:20]]
    real = ask([{'sfen': n['pos'] + ' 1', 'multipv': 'all', 'rulef': 'none'} for _, n, _ in nodes])
    free = ask([{'sfen': n['pos'] + ' 1', 'multipv': 'all', 'rulef': 'none', 'maxlen': 1, 'ufz': 'allow'} for _, n, _ in nodes])
    wrong = []
    for (i, n, correct), x, y in zip(nodes, real, free):
        listed = {m['move'] for m in n['mates']}
        if x['unknown'] or n['unknown']:
            continue
        if {m['move'] for m in x['mates']} - set(correct) != listed or not set(correct) <= {m['move'] for m in x['mates']} \
                or n['checks'] != x['checks']:
            wrong.append((i, n))
        if {m['move'] for m in y['mates']} - set(entries(x)) != set(n.get('illegalPawnMates', ())):
            wrong.append((i, n, 'pawn'))
    check('yozume: every position as a question of its own', wrong, len(nodes))

    # Yes or no only, from the region and the full list.
    def ties(x):
        """(certain, distant drops left to the caller) among the correct checks."""
        sure, drops = False, False
        for n in x['region']:
            ms = [m for m, _ in n['moves']]
            if not (n['or'] and n['main'] and len(ms) > 1 and (n['plies'] >= 3 or x['mateLen'] == 1)):
                continue
            if n['plies'] == 1:
                sure |= len({m[:2] for m in ms}) > 1
            elif all(m[1] == '*' and m[0] == ms[0][0] for m in ms):
                # Two drops of a line piece from the same direction may join again.
                k = king(n['pos'])
                sign = lambda a: (a > 0) - (a < 0)
                away = {(sign(int(m[2]) - k[0]), sign(ord(m[3]) - k[1])) for m in ms}
                drops |= ms[0][0] in 'LBR' and len(away) == 1
                sure |= not (ms[0][0] in 'LBR' and len(away) == 1)
            elif len(ms) == 2 and ms[0][:4] == ms[1][:4]:
                a, b = ({m for m, t in x['region'][to]['moves'] if x['region'][to]['amari'] or not x['region'][t]['amari']}
                        for _, to in n['moves'])
                sure |= not a or a != b or any(m[2:4] != ms[0][2:4] or m[1] == '*' for m in a)
            else:
                sure = True
        return sure, drops

    def king(pos):
        for y, row in enumerate(pos.split()[0].split('/')):
            f = 9
            for c in re.findall(r'\+?[^\d+]|\d', row):
                if c == 'k':
                    return f, 97 + y
                f -= int(c) if c.isdigit() else 1

    rows_ = [r for r, *_ in mates]
    quick = ask([{'sfen': r['sfen'], 'post': 'MinLength', 'hasYozume': True, **rule} for r in rows_])
    screen = ask([{'sfen': r['sfen'], 'post': 'MinLength', 'screen': True, **rule} for r in rows_])
    wrong, count = [], {}
    for (r, x, _, _), q, s in zip(mates, quick, screen):
        sure, drops = ties(x)
        sure |= any(n['mates'] for n in x['yozume'])
        unknown = any(n['unknown'] for n in x['yozume'])
        want = 'yes' if sure else 'open' if drops or unknown else 'no'
        got = q['hasYozume']
        count[got] = count.get(got, 0) + 1
        if got != want and not (unknown and want == 'open' and not drops) and not (got == 'open' and q['yozumeOpen']):
            wrong.append((r['id'], want, got))
        amari = not x['region'][0]['clean'] or x['mateLen'] > 1 and any(
            n['or'] and n['main'] and n['plies'] == 1 and any(x['region'][to]['hand'] != '-' for _, to in n['moves']) and len(n['moves']) > 1
            for n in x['region'])
        want = 'amari' if amari else 'yozume' if got == 'yes' else 'inert' if x['inert'] else 'open' if got == 'open' or x['inertUndecided'] else None
        if (s['flaw'] or '').replace('finalAmari', 'amari') != (want or ''):
            wrong.append((r['id'], 'screen', want, s['flaw']))
    check(f'hasYozume and screen against the full lists ({count})', wrong, len(mates))

    # The shortest route, by its definition.
    asked = [(j, n, x['mateLen'] - n['plies']) for j, (_, x, _, _) in enumerate(mates) for n in x['region'] if n['or'] and n['main']]
    free = ask([{'sfen': n['pos'] + ' 1', 'multipv': 'all', 'post': 'MinLength', 'maxlen': n['plies'], 'ufz': 'allow', **rule} for _, n, _ in asked])
    real = ask([{'sfen': n['pos'] + ' 1', 'multipv': 'all', 'post': 'MinLength', 'maxlen': n['plies'], **rule} for _, n, _ in asked])
    best, open_ = {}, set()
    for (j, n, before), x, y in zip(asked, free, real):
        if x['unknown'] or y['unknown']:
            open_.add(j)
        lengths = {m['move']: m['mateLen'] for m in y['mates']}
        for m in x['mates']:
            if m['mateLen'] < lengths.get(m['move'], 9999):
                best[j] = min(best.get(j, (9999,)), (before + m['mateLen'], before + 1))
    wrong = []
    for j, (r, x, _, _) in enumerate(mates):
        t = x['ufzRoute']
        got = (t['route']['length'], t['route']['ply']) if t['has'] else None
        if t['complete'] and j not in open_ and got != best.get(j):
            wrong.append((r['id'], t, best.get(j)))
        if got and (len(t['route']['pv']) != t['route']['relaxedLen'] or t['route']['gap'] != x['mateLen'] - got[0]):
            wrong.append((r['id'], t))
    check(f'ufzRoute: {len(best)} routes by their definition', wrong, len(mates))

    # Without an idle man nothing changes.
    question, wrong, wanted = [], [], []
    for r, x, _, _ in mates:
        for man in x['inert']:
            board, side, hand, *_ = r['sfen'].split()
            if any(man['square'] in (m[:2], m[2:4]) for n in x['region'] for m, _ in n['moves']):
                wrong.append((r['id'], man))
            flat = [[c for cell in re.findall(r'\+?[^\d+]|\d', row) for c in ('.' * int(cell) if cell.isdigit() else [cell])]
                    for row in board.split('/')]
            y, c = ord(man['square'][1]) - 97, 9 - int(man['square'][0])
            piece, flat[y][c] = flat[y][c][-1].lower(), '.'
            text = '/'.join(re.sub(r'\.+', lambda d: str(len(d[0])), ''.join(row)) for row in flat)
            question.append({'sfen': f'{text} {side} {(hand if hand != "-" else "") + piece} 1', 'post': 'MinLength', **rule})
            wanted.append(x['mateLen'])
    wrong += [(q, w, x['verdict']) for q, w, x in zip(question, wanted, ask(question)) if x['verdict'] == 'mate' and length(x) != w
              or x['verdict'] not in ('mate', 'unknown')]
    got = ask([{'sfen': s, 'post': 'MinLength', 'inert': True, **rule} for s, _ in IDLE])
    wrong += [(s, x['inert']) for (s, w), x in zip(IDLE, got) if w is not None and [(m['square'], m['piece']) for m in x['inert']] != w]
    check('inert: fixed diagrams, and the length without each such man', wrong, len(question) + len(IDLE))


# Fields of earlier versions. A caller that still sends one must hear of it.
GONE = {'movingBlocks': False, 'surplusTies': False, 'shortRecapture': False, 'checkLine': True, 'regionMax': 1000, 'escapeNodes': 9}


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
        q(ufz='maybe'): 'bad ufz', q(ufz=1): 'bad ufz', q(inert=True): 'inert', q(yozume=True, post='MinLength'): 'inert',
        q(ufzRoute=True, post='MinLength', rulef='tsume', ufz='allow'): 'without', q(firstFlaw='x'): 'bad firstFlaw',
        q(checkDepth=0): 'bad checkDepth', q(checkDepth=9, multipv='all'): 'of its own',
        q(checkDepth=9, moves=['G*1b']): 'attacker to move', q(screen=True): 'screen', q(nodes=2**63): 'bad nodes',
        q(sfen='8k/9/7G1/9/9/9/9/9/9 b G 2147483647'): 'move number', q(graph=True): 'graph needs', q(escapes=True): 'escapes needs graph',
        q(sfen='7bk/9/6G2/7N1/5K3/9/9/9/9 b RG 1', rulef='tsume', post='MinLength', graph=True, escapes=True): 'without a king',
        q(rulef='tsume', post='MinLength', graph=True, escapes=True, ufz='allow'): 'without ufz',
        q(nodes=10**12 + 1): 'bad nodes',
        q(pv='canonical'): 'unknown field', q(multipv=2): 'not supported', q(post='UpperBound'): 'not supported',
        **{q(rulef='tsume', post='MinLength', **{k: v}): 'unknown field ' + k for k, v in GONE.items()}, q(rulef='toki'): 'not supported',
        q(region=True): 'region needs', q(region=True, post='MinLength', multipv='all'): 'region needs',
        q(replies=True): 'replies', q(threads=2): 'unknown field', q(nodes=-1): 'bad nodes', q(nodes=1.5): 'bad nodes', q(nodes='9'): 'bad nodes',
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
        # Both kings. A black king in check defends, as KomoringHeights reads it.
        ({'sfen': '8k/9/7G1/9/9/9/9/9/K8 b G 1'}, {'verdict': 'mate', 'mateLen': 1, 'rootOr': True}),
        ({'sfen': '8k/9/7G1/9/9/9/9/8r/8K b G 1', 'listMoves': True},
         {'verdict': 'nomate', 'rootOr': False, 'rootMoves': ['1i1h', '1i2i']}),
        ({'sfen': '9/9/9/9/9/9/1g7/9/K8 w g 1'}, {'verdict': 'mate', 'pv': ['G*9h'], 'rootOr': True,
                                                  'rootSfen': '9/9/9/9/9/9/1g7/9/K8 w g 1'}),
        # The only mate here would be the pawn drop.
        ({'sfen': '7lk/7l1/7G1/9/9/9/9/9/9 b P 1', 'listMoves': True, 'nodes': 100000}, {'rootMoves': ['2c1b', '2c2b']}),
        # The switch holds for one question only: here it is legal, in the next it is not.
        ({'sfen': '7lk/7l1/7G1/9/9/9/9/9/9 b P 1', 'listMoves': True, 'ufz': 'allow'},
         {'verdict': 'mate', 'mateLen': 1, 'pv': ['P*1b'], 'ufz': 'allow', 'rootMoves': ['2c1b', '2c2b', 'P*1b']}),
        ({'sfen': '7lk/7l1/7G1/9/9/9/9/9/9 b P 1', 'moves': ['P*1b'], 'ufz': 'allow'}, {'verdict': 'mate', 'mateLen': 0}),
        ({'sfen': '7lk/7l1/7G1/9/9/9/9/9/9 b P 1', 'listMoves': True, 'nodes': 100000}, {'rootMoves': ['2c1b', '2c2b']}),
    ]
    answers = B.raw(EXE, [json.dumps({'id': None, 'sfen': MATE1, **a}) for a, _ in fine])
    check('small questions', [(q, a) for (q, w), a in zip(fine, answers) if any(a.get(k) != v for k, v in w.items())],
          len(fine))

    with tempfile.TemporaryDirectory() as d:
        source, target = os.path.join(d, 'q'), os.path.join(d, 'a')
        with open(source, 'w', newline='\r\n') as f:
            f.write(json.dumps({'id': 1, 'sfen': MATE5, 'post': 'MinLength'}) + '\n\n' + good + '\nend\n' + good + '\n')
        p = subprocess.run([EXE, 'toki-batch', 'hash=8', 'nodes=0', 'in=' + source, 'out=' + target],
                           capture_output=True, creationflags=B.FLAGS)
        got = [json.loads(x) for x in open(target, encoding='utf-8')]
        wrong = [] if p.returncode == 0 and [a['mateLen'] for a in got] == [5, 1] and got[0]['ruleF'] == 'none' else [got]
        for bad in ('foo=1', 'hash=0', 'hash=x', 'rulef=tsume', 'threads=1', 'nodes', 'in=' + os.path.join(d, 'none')):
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
escapes(figures)
if FIXED:
    material()
    two_kings()
    missing()
    reasons()
    rules()
    routes()
    usi()
    depths(figures)
flaws(figures)
print('FAILED' if failures else 'all passed')
sys.exit(bool(failures))
