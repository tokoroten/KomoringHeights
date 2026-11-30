"""Compare a run (jsonl with qid,status|verdict,nodes,pv) against the sample's 1.1.0 reference (ref_status, ref_nodes, ref_pv)."""
import json, sys
ref = {json.loads(l)['qid']: json.loads(l) for l in open(sys.argv[1], encoding='utf-8')}
run = [json.loads(l) for l in open(sys.argv[2], encoding='utf-8')]
same = diffv = diffn = diffpv = 0
for r in run:
    q = ref[r.get('qid') or r.get('id')]
    st = r.get('status') or r.get('verdict')
    st = {'unknown': 'timeout'}.get(st, st)
    if st != q['ref_status']:
        diffv += 1; print('VERDICT', q['qid'], q['ref_status'], st, q['ref_nodes'], r['nodes']); continue
    if st == 'timeout':
        same += 1; continue
    if r['nodes'] != q['ref_nodes']:
        diffn += 1; print('NODES', q['qid'], st, q['ref_nodes'], r['nodes']); continue
    if st == 'mate' and r['pv'] != q['ref_pv']:
        diffpv += 1; print('PV', q['qid']); continue
    same += 1
print(f'{len(run)} rows: identical {same}, verdict differs {diffv}, nodes differ {diffn}, pv differs {diffpv}')
