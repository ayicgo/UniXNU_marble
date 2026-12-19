# fix2 baseline freeze (Stage 0, 2026-12-17)

`fix2-baseline-20261217` freezes the device-verified fix2 baseline before any P0 candidate is applied.

- Baseline snapshot (44 files, immutable by hash manifest): `outputs/UniXNU_marble/ios18-port/native-metal/baselines/fix2-20261217/`
- Machine-readable manifest: `records/baselines/fix2-baseline-20261217.json` (same as snapshot `manifest.json`)
- Verifier: `python3 records/baselines/verify_fix2_baseline.py`
- Git tags (local, not pushed):
  - `work/UniXNU-marble` `marble-fix2-baseline-20261217` -> `a2771cfb3273f4b7a9e4d7859c95542a138ca628` (fix2 artifacts commit `5b93fc181`)
  - `work/upstream/NativeMetal` `marble-fix2-baseline-20261217` -> `78bc9b7256eeef91c682ccb5302bc15dd278fb43`
- Post-fix2 working-tree changes are separated as patches (not in the tags):
  - `post-fix2-unixnu-marble.patch` (sha256 `1c7fb354...`)
  - `post-fix2-native-metal.patch` (sha256 `ec383d85...`)
- Truth remains current fix2: `docs/build-manifest.json`, `docs/verification-index.md`, `CURRENT.json` all point to `upstream-merge-c759a86-fix2-mesa-v115`; baseline hashes were cross-checked against `docs/build-manifest.json` and `persistent/install-backup/installation.json`.
- Device observation at 2026-12-17 14:40 CST: read-only quickstate snapshot saved in snapshot `device-observation.txt`; device remains on fix2; no device control action was performed.