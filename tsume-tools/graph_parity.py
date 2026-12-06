"""Parity of the solution graph (tsume-batch "graph": true, docs/tsume/graph.md) against TSUME's Rust solver.

Usage:
  python tsume-tools/graph_parity.py <kh exe> <rust exe> <rows.jsonl> <work dir> [--nodes N] [--jobs J]
         [--catalog-tools <tsume>/tools/catalog] [--max-ply 11] [--limit N] [--rust-records <rec.jsonl> ...]

<rows.jsonl>: one diagram per line with "sfen" (attacker to move) and optional "matePly", "id".
Rust graphs: the solution of each row in --rust-records files (TSUME --emit-record / solve output records, matched by
sfen), else a fresh run of <rust exe> on the rows (validate, then solve --max-ply <matePly> --node-budget 20M with
TSUME_RULE_B_DEEP_CAP_FOR_TESTS=1: rule B's deep questions off, which changes no graph, only which records keep one:
a record keeps its solution when accepted or rejected by rule B alone).

Per row with both graphs:
  exact        the stored graph objects are equal (node ids, order, every field)
  structure    the graphs are equal up to node ids (a signature of each node from its side, sfen, distance, moves and
               the signatures of its children)
  defence      every defence node of the stored graph has the same replies as Rust's (paired walk), and KH says
               defenseCoverageVerified
  pi           Π (tools/catalog/mainpaths.py) equal as sets; KH's main line and Rust's are in KH's Π
  mlp          Rust's main-line-paths on both solutions: nMainPaths and hasFinalAlt equal
  futile       features.numberOfUselessInterpositions equal (catalog has_futile_interposition)
  features     every feature but totalSearchNodes equal; header fields and stats.nodesNonFutile / cacheHits / maxPly
  catalog      Rust's catalog record with KH's solution in place passes record.validate, class_of is positive and its
               main line is in Π (sound records only)
Writes <work>/kh-questions.jsonl, kh-answers.jsonl, rust-*.jsonl, report.json, mismatches.jsonl.
Runs every process at BELOW_NORMAL without a console window.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

FLAGS = 0x08000000 | 0x00004000 if os.name == 'nt' else 0  # CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS

PROVENANCE = {"sourceType": "random_direct", "generatorVersion": "graph-parity", "generatorConfigHash": "0" * 64,
              "mateSolverVersion": "bounded-and-or-v1", "createdAt": "1970-01-01T00:00:00.000Z",
              "historicalReachabilityChecked": False, "transformations": [], "originClass": "own_generated",
              "origins": ["own"], "lineage": []}


def run(cmd, data=None, env=None):
    p = subprocess.run(cmd, input=data, capture_output=True, creationflags=FLAGS, env=env)
    if p.returncode != 0:
        raise RuntimeError('%s failed: %s' % (cmd[:2], p.stderr.decode('utf-8', 'replace')[-2000:]))
    return p.stdout


def ask_kh(exe, work, rows, nodes, jobs):
    qs = [{"id": i, "sfen": r["sfen"], "rulef": 1, "pv": "canonical", "post": "MinLength", "nodes": nodes,
           "graph": True} for i, r in enumerate(rows)]
    with open(os.path.join(work, 'kh-questions.jsonl'), 'w', encoding='utf-8', newline='\n') as f:
        for q in qs:
            f.write(json.dumps(q) + '\n')
    chunks = [qs[i::jobs] for i in range(jobs)]

    def one(i):
        qi = os.path.join(work, 'kh-q%d.jsonl' % i)
        ai = os.path.join(work, 'kh-a%d.jsonl' % i)
        with open(qi, 'w', encoding='utf-8', newline='\n') as f:
            for q in chunks[i]:
                f.write(json.dumps(q) + '\n')
        run([exe, 'tsume-batch hash=256 in=%s out=%s' % (qi, ai), ',', 'quit'])
        return [json.loads(x) for x in open(ai, encoding='utf-8') if x.startswith('{')]

    with ThreadPoolExecutor(jobs) as ex:
        parts = list(ex.map(one, range(jobs)))
    by = {}
    for p in parts:
        for a in p:
            by[a['id']] = a
    with open(os.path.join(work, 'kh-answers.jsonl'), 'w', encoding='utf-8', newline='\n') as f:
        for i in range(len(rows)):
            f.write(json.dumps(by.get(i)) + '\n')
    return [by.get(i) for i in range(len(rows))]


def rust_solve(exe, work, rows, jobs):
    """Fresh Rust records: {sfen: (solution or None, catalog record or None)} by the row's sfen."""
    out = {}
    imported = []
    for i, r in enumerate(rows):
        sid = hashlib.sha256(r['sfen'].encode()).hexdigest()
        imported.append({"schemaVersion": 1, "stage": "imported", "sourceId": sid, "sourceSfen": r['sfen'],
                         "originalCandidateId": sid, "targetMatePly": r['matePly'],
                         "provenance": dict(PROVENANCE, rootSourceId="graph-parity:" + sid[:16])})
    src = ''.join(json.dumps(x) + '\n' for x in imported).encode()
    validated = run([exe, 'validate', '--threads', str(jobs)], src)
    groups = {}
    for line in validated.decode().splitlines():
        if line.strip():
            rec = json.loads(line)
            groups.setdefault(rec.get('targetMatePly'), []).append(line + '\n')
    env = dict(os.environ)
    env['TSUME_RULE_B_DEEP_CAP_FOR_TESTS'] = '1'
    sfen_of = {hashlib.sha256(r['sfen'].encode()).hexdigest(): r['sfen'] for r in rows}
    for ply, lines in sorted(groups.items()):
        rec_path = os.path.join(work, 'rust-p%s.rec.jsonl' % ply)
        o = run([exe, 'solve', '--max-ply', str(ply), '--node-budget', '20000000', '--threads', str(jobs),
                 '--prober-threads', '1', '--emit-record', rec_path, '--record-produced-by', 'graph-parity',
                 '--record-route', 'import'], ''.join(lines).encode(), env)
        open(os.path.join(work, 'rust-p%s.out.jsonl' % ply), 'wb').write(o)
        recs = {}
        for line in open(rec_path, encoding='utf-8'):
            rec = json.loads(line)
            recs[rec['canonicalHash']] = rec
        for line in o.decode().splitlines():
            if not line.strip():
                continue
            pr = json.loads(line)
            sfen = sfen_of.get(pr.get('sourceId'))
            if sfen is not None:
                out[sfen] = (pr.get('solution'), recs.get(pr.get('canonicalHash')))
    return out


