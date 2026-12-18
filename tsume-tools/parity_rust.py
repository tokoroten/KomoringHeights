"""Parity of the tsume-batch MultiPV / ufz options against TSUME's Rust solver (tools/tsume-solver).

Usage:
  python tsume-tools/parity_rust.py <kh exe> ruleb <rust record dir> <work dir> [--nodes N] [--jobs J]
  python tsume-tools/parity_rust.py <kh exe> ufz <rust record dir> <work dir> [--nodes N] [--jobs J] [--reuse]
  python tsume-tools/parity_rust.py <kh exe> mainline <rust record dir> <work dir> [--nodes N] [--jobs J]

<rust record dir> holds TSUME's --emit-record files p<ply>.s1.rec.jsonl / p<ply>.s2.rec.jsonl (the stage-2 record of a
diagram replaces its stage-1 record), e.g. tsume/reports/work/bench200-1129/out-r6-main.

ruleb: every wrong check of judgement.rejudge.ruleBWrongChecks (the attack node at that ply of the record's main line)
       is compared with KomoringHeights' MultiPV listing of that node under the real rule (ufz=forbid, rulef=0,
       multipv=999, post=None, --nodes a check). Rust's verdict: mate (deep "mate" or unbounded "mate"), nomate
       (unbounded "neverMate" or deep "noMate" with deepKind "checksExhausted"), else open. KomoringHeights' mates
       that are neither the main-line move nor in Rust's list are reported as extra.
ufz:   at every attack node of the record's main line (ply p, mate in M): KomoringHeights' listing under ufz=allow
       and under ufz=forbid (rulef=2, post=MinLength, multipv=999). 打開 (dakai): a pawn drop that mates at once under
       ufz=allow and is not a check under the real rule; its length is p. 回避 (kaihi, p < M): a check that mates
       within M - p + 1 plies under ufz=allow (shortest length L, lenMinimal) and not within M - p + 1 under the real
       rule; its length is p - 1 + L. Compared with the record's judgement.rejudge.uchifuzume points on the main line
       (kinds dakai / kaihi; Rust gives the first drop in USI order for dakai).
mainline: KomoringHeights' shortest mate at the root (rulef=2, post=MinLength, pv=canonical: attacker and defender
       ties broken by USI order) against the record's matePly and main line.
--reuse (ufz): read <work>/ufz-answers.jsonl instead of asking the engine again.
Writes <work>/<mode>-questions.jsonl, -answers.jsonl, -report.json and prints a summary with the SFENs that differ.
Runs the engine at BELOW_NORMAL priority without a console window, J processes (default 4), 256 MB each.
"""
import glob
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

FLAGS = 0x08000000 | 0x00004000 if os.name == 'nt' else 0


def load_records(d):
    by = {}
    for stage in ('s1', 's2'):
        for f in sorted(glob.glob(os.path.join(d, f'p*.{stage}.rec.jsonl'))):
            for line in open(f, encoding='utf-8'):
                if line.strip():
                    r = json.loads(line)
                    by[r['canonicalHash']] = r
    return list(by.values())


def run_kh(exe, work, tag, questions, args, jobs):
    # post and pv are question fields (their batch arguments were removed 2026-12-02 and 2026-12-18)
    words = args.split()
    fields = {w.partition('=')[0]: w.partition('=')[2] for w in words if w.partition('=')[0] in ('post', 'pv')}
    args = ' '.join(w for w in words if w.partition('=')[0] not in ('post', 'pv'))
    if fields:
        questions = [{**fields, **q} for q in questions]
    qpath = os.path.join(work, f'{tag}-questions.jsonl')
    apath = os.path.join(work, f'{tag}-answers.jsonl')
    with open(qpath, 'w', encoding='utf-8', newline='\n') as f:
        for q in questions:
            f.write(json.dumps(q) + '\n')
    chunks = [questions[i::jobs] for i in range(jobs)]

    def one(i):
        qi = os.path.join(work, f'{tag}-q{i}.jsonl')
        ai = os.path.join(work, f'{tag}-a{i}.jsonl')
        with open(qi, 'w', encoding='utf-8', newline='\n') as f:
            for q in chunks[i]:
                f.write(json.dumps(q) + '\n')
        subprocess.run([exe, f'tsume-batch hash=256 {args} in={qi} out={ai}', ',', 'quit'], capture_output=True,
                       creationflags=FLAGS, check=True)
        return [json.loads(l) for l in open(ai, encoding='utf-8') if l.startswith('{')]

    with ThreadPoolExecutor(jobs) as ex:
        parts = list(ex.map(one, range(jobs)))
    answers = {}
    for p in parts:
        for a in p:
            answers[a['id']] = a
    with open(apath, 'w', encoding='utf-8', newline='\n') as f:
        for q in questions:
            f.write(json.dumps(answers.get(q['id'])) + '\n')
    for i in range(jobs):
        for k in ('q', 'a'):
            os.remove(os.path.join(work, f'{tag}-{k}{i}.jsonl'))
    return answers


