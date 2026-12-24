- **vmafx-tune:** `auto --execute` now decodes a container reference once and
  each `.mkv` encode before scoring, instead of passing both to the raw-YUV-only
  vmaf CLI. Every cell used to fail its score step with exit 2; the executor
  [records a score failure](pkg/tune/executor/executor_test.go) if either
  decode fails (issue 3711). `--execute`
  refuses a raw `--src` with exit 2, because no flag gives its size.
