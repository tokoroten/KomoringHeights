"""Regression test of the tsume-batch entry point.

Usage: python tsume-tools/test_batch.py <binary> [hash_mb]
  <binary> is a Windows exe, or docker:/src/build/linux-<name>/kh-tsume for the Linux build (image kh-build:jammy).

Checks
  1. tests/cases.jsonl (30 positions, 26 without an attacker king, 4 with both kings): verdict, node count and PV equal
     the official KomoringHeights 1.1.0 binary (Threads 1, USI_Hash 1024, PostSearchLevel None, fresh process).
     Half of the questions use "sfen"+"moves", half use "position".
  2. Exact node limit: budgets 1, 1000, 54321, 300000 on a 877,784-node question stop with verdict "unknown" and
     nodes in [budget, budget + 64]; the same budget gives the same node count wherever it sits in the batch.
  3. Order independence: the same questions in reverse order in another process give the same answers.
  4. Bad input (bad JSON, illegal move, missing sfen) gives verdict "error" and the batch goes on.
  5. With cert=1 every mate / nomate answer of tests/cases.jsonl has a certificate (m1 / nm2) that this engine's
     own replay (tsume-describe, the rules of TSUME's verify_certificate) accepts. TSUME's checker itself is run
     outside this test (cert-emit verify, docs/tsume/README.md).
Runs the engine at BELOW_NORMAL priority without a console window.
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FLAGS = 0x08000000 | 0x00004000 if os.name == 'nt' else 0


def run_batch(binary, lines, hash_mb):
    if binary.startswith('docker:'):
        cmd = ['docker', 'run', '--rm', '-i', '--cpus', '1', '-v', 'E:/GitHub/KomoringHeights:/src', 'kh-build:jammy',
               binary[7:], f'tsume-batch hash={hash_mb}', ',', 'quit']
    else:
        cmd = [binary, f'tsume-batch hash={hash_mb}', ',', 'quit']
    p = subprocess.run(cmd, input=''.join(x + '\n' for x in lines) + 'end\n', capture_output=True,
                       text=True, creationflags=FLAGS, env={**os.environ, 'MSYS_NO_PATHCONV': '1'})
    out = []
    for line in p.stdout.splitlines():
        if line.startswith('{'):
            out.append(json.loads(line))
    if len(out) != len(lines):
        print(p.stdout[-2000:], p.stderr[-2000:])
        raise SystemExit(f'expected {len(lines)} answers, got {len(out)}')
    return out


def run_lines(binary, command, text):
    if binary.startswith('docker:'):
        cmd = ['docker', 'run', '--rm', '-i', '--cpus', '1', '-v', 'E:/GitHub/KomoringHeights:/src', 'kh-build:jammy',
               binary[7:], command, ',', 'quit']
    else:
        cmd = [binary, command, ',', 'quit']
    p = subprocess.run(cmd, input=text, capture_output=True, text=True, creationflags=FLAGS,
                       env={**os.environ, 'MSYS_NO_PATHCONV': '1'})
    return p.stdout.splitlines()


def main():
    binary = sys.argv[1]
    hash_mb = int(sys.argv[2]) if len(sys.argv) > 2 else 1024
    cases = [json.loads(l) for l in open(os.path.join(HERE, 'tests', 'cases.jsonl'), encoding='utf-8')]
    qs = []
    for i, c in enumerate(cases):
        if i % 2 == 0:
            parts = c['position'].split(' moves ')
            q = {'id': c['id'], 'sfen': parts[0], 'nodes': c['nodes']}
            if len(parts) > 1:
                q['moves'] = parts[1].split()
        else:
            q = {'id': c['id'], 'position': c['position'], 'nodes': c['nodes']}
        qs.append(q)
    heavy = next(c for c in cases if c['id'] == 'kh2-7g7i')
    budgets = [1, 1000, 54321, 300000]
    limit_qs = [{'id': f'limit-{b}', 'position': heavy['position'], 'nodes': b} for b in budgets]
    bad_qs = [{'id': 'bad-move', 'position': '8k/9/9/9/9/9/9/9/9 b G 1 moves 1a1b'},
              {'id': 'no-sfen', 'nodes': 5}]
    batch = limit_qs[:2] + qs[:15] + bad_qs[:1] + limit_qs[2:] + qs[15:] + bad_qs[1:]
    raw_lines = [json.dumps(x) for x in batch]
    raw_lines.insert(5, '{"id": "bad-json", ')  # broken line in the middle
    fails = 0
    out1 = run_batch(binary, raw_lines, hash_mb)
    out2 = run_batch(binary, raw_lines[::-1], hash_mb)
    out3 = run_batch(binary, [json.dumps(x) for x in limit_qs[::-1] + limit_qs], hash_mb)

    by_id = {}
    for r in out1:
        by_id.setdefault(r['id'], []).append(r)
    # 1. 1.1.0 reproduction
    for c in cases:
        r = by_id[c['id']][0]
        ref = c['kh110']
        st = {'unknown': 'timeout'}.get(r['verdict'], r['verdict'])
        ok = st == ref['status'] and r['nodes'] == ref['nodes'] and r.get('pv', []) == ref['pv']
        if not ok:
            fails += 1
            print('FAIL 1.1.0', c['id'], ref['status'], ref['nodes'], '->', r['verdict'], r['nodes'])
    print(f'1. 1.1.0 reproduction: {len(cases) - fails}/{len(cases)} identical '
          f'({sum(1 for c in cases if not c["attackerKing"])} without an attacker king)')
    # 2. exact node limit
    f2 = 0
    for b in budgets:
        rs = [r for r in out1 + out3 if r['id'] == f'limit-{b}']
        nodes = {r['nodes'] for r in rs}
        ok = all(r['verdict'] == 'unknown' for r in rs) and len(nodes) == 1 and b <= min(nodes) <= b + 64
        print(f'2. budget {b}: nodes {sorted(nodes)} over {len(rs)} runs', 'ok' if ok else 'FAIL')
        f2 += not ok
    fails += f2
    # 3. order independence
    strip = lambda r: {k: v for k, v in r.items() if k != 'ms'}
    a = sorted(json.dumps(strip(r), sort_keys=True) for r in out1)
    b = sorted(json.dumps(strip(r), sort_keys=True) for r in out2)
    print('3. reversed order gives the same answers:', 'ok' if a == b else 'FAIL')
    fails += a != b
    # 4. errors
    errs = {r['id']: r for r in out1 if r['verdict'] == 'error'}
    ok = set(errs) == {'bad-move', 'no-sfen', None}
    print('4. errors:', {k: v['error'] for k, v in errs.items()}, 'ok' if ok else 'FAIL')
    fails += not ok
    # 5. certificates
    cert_out = run_batch(binary, [json.dumps({**q, 'cert': True}) for q in qs], hash_mb)
    nl = chr(10)
    feed = ''.join(json.dumps({'sfen': r['rootSfen'], 'certificate': r['cert']['certificate']}) + nl
                   for r in cert_out if r.get('cert', {}).get('built'))
    lines = [l for l in run_lines(binary, 'tsume-describe', feed + 'end' + nl)
             if 'accepted' in l or 'rejected' in l]
    built = [r for r in cert_out if r.get('cert', {}).get('built')]
    kinds_ok = all((r['verdict'] == 'mate') == (r['cert']['kind'] == 'm1') for r in built)
    accepted = sum(1 for l in lines if 'accepted' in l)
    same_answers = all(r['nodes'] == by_id[r['id']][0]['nodes'] for r in cert_out)
    ok = len(built) == len(qs) and accepted == len(built) and kinds_ok and same_answers
    print(f'5. certificates: built {len(built)}/{len(qs)}, accepted by replay {accepted}, kinds match {kinds_ok}, '
          f'search nodes unchanged {same_answers}', 'ok' if ok else 'FAIL')
    fails += not ok
    print('RESULT', 'PASS' if fails == 0 else f'{fails} FAIL')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
