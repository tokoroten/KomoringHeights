"""Statistics of a tsume-batch run with cert=1.
Usage: cert_stats.py ANSWERS.jsonl [VERIFIED.jsonl] [TSUME ours_ub.jsonl for size comparison]"""
import json, sys, statistics
from collections import Counter
rows = [json.loads(l) for l in open(sys.argv[1], encoding='utf-8')]
ver = {}
if len(sys.argv) > 2:
    for l in open(sys.argv[2], encoding='utf-8'):
        r = json.loads(l)
        ver[r['id']] = r['rustVerify']
ts = {}
if len(sys.argv) > 3:
    for l in open(sys.argv[3], encoding='utf-8'):
        r = json.loads(l)
        ts[r['qid']] = r
c = Counter()
search_ms = cert_ms = 0
nodes = extra = 0
sizes = {'m1': [], 'nm2': []}
ratio = []
fails = Counter()
for r in rows:
    v = r['verdict']
    cert = r.get('cert')
    search_ms += r['ms'] - (cert or {}).get('ms', 0)
    nodes += r.get('nodes', 0)
    if not cert:
        c[(v, 'no cert')] += 1
        continue
    cert_ms += cert.get('ms', 0)
    extra += cert.get('searchNodes', 0)
    if cert['built']:
        st = ver.get(r['id'])
        want = {'nomate': 'NeverMate', 'mate': 'Mate'}[v]
        c[(v, cert['kind'], cert.get('method', '-'), 'accepted' if st == want else ('unchecked' if st is None else 'REJECTED'))] += 1
        sizes[cert['kind']].append(cert['bytes'])
        t = ts.get(r['id'])
        if t and t.get('certificateBytes'):
            ratio.append(cert['bytes'] / t['certificateBytes'])
    else:
        c[(v, cert['kind'], 'not built')] += 1
        fails[cert.get('reason')] += 1
for k, n in sorted(c.items(), key=str):
    print(k, n)
print('not built reasons:', dict(fails))
print(f'search: {nodes:,} nodes, {search_ms / 1000:.1f} s; certificates: {extra:,} extra nodes, {cert_ms / 1000:.1f} s '
      f'(x{(search_ms + cert_ms) / max(search_ms, 1):.2f} wall)')
for k, s in sizes.items():
    if s:
        s.sort()
        print(f'{k}: n={len(s)} bytes median {statistics.median(s)} p90 {s[int(len(s) * 0.9)]} max {s[-1]} total {sum(s):,}')
if ratio:
    ratio.sort()
    print(f'size / TSUME prover size: median {statistics.median(ratio):.2f} p90 {ratio[int(len(ratio) * 0.9)]:.2f} max {ratio[-1]:.1f} (n={len(ratio)})')
