<!-- markdownlint-disable MD013 MD060 -->
# Upstream port — Netflix/vmaf `a63e77cc` (needs manual port)

**Upstream commit:** [`a63e77cc`](https://github.com/Netflix/vmaf/commit/a63e77cc229b4e0c0a7910d25b8ebe2a14468775)
*"adm: keep the last column out of the dwt2 vector loops"*
— 2026-11-30.

**Watcher issue:** vidiko/vmafx#3736 (`upstream-blocked`).
**Status:** DRAFT — modify/delete cherry-pick conflict, needs manual rewrite.

## What the upstream commit does

A three-line correctness guard (+3/−0 in each kernel): excludes the
final image column from the AVX-2 and AVX-512 `dwt2` vector loops,
because the vector loads read one column past the valid input and the
previous behaviour only worked by accident of the scratch-buffer
padding. Shrinks the checkasm test's need for the workaround
(−14/+1 in `check_adm.c`), i.e. it supersedes part of `1cdb171a`'s
test-side tolerance.

## Why the cherry-pick failed

Modify/delete conflict: upstream edits `libvmaf/src/feature/x86/adm_avx2.c`,
`libvmaf/src/feature/x86/adm_avx512.c` and
`libvmaf/test/checkasm/check_adm.c`; the fork deleted the `libvmaf/`
tree (sources under `core/src/feature/x86/`) and has no checkasm.

## Manual-port plan

1. Apply the last-column loop-bound guard to the fork's
   `core/src/feature/x86/adm_avx2.c` and `adm_avx512.c` `dwt2` loops.
2. Land together with (or after) the `1cdb171a` tail fix — the two
   commits touch the same loop bounds and the guard changes what the
   tail code must cover.
3. Confirm no pixel drift on standard fixture images.
4. Port with `/port-upstream-commit` and add a `ported` row to
   `scripts/upstream-watcher/netflix-dispositions.tsv`.
