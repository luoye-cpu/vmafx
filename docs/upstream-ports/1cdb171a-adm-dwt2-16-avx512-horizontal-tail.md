<!-- markdownlint-disable MD013 MD060 -->
# Upstream port — Netflix/vmaf `1cdb171a` (needs manual port)

**Upstream commit:** [`1cdb171a`](https://github.com/Netflix/vmaf/commit/1cdb171abf132660445e10108437985abaf62c2a)
*"adm: fix the dwt2_16 horizontal tail in the AVX-512 kernel"*
— 2026-11-30.

**Watcher issue:** vidiko/vmafx#3735 (`upstream-blocked`).
**Status:** DRAFT — modify/delete cherry-pick conflict, needs manual rewrite.

## What the upstream commit does

Fixes the horizontal-tail handling of the 16-bit `dwt2_16` path in
`adm_avx512.c` (+60/−3): the vector loop previously assumed the width
was a multiple of the vector lane count and silently dropped or
trampled the last columns; the commit computes an explicit tail
boundary and processes the leftover columns scalar-side, and extends
`libvmaf/test/checkasm/check_adm.c` (+39/−6) with odd/tail-width test
shapes that reproduce the old miscompute.

## Why the cherry-pick failed

Modify/delete conflict: upstream edits `libvmaf/src/feature/x86/adm_avx512.c`
and `libvmaf/test/checkasm/check_adm.c`; the fork deleted the whole
`libvmaf/` tree (feature sources now live under `core/src/feature/x86/`)
and does not carry the upstream checkasm harness.

## Manual-port plan

1. Port the tail-boundary fix into `core/src/feature/x86/adm_avx512.c`
   `dwt2_16` horizontal pass (or the fork's equivalent function after
   the layout move).
2. Re-create the tail-width coverage in the fork's own ADM test
   fixture (the fork's unit tests replace checkasm) — cover widths
   that exercise every remainder class.
3. Verify pixel-exact agreement between fork master output and a
   fork build with the fix on a tail-width image.
4. Port with `/port-upstream-commit` and add a `ported` row to
   `scripts/upstream-watcher/netflix-dispositions.tsv`.
