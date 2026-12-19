#!/usr/bin/env python3
"""Verify the frozen fix2 baseline snapshot and git tags."""
import hashlib
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path("/Volumes/Untitled/marble/FOX")
REPO = ROOT / "work/UniXNU-marble"
NM = ROOT / "work/upstream/NativeMetal"
MANIFEST = REPO / "records/baselines/fix2-baseline-20261217.json"
BASE = ROOT / "outputs/UniXNU_marble/ios18-port/native-metal/baselines/fix2-20261217"


def sha(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def git_tag_commit(repo: Path, tag: str) -> str:
    return subprocess.check_output(["git", "-C", str(repo), "rev-parse", f"{tag}^{{commit}}"], text=True).strip()


def main() -> int:
    m = json.loads(MANIFEST.read_text())
    assert m["schema"] == "fox-marble-ios18/fix2-baseline/v1"
    assert json.loads((BASE / "manifest.json").read_text()) == m, "baseline manifest copy differs"

    # Frozen files
    for rel, info in m["files"].items():
        p = BASE / rel
        assert p.exists(), f"missing baseline file {rel}"
        assert p.stat().st_size == info["bytes"], f"size mismatch {rel}"
        assert sha(p) == info["sha256"], f"sha mismatch {rel}"

    # Key artifacts are aliases of baseline files and must match current truth manifest
    current = json.loads((REPO / "docs/build-manifest.json").read_text())
    assert current["current"] == m["truth_current"], "current truth drifted"
    assert current["artifacts"]["persistent_boot_image"]["sha256"] == m["key_artifacts"]["marble_persistent_boot.img"]["sha256"]
    assert current["artifacts"]["kernel_seed"]["sha256"] == m["key_artifacts"]["KernelSeed_bin"]["sha256"]
    assert current["artifacts"]["merged_gpuaddon"]["sha256"] == m["key_artifacts"]["merged_gpuaddon"]["sha256"]
    assert current["artifacts"]["gpu_addon"]["sha256"] == m["key_artifacts"]["metal_gpuaddon"]["sha256"]
    assert current["artifacts"]["userspace_json"]["sha256"] == m["key_artifacts"]["userspace_json"]["sha256"]
    assert current["artifacts"]["native_adreno_metal_sha256"] == m["key_artifacts"]["NativeAdrenoMetal"]["sha256"]
    assert current["artifacts"]["owner_trustcache_sha256"] == m["key_artifacts"]["owner_trustcache"]["sha256"]
    assert current["artifacts"]["mesa_compat_patch"]["sha256"] == m["key_artifacts"]["fix2_mesa_patch"]["sha256"]
    cur = json.loads((REPO / "CURRENT.json").read_text())
    expected_current = m["source_candidate"].rstrip("/") + "/persistent/assets"
    assert cur["current"].rstrip("/") == expected_current, "CURRENT.json current drifted"
    rec = json.loads((REPO / "records/persistent-ios18-20261217-native-metal-fix2.json").read_text())
    assert rec["status"].startswith("persistent-ufs-native-metal-c759a86-fix2"), "fix2 record status drifted"

    # Frozen tags
    assert git_tag_commit(REPO, m["source_freeze"]["unixnu_marble"]["tag"]) == m["source_freeze"]["unixnu_marble"]["tag_commit"]
    assert git_tag_commit(NM, m["source_freeze"]["native_metal"]["tag"]) == m["source_freeze"]["native_metal"]["tag_commit"]
    print(f"PASS fix2 baseline: {len(m['files'])} files, tags resolved, current truth=fixed")
    return 0


if __name__ == "__main__":
    sys.exit(main())