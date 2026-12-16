<!-- markdownlint-disable MD013 MD060 -->
# Upstream port — Netflix/vmaf `69c81c9f` (needs manual port)

**Upstream commit:** [`69c81c9f`](https://github.com/Netflix/vmaf/commit/69c81c9f5d21a2dbc272d80bb0ddbe3dc6b94a06)
*"adm: compute the leftover columns in the NEON dwt2_8 vertical pass"*
— 2026-11-30.

**Watcher issue:** vidiko/vmafx#3737 (`upstream-blocked`).
**Status:** DRAFT — modify/delete cherry-pick conflict, needs manual rewrite.

## What the upstream commit does

The NEON counterpart of the AVX tail fixes (+18/−0 in
`libvmaf/src/feature/arm64/adm_neon.c`): the `dwt2_8` vertical pass
skipped the trailing columns when the width was not a multiple of the
NEON vector width; the commit adds an explicit scalar remainder loop
so those columns are computed instead of left stale.

## Why the cherry-pick failed

Modify/delete conflict: upstream edits `libvmaf/src/feature/arm64/adm_neon.c`,
which the fork deleted when moving the feature sources to
`core/src/feature/arm64/`.

## Manual-port plan

1. Add the remainder-column loop to the fork's
   `core/src/feature/arm64/adm_neon.c` `dwt2_8` vertical pass.
2. Add a tail-width (non-multiple-of-vector) ADM test on the ARM64 CI
   lane so the remainder path is actually executed by CI.
3. Verify against the fork's CPU reference on a tail-width image.
4. Port with `/port-upstream-commit` and add a `ported` row to
   `scripts/upstream-watcher/netflix-dispositions.tsv`.