def listing(a):
    """move -> (state, entry)"""
    out = {}
    for e in a.get('mates', []):
        out[e['move']] = ('mate', e)
    for e in a.get('refuted', []):
        out[e['move']] = ('nomate', e)
    for e in a.get('unknown', []):
        out[e['move']] = ('unknown', e)
    for m in a.get('unsearched', []):
        out[m] = ('unsearched', None)
    for e in a.get('errors', []):
        out[e['move']] = ('error', e)
    return out


def rust_verdict(ch):
    unb = (ch.get('unbounded') or {}).get('verdict')
    if ch.get('deep') == 'mate' or unb == 'mate':
        return 'mate'
    if unb == 'neverMate' or (ch.get('deep') == 'noMate' and ch.get('deepKind') == 'checksExhausted'):
        return 'nomate'
    return 'open'


def mode_ruleb(exe, recs, work, nodes, jobs):
    qs, meta = [], {}
    for r in recs:
        rb = (r.get('judgement', {}).get('rejudge') or {}).get('ruleBWrongChecks')
        if not rb:
            continue
        line = r['mainLine']['moves']
        for ply in sorted({c['ply'] for c in rb['checks']}):
            qid = f'{r["canonicalHash"][:16]}:{ply}'
            qs.append({'id': qid, 'sfen': r['sfen'], 'moves': line[:ply - 1], 'nodes': nodes, 'multipv': 999})
            meta[qid] = (r, ply, [c for c in rb['checks'] if c['ply'] == ply], line[ply - 1] if ply <= len(line) else None)
    ans = run_kh(exe, work, 'ruleb', qs, f'nodes={nodes} rulef={RULEF[0] if RULEF[0] is not None else 0} post=None', jobs)
    matrix, diffs, extra, missing = {}, [], [], []
    for qid, (r, ply, checks, main_move) in meta.items():
        a = ans.get(qid)
        if a is None or a.get('verdict') == 'error':
            missing.append((qid, a and a.get('error')))
            continue
        lst = listing(a)
        listed = {c['usi'] for c in checks}
        for c in checks:
            rv = rust_verdict(c)
            kv = lst.get(c['usi'], ('absent', None))[0]
            matrix[(rv, kv)] = matrix.get((rv, kv), 0) + 1
            if (rv, kv) in (('mate', 'nomate'), ('nomate', 'mate'), ('mate', 'absent'), ('nomate', 'absent')):
                e = lst.get(c['usi'], (None, None))[1]
                diffs.append({'sfen': a['rootSfen'], 'check': c['usi'], 'rust': rv, 'rustMatePly': c.get('matePly'),
                              'kh': kv, 'khMateLen': e and e.get('mateLen'), 'khPv': e and e.get('pv'),
                              'record': r['canonicalHash'], 'ply': ply})
        for m, (st, e) in lst.items():
            if st == 'mate' and m not in listed and m != main_move:
                extra.append({'sfen': a['rootSfen'], 'check': m, 'mateLen': e.get('mateLen'), 'record': r['canonicalHash'],
                              'ply': ply, 'rustStatus': r['judgement'].get('status')})
    rep = {'questions': len(qs), 'checks': sum(matrix.values()),
           'matrix': {f'{k[0]}->{k[1]}': v for k, v in sorted(matrix.items())}, 'mismatches': diffs,
           'extraMates': extra, 'missing': missing}
    json.dump(rep, open(os.path.join(work, 'ruleb-report.json'), 'w', encoding='utf-8'), indent=1)
    print(f'ruleb: {len(qs)} attack nodes, {rep["checks"]} wrong checks of Rust')
    for k, v in rep['matrix'].items():
        print(f'  rust {k}: {v}')
    print(f'  mismatches {len(diffs)}, extra KH mates (not in Rust\'s list, not the main-line move) {len(extra)}, '
          f'missing answers {len(missing)}')
    for d in diffs[:40]:
        print('  DIFF', json.dumps(d))
    for d in extra[:20]:
        print('  EXTRA', json.dumps(d))


