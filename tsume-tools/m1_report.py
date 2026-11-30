"""Summarize measurement 1 (hash x budget) runs. Usage: python m1_report.py <m1 dir> <kh-verify-1130 dir> <meta.tsv>
Per configuration: unknown (budget exhausted), process CPU / wall, peak working set and commit (and the part beyond the
table), GC calls, time spent clearing the table, and CPU per 10,000 catalog rows by the bench200 weights
(row cost = sum over the row's distinct questions of search ms + clear ms; rows without wrong checks cost 0)."""
import json, os, sys, glob
m1, kv, meta = sys.argv[1:4]
w = {}
for l in open(meta, encoding='utf-8').read().splitlines()[1:]:
    f = l.split('\t'); w[f[0]] = float(f[4])
item_row = {json.loads(l)['id']: json.loads(l)['hash'] for l in open(os.path.join(kv, 'items.jsonl'), encoding='utf-8')}
row_q = {}
for l in open(os.path.join(kv, 'questions.jsonl'), encoding='utf-8'):
    q = json.loads(l)
    for it in q['items']:
        row_q.setdefault(item_row[it], set()).add(q['qid'])
W = sum(w.values())
print(f'bench200 weight sum {W:.0f}; rows with wrong checks {len(row_q)} (weight {sum(w.get(h, 0) for h in row_q):.0f})')
hdr = 'hash budget | unknown | cpu_s wall_s | sum_ms clear_s | peakWS_MB beyondTable_MB peakCommit_MB | gc gcRep | cpu_s_per_10k_rows (search+clear, search only)'
print(hdr)
for s in sorted(glob.glob(os.path.join(m1, 'sum_h*_b*.json')), key=lambda p: (int(p.split('_b')[1].split('.')[0]), int(p.split('_h')[1].split('_')[0]))):
    S = json.load(open(s))
    h = int(s.split('_h')[1].split('_')[0]); b = int(s.split('_b')[1].split('.')[0])
    rows = [json.loads(l) for l in open(os.path.join(m1, f'run_h{h}_b{b}.jsonl'))]
    R = {r['id']: r for r in rows}
    unk = sum(r['verdict'] == 'unknown' for r in rows)
    err = sum(r['verdict'] == 'error' for r in rows)
    ms = sum(r.get('ms', 0) for r in rows); cl = sum(r.get('clearMs', 0) for r in rows)
    gc = sum(r.get('gc', 0) for r in rows); gr = sum(r.get('gcRep', 0) for r in rows)
    c_all = sum(w.get(hh, 0) * sum(R[q].get('ms', 0) + R[q].get('clearMs', 0) for q in qs) for hh, qs in row_q.items())
    c_srch = sum(w.get(hh, 0) * sum(R[q].get('ms', 0) for q in qs) for hh, qs in row_q.items())
    per10k = 10000 / W / 1000
    print(f'{h} {b//10**6}M | {unk}{" err "+str(err) if err else ""} | {S["cpuUser"]+S["cpuKernel"]:.0f} {S["wall"]:.0f} | {ms} {cl/1000:.0f} | '
          f'{S["peakWorkingSetMB"]} {S["peakWorkingSetMB"]-h} {S["peakCommitMB"]} | {gc} {gr} | {c_all*per10k:.0f} {c_srch*per10k:.0f}')
