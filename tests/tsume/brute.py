"""Toki against a small full-width search of our own, on random positions with few men.

Usage: python tests/tsume/brute.py BINARY [COUNT [SEED [JOBS]]]

Nothing here comes from the engine: the moves are generated square by square, and every line is played out to PLIES
plies. It is slow and simple on purpose. The defender may hold any men, so the sets of men differ from one position to
the next, and every second question keeps the tables of the one before."""
import functools
import random
import re
import sys

import batchlib as B

PLIES = 5
ORTHO, DIAG = ((0, 1), (0, -1), (1, 0), (-1, 0)), ((1, 1), (1, -1), (-1, 1), (-1, -1))
GOLD = ((0, -1), (1, -1), (-1, -1), (1, 0), (-1, 0), (0, 1))     # (file to the left, rank down), for black
STEP = {'P': ((0, -1),), 'N': ((1, -2), (-1, -2)), 'S': ((0, -1), *DIAG), 'G': GOLD, 'K': ORTHO + DIAG, 'L': (), 'B': (), 'R': (),
        '+B': ORTHO, '+R': DIAG, **{'+' + p: GOLD for p in 'PLNS'}}
SLIDE = {'L': ((0, -1),), 'B': DIAG, 'R': ORTHO, '+B': DIAG, '+R': ORTHO}
STOCK = {'P': 18, 'L': 4, 'N': 4, 'S': 4, 'G': 4, 'B': 2, 'R': 2}
name = lambda s: f'{s[0]}{chr(96 + s[1])}'

# A position is (board, black's hand, white's hand): board a sorted tuple of ((file, rank), black?, man).


def reach(men, at, black, man):
    """Squares it guards, its own men included."""
    d = 1 if black else -1
    for f, r in STEP[man]:
        to = at[0] + f * d, at[1] + r * d
        if 1 <= to[0] <= 9 and 1 <= to[1] <= 9:
            yield to
    for f, r in SLIDE.get(man, ()):
        to = at[0] + f * d, at[1] + r * d
        while 1 <= to[0] <= 9 and 1 <= to[1] <= 9:
            yield to
            if to in men:
                break
            to = to[0] + f * d, to[1] + r * d


def in_check(men, black):
    king = next((s for s, (b, p) in men.items() if p == 'K' and b == black), None)
    return king is not None and any(king in reach(men, s, b, p) for s, (b, p) in men.items() if b != black)


def stuck(man, black, rank):
    left = rank - 1 if black else 9 - rank
    return man in 'PL' and left < 1 or man == 'N' and left < 2


@functools.lru_cache(None)
def moves(pos, black, free):
    """Legal moves that check (black) or that are legal at all (white), with the position after each. free: a mate by
    a pawn drop is legal, too."""
    board, *hands = pos
    men = {s: (b, p) for s, b, p in board}
    found = []

    def add(text, after, hand, pawn=False):
        if in_check(after, black) or black and not in_check(after, False):
            return
        new = (tuple(sorted((s, b, p) for s, (b, p) in after.items())), *(hand if black else hand[::-1]))
        # This is recursive, but only one ply deep: the answer to a pawn drop cannot be another mate that matters.
        if pawn and not free and in_check(after, not black) and not replies(new, not black):
            return
        found.append((text, new))
    mine, theirs = (hands[0], hands[1]) if black else (hands[1], hands[0])
    for s, (b, man) in men.items():
        if b != black:
            continue
        for to in set(reach(men, s, b, man)):
            if to in men and (men[to][0] == black or men[to][1] == 'K'):
                continue
            hand = ''.join(sorted(mine + men[to][1][-1])) if to in men else mine
            zone = any((r <= 3 if black else r >= 7) for r in (s[1], to[1]))
            for up in (False, True):
                if up and (not zone or man[0] == '+' or man in 'KG') or not up and stuck(man, black, to[1]):
                    continue
                after = {k: v for k, v in men.items() if k != s}
                after[to] = (black, '+' + man if up else man)
                add(name(s) + name(to) + '+' * up, after, (hand, theirs))
    # A drop checks by itself, and only a drop between the king and every man that checks him answers a check.
    king = next(s for s, (b, p) in men.items() if p == 'K' and b != black) if black else None
    checkers = [set(reach(men, s, b, p)) for s, (b, p) in men.items() if b != black and any(
        men.get(t) == (black, 'K') for t in reach(men, s, b, p))]
    for man in sorted(set(mine)):
        for f in range(1, 10):
            for r in range(1, 10):
                if (f, r) in men or stuck(man, black, r) or any((f, r) not in c for c in checkers):
                    continue
                if black and king not in reach(men, (f, r), black, man):
                    continue
                if man == 'P' and any(men.get((f, k)) == (black, 'P') for k in range(1, 10)):
                    continue
                add(man + '*' + name((f, r)), {**men, (f, r): (black, man)}, (mine.replace(man, '', 1), theirs), man == 'P')
    return found