def mode_ufz(exe, recs, work, nodes, jobs):
    qs, meta = [], {}
    for r in recs:
        ml = (r.get('mainLine') or {}).get('moves') or []
        mate = r.get('matePly') or len(ml)
        if not ml:
            continue
        for p in range(1, len(ml) + 1, 2):
            for rule in ('allow', 'forbid'):
                qid = f'{r["canonicalHash"][:16]}:{p}:{rule}'
                qs.append({'id': qid, 'sfen': r['sfen'], 'moves': ml[:p - 1], 'nodes': nodes, 'multipv': 999,
                           'ufz': rule})
            meta[(r['canonicalHash'], p)] = (r, mate)
    reuse = os.path.exists(os.path.join(work, 'ufz-answers.jsonl')) and REUSE[0]
    if reuse:
        ans = {}
        for line in open(os.path.join(work, 'ufz-answers.jsonl'), encoding='utf-8'):
            a = json.loads(line)
            if a:
                ans[a['id']] = a
    else:
        ans = run_kh(exe, work, 'ufz', qs, f'nodes={nodes} rulef={RULEF[0] if RULEF[0] is not None else 2} post=MinLength', jobs)
    by_rec = {}
    for (h, p), (r, mate) in meta.items():
        by_rec.setdefault(h, (r, mate, []))[2].append(p)
    stats = {'rows': 0, 'dakaiSame': 0, 'flagSame': 0, 'kaihiSameMoves': 0, 'kaihiSameLengths': 0}
    diffs, unresolved, cause = [], [], {}
    for h, (r, mate, plies) in by_rec.items():
        stats['rows'] += 1
        ml = r['mainLine']['moves']
        kh_dakai, kh_kaihi, kh_long = {}, {}, {}
        for p in sorted(plies):
            al = ans.get(f'{h[:16]}:{p}:allow')
            fb = ans.get(f'{h[:16]}:{p}:forbid')
            if not al or not fb or al.get('verdict') == 'error' or fb.get('verdict') == 'error':
                unresolved.append((h, p, 'error'))
                continue
            la, lf = listing(al), listing(fb)
            drops = sorted(m for m, (st, e) in la.items()
                           if st == 'mate' and m.startswith('P*') and e.get('mateLen') == 1 and m not in lf)
            if drops:
                kh_dakai[p] = drops
            left = mate - p + 1  # plies the check may take, the check included
            if mate - p <= 0:
                continue
            for m, (st, e) in la.items():
                if st != 'mate' or (m.startswith('P*') and m not in lf):
                    continue
                if not e.get('lenMinimal') or 'mateLen' not in e:
                    unresolved.append((h, p, m, 'relaxed length not minimal'))
                    continue
                st_f, e_f = lf.get(m, ('absent', None))
                if e['mateLen'] > left:
                    continue
                if st_f == 'mate':
                    if not e_f.get('lenMinimal'):
                        unresolved.append((h, p, m, 'real length not minimal'))
                        continue
                    if e_f['mateLen'] <= left:
                        continue
                    # a real mate, but longer than the plies left (under KomoringHeights' rule F2 only)
                    kh_long[(p, m)] = e_f['mateLen']
                elif st_f != 'nomate':
                    unresolved.append((h, p, m, 'real ' + st_f))
                    continue
                kh_kaihi[(p, m)] = p - 1 + e['mateLen']
        uz = r['judgement'].get('rejudge', {}).get('uchifuzume') or r['judgement'].get('uchifuzume') or {}
        rs_dakai = {pt['ply']: sorted(pt['drops']) for pt in (uz.get('mainLine') or {}).get('ufz', [])}
        main_plies = set(plies)
        rs_kaihi = {}
        # a point marked on the main line wins over a point of the same ply and move reached by another path
        for pt in sorted(uz.get('points', []), key=lambda x: bool(x.get('mainLine'))):
            if pt['kind'] == 'kaihi' and pt['ply'] in main_plies:
                rs_kaihi[(pt['ply'], pt['usi'])] = pt
        same_dakai = rs_dakai == kh_dakai
        stats['dakaiSame'] += same_dakai
        rs_flag = bool(rs_dakai) or any(pt.get('mainLine') for pt in rs_kaihi.values())
        kh_flag = bool(kh_dakai) or bool(kh_kaihi)
        stats['flagSame'] += rs_flag == kh_flag
        # Rust points without the main-line mark were reached by another path; matched when KomoringHeights lists
        # them at the main-line node, otherwise not counted
        only_kh = sorted(k for k in kh_kaihi if k not in rs_kaihi)
        only_rs = sorted(k for k in rs_kaihi if k not in kh_kaihi and rs_kaihi[k].get('mainLine'))
        len_diff = sorted((k, rs_kaihi[k].get('length'), kh_kaihi[k]) for k in kh_kaihi
                          if k in rs_kaihi and rs_kaihi[k].get('length') != kh_kaihi[k])
        stats['kaihiSameMoves'] += not only_kh and not only_rs
        stats['kaihiSameLengths'] += not only_kh and not only_rs and not len_diff
        for k in only_kh:
            c = 'kh: real mate longer than the plies left' if k in kh_long else 'kh: real no-mate'
            if k[1] == ml[k[0] - 1]:
                c += ' (the main-line move)'
            cause[c] = cause.get(c, 0) + 1
        for k in only_rs:
            cause['rust only'] = cause.get('rust only', 0) + 1
        for k in len_diff:
            c = 'length: kh longer' if k[2] > (k[1] or 0) else 'length: kh shorter'
            cause[c] = cause.get(c, 0) + 1
        if not same_dakai or only_kh or only_rs or len_diff:
            diffs.append({'sfen': r['sfen'], 'mainLine': ml, 'matePly': mate,
                          'dakai': None if same_dakai else {'kh': kh_dakai, 'rust': rs_dakai},
                          'kaihiOnlyKh': [[p, m, kh_kaihi[(p, m)], kh_long.get((p, m))] for p, m in only_kh],
                          'kaihiOnlyRust': [[p, m, rs_kaihi[(p, m)].get('length')] for p, m in only_rs],
                          'kaihiLength': [[k[0], k[1], rl, kl] for k, rl, kl in len_diff], 'record': h})
    rep = {**stats, 'causes': cause, 'diffs': diffs, 'unresolved': unresolved}
    json.dump(rep, open(os.path.join(work, 'ufz-report.json'), 'w', encoding='utf-8'), indent=1)
    print(f'ufz: {stats["rows"]} rows. dakai (pawn-drop mates at main-line attack nodes, every drop) identical on '
          f'{stats["dakaiSame"]}; main-line uchifuzume flag agrees on {stats["flagSame"]}; kaihi moves identical on '
          f'{stats["kaihiSameMoves"]}, with lengths on {stats["kaihiSameLengths"]}; KH unresolved {len(unresolved)}')
    print('  causes:', json.dumps(cause, ensure_ascii=False))
    for d in diffs[:80]:
        print('  DIFF', json.dumps(d, ensure_ascii=False))


