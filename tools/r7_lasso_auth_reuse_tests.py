"""Check physical frame reuse and independent verification for Mask and leaf paths."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
if len(sys.argv) > 2:
    output = Path(sys.argv[2])
    output.mkdir()
else:
    output = Path(tempfile.mkdtemp(prefix="r7-lasso-reuse-", dir=Path.cwd()))

def run(label, action, kind, proof, *, enabled, fault="none", attack=None, reject=None, opening="a2"):
    env = dict(os.environ, ZKGPT_LASSO_AUTH_REUSE="zero-and-alias-v1" if enabled else "baseline",
               ZKGPT_SMALL_OPENING_PROTOCOL=opening, ZKGPT_LASSO_PUBLIC_EQUALITY="public-v1",
               ZKGPT_SIGMA_BATCH="cross-xy", ZKGPT_SIGMA_BATCH_SIZE="16",
               ZKGPT_SIGMA_FIXED_BASE="baseline", ZKGPT_PUBLIC_RELATIONS="full")
    cmd = [binary, action, kind, "all", "4", "4", str(proof), fault]
    if attack:
        cmd.append(attack)
    p = subprocess.run(cmd, env=env, text=True, capture_output=True)
    (output / (label + ".log")).write_text(p.stdout + p.stderr)
    if reject:
        assert p.returncode == 1 and reject in p.stderr, (label, p.returncode, p.stderr)
        if attack:
            assert "ATTACK_REACHED " in p.stderr
        return None
    assert p.returncode == 0, (label, p.returncode, p.stderr)
    row, = (json.loads(line[7:]) for line in p.stdout.splitlines() if line.startswith("RESULT "))
    return row

def frames(path):
    data = path.read_bytes()
    assert data[:8] == b"ZKR7FS1\0"
    at = 12 + struct.unpack_from("<I", data, 8)[0]
    labels = set()
    while at < len(data):
        _, _, n = struct.unpack_from("<cQQ", data, at)
        at += 17
        label = data[at:at+n].decode()
        labels.add(label)
        at += n
        payload, = struct.unpack_from("<Q", data, at)
        at += 8 + payload
    assert at == len(data)
    return labels

for kind in ("batch", "single", "range", "memory"):
    base = output / (kind + "-baseline.proof")
    candidate = output / (kind + "-reuse.proof")
    run(kind+"-base-p", "prove", kind, base, enabled=False)
    old = run(kind+"-base-v", "verify", kind, base, enabled=False)
    run(kind+"-new-p", "prove", kind, candidate, enabled=True)
    new = run(kind+"-new-v", "verify", kind, candidate, enabled=True)
    old_labels, new_labels = frames(base), frames(candidate)
    zero = "/level/0/sumcheck/masked/"
    for stem in ("endpoint-opening/", "endpoint-mask/commitment"):
        assert any(zero+stem in label for label in old_labels), (kind, stem)
        assert not any(zero+stem in label for label in new_labels), (kind, stem)
    assert any(zero+"sum-opening/" in label for label in new_labels)
    if kind in ("batch", "single"):
        assert any("/level/1/sumcheck/masked/endpoint-opening/" in label for label in new_labels)
    if kind in ("range", "memory"):
        expected = any("/product/01/leaf/value/handle" in label for label in new_labels)
        assert expected == (kind == "memory"), (kind, expected)
    assert old["coverage"] == new["coverage"] and new["proof_bytes"] < old["proof_bytes"]
    run(kind+"-old-to-new", "verify", kind, base, enabled=True, reject="suite/version/framing")
    run(kind+"-new-to-old", "verify", kind, candidate, enabled=False, reject="suite/version/framing")

run("still-check-mask-sum", "verify", "batch", output/"batch-reuse.proof", enabled=True,
    attack="/level/0/sumcheck/masked/sum-opening/A2/responses", reject="A2 vector equation failed")
alt = output / "single-a3-reuse.proof"
run("single-a3-p", "prove", "single", alt, enabled=True, opening="a3")
run("single-a3-v", "verify", "single", alt, enabled=True, opening="a3")
assert not any("/level/0/sumcheck/masked/endpoint-opening/" in label for label in frames(alt))
bad = output / "aliased-inconsistent-source.proof"
run("bad-alias-p", "prove", "memory-alias", bad, enabled=True, fault="fixture/address")
run("bad-alias-v", "verify", "memory-alias", bad, enabled=True, fault="fixture/address",
    reject="A3 Schnorr equation failed")
print("PASS zero-dimensional mask reuse, shared leaf register, and wire version guards", output)
