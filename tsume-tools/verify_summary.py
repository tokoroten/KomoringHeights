"""Summarize cert-emit verify output: KH verdict vs rustVerify. Usage: verify_summary.py VERIFIED.jsonl"""
import json, sys
from collections import Counter
c = Counter()
bad = []
for l in open(sys.argv[1], encoding='utf-8'):
    r = json.loads(l)
    want = {'nomate': 'NeverMate', 'mate': 'Mate'}[r['verdict']]
    ok = r['rustVerify'] == want
    c[(r['kind'], 'accepted' if ok else 'REJECTED:' + r['rustVerify'])] += 1
    if not ok:
        bad.append(r['id'])
for k, v in sorted(c.items()):
    print(k, v)
print('rejected ids:', bad[:20])