def signatures(graph):
    """Node id -> signature (ids-free), memoised; the graph is a DAG."""
    nodes = graph['nodes']
    memo = {}

    def sig(nid):
        if nid in memo:
            return memo[nid]
        memo[nid] = None  # a cycle would read None
        n = nodes.get(nid)
        if n is None:
            memo[nid] = 'missing'
            return 'missing'
        parts = [n['side'], n['sfen'], str(n.get('distance')), n['outcome']]
        for m in n['moves']:
            parts.append('|'.join([m['usi'], m['outcome'], str(m.get('distance')), str(m.get('refutation')),
                                   sig(m['next']) if m.get('next') else '-', str(m.get('useless', False))]))
        h = hashlib.sha1('\n'.join(parts).encode()).hexdigest()
        memo[nid] = h
        return h

    for nid in nodes:
        sig(nid)
    return memo


def first_difference(kg, rg):
    """A description of the first node where the graphs differ (paired walk from the roots by USI)."""
    kn, rn = kg['nodes'], rg['nodes']
    ks, rs = signatures(kg), signatures(rg)
    stack = [(kg['root'], rg['root'], [])]
    seen = set()
    while stack:
        a, b, path = stack.pop()
        if (a, b) in seen:
            continue
        seen.add((a, b))
        if ks.get(a) == rs.get(b):
            continue
        x, y = kn.get(a), rn.get(b)
        if x is None or y is None:
            return {'path': path, 'kind': 'missingNode'}
        for f in ('side', 'sfen', 'distance', 'outcome'):
            if x.get(f) != y.get(f):
                return {'path': path, 'kind': 'node.' + f, 'kh': x.get(f), 'rust': y.get(f)}
        xm = {m['usi']: m for m in x['moves']}
        ym = {m['usi']: m for m in y['moves']}
        if set(xm) != set(ym):
            return {'path': path, 'kind': 'moveSet', 'side': x['side'], 'khOnly': sorted(set(xm) - set(ym)),
                    'rustOnly': sorted(set(ym) - set(xm))}
        if [m['usi'] for m in x['moves']] != [m['usi'] for m in y['moves']]:
            return {'path': path, 'kind': 'moveOrder', 'side': x['side']}
        for u in xm:
            p, q = xm[u], ym[u]
            for f in ('outcome', 'distance', 'refutation', 'useless'):
                if p.get(f) != q.get(f):
                    return {'path': path + [u], 'kind': 'move.' + f, 'side': x['side'], 'kh': p.get(f),
                            'rust': q.get(f)}
            if bool(p.get('next')) != bool(q.get('next')):
                return {'path': path + [u], 'kind': 'move.next', 'side': x['side']}
        for u in xm:
            if xm[u].get('next'):
                stack.append((xm[u]['next'], ym[u]['next'], path + [u]))
    return {'kind': 'idsOrOrderOnly'}


