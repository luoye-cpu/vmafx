# Research-3885: CUDA preallocated pool conversion-target validation

- **Status**: Active
- **Workstream**: PR #3885
- **Last updated**: 2026-12-22

## Question

When models convert submitted pictures before feature extraction, which geometry
and format should a preallocated CUDA picture pool validate, and can a rejected
first pair be retried with a different source geometry?

## Sources

- [`libvmaf.c`](../../core/src/libvmaf.c): conversion, pair validation, and
  submitted-input baseline commitment.
- [`conversion_context.c`](../../core/src/conversion_context.c): cached zimg
  contexts are initialized from the first source picture's format and geometry.
- [`test_cuda_pic_preallocation.c`](../../core/test/test_cuda_pic_preallocation.c):
  CUDA pool acceptance, rejection, and retry cases.
- [PR #3885](https://github.com/VMAFx/vmafx/pull/3885): review context.

## Findings

`vmaf_read_pictures()` applies the model conversion before
`validate_pic_params()`. A CUDA preallocated pool can therefore describe the
converted/scaled pictures consumed by feature extractors rather than the
submitted source pictures. Validation compares the processed pair's width,
height, format, and bit depth with the pool, while retaining a separate stable
baseline for submitted source metadata.

The submitted-input baseline is committed only after the first processed
reference and distorted pictures pass pair and pool validation. A rejected
first pair must not poison that baseline. It also must not leave zimg conversion
contexts cached for source dimensions that a later valid retry can change: a
reused context rejects a different source format or geometry before conversion.
The error path now closes those contexts after conversion or validation fails;
successful frames continue reusing their contexts.

## Alternatives explored

Committing the first submitted picture before processed-pair validation makes
retry fail even when the second pair is valid. Keeping the conversion context
after a rejected pair makes a retry with a different source geometry fail in
`vmaf_picture_convert()`. Closing the conversion context on the failed-frame
path preserves successful-frame reuse and lets the retry rebuild for its own
source.

## Open questions

- The zimg + CUDA retry case needs a successful hosted Linux Intel LLVM run.
  The local Windows CUDA build has `enable_zimg=false`; its test binary fails in
  the earlier `test_cuda_picture_preallocation_method_none` case with
  `context could not be synchronized`, before the zimg tests are reached.

## Related

- PRs: #3885
- Issues: none

## Reproducer

```text
python3 scripts/ci/run_meson_test.py -- -C build test_cuda_pic_preallocation
```

The CUDA + zimg coverage is in the `Build / Linux Intel LLVM` workflow lane.
