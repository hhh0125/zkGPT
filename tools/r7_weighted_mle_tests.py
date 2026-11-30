"""Exercise one weighted native declaration over four terms in independent P/V."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]) if len(sys.argv)>2 else Path(tempfile.mkdtemp(prefix='r7-weighted-mle-'))
out.mkdir(parents=True,exist_ok=True)
proof = out/'weighted.proof'
identity_fields = ('suite', 'session', 'proof_sha256', 'proof_bytes', 'challenge_digest', 'transcript_digest', 'complete')
records = []

def run(tag, role, mode, expected):
    result = subprocess.run([str(binary), role, mode, str(proof)], capture_output=True, text=True, timeout=60)
    (out/f'{tag}.log').write_text(result.stdout+result.stderr)
    records.append(dict(tag=tag,exit_code=result.returncode,accept=expected))
    assert (result.returncode==0)==expected, (tag,result.stderr[-2000:])
    return json.loads(result.stdout) if expected else None

p = run('P','prove','weighted',True)
v = run('V','verify','weighted',True)
assert all(p[key]==v[key] for key in identity_fields)
assert p['complete'] and 'DIRECT-MATRIX-ENDPOINT' in p['suite']
run('V-changed-coefficient','verify','weighted-changed',False)
assert 'public statement/parent binding mismatch' in (out/'V-changed-coefficient.log').read_text()
(out/'RESULT.json').write_text(json.dumps(dict(success=True,records=records),indent=2)+'\n')
print('PASS weighted multi-MLE P/V and changed-coefficient rejection',out)
