"""Run JSON-lines questions through toki-batch, or KomoringHeights' tsume-batch, in several processes."""
import concurrent.futures
import json
import os
import subprocess
import threading
import time

FLAGS = 0x08000000 | 0x00004000 if os.name == 'nt' else 0   # no console window, below normal priority


def popen(exe, args):
    command = [os.path.abspath(exe), 'tsume-batch ' + args, ',', 'quit']      # toki-batch accepts this form too
    return subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                            text=True, encoding='utf-8', creationflags=FLAGS)


def raw(exe, lines, args='hash=64'):
    """Answers to raw lines by one process, all sent at once."""
    out, _ = popen(exe, args).communicate(''.join(x + '\n' for x in lines) + 'end\n')
    return [json.loads(x) for x in out.splitlines() if x.startswith('{')]


def ask(exe, questions, args='hash=64', jobs=1, out=None, limit=None):
    """Answers in the order of the questions. Each worker takes the next question when it is free.
    limit: seconds for one question, after which its process is replaced ({'verdict': 'unknown', 'watchdog': True})."""
    answers = [None] * len(questions)
    lock = threading.Lock()
    todo = iter(range(len(questions)))
    file = open(out, 'w', encoding='utf-8') if out else None

    def work():
        p = None
        while True:
            with lock:
                i = next(todo, None)
            if i is None:
                break
            if p is None:
                p = popen(exe, args)
            q = dict(questions[i], id=i)
            start = time.perf_counter()
            timer = threading.Timer(limit, p.kill) if limit else None
            if timer:
                timer.start()
            answer = None
            try:
                p.stdin.write(json.dumps(q) + '\n')
                p.stdin.flush()
                for line in p.stdout:
                    if line.startswith('{'):
                        answer = json.loads(line)
                        break
            except OSError:
                pass
            wall = time.perf_counter() - start
            if timer:
                timer.cancel()
            if answer is None:
                p.wait()
                answer = {'id': i, 'verdict': 'unknown', 'nodes': 0}
                answer['watchdog' if limit and wall >= limit else 'crash'] = True
                p = None
            assert answer['id'] == i, (q, answer)
            answer['id'] = questions[i].get('id', i)
            answer['wall'] = round(wall, 6)
            answers[i] = answer
            if file:
                with lock:
                    file.write(json.dumps(answer, ensure_ascii=False) + '\n')
        if p:
            p.communicate('end\n')

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for done in [pool.submit(work) for _ in range(jobs)]:
            done.result()
    if file:
        file.close()
    return answers


def mirror_sfen(sfen):
    import re
    board, *rest = sfen.split()
    rows = [''.join(reversed(re.findall(r'\+?[A-Za-z]|\d', r))) for r in board.split('/')]
    return ' '.join(['/'.join(rows), *rest])


def mirror_move(usi):
    flip = lambda s: str(10 - int(s[0])) + s[1:]
    return usi[:2] + flip(usi[2:]) if usi[1] == '*' else flip(usi[:2]) + flip(usi[2:])


def strip(answer):
    """An answer without its times."""
    return {k: v for k, v in answer.items() if k not in ('ms', 'wall', 'id', 'clearMs', 'tableKept')}
