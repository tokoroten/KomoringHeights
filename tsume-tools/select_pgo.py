"""Pick PGO training questions from the bench200 wrong checks, by row weight (2026-11-30).
Draw rows with probability proportional to their bench200 weight (meta.tsv), take one of the row's questions
(sha256 order with a salt), until N distinct questions. Deterministic.
Usage: python select_pgo.py <kh-verify-1130 dir> <meta.tsv> <q.jsonl> <out.jsonl> [N]"""
import hashlib, json, os, sys, random
kv, meta, qpath, out = sys.argv[1:5]
N = int(sys.argv[5]) if len(sys.argv) > 5 else 300
w = {}
for l in open(meta, encoding='utf-8').read().splitlines()[1:]:
    f = l.split('\t'); w[f[0]] = float(f[4])
item_row = {json.loads(l)['id']: json.loads(l)['hash'] for l in open(os.path.join(kv, 'items.jsonl'), encoding='utf-8')}
row_q = {}
for l in open(os.path.join(kv, 'questions.jsonl'), encoding='utf-8'):
    q = json.loads(l)
    for it in q['items']:
        row_q.setdefault(item_row[it], set()).add(q['qid'])
rows = sorted(h for h in row_q if h in w)
rng = random.Random('kh-pgo-1130')
key = lambda s: hashlib.sha256(('kh-pgo-1130' + s).encode()).hexdigest()
picked, used = [], {h: 0 for h in rows}
weights = [w[h] for h in rows]
while len(picked) < N and any(used[h] < len(row_q[h]) for h in rows):
    h = rng.choices(rows, weights)[0]
    qs = sorted(row_q[h], key=key)
    if used[h] < len(qs):
        q = qs[used[h]]; used[h] += 1
        if q not in picked:
            picked.append(q)
sel = set(picked)
with open(out, 'w', encoding='utf-8', newline='\n') as f:
    for l in open(qpath, encoding='utf-8'):
        if json.loads(l)['id'] in sel:
            f.write(l)
print(len(sel), 'questions from', sum(1 for h in rows if used[h]), 'rows')
