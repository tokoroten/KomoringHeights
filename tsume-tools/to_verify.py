"""Batch output (with cert) -> cert-emit verify input {id, sfen, certificate, verdict}. Usage: to_verify.py IN OUT"""
import json, sys
with open(sys.argv[2], 'w', encoding='utf-8', newline='\n') as f:
    for l in open(sys.argv[1], encoding='utf-8'):
        r = json.loads(l)
        c = r.get('cert')
        if c and c.get('built'):
            f.write(json.dumps({'id': r['id'], 'sfen': r['rootSfen'], 'certificate': c['certificate'],
                                'verdict': r['verdict'], 'kind': c['kind']}) + '\n')
