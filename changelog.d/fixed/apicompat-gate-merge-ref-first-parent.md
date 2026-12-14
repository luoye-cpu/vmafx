- **Go API Compatibility gate on a stale merge-base:** a pull request whose
  merge-base fell behind the base branch no longer has master's own API
  changes charged to it. On a two-parent merge ref the gate compares from
  `HEAD^1`, the base tip the head was merged into, so the range holds only the
  pull request's changes; a single-parent head (a push, a local run, an
  up-to-date merge ref) keeps the revision the caller gave
  ([`main_test.go`](tools/apicompat/gate/main_test.go)).
