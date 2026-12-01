#!/usr/bin/env python3
"""Benchmark of the FutileInterposition option (None / AllDrops / Classical) against the upstream base.

Each position is solved by a fresh engine process (USI, `go mate`), single thread, fixed USI_Hash and NodesLimit,
one after another (never in parallel). Every (position, engine, mode) is run --runs times and the median is reported.

Modes:
  search : PostSearchLevel=None (mate search only). For an engine with FutileInterposition=Classical the search
           mode uses AllDrops instead: the df-pn of Classical is AllDrops' (Classical only adds a pass after it),
           so this measures Classical's search phase without its post pass.
  full   : PostSearchLevel=MinLength (mate search, then the length minimisation; with Classical also its pass).

Phases (from the engine's own output, see README.md):
  search  : nodes / time of the first proof ("# 1st result" line of the full run) and the peak RSS of the search run.
  minlen  : nodes / time from the first to the last "# Nth result" line of the full run.
  classical : nodes / time of the Classical pass ("info string classical ..." line).
  total   : wall time of the full run (go -> checkmate) and its peak RSS.

Peak RSS comes from `/usr/bin/time -l` (macOS, bytes) or `/usr/bin/time -v` (Linux, KiB). Elsewhere (Windows smoke
tests) it is taken from psutil when installed, else left blank.

Usage:
  python3 bench_futile.py --positions <file or URL> \
      --engine base=/path/kh-base --engine off=/path/kh-new,FutileInterposition=None \
      --engine f2=/path/kh-new,FutileInterposition=AllDrops --engine f1f2=/path/kh-new,FutileInterposition=Classical \
      [--hash 256] [--nodes 100000000] [--time-ms 120000] [--runs 3] [--limit N] [--out-dir results]

Positions file: '#' lines are comments; other lines are tab-separated `id <TAB> mate_ply <TAB> futile <TAB> sfen`,
or a bare SFEN per line (id = line number).
"""
import argparse
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
from pathlib import Path

RESULT_RE = re.compile(r'\btime (\d+) nodes (\d+)\b.*string # (\d+)\w* result: (.*)$')
CLASSICAL_RE = re.compile(r'info string classical (mate|unsettled) (\d+) alldrops (\d+) nodes (\d+) time (\d+)')


def load_positions(src):
    if re.match(r'https?://', src):
        with urllib.request.urlopen(src, timeout=60) as r:
            text = r.read().decode('utf-8')
    else:
        text = Path(src).read_text(encoding='utf-8')
    out = []
    for i, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) >= 4:
            out.append({'id': cols[0], 'mate_ply': int(cols[1]), 'futile': cols[2] == '1', 'sfen': cols[3]})
        else:
            out.append({'id': f'line{i}', 'mate_ply': None, 'futile': None, 'sfen': line})
    return out


def parse_engine(spec):
    label, rest = spec.split('=', 1)
    parts = rest.split(',')
    opts = {}
    for p in parts[1:]:
        k, v = p.split('=', 1)
        opts[k] = v
    return {'label': label, 'path': os.path.abspath(parts[0]), 'options': opts}


def time_wrapper():
    """(argv prefix, parser of stderr -> peak RSS in KiB) for /usr/bin/time, or (None, None)."""
    if os.name == 'nt' or not Path('/usr/bin/time').exists():
        return None, None
    if platform.system() == 'Darwin':
        def parse(err):
            m = re.search(r'(\d+)\s+maximum resident set size', err)
            return int(m.group(1)) // 1024 if m else None
        return ['/usr/bin/time', '-l'], parse

    def parse(err):
        m = re.search(r'Maximum resident set size \(kbytes\): (\d+)', err)
        return int(m.group(1)) if m else None
    return ['/usr/bin/time', '-v'], parse


