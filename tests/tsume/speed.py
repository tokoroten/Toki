"""Do changes to the engine slow it down where they are switched off?

Usage: python tests/tsume/speed.py usi|batch FIGURES.jsonl ROUNDS NAME=BINARY NAME=BINARY ...

usi asks toki (go mate infinite), batch asks toki-batch (mate or not, and the length
by rulef toki and tsume). The first binary is the
baseline. Build all of them with the same compiler and flags. Every round runs each binary once over all figures, in
an order that turns from round to round, and compares neighbours in time. First the answers and node counts must be
the same. Then it prints CPU time per node against the baseline: the median over the rounds, the range, and
the cheapest round against the cheapest, which a busy machine disturbs least. On Linux
instructions are counted if the system allows it: then two rounds are enough, and 0.1 % is a real difference. On Windows
it is the process's cycles, where even two copies of one binary differ by some percent on a busy machine."""
import ctypes
import json
import os
import re
import statistics
import struct
import subprocess
import sys

mode, path, rounds = sys.argv[1], sys.argv[2], int(sys.argv[3])
versions = [(n, os.path.abspath(p)) for n, p in (x.split('=', 1) for x in sys.argv[4:])]
figures = [json.loads(x)['sfen'] for x in open(path, encoding='utf-8')]
WINDOWS = sys.platform == 'win32'
FLAGS = 0x4000 | 0x08000000 if WINDOWS else 0       # below normal, no console

KINDS = [{}, {'rulef': 'toki', 'post': 'MinLength'}, {'rulef': 'tsume', 'shortRecapture': False, 'post': 'MinLength'}]


def counter():
    """A counter of the user-space instructions of the next child, or None. Other processes do not disturb it at all.
    In a container it needs --cap-add=PERFMON."""
    if not sys.platform.startswith('linux') or os.uname().machine != 'x86_64':
        return None
    attr = bytearray(128)
    disabled, inherit, exclude_kernel, exclude_hv, enable_on_exec = (1 << i for i in (0, 1, 5, 6, 12))
    struct.pack_into('IIQ', attr, 0, 0, len(attr), 1)                      # hardware, size, instructions
    struct.pack_into('Q', attr, 40, disabled | inherit | exclude_kernel | exclude_hv | enable_on_exec)
    fd = ctypes.CDLL(None).syscall(298, (ctypes.c_char * 128).from_buffer(attr), 0, -1, -1, 0)
    return fd if fd >= 0 else None


def cost(p, fd=None):
    if fd is not None:
        n = int.from_bytes(os.read(fd, 8), 'little')
        os.close(fd)
        return n
    if WINDOWS:
        n = ctypes.c_ulonglong()
        ctypes.windll.kernel32.QueryProcessCycleTime(ctypes.c_void_p(int(p._handle)), ctypes.byref(n))
        return n.value
    import resource
    return resource.getrusage(resource.RUSAGE_CHILDREN).ru_utime


def run(exe):
    """(cost, answers with their node counts)"""
    fd = counter()
    before = 0 if WINDOWS or fd is not None else cost(None)
    if mode == 'batch':
        text = ''.join(json.dumps({'id': i, 'sfen': s, 'nodes': 50_000_000, **q}) + '\n' for i, s in enumerate(figures) for q in KINDS)
        p = subprocess.Popen([exe, 'hash=256'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, creationflags=FLAGS)
        out, _ = p.communicate(text)
        got = [(a['verdict'], a.get('mateLen'), a.get('pv'), a['nodes']) for a in map(json.loads, out.splitlines())]
        return cost(p, fd) - before, got, sum(a[-1] for a in got)
    p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding='utf-8', errors='replace', creationflags=FLAGS)

    def send(*lines):
        p.stdin.write(''.join(x + '\n' for x in lines))
        p.stdin.flush()
    send('usi', 'setoption name USI_Hash value 256', 'setoption name OPTIMAL_LIMIT value 99', 'isready')
    while p.stdout.readline().strip() != 'readyok':
        pass
    got, total = [], 0
    for s in figures:
        send('usinewgame', 'position sfen ' + s, 'go mate infinite')
        nodes = 0
        while True:
            line = p.stdout.readline()
            if m := re.search(r' nodes (\d+)', line):
                nodes = int(m[1])
            if line.startswith('checkmate'):
                break
        got.append((line.strip(), nodes))
        total += nodes
    send('quit')
    p.wait()
    return cost(p, fd) - before, got, total


ratios = {name: [] for name, _ in versions[1:]}
best = {}
first = None
for i in range(rounds):
    order = versions[i % len(versions):] + versions[:i % len(versions)]
    done = {name: run(exe) for name, exe in order}
    base = done[versions[0][0]]
    first = first or base[1]
    for name, _ in versions:
        if len(done[name][1]) != len(figures) * (len(KINDS) if mode == 'batch' else 1):
            sys.exit(f'{name}: only {len(done[name][1])} answers')
        differ = [j for j, (x, y) in enumerate(zip(first, done[name][1])) if x != y]
        if differ:
            sys.exit(f'{name}: {len(differ)} answers or node counts differ, the first is number {differ[0]}: '
                     f'{first[differ[0]]} {done[name][1][differ[0]]}')
        best[name] = min(best.get(name, float('inf')), done[name][0])
        if name in ratios:
            ratios[name].append(done[name][0] / done[name][2] / (base[0] / base[2]))
    print(f'round {i + 1}: {base[2]} nodes, ' + ', '.join(f'{n} {r[-1]:.4f}' for n, r in ratios.items()), flush=True)
for name, r in ratios.items():
    print(f'{name}: {100 * statistics.median(r) - 100:+.2f} % per node (range {100 * min(r) - 100:+.2f} to {100 * max(r) - 100:+.2f}), '
          f'cheapest round {100 * best[name] / best[versions[0][0]] - 100:+.2f} %, {len(figures)} figures, same answers and nodes')
