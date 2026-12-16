<!-- markdownlint-disable MD013 MD060 -->
# Upstream port — Netflix/vmaf `0fd3081c` (needs manual port)

**Upstream commit:** [`0fd3081c`](https://github.com/Netflix/vmaf/commit/0fd3081cb0a7c7bd637ecef7dca9e2e3fd63367d)
*"adm: vectorize the angle test in adm_decouple_s123_avx512"*
— 2026-11-12.

**Watcher issue:** vidiko/vmafx#3720 (`upstream-blocked`).
**Status:** DRAFT — modify/delete cherry-pick conflict, needs manual rewrite.

## What the upstream commit does

Replaces the scalar `calc_angle()` unrolling (16 `extract_epi64` +
stack-array + `loadu` round-trip) in `adm_decouple_s123_avx512` with a
fully vectorized `adm_angle_mask8` helper: converts the dp / mag-sq
int64 lanes to double, scales by 1/4096, and produces an `__mmask8`
per 8-lane block via `_mm512_cmp_pd_mask` against `cos_1deg_sq`.
Removes the per-lane `angle_flag[]` array entirely — the two `__m512i`
angle-flag vectors disappear and the downstream masks are built
directly from the `__mmask8` values. Net −7 lines and no
store/reload round-trip in the hot decouple loop.

## Why the cherry-pick failed

`git cherry-pick` against fork master is a **modify/delete** conflict:
upstream touches `libvmaf/src/feature/x86/adm_avx512.c`, which the fork
deleted when it moved the feature sources to `core/src/feature/x86/`.
The fork's `core/src/feature/x86/adm_avx512.c` carries the fork-side
divergence (shared viewing distances, `adm_div_lookup`), so the port
must be redone by hand, not patched in.

## Manual-port plan

1. Re-implement `adm_angle_mask8` in `core/src/feature/x86/adm_avx512.c`
   (adapt include/types to the fork's layout).
2. Replace the 16-lane `calc_angle` unrolling in the fork's
   `adm_decouple_s123_avx512` with the two `adm_angle_mask8` calls,
   keeping the fork's `adm_enhn_gain_limit` / `adm_div_lookup` logic
   untouched.
3. Verify the vectorized comparison is bit-identical to the fork's
   `calc_angle` on the boundary cases (`dp >= 0`, `dp*dp >= rhs`).
4. Port with `/port-upstream-commit` and add a `ported` row to
   `scripts/upstream-watcher/netflix-dispositions.tsv`.