def run_one(engine, mode, sfen, args):
    opts = dict(engine['options'])
    if mode == 'search':
        opts['PostSearchLevel'] = 'None'
        if opts.get('FutileInterposition') == 'Classical':
            opts['FutileInterposition'] = 'AllDrops'
    else:
        opts['PostSearchLevel'] = 'MinLength'
    prefix, parse_rss = time_wrapper()
    argv = (prefix or []) + [engine['path']]
    proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                            encoding='utf-8', errors='replace', bufsize=1)
    err_chunks = []
    t_err = threading.Thread(target=lambda: err_chunks.append(proc.stderr.read()), daemon=True)
    t_err.start()
    peak_ps = [0]
    stop_watch = threading.Event()
    if prefix is None:
        try:
            import psutil  # optional, Windows smoke tests only
            ps = psutil.Process(proc.pid)

            def watch():
                while not stop_watch.is_set():
                    try:
                        mi = ps.memory_info()
                        peak_ps[0] = max(peak_ps[0], getattr(mi, 'peak_wset', 0) or mi.rss)
                    except Exception:
                        return
                    time.sleep(0.05)
            threading.Thread(target=watch, daemon=True).start()
        except ImportError:
            pass

    def send(s):
        proc.stdin.write(s + '\n')
        proc.stdin.flush()

    deadline = time.monotonic() + args.time_ms / 1000 + 60
    lines = []

    def read_until(pred):
        while True:
            if time.monotonic() > deadline:
                return None
            line = proc.stdout.readline()
            if not line:
                return None
            line = line.rstrip('\n')
            lines.append(line)
            if pred(line):
                return line

    rec = {'result': 'error'}
    try:
        send('usi')
        read_until(lambda x: x == 'usiok')
        base = {'Threads': '1', 'USI_Hash': str(args.hash), 'NodesLimit': str(args.nodes)}
        for k, v in {**base, **opts}.items():
            send(f'setoption name {k} value {v}')
        send('isready')
        read_until(lambda x: x == 'readyok')
        send(f'position sfen {sfen}')
        t0 = time.monotonic()
        send(f'go mate {args.time_ms}')
        last = read_until(lambda x: x.startswith('checkmate'))
        wall_ms = (time.monotonic() - t0) * 1000
        send('quit')
        if last is None:
            rec = {'result': 'hang'}
        else:
            body = last[len('checkmate'):].strip()
            if body in ('nomate', 'timeout'):
                rec = {'result': body}
            else:
                rec = {'result': 'mate', 'mate_len': len(body.split()), 'pv': body}
            rec['wall_ms'] = round(wall_ms, 1)
    finally:
        try:
            proc.wait(timeout=30)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        stop_watch.set()
        t_err.join(timeout=5)
    results = [m for m in (RESULT_RE.search(x) for x in lines) if m]
    if results:
        rec['first_ms'], rec['first_nodes'] = int(results[0].group(1)), int(results[0].group(2))
        rec['last_ms'], rec['last_nodes'] = int(results[-1].group(1)), int(results[-1].group(2))
    for x in lines:
        m = CLASSICAL_RE.search(x)
        if m:
            rec['classical'] = {'state': m.group(1), 'len': int(m.group(2)), 'alldrops_len': int(m.group(3)),
                                'nodes': int(m.group(4)), 'ms': int(m.group(5))}
    err = ''.join(err_chunks)
    rec['rss_kb'] = parse_rss(err) if parse_rss else (peak_ps[0] // 1024 if peak_ps[0] else None)
    return rec


def median(xs):
    xs = [x for x in xs if x is not None]
    return statistics.median(xs) if xs else None


def summarise(runs):
    """Median over the runs of one (position, engine, mode)."""
    out = {'result': runs[0].get('result'), 'mate_len': runs[0].get('mate_len'), 'pv': runs[0].get('pv'),
           'consistent': len({(r.get('result'), r.get('mate_len'), r.get('pv')) for r in runs}) == 1}
    for k in ('wall_ms', 'rss_kb', 'first_ms', 'first_nodes', 'last_ms', 'last_nodes'):
        out[k] = median([r.get(k) for r in runs])
    cl = [r['classical'] for r in runs if 'classical' in r]
    if cl:
        out['classical'] = {'state': cl[0]['state'], 'len': cl[0]['len'],
                            'nodes': median([c['nodes'] for c in cl]), 'ms': median([c['ms'] for c in cl])}
    return out


def fmt(x, div=1, nd=0):
    if x is None:
        return '-'
    v = x / div
    return f'{v:,.{nd}f}'


def write_report(path, positions, engines, table, args, meta):
    strata = sorted({p['mate_ply'] for p in positions if p['mate_ply'] is not None})
    groups = [(f'{s}' if s < 17 else '17+', [p for p in positions if (p['mate_ply'] == s if s < 17 else (p['mate_ply'] or 0) >= 17)])
              for s in strata if s < 17] + ([('17+', [p for p in positions if (p['mate_ply'] or 0) >= 17])]
                                            if any((p['mate_ply'] or 0) >= 17 for p in positions) else [])
    groups.append(('all', positions))
    L = []
    L.append('# FutileInterposition ベンチマークの結果\n')
    L.append(f'- 日時: {meta["date"]}、マシン: {meta["machine"]}、Python {meta["python"]}')
    L.append(f'- 局面: `{args.positions}`（{len(positions)} 局面）')
    L.append(f'- 条件: Threads=1、USI_Hash={args.hash}、NodesLimit={args.nodes:,}、`go mate {args.time_ms}`、'
             f'各 {args.runs} 回の中央値、1 局面ずつ順に実行')
    L.append('- エンジン: ' + '、'.join(f'`{e["label"]}` = `{Path(e["path"]).name}` '
                                     + (' '.join(f'{k}={v}' for k, v in e['options'].items()) or '（オプションなし）')
                                     for e in engines))
    L.append('')
    L.append('各列の意味は README.md の「出力」を見てください。nodes と時間は局面ごとの中央値の合計、RSS は局面ごとの'
             '中央値の中央値と最大です。`len=ply` はデータセットの `mate_ply`（F1 + F2 の手数）と同じ手数を返した局面の数です。\n')
    for gname, ps in groups:
        L.append(f'## mate_ply = {gname}（{len(ps)} 局面）\n')
        L.append('| engine | solved | len=ply | search nodes | search s | minlen nodes | minlen s | classical nodes '
                 '| classical s | total s | RSS search MB (med / max) | RSS full MB (med / max) |')
        L.append('|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|')
        for e in engines:
            rows = [(table.get((p['id'], e['label'], 'search')), table.get((p['id'], e['label'], 'full')), p) for p in ps]
            solved = sum(1 for s, f, p in rows if f and f['result'] == 'mate')
            same = sum(1 for s, f, p in rows if f and f.get('mate_len') == p['mate_ply'])
            sn = sum(f['first_nodes'] or 0 for s, f, p in rows if f and f.get('first_nodes') is not None)
            st = sum(f['first_ms'] or 0 for s, f, p in rows if f and f.get('first_ms') is not None)
            mn = sum((f['last_nodes'] or 0) - (f['first_nodes'] or 0) for s, f, p in rows
                     if f and f.get('last_nodes') is not None)
            mt = sum((f['last_ms'] or 0) - (f['first_ms'] or 0) for s, f, p in rows if f and f.get('last_ms') is not None)
            cn = sum(f['classical']['nodes'] for s, f, p in rows if f and 'classical' in f)
            ct = sum(f['classical']['ms'] for s, f, p in rows if f and 'classical' in f)
            has_cl = any(f and 'classical' in f for s, f, p in rows)
            tt = sum(f['wall_ms'] or 0 for s, f, p in rows if f and f.get('wall_ms') is not None)
            rs = [s['rss_kb'] for s, f, p in rows if s and s.get('rss_kb')]
            rf = [f['rss_kb'] for s, f, p in rows if f and f.get('rss_kb')]
            L.append(f'| `{e["label"]}` | {solved} | {same} | {fmt(sn)} | {fmt(st, 1000, 2)} | {fmt(mn)} | '
                     f'{fmt(mt, 1000, 2)} | {fmt(cn) if has_cl else "-"} | {fmt(ct, 1000, 2) if has_cl else "-"} | '
                     f'{fmt(tt, 1000, 2)} | {fmt(median(rs), 1024)} / {fmt(max(rs) if rs else None, 1024)} | '
                     f'{fmt(median(rf), 1024)} / {fmt(max(rf) if rf else None, 1024)} |')
        L.append('')
    incons = [k for k, v in table.items() if not v['consistent']]
    L.append(f'回ごとに答え（結果・手数・手順）が違った組: {len(incons)}')
    for k in incons[:20]:
        L.append(f'- `{k[0]}` `{k[1]}` {k[2]}')
    Path(path).write_text('\n'.join(L) + '\n', encoding='utf-8')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--positions', required=True, help='positions file or http(s) URL')
    ap.add_argument('--engine', action='append', required=True, help='label=PATH[,Option=Value...]')
    ap.add_argument('--hash', type=int, default=256)
    ap.add_argument('--nodes', type=int, default=100_000_000)
    ap.add_argument('--time-ms', type=int, default=120_000)
    ap.add_argument('--runs', type=int, default=3)
    ap.add_argument('--modes', default='search,full')
    ap.add_argument('--limit', type=int, default=0, help='use the first N positions only (0 = all)')
    ap.add_argument('--out-dir', default='bench-futile-results')
    args = ap.parse_args()

    positions = load_positions(args.positions)
    if args.limit:
        positions = positions[:args.limit]
    engines = [parse_engine(s) for s in args.engine]
    modes = args.modes.split(',')
    out = Path(args.out_dir)
    out.mkdir(parents=True, exist_ok=True)
    raw_path = out / 'runs.jsonl'
    done = {}
    if raw_path.exists():  # resume
        for line in raw_path.read_text(encoding='utf-8').splitlines():
            r = json.loads(line)
            done.setdefault((r['id'], r['engine'], r['mode']), []).append(r)
    meta = {'date': time.strftime('%Y-%m-%d %H:%M %Z'), 'machine': f'{platform.platform()} {platform.machine()}',
            'python': platform.python_version()}
    total = len(positions) * len(engines) * len(modes) * args.runs
    k = 0
    with raw_path.open('a', encoding='utf-8') as w:
        for run in range(args.runs):
            for p in positions:
                for e in engines:
                    for mode in modes:
                        k += 1
                        key = (p['id'], e['label'], mode)
                        if len(done.get(key, [])) > run:
                            continue
                        rec = run_one(e, mode, p['sfen'], args)
                        rec.update({'id': p['id'], 'engine': e['label'], 'mode': mode, 'run': run})
                        w.write(json.dumps(rec, ensure_ascii=False) + '\n')
                        w.flush()
                        done.setdefault(key, []).append(rec)
                        print(f'[{k}/{total}] {p["id"][:12]} {e["label"]} {mode} run{run}: {rec.get("result")} '
                              f'{rec.get("mate_len", "")} {rec.get("wall_ms", "")} ms', flush=True)
    table = {key: summarise(runs) for key, runs in done.items()
             if any(p['id'] == key[0] for p in positions)}
    with (out / 'summary.jsonl').open('w', encoding='utf-8') as w:
        for (pid, label, mode), v in sorted(table.items()):
            w.write(json.dumps({'id': pid, 'engine': label, 'mode': mode, **v}, ensure_ascii=False) + '\n')
    write_report(out / 'report.md', positions, engines, table, args, meta)
    print(f'wrote {out / "report.md"}')


if __name__ == '__main__':
    main()