def replies(pos, black):
    """Is there any way out of check, for either side?"""
    board, *hands = pos
    men = {s: (b, p) for s, b, p in board}
    mine = hands[0] if black else hands[1]
    for s, (b, man) in men.items():
        if b == black:
            for to in set(reach(men, s, b, man)):
                if to not in men or men[to][0] != black:
                    after = {k: v for k, v in men.items() if k != s}
                    after[to] = (b, man)
                    if not in_check(after, black):
                        return True
    # Any man will do on a square, if it may stand there at all.
    return any(not in_check({**men, (f, r): (black, man)}, black) for man in set(mine) for f in range(1, 10) for r in range(1, 10)
               if (f, r) not in men and not stuck(man, black, r)
               and not (man == 'P' and any(men.get((f, k)) == (black, 'P') for k in range(1, 10))))


@functools.lru_cache(None)
def mates(pos, left, free=False):
    """Black mates within 'left' plies, every reply counted."""
    return left > 0 and any(mated(p, left - 1, free) for _, p in moves(pos, True, free))


@functools.lru_cache(None)
def mated(pos, left, free=False):
    out = moves(pos, False, free)
    return not out or left >= 2 and all(mates(p, left - 1, free) for _, p in out)


def shortest(pos, black):
    return next((n for n in range(black, PLIES + 1, 2) if (mates if black else mated)(pos, n)), None)


def interposes(pos, m):
    men = {s: (b, p) for s, b, p in pos[0]}
    square = lambda t: (int(t[0]), ord(t[1]) - 96)
    return m[1] == '*' or men[square(m)] != (False, 'K') and square(m[2:]) not in men


def solution(pos, plies):
    """Every position on a shortest mate against longest replies, with the moves that stay on one. Nothing if some reply
    is an interposition: which of those count takes the rules."""
    nodes, todo = {}, [(pos, True, plies)]
    while todo:
        p, black, left = todo.pop()
        if (sfen(p), black, left) in nodes:
            continue
        out = moves(p, black, False)
        if black and any(interposes(q, m) for _, q in out for m, _ in moves(q, False, False)):
            return None
        good = [(m, q) for m, q in out if shortest(q, not black) == left - 1]
        nodes[sfen(p), black, left] = {m for m, _ in good}
        todo += [(q, not black, left - 1) for _, q in good]
    return nodes


def sfen(pos):
    board, black, white = pos
    men = {s: (b, p) for s, b, p in board}
    rows = '/'.join(re.sub(r'\.+', lambda m: str(len(m[0])), ''.join(
        men[f, r][1] if (f, r) in men and men[f, r][0] else men[f, r][1].lower() if (f, r) in men else '.'
        for f in range(9, 0, -1))) for r in range(1, 10))
    text = lambda h: ''.join((str(h.count(p)) if h.count(p) > 1 else '') + p for p in 'RBGSNLP' if p in h)
    return f'{rows} b {(text(black) + text(white).lower()) or "-"} 1'


