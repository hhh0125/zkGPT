"""Independent public mapping P/V, wrong K rejection, and suite isolation."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

binary = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(tempfile.mkdtemp(prefix="r7-public-mapping-"))
out.mkdir(parents=True, exist_ok=True)
records = []


def run(tag, role, mode, proof, rejection=None):
    result = subprocess.run([str(binary), role, mode, str(out / proof)],
                            capture_output=True, text=True, timeout=90)
    (out / (tag + ".log")).write_text(result.stdout + result.stderr)
    records.append(dict(tag=tag, exit_code=result.returncode, expected_rejection=rejection))
    if rejection:
        assert result.returncode != 0 and rejection in result.stderr, (tag, result.stderr[-3000:])
        return None
    assert result.returncode == 0, (tag, result.stderr[-3000:])
    data = json.loads(result.stdout)
    assert data["complete"], tag
    return data


new = "public-map"
old = "public-map-legacy"
prover = run("new-P", "prove", new, "new.proof")
verifier = run("new-V", "verify", new, "new.proof")
assert prover["transcript_digest"] == verifier["transcript_digest"]
assert prover["challenge_digest"] == verifier["challenge_digest"]
assert "PUBLIC-DETERMINISTIC-MAPPING" in verifier["suite"]
for tag in ("new-P", "new-V"):
    metrics, = [json.loads(line.split(" ", 1)[1]) for line in (out / (tag + ".log")).read_text().splitlines()
                if line.startswith("PUBLIC_MAPPING_ZERO_HASH ")]
    assert metrics["public_deterministic_templates"] == 2
    assert metrics["maphash_bytes"] == metrics["maphash_updates"] == metrics["canonical_record_encodes"] == 0
run("old-P", "prove", old, "old.proof")
run("old-V", "verify", old, "old.proof")
for tag, mode, proof in (("new-rejects-old", new, "old.proof"), ("old-rejects-new", old, "new.proof")):
    run(tag, "verify", mode, proof, "FS unknown suite/version/framing; no downgrade")
run("reversed-K-P", "prove", "public-map-reversed", "reversed.proof")
run("reversed-K-V", "verify", new, "reversed.proof", "R7 public statement/parent binding mismatch")
negative = (out / "reversed-K-V.log").read_text()
assert "CATEGORY_K_ENDPOINT" in negative and "UNIFIED_SUMCHECK " not in negative
(out / "RESULT.json").write_text(json.dumps(dict(success=True, records=records), indent=2) + "\n")
print("PASS public mapping independent verification and rejection fixtures", out)