def defence_walk(kg, rg):
    """Paired walk: every defence node of KH's stored graph has Rust's replies (by USI set)."""
    kn, rn = kg['nodes'], rg['nodes']
    stack = [(kg['root'], rg['root'])]
    seen = set()
    nodes = 0
    while stack:
        a, b = stack.pop()
        if (a, b) in seen:
            continue
        seen.add((a, b))
        x, y = kn.get(a), rn.get(b)
        if x is None or y is None:
            return False, nodes
        xm = {m['usi']: m for m in x['moves']}
        ym = {m['usi']: m for m in y['moves']}
        if x['side'] == 'defense':
            nodes += 1
            if set(xm) != set(ym):
                return False, nodes
        for u, m in xm.items():
            if m.get('next') and u in ym and ym[u].get('next'):
                stack.append((m['next'], ym[u]['next']))
    return True, nodes


def main_line_paths(exe, sols):
    data = ''.join(json.dumps({"canonicalHash": str(i), "solution": s}) + '\n' for i, s in enumerate(sols))
    o = run([exe, 'main-line-paths', '--threads', '2'], data.encode())
    return [json.loads(x) for x in o.decode().splitlines() if x.strip()]


HEADER = ('matePly', 'uniqueFirstMove', 'firstMove', 'yozumeAllowed', 'attackerBranchNodes', 'maxAttackerBranching',
          'defenseCoverageVerified')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('kh')
    ap.add_argument('rust')
    ap.add_argument('rows')
    ap.add_argument('work')
    ap.add_argument('--nodes', type=int, default=20000000)
    ap.add_argument('--jobs', type=int, default=3)
    ap.add_argument('--max-ply', type=int, default=11)
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--catalog-tools', default='E:/GitHub/tsume-wt-khingest/tools/catalog')
    ap.add_argument('--rust-records', nargs='*', default=[])
    ap.add_argument('--reuse', action='store_true', help='read <work>/kh-answers.jsonl instead of asking KH again')
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    sys.path.insert(0, args.catalog_tools)
    import mainpaths
    import record as catalog_record

    rows = []
    seen = set()
    for line in open(args.rows, encoding='utf-8'):
        if not line.strip():
            continue
        r = json.loads(line)
        if r.get('moves') or r['sfen'] in seen:
            continue
        if r.get('matePly') is not None and r['matePly'] > args.max_ply:
            continue
        seen.add(r['sfen'])
        rows.append(r)
    if args.limit:
        rows = rows[:args.limit]

    given = {}
    for path in args.rust_records:
        for line in open(path, encoding='utf-8'):
            if line.strip():
                rec = json.loads(line)
                if isinstance(rec.get('solution'), dict) and rec.get('sfen'):
                    given[rec['sfen']] = (rec['solution'], rec)

    kh_path = os.path.join(args.work, 'kh-answers.jsonl')
    if args.reuse and os.path.exists(kh_path):
        kh = [json.loads(x) for x in open(kh_path, encoding='utf-8')]
    else:
        kh = ask_kh(args.kh, args.work, rows, args.nodes, args.jobs)
    need = [r for r, a in zip(rows, kh) if r['sfen'] not in given and a and a.get('verdict') == 'mate'
            and a.get('mateLen') is not None and a['mateLen'] <= args.max_ply]
    for r, a in zip(rows, kh):
        if r.get('matePly') is None and a and a.get('mateLen') is not None:
            r['matePly'] = a['mateLen']
    fresh = rust_solve(args.rust, args.work, need, args.jobs) if need else {}

    counts = {}

    def bump(k, n=1):
        counts[k] = counts.get(k, 0) + n

    mism = open(os.path.join(args.work, 'mismatches.jsonl'), 'w', encoding='utf-8', newline='\n')
    pairs = []
    for r, a in zip(rows, kh):
        bump('rows')
        if not a or a.get('verdict') != 'mate':
            bump('kh:notMate')
            continue
        ks = a.get('solution')
        if ks is None:
            bump('kh:noGraph:' + str(a.get('graphError')))
        src = 'given' if r['sfen'] in given else 'fresh'
        rs, rec = given.get(r['sfen']) or fresh.get(r['sfen']) or (None, None)
        if rs is None:
            bump('rust:noGraph')
            continue
        if ks is None:
            mism.write(json.dumps({'sfen': r['sfen'], 'kind': 'khNoGraph', 'why': a.get('graphError')}) + '\n')
            continue
        bump('both:' + src)
        pairs.append((r, a, ks, rs, rec))

    mlp = main_line_paths(args.rust, [p[2] for p in pairs] + [p[3] for p in pairs]) if pairs else []
    n = len(pairs)
    for i, (r, a, ks, rs, rec) in enumerate(pairs):
        bad = {}
        kg, rg = ks['graph'], rs['graph']
        if kg == rg:
            bump('exact:eq')
        else:
            bump('exact:ne')
        ksig, rsig = signatures(kg), signatures(rg)
        if ksig[kg['root']] == rsig[rg['root']]:
            bump('structure:eq')
        else:
            bump('structure:ne')
            d = first_difference(kg, rg)
            bad['structure'] = d
            bump('structure:ne:' + d['kind'])
        ok, dn = defence_walk(kg, rg)
        bump('defence:' + ('eq' if ok else 'ne'))
        bump('defence:nodes', dn)
        bump('defenseCoverageVerified:' + str(ks.get('defenseCoverageVerified')))
        try:
            kp, rp = mainpaths.paths(kg), mainpaths.paths(rg)
            if kp == rp:
                bump('pi:eq')
            else:
                bump('pi:ne')
                bad['pi'] = {'kh': None if kp is None else len(kp), 'rust': None if rp is None else len(rp)}
            bump('pi:multi' if kp and len(kp) >= 2 else 'pi:single')
            if kp is not None:
                bump('pi:khLineIn' if tuple(a['pv']) in set(kp) else 'pi:khLineOut')
                rl = (rec or {}).get('mainLine', {}).get('moves') if rec else None
                if rl:
                    bump('pi:rustLineInKh' if tuple(rl) in set(kp) else 'pi:rustLineOutKh')
                    bump('mainLine:eq' if list(rl) == list(a['pv']) else 'mainLine:ne')
        except mainpaths.GraphError as e:
            bump('pi:error')
            bad['pi'] = str(e)
        km, rm = mlp[i], mlp[n + i]
        for f in ('nMainPaths', 'hasFinalAlt', 'error'):
            if km.get(f) != rm.get(f):
                bad.setdefault('mlp', {})[f] = [km.get(f), rm.get(f)]
        bump('mlp:' + ('ne' if 'mlp' in bad else 'eq'))
        bump('hasFinalAlt:%s' % km.get('hasFinalAlt'))
        kf, rf = ks.get('features', {}), rs.get('features', {})
        if kf.get('numberOfUselessInterpositions') == rf.get('numberOfUselessInterpositions'):
            bump('futile:eq')
            bump('futile:flag%d' % (1 if (kf.get('numberOfUselessInterpositions') or 0) >= 1 else 0))
        else:
            bump('futile:ne')
            bad['futile'] = [kf.get('numberOfUselessInterpositions'), rf.get('numberOfUselessInterpositions')]
        fd = {k: [kf.get(k), rf.get(k)] for k in set(kf) | set(rf) if k != 'totalSearchNodes' and kf.get(k) != rf.get(k)}
        for k in HEADER:
            if ks.get(k) != rs.get(k):
                fd['solution.' + k] = [ks.get(k), rs.get(k)]
        for k in ('nodesNonFutile', 'cacheHits', 'maxPly'):
            if ks['stats'].get(k) != rs['stats'].get(k):
                fd['stats.' + k] = [ks['stats'].get(k), rs['stats'].get(k)]
        for k in ('capturedPromoAltNodes', 'distantDrops'):
            if rs.get(k):
                bump('rust:' + k)  # judgement facts the driver writes (not KH)
        if fd:
            bump('features:ne')
            for k in fd:
                bump('features:ne:' + k)
            bad['features'] = fd
        else:
            bump('features:eq')
        if rec is not None and rec.get('judgement', {}).get('status') == 'sound':
            # the record's own problems (e.g. a solve without reduction: reduce:sound-but-unknown) are not the
            # graph's: only problems that KH's solution adds count. class_of is read with the reduce status a
            # reduced row has (minimal), so it says whether the solution makes the row positive
            r2 = json.loads(json.dumps(rec))
            r2['solution'] = ks
            r2['solutionAbsent'] = None
            probs = sorted(set(catalog_record.validate(r2)) - set(catalog_record.validate(rec)))
            r3 = json.loads(json.dumps(r2))
            r3['reduce'] = dict(r3.get('reduce') or {}, status='minimal')
            cls = catalog_record.class_of(r3)
            inpi = mainpaths.line_in_pi(kg, r2['mainLine']['moves'])
            if not probs and cls == 'positive' and inpi == mainpaths.IN:
                bump('catalog:positive')
            else:
                bump('catalog:fail')
                bad['catalog'] = {'problems': probs, 'class': cls, 'inPi': inpi}
        elif rec is not None:
            bump('catalog:skip:' + str(rec.get('judgement', {}).get('status')))
        if bad:
            mism.write(json.dumps({'sfen': r['sfen'], 'matePly': a.get('mateLen'), 'bad': bad}) + '\n')
    mism.close()
    report = {'counts': dict(sorted(counts.items())), 'kh': args.kh, 'rust': args.rust, 'rows': args.rows,
              'nodes': args.nodes}
    json.dump(report, open(os.path.join(args.work, 'report.json'), 'w'), indent=1)
    for k, v in sorted(counts.items()):
        print('%-40s %d' % (k, v))


if __name__ == '__main__':
    main()
