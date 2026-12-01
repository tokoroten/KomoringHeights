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
  6. clearlog=1 (clear only the entries used since the last question) gives the same answers as clearlog=0, at
     2 MB and at most 200,000 nodes a question, so that GC runs (the log overflows) inside the batch.
  7. rulef=2: verdicts equal rulef=0 and mate lengths are never longer (MinLength); the review's counterexample
     (a promoting capture outside the promotion zone) keeps its 2-ply mate.
  8. threads=2: no verdict contradicts 1 thread; certificates are refused.
  9. Bad arguments stop the batch with a message; bad lines (escape, board, number overflow, rulef) answer "error".
 9b. Escaped keys are decoded ("mo\\u0076es" is "moves"); duplicate keys, bare ids other than numbers / true /
     false / null, 10-rank boards and 2^64 nodes are errors.
 11. A 1 MB table (it fills up between GC checks) with node limits up to 1,000,000 finishes and reports "ttFull".
 10. Small budgets (1..200 nodes) never answer against the full search, and every mate PV is complete (replayed
     from the root to a mate). post=Full is accepted as MinLength; mateLenMinimal is reported with MinLength.
 12. ufz=allow (pawn-drop mate legal): a pawn-drop mate in 1 is found (the 1-ply mate routine has no pawn drops);
     the question's "ufz" overrides the batch argument; on the questions of check 1 without an attacker king, a mate
     under the real rule stays a mate and a no-mate under the relaxed rule stays a no-mate under the real rule
     (relaxing only adds attacker moves); certificates are refused; answers carry "ufz" only when allowed.
 13. multipv=N: every root check is listed in USI order with a verdict; each entry equals a plain question on the
     position after that check (verdict, nodes, PV, MinLength length); twins (m and m+ both mate) name each other;
     hand / komaAmari at the end of the PV; stop "multipv" after N mates, "budget" when multipvnodes runs out;
     an AND root and cert=1 are errors; a pawn-drop mate in 1 is listed under ufz=allow.
 14. pv=canonical (with post=MinLength, rulef=2): the PV is TSUME's designated main line (docs/rules.md, Rust
     designated_main_line: C(n), L(m), Amari / P(m), Clean, main-line key). Checked by asking the engine: at every
     attack node of the PV the chosen check mates in the plies left, and at every defence node no reply mates in more
     plies than the chosen one; two rows reproduce the Rust main line exactly (an effective interposition the old
     USI-first walk did not take). The length equals the plain answer's. A length the budget left uncertified keeps
     KomoringHeights' PV (pvCanonical false).
 15. maxlen=L counts plies from the question's root, the root move included: a plain question answers "mate" within L
     or "notWithin"; with multipv every check is answered within L (the check included) and each mate entry of
     length M is listed as a mate at L = M and under "notWithin" at L = M - 1. multipv "all" has no cap.
 16. rulef=1 (rule F classical = F1 + F2, rule_f1.hpp): the mate lengths and main lines of TSUME's Rust solver on
     its own fixtures (credit.rs EXAMPLE_1/2/3, the defender root, SHORTENED_7_TO_5, two effective interpositions,
     the owner's 15 -> 11 example), maxlen under F (11: mate although F2 needs 15; 9: notWithin), the MultiPV entry
     of the owner's first move, verdicts equal rulef=2 and lengths never longer on the questions of check 1, and
     threads=2 refused.
 18. rulef=1 on the three v2-gate rows with chains of pawn interpositions (each captured, then another): F2 says 17
     plies, F1 + F2 says 11, 11 and 7 (Rust's matePly) with Rust's main lines, given pvnodes=20M (with the nomate
     check of C(n) they need 2 K, 1.35 M and 7.4 M F1 nodes; the last one does not fit in 5 M).
 17. targetLen=L (rulef=1, bounded question): every Rust fixture of check 16 at its own length answers withinTarget
     yes, belowTarget no, the same length and main line as the plain question; the owner's example at 13 finds the
     11-ply mate (belowTarget yes), at 9 answers notWithin; targetLen without rulef=1 is refused.
Checks 19 - 24 are the regressions of the Codex review of 2f310445..024bdab2 (2026-12-01); TEST_BATCH_ONLY=review runs
only them.
 19. A batch leaves no search option or rule behind: an ordinary `go mate` sent right after it (no isready) answers as
     after a batch that set nothing, after maxlen=4 / maxlen=0 / multipv with maxlen / ufz=allow / rulef=2 / rulef=1.
 20. targetLen / maxlen with a bound of the other parity (rulef=1): the largest length of the root's parity at or
     below L counts (EXAMPLE_1, 5 plies: targetLen 6 and maxlen 6 + targetLen 6 are mate 5, targetLen 8 finds the
     shorter 5, targetLen 4 is notWithin; a defender root already mated is mate 0 at targetLen 1).
 21. rulef=1: a proven F1 mate is "mate" even when its main line does not fit in pvnodes (mateLen and mateLenMinimal
     from the proof, pvComplete / pvLen for the line actually printed), and a maxlen question lets F1 run when the F2
     search stopped on its budget.
 22. multipvNodes bounds the whole listing, F1 and pv=canonical included (at most 1,000 nodes over; the stop check
     sits between oracle questions); the canonical nodes are counted.
 23. A move prefix with a drop on a dead rank (P*5a, N*5b) is an error under ufz=forbid and ufz=allow.
 24. A budget-limited PV reconstruction never replaces a complete mate line by a prefix (post=MinLength, budgets
     around the end of the shortening on four fixtures: every mate answer has a complete PV), and a MultiPV entry
     carries endsPawnDrop only with a complete PV.
 25. Rule F on the 13 positions of shtsume issue #15 (tests/issue15.tsv: useless interpositions on a line, chained
     drops, a pinned knight): rulef=1 mates in 1, P1 - P3 (the king has another evasion) in 3 with TSUME's Rust first
     moves; rulef=2 and rulef=0 keep their lengths (P1 7, P2 5, P3 9 under F2; 5 - 13 plies without rule F); every
     length minimal.
 26. A bounded rulef=1 question (maxlen, targetLen, a MultiPV listing) on a position with no mate at all is refuted
     at once (F2's unbounded no-mate settles it before F1 reads the bounded tree).
Runs the engine at BELOW_NORMAL priority without a console window.
"""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
FLAGS = 0x08000000 | 0x00004000 if os.name == 'nt' else 0


def run_batch(binary, lines, hash_mb, extra='', expect=None, timeout=None):
    command = f'tsume-batch hash={hash_mb} {extra}'.strip()
    if binary.startswith('docker:'):
        cmd = ['docker', 'run', '--rm', '-i', '--cpus', '2', '-v', 'E:/GitHub/KomoringHeights:/src', 'kh-build:jammy',
               binary[7:], command, ',', 'quit']
    else:
        cmd = [binary, command, ',', 'quit']
    p = subprocess.run(cmd, input=''.join(x + '\n' for x in lines) + 'end\n', capture_output=True,
                       text=True, creationflags=FLAGS, env={**os.environ, 'MSYS_NO_PATHCONV': '1'}, timeout=timeout)
    out = []
    for line in p.stdout.splitlines():
        if line.startswith('{'):
            out.append(json.loads(line))
    if expect is not None:
        return out, p.stdout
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


OWNER = 'pBk6/5G3/S3L4/1+p7/2G6/2L6/9/9/9 b P2rb2g3s4n2l15p 1'


def go_mate_after_batch(binary, args, question, sfen, timeout=300):
    """The `checkmate ...` line of an ordinary `go mate infinite` on `sfen`, sent right after a one-question batch in
    the same process (no isready in between)."""
    p = subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                         encoding='utf-8', errors='replace', creationflags=FLAGS)
    p.stdin.write(f'tsume-batch hash=64 {args}\n{json.dumps(question)}\nend\nposition sfen {sfen}\n'
                  'go mate infinite\n')
    p.stdin.flush()
    last = None
    for line in p.stdout:
        if line.startswith('checkmate'):
            last = line.rstrip('\r\n')
            break
    try:
        p.stdin.write('quit\n')
        p.stdin.flush()
    except OSError:
        pass
    p.wait(timeout=timeout)
    return last


def issue15_check(binary, hash_mb):
    """Check 25: the 13 positions of shtsume issue #15 under rulef=1 / 2 / 0."""
    rows = [l.rstrip('\n').split('\t') for l in open(os.path.join(HERE, 'tests', 'issue15.tsv'), encoding='utf-8')
            if l.strip() and not l.startswith('#')]
    # id -> (rulef=1, rulef=2, rulef=0) lengths
    expect = {'A1': (1, 1, 7), 'A2': (1, 1, 7), 'B1': (1, 1, 11), 'B2': (1, 1, 11), 'C1': (1, 1, 5), 'C2': (1, 1, 13),
              'D1': (1, 1, 9), 'E1': (1, 1, 9), 'D2': (1, 1, 9), 'P1': (3, 7, 7), 'P2': (3, 5, 5), 'P3': (3, 9, 9),
              'X': (1, 1, 9)}
    first = {'P1': ('5d5a', '5d5a+'), 'P2': ('1g4d',), 'P3': ('7c7i',)}
    probs = []
    for k, rulef in enumerate((1, 2, 0)):
        rs = run_batch(binary, [json.dumps({'id': r[0], 'sfen': r[1]}) for r in rows], hash_mb,
                       f'post=MinLength pv=canonical nodes=5000000 pvnodes=20000000 rulef={rulef}')
        for r in rs:
            if r['verdict'] != 'mate' or r.get('mateLen') != expect[r['id']][k] or not r.get('mateLenMinimal') or \
                    not r.get('pvComplete') or (rulef == 1 and r['id'] in first and r['pv'][0] not in first[r['id']]):
                probs.append((rulef, r['id'], r['verdict'], r.get('mateLen'), r.get('pv', [])[:1]))
    ok = not probs
    print(f'25. shtsume issue #15 under rule F: {len(rows)} positions x 3 rules, problems {probs[:4]}',
          'ok' if ok else 'FAIL')
    return int(not ok)


def f1_nomate_check(binary, hash_mb):
    """Check 26: a bounded rulef=1 question on a position with no mate at all is refuted (rule F never makes a mate)."""
    s = '3+R5/9/4ppp2/3p5/6k2/3P3R1/3S1PPP1/9/9 b SNP2b4g2s3n4l9p 1'  # cycle-set row t3-0003c9e4
    args = 'nodes=20000000 pvnodes=2000000 rulef=1'
    qs = [{'id': 'maxlen', 'sfen': s, 'moves': ['2f2e'], 'maxlen': 40},
          {'id': 'target', 'sfen': s, 'moves': ['2f2e'], 'targetLen': 40},
          {'id': 'multipv', 'sfen': s, 'multipv': 'all', 'maxlen': 41}]
    probs = []
    for a in run_batch(binary, [json.dumps(q) for q in qs], hash_mb, args):
        if a['id'] == 'multipv':
            refuted = sorted(e['move'] for e in a.get('notWithin', []))
            if refuted != ['2f2e', 'S*2d', 'S*4d', 'S*4f'] or a.get('unknown'):
                probs.append(('multipv', refuted, a.get('unknown')))
        elif a['verdict'] != 'notWithin' or a.get('pvNodes', 0) > 300000:
            probs.append((a['id'], a['verdict'], a.get('pvNodes')))
    ok = not probs
    print(f'26. bounded rulef=1 questions on a no-mate position: {len(qs)} questions, problems {probs}',
          'ok' if ok else 'FAIL')
    return int(not ok)


def review_checks(binary, hash_mb):
    """Checks 19 - 24 (the Codex review of 2f310445..024bdab2)."""
    fails = 0

    # 19. go mate after a batch
    s_m5 = '7pk/9/6S2/7N1/9/9/9/9/9 b BP2rb4g3s3n4l16p 1'
    s_g = '4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1'
    s_ufz = '7p1/8k/7np/6NN1/9/9/9/9/9 w P 1'
    base = {s: go_mate_after_batch(binary, 'nodes=1000', {'id': 0, 'sfen': s}, s) for s in (s_m5, s_g, s_ufz, OWNER)}
    probs19 = []
    if not base[s_m5] or len(base[s_m5].split()) != 6 or base[s_g] != 'checkmate G*5b' or \
            base[s_ufz] != 'checkmate nomate':
        probs19.append(('base', base))
    cases19 = [('maxlen=4', 'nodes=1000000', {'sfen': s_m5, 'maxlen': 4}, s_m5),
               ('maxlen=0', 'nodes=1000000', {'sfen': s_g, 'maxlen': 0}, s_g),
               ('multipv maxlen', 'nodes=1000000', {'sfen': s_m5, 'multipv': 'all', 'maxlen': 3}, s_m5),
               ('ufz=allow', 'nodes=1000000 ufz=allow', {'sfen': s_ufz}, s_ufz),
               ('rulef=2', 'nodes=10000000 rulef=2', {'sfen': OWNER}, OWNER),
               ('rulef=1', 'nodes=10000000 rulef=1 pv=canonical', {'sfen': OWNER}, OWNER)]
    for name, args, q, s in cases19:
        got = go_mate_after_batch(binary, args, {'id': 1, **q}, s)
        if got != base[s]:
            probs19.append((name, got, base[s]))
    ok = not probs19
    print(f'19. go mate after a batch: {len(cases19)} batches, problems {probs19[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 20. targetLen / maxlen with a bound of the other parity
    s5 = '4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1'
    s0 = '4k4/4G4/4P4/9/9/9/9/9/9 w 2r2b3g4s4n4l17p 1'
    q20 = [{'id': 't6', 'sfen': s5, 'targetLen': 6}, {'id': 'm6t6', 'sfen': s5, 'targetLen': 6, 'maxlen': 6},
           {'id': 'm6', 'sfen': s5, 'maxlen': 6}, {'id': 't8', 'sfen': s5, 'targetLen': 8},
           {'id': 't4', 'sfen': s5, 'targetLen': 4}, {'id': 'd1', 'sfen': s0, 'targetLen': 1}]
    r20 = {r['id']: r for r in run_batch(binary, [json.dumps(q) for q in q20], hash_mb,
                                         'post=MinLength rulef=1 pv=canonical nodes=1000000')}
    probs20 = []
    for k, below in (('t6', 'no'), ('m6t6', 'no'), ('m6', None), ('t8', 'yes')):
        r = r20[k]
        if r['verdict'] != 'mate' or r.get('mateLen') != 5 or not r.get('mateLenMinimal') or \
                r.get('pv') != ['6e3e', '3a2a', '3e2e', '2a1a', '2e2b+'] or \
                (below and (r.get('withinTarget') != 'yes' or r.get('belowTarget') != below)):
            probs20.append((k, r))
    if r20['t4']['verdict'] != 'notWithin' or r20['t4'].get('withinTarget') != 'no':
        probs20.append(('t4', r20['t4']))
    if r20['d1']['verdict'] != 'mate' or r20['d1'].get('mateLen') != 0 or r20['d1'].get('withinTarget') != 'yes':
        probs20.append(('d1', r20['d1']))
    ok = not probs20
    print(f'20. other parity: {len(q20)} questions, problems {probs20[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 21. a proven F1 mate without its main line
    probs21 = []
    partial = 0
    for b in (3000000, 3540000):
        for q in ({'id': 'maxlen', 'sfen': OWNER, 'maxlen': 11, 'nodes': 1000000},
                  {'id': 'target', 'sfen': OWNER, 'targetLen': 11, 'nodes': 1000000}):
            r = run_batch(binary, [json.dumps(q)], hash_mb, f'post=MinLength rulef=1 pv=canonical pvnodes={b}')[0]
            if r['verdict'] not in ('mate', 'unknown') or (r.get('withinTarget') == 'yes') != (
                    q['id'] == 'target' and r['verdict'] == 'mate'):
                probs21.append((b, r))
            if r['verdict'] == 'mate':
                if r.get('mateLen') != 11 or not r.get('mateLenMinimal'):
                    probs21.append((b, r))
                if not r.get('pvComplete') or r.get('pvLen') != 11:
                    partial += 1
                if r.get('pvComplete') and r.get('pvLen') != len(r['pv']):
                    probs21.append((b, r))
    r = run_batch(binary, [json.dumps({'id': 'f2-unknown', 'sfen': OWNER, 'maxlen': 11, 'nodes': 1000})], hash_mb,
                  'post=MinLength rulef=1 pv=canonical pvnodes=20000000')[0]
    if r['verdict'] != 'mate' or r['state'] != 'unknown' or r.get('mateLen') != 11 or not r.get('mateLenMinimal'):
        probs21.append(('f2-unknown', r))
    ok = not probs21
    print(f'21. F1 proof without a main line: {partial} answers with the F2 line or none, problems {probs21[:4]}',
          'ok' if ok else 'FAIL')
    fails += not ok

    # 22. multipvNodes bounds the whole listing
    probs22 = []
    for args in ('rulef=1 pv=canonical', 'rulef=2 pv=canonical'):
        for total in (20000, 100000):
            r = run_batch(binary, [json.dumps({'id': total, 'sfen': OWNER, 'multipv': 'all', 'multipvNodes': total})],
                          hash_mb, f'post=MinLength nodes=10000000 {args}')[0]
            spent = sum(m['nodes'] + m.get('pvNodes', 0) for m in r['mates']) + \
                sum(e['nodes'] for k in ('refuted', 'unknown') for e in r[k])
            if r['nodes'] > total + 1000 or r['nodes'] < spent:
                probs22.append((args, total, r['nodes'], spent, r['stop']))
    ok = not probs22
    print(f'22. multipvNodes with F1 / canonical: problems {probs22[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 23. dead-rank drops in the move prefix
    probs23 = []
    for ufz in ('forbid', 'allow'):
        rs = run_batch(binary, [json.dumps({'id': 'p', 'sfen': '8k/9/9/9/9/9/9/9/K8 b P 1', 'moves': ['P*5a']}),
                                json.dumps({'id': 'n', 'sfen': '8k/9/9/9/9/9/9/9/K8 b N 1', 'moves': ['N*5b']}),
                                json.dumps({'id': 'ok', 'sfen': '8k/9/9/9/9/9/9/9/K8 b P 1', 'moves': ['P*5b']})],
                       hash_mb, f'ufz={ufz} nodes=100')
        if [r['verdict'] for r in rs[:2]] != ['error', 'error'] or rs[2]['verdict'] == 'error':
            probs23.append((ufz, [(r['id'], r['verdict'], r.get('error')) for r in rs]))
    ok = not probs23
    print(f'23. dead-rank drops in moves: problems {probs23[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 24. budget-limited PV reconstruction keeps a complete line; ending metadata only for a complete PV
    cases = {json.loads(l)['id']: json.loads(l) for l in open(os.path.join(HERE, 'tests', 'cases.jsonl'),
                                                                encoding='utf-8')}
    probs24 = []
    asked = 0
    for cid in ('figA1c', 'a0208', 'dk-5f5e', 'dk-5f5e-hand'):
        c = cases[cid]
        full = c['kh110']['nodes']
        qs = [{'id': f'{cid}@{b}', 'position': c['position'], 'nodes': b}
              for b in range(full // 2, full * 6, max(97, full // 15))]
        asked += len(qs)
        for r in run_batch(binary, [json.dumps(q) for q in qs], hash_mb, 'post=MinLength'):
            if r['verdict'] == 'mate' and not r.get('pvComplete'):
                probs24.append((r['id'], len(r.get('pv', []))))
    r = run_batch(binary, [json.dumps({'id': 'mpv', 'position': cases['figA1c']['position'], 'multipv': 'all',
                                       'nodes': 3000})], hash_mb, 'post=MinLength')[0]
    for m in r.get('mates', []):
        if not m.get('pvComplete') and 'endsPawnDrop' in m:
            probs24.append(('mpv', m['move']))
    ok = not probs24
    print(f'24. PV reconstruction under a budget: {asked} questions, problems {probs24[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok
    return fails


def legal_replies(binary, sfen, moves, hash_mb):
    """The root's moves as KomoringHeights generates them ("listMoves": the MovePicker of the root, USI order; for a
    defence root under rulef=2 the futile drops are removed)."""
    out = run_batch(binary, [json.dumps({'id': 0, 'sfen': sfen, 'moves': moves, 'nodes': 1, 'listMoves': True})],
                    hash_mb, 'rulef=2')
    return out[0].get('rootMoves', [])


def out1_sorted(out, qs):
    by = {r['id']: r for r in out}
    return [by[q['id']] for q in qs]


def main():
    binary = sys.argv[1]
    hash_mb = int(sys.argv[2]) if len(sys.argv) > 2 else 1024
    if os.environ.get('TEST_BATCH_ONLY') == 'review':
        fails = review_checks(binary, hash_mb)
        print('RESULT', 'PASS' if fails == 0 else f'{fails} FAIL')
        sys.exit(1 if fails else 0)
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
    strip = lambda r: {k: v for k, v in r.items() if k not in ('ms', 'clearMs')}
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
    # 6. used-entry clear: clearlog=1 gives the same answers as clearing the whole table, with GC (overflow) inside
    # 2 MB with at most 200,000 nodes a question: the table fills, so GC runs (and the log overflows) about 10 times
    small = 2
    capped = [json.dumps({**q, 'nodes': min(q['nodes'] or 200000, 200000)}) for q in qs]
    full = run_batch(binary, capped, small, 'clearlog=0')
    logd = run_batch(binary, capped, small, 'clearlog=1')
    same = [json.dumps(strip(x), sort_keys=True) for x in full] == [json.dumps(strip(x), sort_keys=True) for x in logd]
    gcs = sum(x['gc'] for x in logd)
    ok = same and gcs > 0
    print(f'6. clearlog=1 equals clearlog=0 at {small} MB: {same}, GC runs {gcs}, repetition GC runs '
          f'{sum(x["gcRep"] for x in logd)}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 7. rule F2: verdicts equal rulef=0, lengths never longer; review counterexample (a promoting capture outside the
    #    promotion zone must not make the drop futile) keeps its 2-ply mate
    f2qs = [{'id': 'review-promote', 'sfen': '9/9/5B1G1/8p/6R1k/9/6G2/9/9 w g 1', 'nodes': 1000000},
            {'id': 'gold-knight', 'sfen': '9/9/9/9/9/8R/9/9/6G1k w gn 1', 'nodes': 1000000}]
    f2qs += [q for q in qs if q['id'] != 'kh2-7g7i']
    # post=Full is the old name of MinLength
    r0 = run_batch(binary, [json.dumps(q) for q in f2qs], hash_mb, 'post=Full rulef=0')
    r2 = run_batch(binary, [json.dumps(q) for q in f2qs], hash_mb, 'post=MinLength rulef=2')
    # lengths are compared only when both shortenings finished (mateLenMinimal); a budget stop leaves an upper bound
    both = lambda a, b: a.get('mateLenMinimal') and b.get('mateLenMinimal')
    bad = [(a['id'], a['verdict'], b['verdict'], a.get('mateLen'), b.get('mateLen')) for a, b in zip(r0, r2)
           if (a['verdict'] in ('mate', 'nomate') and b['verdict'] in ('mate', 'nomate') and a['verdict'] != b['verdict'])
           or (a['verdict'] == 'mate' and b['verdict'] == 'mate' and both(a, b) and b['mateLen'] > a['mateLen'])]
    uncert = [a['id'] for a in r0 + r2 if a['verdict'] == 'mate' and not a.get('mateLenMinimal')]
    incomplete = [a['id'] for a in r0 + r2 if a['verdict'] == 'mate' and not a.get('pvComplete')]
    has_flag = all('mateLenMinimal' in a for a in r0 if a['verdict'] == 'mate')
    rp = next(b for b in r2 if b['id'] == 'review-promote')
    ok = not bad and not incomplete and has_flag and rp['verdict'] == 'mate' and rp['mateLen'] == 2 and         rp['mateLenMinimal']
    print(f'7. rulef=2: {len(f2qs)} questions, mismatches {bad}, incomplete PVs {incomplete}, lengths not certified '
          f'(budget) {uncert}, review counterexample {rp["verdict"]} {rp.get("mateLen")} {rp.get("pv")}',
          'ok' if ok else 'FAIL')
    fails += not ok
    # 8. threads=2: no verdict against 1 thread; certificates refused
    rt = run_batch(binary, [json.dumps({**q, 'cert': True}) for q in qs], hash_mb, 'threads=2')
    contra = [(a['id'], a['verdict'], b['verdict']) for a, b in zip(out1_sorted(out1, qs), rt)
              if a['verdict'] in ('mate', 'nomate') and b['verdict'] in ('mate', 'nomate') and a['verdict'] != b['verdict']]
    refused = all(b.get('cert', {}).get('reason') == 'certificates need threads=1' for b in rt
                  if b['verdict'] in ('mate', 'nomate'))
    ok = not contra and refused
    print(f'8. threads=2: contradictions {contra}, certificates refused {refused}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 9. input errors: bad arguments stop the batch with a message; bad lines answer "error" and the batch goes on
    _, text = run_batch(binary, ['{"id": 1, "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}'], hash_mb, 'rulef=3', expect=0)
    arg_ok = 'rulef must be 0, 1 or 2' in text
    _, text2 = run_batch(binary, ['{"id": 1, "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}'], hash_mb, 'nodes=abc', expect=0)
    arg_ok = arg_ok and 'bad tsume-batch argument' in text2
    lines = [r'{"id": "u", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1\uZZZZ"}',
             '{"id": "board", "sfen": "8k/9/9/9/9/9/9/9 b G 1"}',
             '{"id": "big", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1", "nodes": 99999999999999999999999}',
             '{"id": "rulef", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1", "rulef": 3}',
             '{"id": "ten", "sfen": "9/9/9/9/9/9/9/9/9/9/K b - 1"}',
             '{"id": "wrap", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1", "nodes": 18446744073709551616}',
             '{"id": oops, "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}',
             '{"id": [1], "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}',
             '{"id": "dup", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}',
             '{"id": "ok", "sfen": "8k/9/9/9/9/9/9/9/9 b G 1"}',
             # an escaped key is the same key: "mo\\u0076es" is "moves", so the root is after G*1b (mate in 0)
             r'{"id": "esc\u0041", "sfen": "8k/9/9/7N1/9/9/9/9/9 b G 1", "mo\u0076es": ["G*1b"]}']
    re_ = run_batch(binary, lines, hash_mb)
    esc = re_[-1]
    line_ok = [r['verdict'] for r in re_[:-1]] == ['error'] * 9 + ['nomate'] and esc['id'] == 'escA' and \
        esc['verdict'] == 'mate' and esc['mateLen'] == 0 and not esc['rootOr']
    ok = arg_ok and line_ok
    print(f'9. input errors: arguments {arg_ok}, lines {[(r["id"], r.get("error", r["verdict"])) for r in re_]}',
          'ok' if ok else 'FAIL')
    fails += not ok
    # 10. small budgets: a search stopped early never answers against the full search (a stop before the first
    #     result used to leave a default result that looked like a proof), and every mate has a complete PV
    full_by = {r['id']: r for r in out1}
    small_qs = [{**q, 'id': f'{q["id"]}@{b}', 'nodes': b} for q in qs for b in (1, 2, 3, 5, 8, 13, 40, 200)]
    small_qs += [{'id': f'rook@{b}', 'sfen': '8k/9/8R/9/9/9/9/9/K8 w - 1', 'nodes': b} for b in (1, 2, 3)]
    rs = run_batch(binary, [json.dumps(q) for q in small_qs], hash_mb, 'post=MinLength')
    wrong = []
    for r in rs:
        base = r['id'].split('@')[0]
        ref = full_by.get(base, {'verdict': 'nomate'})  # rook: the defender escapes
        if r['verdict'] in ('mate', 'nomate') and ref['verdict'] in ('mate', 'nomate') and r['verdict'] != ref['verdict']:
            wrong.append((r['id'], r['verdict'], ref['verdict']))
        if r['verdict'] == 'mate' and not r.get('pvComplete'):
            wrong.append((r['id'], 'incomplete pv'))
    ok = not wrong
    print(f'10. small budgets: {len(rs)} answers, wrong {wrong}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 1b. every mate of check 1 has a complete PV and mateLen
    bad_pv = [r['id'] for r in out1 if r['verdict'] == 'mate' and not (r.get('pvComplete') and 'mateLen' in r)]
    print(f'1b. complete PVs in check 1: missing {bad_pv}', 'ok' if not bad_pv else 'FAIL')
    fails += bool(bad_pv)
    # 11. a 1 MB table fills up between GC checks: probing a full table used to loop for ever (no node counted, so
    #     the node limit never stopped it). Every question must finish within the time limit, and the full table is
    #     reported as ttFull.
    tiny = [{'id': f'tiny-{b}', 'position': heavy['position'], 'nodes': b} for b in (150000, 200000, 1000000)]
    tiny += [{**q, 'id': q['id'] + '-tiny', 'nodes': 300000} for q in qs[:10]]
    try:
        rt = run_batch(binary, [json.dumps(q) for q in tiny], 1, timeout=600)
        stopped = all(r['verdict'] != 'unknown' or r['nodes'] >= next(q['nodes'] for q in tiny if q['id'] == r['id'])
                      for r in rt)
        full = sum(r.get('ttFull', 0) for r in rt)
        ok = stopped and full > 0
        print(f'11. 1 MB table: {len(rt)} answers within 600 s, all stopped at the limit or solved {stopped}, '
              f'evictions (ttFull) {full}', 'ok' if ok else 'FAIL')
    except subprocess.TimeoutExpired:
        ok = False
        print('11. 1 MB table: did not finish in 600 s FAIL')
    fails += not ok
    # 12. ufz=allow
    ufz_sfen = '7pk/9/6S2/7N1/9/9/9/9/9 b BP2rb4g3s3n4l16p 1'
    u = run_batch(binary, [json.dumps({'id': 'f', 'sfen': ufz_sfen}),
                           json.dumps({'id': 'a', 'sfen': ufz_sfen, 'ufz': 'allow'}),
                           json.dumps({'id': 'a2', 'sfen': ufz_sfen, 'ufz': True, 'cert': True}),
                           json.dumps({'id': 'bad', 'sfen': ufz_sfen, 'ufz': 'maybe'})], hash_mb, 'post=MinLength')
    ub = run_batch(binary, [json.dumps({'id': 'b', 'sfen': ufz_sfen}),
                            json.dumps({'id': 'bf', 'sfen': ufz_sfen, 'ufz': 'forbid'})], hash_mb,
                   'post=MinLength ufz=allow')
    ok_one = (u[0]['verdict'] == 'mate' and u[0]['mateLen'] == 5 and 'ufz' not in u[0] and
              u[1]['pv'] == ['P*1b'] and u[1]['mateLen'] == 1 and u[1]['ufz'] == 'allow' and
              u[2]['cert']['reason'] == 'certificates need ufz=forbid' and u[3]['verdict'] == 'error' and
              ub[0]['pv'] == ['P*1b'] and ub[1]['mateLen'] == 5 and 'ufz' not in ub[1])
    no_king = [q for q, c in zip(qs, cases) if not c['attackerKing'] and q['id'] != 'kh2-7g7i']
    ua = run_batch(binary, [json.dumps({**q, 'ufz': 'allow'}) for q in no_king], hash_mb)
    mono = []
    for q, a in zip(no_king, ua):
        f = full_by[q['id']]
        if f['verdict'] == 'mate' and a['verdict'] == 'nomate':
            mono.append((q['id'], 'mate lost'))
    ok = ok_one and not mono
    print(f'12. ufz=allow: pawn-drop mate in 1 {u[1].get("pv")}, real rule {u[0].get("mateLen")} plies, override '
          f'{ub[1].get("mateLen")}, monotone over {len(no_king)} questions {mono}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 13. multipv
    twin_sfen = '8k/6G2/8P/7N1/9/9/9/9/9 b 2r2b3g4s3n4l17p 1'
    mq = [{'id': 'ufz-f', 'sfen': ufz_sfen, 'nodes': 1000000},
          {'id': 'ufz-a', 'sfen': ufz_sfen, 'nodes': 1000000, 'ufz': 'allow'},
          {'id': 'twin', 'sfen': twin_sfen, 'nodes': 1000000},
          {'id': 'one', 'sfen': twin_sfen, 'nodes': 1000000, 'multipv': 1},
          {'id': 'budget', 'sfen': ufz_sfen, 'nodes': 1000000, 'multipvNodes': 3000},
          {'id': 'and-root', 'sfen': '8k/9/8R/9/9/9/9/9/K8 w - 1', 'nodes': 1000},
          {'id': 'cert', 'sfen': ufz_sfen, 'cert': True}]
    or_cases = [q for q in qs if q['id'] != 'kh2-7g7i'][:12]
    mq += [{**q, 'id': 'c-' + q['id'], 'nodes': min(q['nodes'] or 300000, 300000)} for q in or_cases]
    mr = run_batch(binary, [json.dumps(q) for q in mq], hash_mb, 'post=MinLength multipv=10')
    m = {r['id']: r for r in mr}
    def names(r, key):
        return [e['move'] if isinstance(e, dict) else e for e in r.get(key, [])]
    probs = []
    f = m['ufz-f']
    if names(f, 'mates') != ['B*2b'] or f['mates'][0]['mateLen'] != 5 or not f['mates'][0]['lenMinimal'] or \
            f['stop'] != 'all' or f['checks'] != 4 or f['verdict'] != 'mate':
        probs.append(('ufz-f', f))
    a = m['ufz-a']
    pd = [e for e in a['mates'] if e['move'] == 'P*1b']
    if a['checks'] != 5 or not pd or pd[0]['mateLen'] != 1 or not pd[0]['endsPawnDrop'] or pd[0]['hand'] != 'B' or \
            not pd[0]['komaAmari'] or not pd[0]['lenMinimal'] or a.get('ufz') != 'allow':
        probs.append(('ufz-a', a))
    t = {e['move']: e for e in m['twin']['mates']}
    if t.get('1c1b', {}).get('twin') != '1c1b+' or t.get('1c1b+', {}).get('twin') != '1c1b' or \
            t['1c1b']['mateLen'] != 1 or t['1c1b']['hand'] != '-' or t['1c1b']['komaAmari']:
        probs.append(('twin', m['twin']))
    o = m['one']
    if o['stop'] != 'multipv' or len(o['mates']) != 1 or not o['unsearched']:
        probs.append(('one', o))
    if m['budget']['stop'] != 'budget' or m['budget']['nodes'] < 3000:
        probs.append(('budget', m['budget']))
    if m['and-root']['verdict'] != 'error' or m['cert']['verdict'] != 'error':
        probs.append(('errors', m['and-root'], m['cert']))
    # each entry equals a plain question on the position after the check
    plain, keys = [], []
    for q in or_cases:
        r = m['c-' + q['id']]
        if not r.get('rootOr'):
            continue
        # every check once; each list in USI order; the unsearched checks come after the searched ones
        searched = names(r, 'mates') + names(r, 'refuted') + names(r, 'unknown') + names(r, 'errors')
        rest = names(r, 'unsearched')
        lists = [names(r, k) for k in ('mates', 'refuted', 'unknown', 'unsearched')]
        if len(set(searched + rest)) != r['checks'] or len(searched + rest) != r['checks'] or                 any(x != sorted(x) for x in lists) or (rest and searched and max(searched) > min(rest)):
            probs.append(('order', r['id']))
        for kind in ('mates', 'refuted', 'unknown'):
            for e in r[kind]:
                base = {k: v for k, v in q.items() if k not in ('id', 'position', 'sfen', 'moves')}
                if 'position' in q:
                    base['position'] = q['position'] + (' ' if ' moves ' in q['position'] else ' moves ') + e['move']
                else:
                    base['sfen'] = q['sfen']
                    base['moves'] = q.get('moves', []) + [e['move']]
                base['nodes'] = min(q['nodes'] or 300000, 300000)
                base['id'] = len(plain)
                plain.append(json.dumps(base))
                keys.append((r['id'], kind, e))
    pr = run_batch(binary, plain, hash_mb, 'post=MinLength') if plain else []
    same = 0
    for (rid, kind, e), p_ in zip(keys, pr):
        want = {'mates': 'mate', 'refuted': 'nomate', 'unknown': 'unknown'}[kind]
        ok_e = p_['verdict'] == want and p_['nodes'] == e['nodes']
        if kind == 'mates':
            ok_e = ok_e and p_.get('pv') == e['pv'][1:] and p_.get('mateLenMinimal') == e['lenMinimal'] and \
                (('mateLen' in e) == ('mateLen' in p_)) and (e.get('mateLen', 0) == p_.get('mateLen', -1) + 1
                                                          or 'mateLen' not in e)
        if ok_e:
            same += 1
        else:
            probs.append(('plain', rid, kind, e['move'], p_))
    ok = not probs
    print(f'13. multipv: {len(mq)} questions, entries equal to plain questions {same}/{len(keys)}, problems {probs[:4]}',
          'ok' if ok else 'FAIL')
    fails += not ok
    # 14. pv=canonical
    canon_qs = [{'id': 'f1', 'sfen': 'pBk6/5G3/S3L4/1+p7/2G6/2L6/9/9/9 b P2rb2g3s4n2l15p 1', 'nodes': 5000000},
                {'id': 'ufz', 'sfen': ufz_sfen, 'nodes': 1000000},
                {'id': 'twin', 'sfen': twin_sfen, 'nodes': 1000000}]
    canon_qs += [{**q, 'nodes': min(q['nodes'] or 2000000, 2000000)} for q in qs
                 if full_by[q['id']]['verdict'] == 'mate' and full_by[q['id']].get('rootOr')][:6]
    # the designated main line reads the whole main-line region (Amari / Clean): figA1b (19 plies) needs about 64 M
    cr = run_batch(binary, [json.dumps(q) for q in canon_qs], hash_mb,
                   'post=MinLength rulef=2 pv=canonical pvnodes=100000000')
    pr14 = run_batch(binary, [json.dumps(q) for q in canon_qs], hash_mb, 'post=MinLength rulef=2')
    probs14, asked = [], 0
    for q, c, p_ in zip(canon_qs, cr, pr14):
        if c['verdict'] == 'mate' and not c.get('mateLenMinimal'):
            # the shortening stopped at the budget: the PV is KomoringHeights' own and says so
            if c.get('pvCanonical') is not False:
                probs14.append((q['id'], 'uncertified length marked canonical'))
            continue
        if c['verdict'] != 'mate' or not c.get('pvCanonical'):
            probs14.append((q['id'], 'not canonical', c.get('verdict'), c.get('pvCanonical')))
            continue
        if c['mateLen'] != p_['mateLen'] or not c['pvComplete']:
            probs14.append((q['id'], 'length', c['mateLen'], p_['mateLen']))
        pv = c['pv']
        base = {k: v for k, v in q.items() if k not in ('id', 'position', 'sfen', 'moves')}
        if 'position' in q:
            parts = q['position'].split(' moves ')
            sfen0 = parts[0][5:] if parts[0].startswith('sfen ') else parts[0]
            moves0 = parts[1].split() if len(parts) > 1 else []
        else:
            sfen0, moves0 = q['sfen'], q.get('moves', [])
        lines14, keys14 = [], []
        for i in range(len(pv)):
            left = len(pv) - i
            if i % 2 == 0:
                lines14.append(json.dumps({**base, 'id': f'{q["id"]}:{i}', 'sfen': sfen0, 'moves': moves0 + pv[:i],
                                           'multipv': 999}))
                keys14.append((q['id'], i, 'or', pv[i], left))
        mres = run_batch(binary, lines14, hash_mb, 'post=MinLength rulef=2') if lines14 else []
        dk = []
        for (qid, i, kind, chosen, left), m_ in zip(keys14, mres):
            asked += 1
            entry = next((e for e in m_['mates'] if e['move'] == chosen), None)
            if entry is None or entry.get('mateLen') != left:
                probs14.append((qid, i, 'chosen check is not correct', chosen, entry and entry.get('mateLen'), left))
            # the defence node after the chosen check: no reply resists longer than the chosen one
            if i + 1 < len(pv):
                dk.append((qid, i + 1, pv[i + 1], left - 1))
        rk = [(qid, i, chosen, left, moves0 + pv[:i]) for (qid, i, chosen, left) in dk]
        for (qid, i, chosen, left, pre) in rk:
            replies = [r_ for r_ in legal_replies(binary, sfen0, pre, hash_mb) if r_ != chosen]
            if not replies:
                continue
            ans = run_batch(binary, [json.dumps({**base, 'id': r_, 'sfen': sfen0, 'moves': pre + [r_]})
                                     for r_ in replies], hash_mb, 'post=MinLength rulef=2')
            asked += len(replies)
            for r_, a_ in zip(replies, ans):
                if a_['verdict'] != 'mate' or not a_.get('mateLenMinimal') or a_['mateLen'] > left - 1:
                    probs14.append((qid, i, 'a reply resists longer', r_, a_.get('verdict'), a_.get('mateLen'),
                                    left - 1, chosen))
    rust14 = [('eff', '9/2+B1+R4/9/6g2/6k2/9/5S3/9/9 b Grb2g3s4n4l18p 1', ['7b3f', '3e2d', '5b2b', 'B*2c', 'G*1d']),
              ('eff2', '9/9/R8/9/1G1kp4/9/3G1R3/9/9 b P2b2g4s4n4l16p 1', ['9c6c', 'B*6d', 'P*6f', '6e5d', '4g4c+'])]
    for (i_, sf_, ml_), a_ in zip(rust14, run_batch(binary, [json.dumps({'id': i_, 'sfen': sf_}) for i_, sf_, _ in
                                                            rust14], hash_mb, 'post=MinLength rulef=2 pv=canonical')):
        if a_.get('pv') != ml_ or not a_.get('pvCanonical'):
            probs14.append((i_, 'Rust main line', a_.get('pv')))
    ok = not probs14
    print(f'14. pv=canonical: {len(canon_qs)} questions, {asked} alternatives asked, problems {probs14[:4]}',
          'ok' if ok else 'FAIL')
    fails += not ok
    # 15. maxlen
    probs15 = []
    r15 = run_batch(binary, [json.dumps({'id': f'L{L}', 'sfen': ufz_sfen, 'maxlen': L}) for L in (0, 4, 5, 6)] +
                    [json.dumps({'id': 'none', 'sfen': ufz_sfen})], hash_mb, 'post=MinLength rulef=2')
    want = {'L0': 'notWithin', 'L4': 'notWithin', 'L5': 'mate', 'L6': 'mate', 'none': 'mate'}
    for r_ in r15:
        if r_['verdict'] != want[r_['id']] or (r_['id'] == 'none') == ('maxlen' in r_):
            probs15.append(('plain', r_['id'], r_['verdict']))
        if r_['verdict'] == 'mate' and r_['mateLen'] != 5:
            probs15.append(('plain length', r_['id'], r_['mateLen']))
    roots15 = [{'id': 'ufz', 'sfen': ufz_sfen, 'nodes': 1000000, 'ufz': 'allow'},
               {'id': 'ufzf', 'sfen': ufz_sfen, 'nodes': 1000000},
               {'id': 'twin', 'sfen': twin_sfen, 'nodes': 1000000}]
    roots15 += [{**q, 'nodes': 300000} for q in or_cases[:6]]
    base15 = run_batch(binary, [json.dumps({**q, 'multipv': 'all'}) for q in roots15], hash_mb,
                       'post=MinLength rulef=2')
    lines15, keys15 = [], []
    for q, b_ in zip(roots15, base15):
        if not b_.get('rootOr'):
            continue  # a defence root: multipv answers an error (check 13)
        if b_.get('multipv') != 'all' or b_.get('stop') != 'all' or b_.get('unsearched'):
            probs15.append(('all', q['id'], b_.get('multipv'), b_.get('stop')))
        for e in b_.get('mates', []):
            if not e.get('lenMinimal'):
                continue
            for L in (e['mateLen'], e['mateLen'] - 1):
                if L >= 1:
                    lines15.append(json.dumps({**q, 'id': len(lines15), 'multipv': 'all', 'maxlen': L}))
                    keys15.append((q['id'], e['move'], L, L == e['mateLen']))
    a15 = run_batch(binary, lines15, hash_mb, 'post=MinLength rulef=2') if lines15 else []
    for (qid, mv, L, within), r_ in zip(keys15, a15):
        in_mates = mv in [x['move'] for x in r_['mates']]
        in_not = mv in [x['move'] for x in r_.get('notWithin', [])]
        if r_.get('maxlen') != L or (within and not in_mates) or (not within and not in_not):
            probs15.append((qid, mv, L, within, in_mates, in_not))
        for x in r_['mates']:
            if x.get('mateLen', 0) > L:
                probs15.append((qid, mv, L, 'mate longer than maxlen', x['move'], x.get('mateLen')))
    ok = not probs15
    print(f'15. maxlen: {len(r15)} plain, {len(keys15)} bounded listings, problems {probs15[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 16. rulef=1: rule F classical (F1 + F2)
    probs16 = []
    owner = 'pBk6/5G3/S3L4/1+p7/2G6/2L6/9/9/9 b P2rb2g3s4n2l15p 1'
    owner_pv = ['7e8d', '7a8a', '9c8b+', '8a8b', '7f7c+', '8b7a', 'P*7b', '7a8a', 'P*8b', '8a9b', '7c8c']
    f1cases = [
        ('ex3', '6G1k/9/9/6N2/6+B2/9/9/9/9 b 2rb3g4s3n4l18p 1', ['3e4d', '1a1b', '4d2b']),
        ('ex3def', '6G1k/9/9/5+BN2/9/9/9/9/9 w 2rb3g4s3n4l18p 1', ['1a1b', '4d2b']),
        ('ex1', '4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1', ['6e3e', '3a2a', '3e2e', '2a1a', '2e2b+']),
        ('ex2', '4+B1k2/2+R6/9/9/9/9/9/9/3R5 b b4g4s4n4l18p 1', ['6i3i', '3a2a', '3i2i', '2a1a', '2i2b+']),
        ('s75', '9/5+R3/9/7k1/5+S1B1/9/6G2/9/+B8 b 18p4l4n3s3gr 1', ['9i3c', '2d2e', '4b2b', '2e1d', '2b2c']),
        ('eff', '9/2+B1+R4/9/6g2/6k2/9/5S3/9/9 b Grb2g3s4n4l18p 1', ['7b3f', '3e2d', '5b2b', 'B*2c', 'G*1d']),
        ('eff2', '9/9/R8/9/1G1kp4/9/3G1R3/9/9 b P2b2g4s4n4l16p 1', ['9c6c', 'B*6d', 'P*6f', '6e5d', '4g4c+']),
        ('owner', owner, owner_pv),
    ]
    r16 = run_batch(binary, [json.dumps({'id': i, 'sfen': sf}) for i, sf, _ in f1cases] +
                    [json.dumps({'id': 'L11', 'sfen': owner, 'maxlen': 11}),
                     json.dumps({'id': 'L9', 'sfen': owner, 'maxlen': 9}),
                     json.dumps({'id': 'mpv', 'sfen': owner, 'multipv': 1})], hash_mb, 'post=MinLength rulef=1')
    for (i, _, pv), r_ in zip(f1cases, r16):
        if r_['verdict'] != 'mate' or r_.get('pv') != pv or r_.get('mateLen') != len(pv) or \
                not r_.get('mateLenMinimal') or not r_.get('pvCanonical') or r_.get('rulef') != 1:
            probs16.append((i, r_['verdict'], r_.get('mateLen'), r_.get('pv')))
    l11, l9, mpv = r16[len(f1cases):]
    if l11['verdict'] != 'mate' or l11.get('pv') != owner_pv:
        probs16.append(('L11', l11['verdict'], l11.get('pv')))
    if l9['verdict'] != 'notWithin':
        probs16.append(('L9', l9['verdict']))
    m0 = (mpv.get('mates') or [{}])[0]
    if m0.get('move') != '7e8d' or m0.get('mateLen') != 11 or not m0.get('lenMinimal') or m0.get('pv') != owner_pv \
            or not m0.get('pvCanonical'):
        probs16.append(('mpv', m0))
    # rulef=2 on the same position still says 15 (F1 is not F2)
    f2 = run_batch(binary, [json.dumps({'id': 'f2', 'sfen': owner})], hash_mb, 'post=MinLength rulef=2')[0]
    if f2.get('mateLen') != 15:
        probs16.append(('rulef=2', f2.get('mateLen')))
    qs16 = [{**q, 'nodes': 300000} for q in or_cases[:12]]
    a2 = run_batch(binary, [json.dumps(q) for q in qs16], hash_mb, 'post=MinLength rulef=2')
    a1 = run_batch(binary, [json.dumps(q) for q in qs16], hash_mb, 'post=MinLength rulef=1')
    for x2, x1 in zip(a2, a1):
        if 'mate' in (x2['verdict'], x1['verdict']) and 'nomate' in (x2['verdict'], x1['verdict']):
            probs16.append(('verdict', x2['id'], x2['verdict'], x1['verdict']))
        if x2.get('mateLenMinimal') and x1.get('mateLenMinimal') and x1['mateLen'] > x2['mateLen']:
            probs16.append(('longer', x2['id'], x2['mateLen'], x1['mateLen']))
    t2 = run_batch(binary, [json.dumps({'id': 't2', 'sfen': owner})], hash_mb, 'threads=2 rulef=1')[0]
    if t2['verdict'] != 'error':
        probs16.append(('threads=2', t2['verdict']))
    ok = not probs16
    print(f'16. rulef=1: {len(f1cases)} Rust fixtures, maxlen, multipv, {len(qs16)} verdict checks, problems '
          f'{probs16[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 17. targetLen: the bounded question (a) mate within L, (b) no mate within L - 2, (c) the main line within L
    probs17 = []
    r17 = run_batch(binary, [json.dumps({'id': i, 'sfen': sf, 'targetLen': len(pv)}) for i, sf, pv in f1cases] +
                    [json.dumps({'id': 'T13', 'sfen': owner, 'targetLen': 13}),
                     json.dumps({'id': 'T9', 'sfen': owner, 'targetLen': 9})], hash_mb, 'post=MinLength rulef=1')
    for (i, _, pv), r_ in zip(f1cases, r17):
        if r_['verdict'] != 'mate' or r_.get('pv') != pv or r_.get('mateLen') != len(pv) or                 r_.get('withinTarget') != 'yes' or r_.get('belowTarget') != 'no' or not r_.get('mateLenMinimal') or                 not r_.get('pvCanonical'):
            probs17.append((i, r_['verdict'], r_.get('withinTarget'), r_.get('belowTarget'), r_.get('pv')))
    t13, t9 = r17[len(f1cases):]
    if t13['verdict'] != 'mate' or t13.get('mateLen') != 11 or t13.get('belowTarget') != 'yes' or             t13.get('pv') != owner_pv:
        probs17.append(('T13', t13['verdict'], t13.get('mateLen'), t13.get('belowTarget')))
    if t9['verdict'] != 'notWithin' or t9.get('withinTarget') != 'no':
        probs17.append(('T9', t9['verdict'], t9.get('withinTarget')))
    e17 = run_batch(binary, [json.dumps({'id': 'e', 'sfen': owner, 'targetLen': 11})], hash_mb, 'rulef=2')[0]
    if e17['verdict'] != 'error':
        probs17.append(('rulef=2', e17['verdict']))
    ok = not probs17
    print(f'17. targetLen: {len(f1cases)} fixtures at their length, 13 and 9 on the owner example, problems '
          f'{probs17[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok

    # 18. chains of pawn interpositions (v2 gate rows): every drop of the chain is useless under F1
    probs18 = []
    chains = [
        ('t3-0067990e37ee7ead', '9/9/9/9/9/6B2/8R/5+S2S/8k b rb4g2s4n4l18p 1',
         ['1h2g', '1i2h', '1g1h', '2h3i', '1h3h', '3i2i', '2g1h', '2i1i', '3h3i', '1i2h', '3i2i']),
        ('t3-005601ad005a7258', '9/9/8R/9/9/9/6p2/R6+l1/5G1k1 b S2b3g3s4n3l17p 1',
         ['9h2h', '2i2h', 'L*2i', '2h2i', 'S*1h', '2i2h', '1c1g+', '2h1i', '1h2g', '1i2i', '1g1h']),
        ('t3-ff57be71b5a8c3b0', 'B8/9/9/9/4+R2+S1/7l1/8G/7k1/7+s1 b rb3g2s4n3l18p 1',
         ['5e3e', '2h1g', '3e2f', '1g1h', 'L*1i', '2i1i', '2f2h']),
    ]
    r18 = run_batch(binary, [json.dumps({'id': i, 'sfen': sf}) for i, sf, _ in chains], hash_mb,
                    'post=MinLength rulef=1 pv=canonical nodes=5000000 pvnodes=20000000')
    for (i, _, pv), r_ in zip(chains, r18):
        if r_['verdict'] != 'mate' or r_.get('pv') != pv or not r_.get('mateLenMinimal') or not r_.get('pvCanonical'):
            probs18.append((i, r_['verdict'], r_.get('mateLen'), r_.get('pvNodes')))
    ok = not probs18
    print(f'18. chained pawn interpositions: {len(chains)} rows, problems {probs18[:4]}', 'ok' if ok else 'FAIL')
    fails += not ok
    # 25. shtsume issue #15 positions under rule F
    fails += issue15_check(binary, hash_mb)
    fails += f1_nomate_check(binary, hash_mb)
    fails += review_checks(binary, hash_mb)
    print('RESULT', 'PASS' if fails == 0 else f'{fails} FAIL')
    sys.exit(1 if fails else 0)


if __name__ == '__main__':
    main()