def parse(text):
    rows, _, hands, *_ = text.split()
    board = []
    for r, row in enumerate(rows.split('/'), 1):
        f = 9
        for c in re.findall(r'\+?[^\d+]|\d', row):
            if c.isdigit():
                f -= int(c)
            else:
                board.append(((f, r), c[-1].isupper(), c.upper()))
                f -= 1
    both = ['', '']
    for n, c in re.findall(r'(\d*)([A-Za-z])', hands):
        both[c.islower()] += c.upper() * int(n or 1)
    return (tuple(sorted(board)), *(''.join(sorted(h)) for h in both))


def position(rng):
    while True:
        stock = {p: n for p, n in STOCK.items()}
        king = rng.randint(1, 9), rng.choice((1, 1, 2, 3, 5, 9))
        men = {king: (False, 'K')}
        if rng.random() < .15:
            men[rng.choice([s for s in ((f, r) for f in range(1, 10) for r in range(1, 10)) if s != king])] = (True, 'K')

        def take():
            p = rng.choice([p for p, n in stock.items() if n for _ in range(3 if p in 'GSPBR' else 2)])
            stock[p] -= 1
            return p
        for black, most in (True, 4), (False, 3):
            for _ in range(rng.randint(1 if black else 0, most)):
                p, near = take(), 2 if rng.random() < .8 else 8
                at = tuple(min(9, max(1, k + rng.randint(-near, near))) for k in king)
                if p != 'G' and rng.random() < .25:
                    p = '+' + p
                if at not in men and not stuck(p, black, at[1]) and not (
                        p == 'P' and any(men.get((at[0], r)) == (black, 'P') for r in range(1, 10))):
                    men[at] = (black, p)
        hands = [''.join(sorted(take() for _ in range(rng.randint(0, 2)))) for _ in 'bw']
        if not in_check(men, False) and not in_check(men, True):
            return (tuple(sorted((s, b, p) for s, (b, p) in men.items())), *hands)


