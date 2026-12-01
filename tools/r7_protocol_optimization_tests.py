"""Exercise the experimental wire boundary and Sigma acceptance via real FS IO."""
import json
import os
import struct
from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
if len(sys.argv)>2:
    out = Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=False)
else:
    out = Path(tempfile.mkdtemp(prefix="r7-protocol-fixture-",dir=Path.cwd()))

def try_proof(label, action, kind, n, proof, *, equality=False, batch="baseline",
              target=None, reject=None, fault="none", virtual=False):
    env = dict(os.environ, ZKGPT_SIGMA_BATCH=batch, ZKGPT_SIGMA_BATCH_MIN="4",
               ZKGPT_SIGMA_BATCH_SIZE="16", ZKGPT_SIGMA_FIXED_BASE="baseline",
               ZKGPT_PUBLIC_RELATIONS="virtual-v1" if virtual else "full",
               ZKGPT_LASSO_PUBLIC_EQUALITY="public-v1" if equality else "baseline")
    cmd = [binary, action, kind, "all", str(n), str(n), str(proof), fault]
    if target is not None:
        cmd.append(target)
    proc = subprocess.run(cmd, env=env, text=True, capture_output=True)
    (out / (label + ".log")).write_text(proc.stdout + proc.stderr)
    if reject:
        assert proc.returncode == 1 and reject in proc.stderr, (label, proc.returncode, proc.stderr)
        if target is not None:
            assert "ATTACK_REACHED " in proc.stderr, (label, proc.stderr)
    else:
        assert proc.returncode == 0, (label, proc.returncode, proc.stderr)
    return proc

def frames(proof):
    at = 12 + struct.unpack_from("<I", proof, 8)[0]
    while at < len(proof):
        begin = at
        _, sequence, label_size = struct.unpack_from("<cQQ", proof, at)
        at += 17
        label = proof[at:at+label_size].decode()
        at += label_size
        size = struct.unpack_from("<Q", proof, at)[0]
        at += 8 + size
        yield sequence, label, begin, at

def verify_omission(kind, full, virtual):
    full_bytes = full.read_bytes()
    virtual_bytes = virtual.read_bytes()
    original = list(frames(full_bytes))
    reconstructed = list(frames(virtual_bytes))
    assert len(virtual_bytes) < len(full_bytes)
    actual = {label for _, label, _, _ in reconstructed}
    missing = next(row for row in original if row[1].endswith("/initial-boundary/statement"))
    assert missing[1] not in actual
    _, _, insert, _ = next(row for row in reconstructed if row[0] > missing[0])
    augmented = out / f"{kind}-unexpected-frame.proof"
    augmented.write_bytes(virtual_bytes[:insert]+full_bytes[missing[2]:missing[3]]+virtual_bytes[insert:])
    try_proof(f"{kind}-unexpected-frame", "verify", kind, 4, augmented, equality=True, virtual=True,
              reject="reordered/unknown event or sequence")

for kind in ('batch', 'single'):
    for n in (1, 2, 4):
        proof = out / f'{kind}-{n}.proof'
        try_proof(f'{kind}-{n}-p', 'prove', kind, n, proof, equality=True)
        try_proof(f'{kind}-{n}-v', 'verify', kind, n, proof, equality=True, batch='local-xy')
        try_proof(f'{kind}-{n}-legacy', 'verify', kind, n, proof, reject='suite/version/framing')
    for sample in ('equality-zero', 'equality-one', 'equality-general'):
        proof = out / f'{kind}-{sample}.proof'
        try_proof(f'{kind}-{sample}-p', 'prove', kind, 4, proof, equality=True, fault=sample)
        try_proof(f'{kind}-{sample}-v', 'verify', kind, 4, proof, equality=True, fault=sample)
    proof = out / f'{kind}-4.proof'
    try_proof(f'{kind}-wrong-challenge', 'verify', kind, 4, proof, equality=True,
              target='coin:/level/1/sumcheck/masked/round/0/r', reject='public statement/parent binding mismatch')
    try_proof(f'{kind}-wrong-carry', 'verify', kind, 4, proof, equality=True,
              target=('carry:/level/0/instance/0/carry' if kind == 'batch' else 'carry:/level/0/carry'), reject='public statement/parent binding mismatch')
    try_proof(f'{kind}-wrong-equality-point', 'verify', kind, 4, proof, equality=True,
              target='equality-point:/level/1/sumcheck/statement', reject='public statement/parent binding mismatch')
    try_proof(f'{kind}-local-handles', 'verify', kind, 4, proof, equality=True, batch='local')
    cross = try_proof(f'{kind}-cross', 'verify', kind, 4, proof, equality=True, batch='cross-xy')
    stats, = (json.loads(line.split(" ", 1)[1]) for line in cross.stderr.splitlines()
              if line.startswith("SIGMA_PHASE_BATCH "))
    assert stats["equations"] > stats["capacity"] and stats["batches"] >= 2
    assert stats["commitment_merges"] > 0
    try_proof(f'{kind}-no-flush', 'verify', kind, 4, proof, equality=True, batch='cross-xy',
              fault='skip-flush', reject='unfinished Sigma batch phase')
    virtual = out / f'{kind}-virtual.proof'
    try_proof(f'{kind}-virtual-p', 'prove', kind, 4, virtual, equality=True, virtual=True)
    try_proof(f'{kind}-virtual-v', 'verify', kind, 4, virtual, equality=True, virtual=True, batch='cross-xy')
    verify_omission(kind, proof, virtual)
    try_proof(f'{kind}-virtual-to-full', 'verify', kind, 4, virtual, equality=True, reject='suite/version/framing')
    try_proof(f'{kind}-full-to-virtual', 'verify', kind, 4, proof, equality=True, virtual=True, reject='suite/version/framing')
    legacy = out / f'{kind}-legacy.proof'
    try_proof(f'{kind}-legacy-p', 'prove', kind, 4, legacy)
    try_proof(f'{kind}-legacy-to-public', 'verify', kind, 4, legacy, equality=True,
              reject='suite/version/framing')
    for how, expected in [('opposite:', 'randomized representation batch'),
                          ('product:', 'product Sigma multiplication equation failed'),
                          ('x-blind:', 'randomized representation batch'),
                          ('y-blind:', 'randomized representation batch'),
                          ('linear:', 'compressed linear relation failed'),
                          ('reorder:', 'randomized representation batch'),
                          ('duplicate:', 'trailing bytes'),
                          ('missing:', 'truncated wire')]:
        try_proof(f'{kind}-{how[:-1]}', 'verify', kind, 4, proof, equality=True, batch='local-xy',
                  target=how+'/terminal/responses', reject=expected)
    try_proof(f'{kind}-cross-opposite', 'verify', kind, 4, proof, equality=True,
              batch='cross-xy', target='opposite:/terminal/responses', reject='randomized representation batch')
for field in ("address","value"):
    proof = out/f"wrong-lookup-{field}.proof"
    fault = f"fixture/{field}"
    try_proof(f"wrong-lookup-{field}-p","prove","memory",8,proof,equality=True,fault=fault)
    try_proof(f"wrong-lookup-{field}-v","verify","memory",8,proof,equality=True,batch="cross-xy",
              fault=fault,reject="A3 Schnorr equation failed")
subprocess.run([binary, 'batch-lifecycle'], check=True)
print("PASS experimental Lasso wire, equality edges and randomized Sigma regression")
