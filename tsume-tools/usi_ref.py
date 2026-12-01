"""Run questions through a KH binary over USI, one fresh process per question (like kh-verify-1130/khlib.py).
Usage: python usi_ref.py <exe or 'docker:<linux binary path in /src>'> <questions.jsonl> <out.jsonl> [nodes]
Each input line needs id, sfen and optional moves (as tsume-batch questions). BELOW_NORMAL, no console window."""
import json, subprocess, sys, os
FL = 0x08000000 | 0x00004000
exe, qpath, out = sys.argv[1], sys.argv[2], sys.argv[3]
nodes = int(sys.argv[4]) if len(sys.argv) > 4 else 20000000
# optional 5th argument: extra options 'Name=Value;Name=Value'
extra = [kv.split('=', 1) for kv in sys.argv[5].split(';')] if len(sys.argv) > 5 and sys.argv[5] else []

def script(sfen, moves):
    return '\n'.join(['usi', 'setoption name Threads value 1', 'setoption name USI_Hash value 1024',
                      f'setoption name NodesLimit value {nodes}', 'setoption name PostSearchLevel value None',
                      'setoption name GenerateAllLegalMoves value true', 'setoption name MultiPV value 1',
                      'setoption name PvInterval value 0'] + [f'setoption name {k} value {v}' for k, v in extra] + ['isready', 'usinewgame', 'position sfen ' + sfen + (' moves ' + ' '.join(moves) if moves else ''),
                      'go mate infinite', '']) 

def parse(text):
    n = None; ans = None
    for line in text.splitlines():
        t = line.split()
        if t and t[0] == 'info' and 'nodes' in t:
            n = int(t[t.index('nodes') + 1])
        if line.startswith('checkmate'):
            ans = line[len('checkmate'):].strip()
    return n, ans

qs = [json.loads(l) for l in open(qpath, encoding='utf-8')]
with open(out, 'w', encoding='utf-8') as fo:
    for q in qs:
        cmd = (['docker', 'run', '--rm', '-i', '--cpus', '1', '-v', 'E:/GitHub/KomoringHeights:/src', 'kh-build:jammy', exe[7:]]
               if exe.startswith('docker:') else [exe])
        p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding='utf-8', errors='replace', creationflags=FL, cwd=os.path.dirname(exe) if not exe.startswith('docker:') else None,
                             env={**os.environ, 'MSYS_NO_PATHCONV': '1'})
        p.stdin.write(script(q['sfen'], q.get('moves', []))); p.stdin.flush()
        buf = []
        for line in p.stdout:
            buf.append(line)
            if line.startswith('checkmate'):
                break
        p.stdin.write('quit\n'); p.stdin.flush(); p.wait(60)
        text = ''.join(buf)
        n, ans = parse(text)
        st = 'mate' if ans and ans not in ('nomate', 'timeout', 'notimplemented') else ans
        fo.write(json.dumps({'id': q['id'], 'status': st, 'nodes': n, 'pv': ans.split() if st == 'mate' else []}) + '\n')
        fo.flush()
