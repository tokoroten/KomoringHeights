"""Summarize a paired A/B run (paired-linux.sh). Usage: python paired_report.py <paired dir>
Per chunk: B/A ratio of user+sys CPU. Prints median and IQR of the ratios, and per-question identity
(verdict, nodes, pv) between A and B."""
import json, os, statistics, sys
d = sys.argv[1]
t = {}
for l in open(os.path.join(d, 'times.tsv')):
    c, side, rest = l.rstrip('\n').split('\t')
    u, s, r = map(float, rest.split())
    t[(c, side)] = u + s
chunks = sorted({c for c, _ in t})
ratios, sa, sb = [], 0, 0
for c in chunks:
    if (c, 'A') in t and (c, 'B') in t:
        ratios.append(t[(c, 'B')] / t[(c, 'A')]); sa += t[(c, 'A')]; sb += t[(c, 'B')]
q = statistics.quantiles(ratios, n=4)
same = diff = 0
for c in chunks:
    fa, fb = os.path.join(d, f'{c}_A.jsonl'), os.path.join(d, f'{c}_B.jsonl')
    if not (os.path.exists(fa) and os.path.exists(fb)):
        continue
    A = {json.loads(l)['id']: json.loads(l) for l in open(fa)}
    B = {json.loads(l)['id']: json.loads(l) for l in open(fb)}
    for k in A:
        if (A[k]['verdict'], A[k]['nodes'], A[k].get('pv')) == (B[k]['verdict'], B[k]['nodes'], B[k].get('pv')):
            same += 1
        else:
            diff += 1
print(f'{os.path.basename(d)}: chunks {len(ratios)}, B/A median {statistics.median(ratios):.3f}, IQR {q[0]:.3f}-{q[2]:.3f}, '
      f'min {min(ratios):.3f} max {max(ratios):.3f}; totals A {sa:.0f} s B {sb:.0f} s; questions identical {same}, differ {diff}')