REUSE = [False]
# --rulef N: KomoringHeights' rule F option (default: 0 for ruleb, 2 for ufz and mainline; 1 = F1 + F2)
RULEF = [None]


def mode_mainline(exe, recs, work, nodes, jobs):
    """KomoringHeights' shortest mate (rulef=2, post=MinLength, pv=canonical) against the record's matePly and main
    line."""
    qs, meta = [], {}
    for r in recs:
        ml = (r.get('mainLine') or {}).get('moves') or []
        if not ml:
            continue
        qid = r['canonicalHash'][:16]
        qs.append({'id': qid, 'sfen': r['sfen'], 'nodes': nodes})
        meta[qid] = r
    ans = run_kh(exe, work, 'mainline', qs, f'nodes={nodes} rulef={RULEF[0] if RULEF[0] is not None else 2} post=MinLength pv=canonical', jobs)
    c = {'rows': len(qs), 'sameLength': 0, 'samePv': 0, 'notMinimal': 0, 'notCanonical': 0, 'noMate': 0}
    longer, shorter, other, pv_diffs = [], [], [], []
    pv_diff_first = {}
    for qid, r in meta.items():
        a = ans.get(qid) or {}
        ml = r['mainLine']['moves']
        if a.get('verdict') != 'mate' or 'mateLen' not in a:
            c['noMate'] += 1
            other.append({'sfen': r['sfen'], 'kh': a.get('verdict'), 'matePly': r.get('matePly')})
            continue
        if not a.get('mateLenMinimal'):
            c['notMinimal'] += 1
        if not a.get('pvCanonical'):
            c['notCanonical'] += 1
        if a['mateLen'] == r['matePly']:
            c['sameLength'] += 1
            if a['pv'] == ml:
                c['samePv'] += 1
            else:
                i = next(k for k in range(len(ml)) if a['pv'][k] != ml[k])
                side = 'attacker' if i % 2 == 0 else 'defender'
                pv_diff_first[side] = pv_diff_first.get(side, 0) + 1
                pv_diffs.append({'sfen': r['sfen'], 'matePly': r['matePly'], 'firstDiff': i, 'side': side,
                                 'canonical': a.get('pvCanonical'), 'khPv': a['pv'], 'mainLine': ml})
        else:
            (longer if a['mateLen'] > r['matePly'] else shorter).append(
                {'sfen': r['sfen'], 'matePly': r['matePly'], 'khLen': a['mateLen'], 'minimal': a.get('mateLenMinimal'),
                 'khPv': a['pv'], 'mainLine': ml, 'status': r['judgement'].get('status')})
    rep = {**c, 'pvFirstDifference': pv_diff_first, 'khLonger': longer, 'khShorter': shorter, 'other': other,
           'pvDiffs': pv_diffs}
    json.dump(rep, open(os.path.join(work, 'mainline-report.json'), 'w', encoding='utf-8'), indent=1)
    print(f'mainline: {c["rows"]} rows; KH length == matePly on {c["sameLength"]} (KH longer {len(longer)}, shorter '
          f'{len(shorter)}, no mate / unknown {c["noMate"]}); of the equal lengths, PV == record main line on '
          f'{c["samePv"]}, first difference by side {pv_diff_first}; lengths not certified {c["notMinimal"]}, '
          f'PV not canonical {c["notCanonical"]}')
    for d in shorter + longer[:30]:
        print('  LEN', json.dumps({k: d[k] for k in ('sfen', 'matePly', 'khLen', 'minimal', 'status')}))
    for d in other:
        print('  NOMATE', json.dumps(d))


def main():
    exe, mode, rdir, work = sys.argv[1:5]
    args = sys.argv[5:]
    nodes = int(args[args.index('--nodes') + 1]) if '--nodes' in args else 2000000
    jobs = int(args[args.index('--jobs') + 1]) if '--jobs' in args else 4
    os.makedirs(work, exist_ok=True)
    recs = load_records(rdir)
    REUSE[0] = '--reuse' in args
    if '--rulef' in args:
        RULEF[0] = int(args[args.index('--rulef') + 1])
    if mode == 'ruleb':
        mode_ruleb(exe, recs, work, nodes, jobs)
    elif mode == 'mainline':
        mode_mainline(exe, recs, work, nodes, jobs)
    else:
        mode_ufz(exe, recs, work, nodes, jobs)


if __name__ == '__main__':
    main()
