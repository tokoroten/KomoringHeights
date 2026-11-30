"""Compare tsume-batch output (rulef 0/2) on the rule F testset with its expectations.
Usage: python rulef_eval.py <rulef.jsonl> <out.jsonl> <pvcheck_in.jsonl>
Writes the rulef=2 PVs as pvcheck input ({key, usiPosition, pv})."""
import json, sys, collections
tests = {json.loads(l)['id']: json.loads(l) for l in open(sys.argv[1], encoding='utf-8')}
out = [json.loads(l) for l in open(sys.argv[2], encoding='utf-8')]
by = collections.defaultdict(dict)
for r in out:
    tid, f = r['id'].rsplit('|', 1)
    by[tid][f] = r
stat = collections.defaultdict(collections.Counter)
bad = []
with open(sys.argv[3], 'w', encoding='utf-8') as fo:
    for tid, t in tests.items():
        e = t['expected']; cat = t['category']
        for f in ('f0', 'f2'):
            r = by[tid].get(f)
            if r is None or 'error' in r:
                stat[cat][f + ':error'] += 1; bad.append((tid, f, 'error', r and r.get('error'))); continue
            if r['verdict'] not in ('mate', 'nomate'):
                stat[cat][f + ':unknown'] += 1; continue
            if r['verdict'] != e['verdict']:
                stat[cat][f + ':VERDICT'] += 1; bad.append((tid, f, 'verdict', r['verdict'])); continue
            if e['verdict'] == 'nomate':
                stat[cat][f + ':ok'] += 1; continue
            ln = r.get('mateLen'); mp = e.get('matePly')
            if f == 'f0':
                kl = t.get('kh110', {}).get('len')
                stat[cat]['f0:' + ('=kh110' if ln == kl else 'kh110-diff')] += 1
                if ln != kl: bad.append((tid, f, 'kh110', ln, kl))
                continue
            fo.write(json.dumps({'key': tid, 'usiPosition': t['usiPosition'], 'pv': r.get('pv', [])}) + '\n')
            if mp is None:
                stat[cat]['f2:noexp'] += 1
            elif ln == mp:
                stat[cat]['f2:len='] += 1
            elif ln > mp:
                stat[cat]['f2:longer'] += 1; bad.append((tid, f, 'longer', ln, mp))
            else:
                stat[cat]['f2:SHORTER'] += 1; bad.append((tid, f, 'SHORTER', ln, mp))
for cat, c in stat.items():
    print(cat, dict(c))
for b in bad:
    if b[2] != 'longer':
        print(*b)
print('longer:', sum(1 for b in bad if b[2] == 'longer'))
