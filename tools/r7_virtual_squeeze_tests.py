"""Independently verify squeezed proofs against the virtual wiring predicate."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary=Path(sys.argv[1]).resolve()
out=Path(sys.argv[2]) if len(sys.argv)>2 else Path(tempfile.mkdtemp(prefix='r7-virtual-squeeze-'))
out.mkdir(parents=True,exist_ok=True)
fields=('session','proof_sha256','proof_bytes','challenge_digest','transcript_digest','complete')
for layout in ('ordinary','full','matrix'):
    proof=out/(layout+'.fsproof')
    results=[]
    for side in ('prove','verify'):
        command=[str(binary),side,str(proof)]
        if layout!='ordinary':
            command.append(layout)
        p=subprocess.run(command,env=dict(os.environ,ZKGPT_TEST_MATRIX_COUNT='3'),
                         capture_output=True,text=True,timeout=60)
        (out/f'{layout}-{side}.log').write_text(p.stdout+p.stderr)
        assert p.returncode==0,(command,p.stderr[-3000:])
        results.append(json.loads(p.stdout))
        profiles=[json.loads(line.partition(' ')[2]) for line in p.stderr.splitlines() if line.startswith('GKR_SCRATCH_PROFILE ')]
        profile,=profiles
        if side=='verify':
            assert profile['materialized_unary_gate_bytes']==profile['materialized_binary_gate_bytes']==profile['master_index_copy_bytes']==0
            assert profile['virtual_descriptor_bytes']>0
    assert results[0]['complete'] and all(results[0][f]==results[1][f] for f in fields)
incomplete=out/'truncated.fsproof'
incomplete.write_bytes((out/'full.fsproof').read_bytes()[:-1])
rejected=subprocess.run([str(binary),'verify',str(incomplete),'full'],
                        capture_output=True,text=True,timeout=60)
(out/'truncated-verify.log').write_text(rejected.stdout+rejected.stderr)
assert rejected.returncode!=0 and 'truncated' in rejected.stderr.lower(),rejected.stderr[-2000:]
print('PASS ordinary, full and matrix virtual predicate P/V and truncated-proof rejection',out)

# Fixed randomness and the real canonical transcript exercise the batch's
# native mask and authenticated endpoint openings across all four kernels.
baseline = None
for mode in ('direct', 'grouped', 'grouped_sparse', 'grouped_lut', 'auto'):
    env = dict(os.environ, ZKGPT_TEST_MATRIX_COUNT='3', ZKGPT_R7_MATRIX_CONTRACTION=mode)
    result = subprocess.run([str(binary), 'deterministic', str(out/'unused'), 'full'],
                            env=env, capture_output=True, text=True, timeout=60)
    (out/f'{mode}-deterministic.log').write_text(result.stdout+result.stderr)
    assert result.returncode == 0, (mode, result.stderr[-3000:])
    if baseline is None:
        baseline = result.stdout
    assert result.stdout == baseline and len(result.stdout.split()) == 2, mode

for fault, expected in (('bad-input', None), ('bad-weight', None), ('bad-matrix', None),
                        ('bad-lane', None), ('bad-padding', 'matrix public padding is nonzero')):
    proof = out/(fault+'.fsproof')
    env = dict(os.environ, ZKGPT_TEST_MATRIX_COUNT='3', ZKGPT_R7_MATRIX_CONTRACTION='grouped_lut')
    result = subprocess.run([str(binary), fault, str(proof), 'full'], env=env,
                            capture_output=True, text=True, timeout=60)
    (out/f'{fault}-prove.log').write_text(result.stdout+result.stderr)
    if expected:
        assert result.returncode != 0 and expected in result.stderr, result.stderr
    if not result.returncode:
        result = subprocess.run([str(binary), 'verify', str(proof), 'full'], env=env,
                                capture_output=True, text=True, timeout=60)
        (out/f'{fault}-verify.log').write_text(result.stdout+result.stderr)
    assert result.returncode != 0, fault
print('PASS fixed batch transcript differential and five negative fixtures', out)