def main():
    exe = sys.argv[1]
    count, seed, jobs = (int(x) if x else d for x, d in zip((sys.argv[2:] + [''] * 3)[:3], (200, 1, 2)))
    rng, positions = random.Random(seed), []
    while len(positions) < count:
        some = [position(rng) for _ in range(500)]
        # Most of them are no mate. Keep one in twenty of those, the engine's word being taken only for this choice.
        for p, x in zip(some, B.ask(exe, [{'sfen': sfen(p), 'nodes': 3000} for p in some], 'hash=16', jobs)):
            if x['verdict'] == 'mate' or rng.random() < .05:
                positions.append(p)
                # The same board and attacker again, with other men in the defender's hand.
                if rng.random() < .3:
                    used = [q[-1] for _, _, q in p[0]] + list(p[1])
                    left = [q for q in 'PLNSG' for _ in range(min(2, STOCK[q] - used.count(q)))]
                    positions.append((p[0], p[1], ''.join(sorted(rng.sample(left, rng.randint(0, 2))))))
    del positions[count:]
    # Hardly any of those turn on the pawn-drop rule. Look for some that do.
    extra = count + max(1, count // 20)
    while len(positions) < extra:
        some = [(p[0], p[1] if 'P' in p[1] else ''.join(sorted(p[1] + 'P')), p[2]) for p in (position(rng) for _ in range(500))]
        said = [B.ask(exe, [{'sfen': sfen(p), 'maxlen': PLIES, 'nodes': 3000, **ufz} for p in some], 'hash=16', jobs)
                for ufz in ({}, {'ufz': 'allow'})]
        positions += [p for p, x, y in zip(some, *said) if (x['verdict'], y['verdict']) == ('notWithin', 'mate')]
    rows = [sfen(p) for p in positions]
    common = {'nodes': 300_000}
    ask = lambda qs: B.ask(exe, [{**common, **q} for q in qs], 'hash=16', jobs)
    wrong, tally = [], {}
    for free in (False, True):
        ufz = {'ufz': 'allow'} if free else {}
        proof = ask([{'sfen': s, 'keepTable': i % 2 == 1, 'listMoves': True, **ufz} for i, s in enumerate(rows)])
        # Growing and shrinking windows in a row on the same tables.
        windows = [(i, n) for i in range(len(rows)) for n in rng.sample((1, 3, 5), 3)]
        bound = ask([{'sfen': rows[i], 'maxlen': n, 'keepTable': True, **ufz} for i, n in windows])
        exact = ask([{'sfen': s, 'post': 'MinLength', **ufz} for s in rows])
        few = ask([{'sfen': s, 'nodes': n, **ufz} for s in rows for n in (1, 3, 10, 100)])
        for i, p in enumerate(positions):
            x, y = proof[i], exact[i]
            if 'error' in (x['verdict'], y['verdict']):
                wrong.append((rows[i], free, x.get('error'), y.get('error')))
                continue
            if sorted(m for m, _ in moves(p, True, free)) != sorted(x['rootMoves']):
                wrong.append((rows[i], free, 'moves', sorted(m for m, _ in moves(p, True, free)), x['rootMoves']))
            short = next((n for n in range(1, PLIES + 1, 2) if mates(p, n, free)), None)
            tally[free, short] = tally.get((free, short), 0) + 1
            if short and x['verdict'] == 'nomate':
                wrong.append((rows[i], free, short, x['verdict']))
            if y.get('mateLenMinimal') and (y['mateLen'] != short if short else y['mateLen'] <= PLIES):
                wrong.append((rows[i], free, short, y['mateLen']))
            if {x['verdict'], y['verdict']} >= {'mate', 'nomate'}:
                wrong.append((rows[i], free, 'verdicts differ'))
            for z in few[4 * i:4 * i + 4]:
                if z['verdict'] != 'unknown' and x['verdict'] != 'unknown' and z['verdict'] != x['verdict']:
                    wrong.append((rows[i], free, 'few nodes', z['verdict'], x['verdict']))
        for (i, n), x in zip(windows, bound):
            if x['verdict'] != 'unknown' and x['verdict'] != ('mate' if mates(positions[i], n, free) else 'notWithin'):
                wrong.append((rows[i], free, 'maxlen', n, x))
    # The region itself.
    regions = 0
    for p, s, x in zip(positions, rows, ask([{'sfen': s, 'rulef': 'tsume', 'post': 'MinLength', 'region': True} for s in rows])):
        want = solution(p, x['mateLen']) if x.get('mateLenMinimal') and x['mateLen'] <= PLIES else None
        if want is not None and not any(interposes(q, m) for n in x['region'] if not n['or'] for q in [parse(n['pos'])]
                                        for m, _ in moves(q, False, False)):
            regions += 1
            got = {(sfen(parse(n['pos'])), n['or'], n['plies']): {m for m, _ in n['moves']} for n in x['region']}
            if got != want:
                wrong.append((s, 'region', sorted(set(got) ^ set(want))[:3]))
    # Another mate, sought by hand at every place where hasYozume says there is none.
    judged = ask([{'sfen': s, 'rulef': 'tsume', 'post': 'MinLength', 'region': True, 'hasYozume': True} for s in rows])
    says = {}
    for s, x in zip(rows, judged):
        says[x.get('hasYozume')] = says.get(x.get('hasYozume'), 0) + 1
        for n in x['region'] if x.get('hasYozume') == 'no' else ():
            if n['or'] and n['main'] and n['plies'] >= 3:
                right = {m for m, _ in n['moves']}
                found = [m for m, p in moves(parse(n['pos']), True, False) if m not in right and mated(p, PLIES - 1)]
                if found:
                    wrong.append((s, n['pos'], 'another mate', found))
    print(f'{"FAIL" if wrong else "ok  "} brute force to {PLIES} plies: {len(rows)} positions, (pawn-drop mates legal, length): '
          f'{sorted(tally.items(), key=str)}, {regions} regions, hasYozume {says}' + (f', {len(wrong)} wrong, first {wrong[:3]}' if wrong else ''))
    sys.exit(bool(wrong))


if __name__ == '__main__':
    main()
