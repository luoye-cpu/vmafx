---
paths:
  - scripts/ci/tidy-ratchet.py
  - scripts/ci/tidy-baseline-*.json
  - scripts/ci/tests/test_tidy_ratchet.py
  - scripts/ci/tests/test_tidy_scoped_write.py
invariant: `tus` is derived from `measured_sources`; a baseline that omits the list or whose stored count disagrees fails closed.
area: tidy
---
<!-- markdownlint-disable MD013 MD060 -->
# Tidy ratchet `tus` count invariant

- A baseline's `tus` is always `len(measured_sources)`.
- `Measurement.tus` is a derived property; full and scoped writers serialize the
  source-list length, including source additions and deleted-source drops.
- `Measurement.from_json` rejects a baseline that omits `measured_sources` or
  whose stored `tus` disagrees with it; a scoped write therefore refuses a
  list-less baseline instead of retaining a stale count.
- `test_every_checked_in_baseline_counts_its_measured_sources` checks every
  committed `scripts/ci/tidy-baseline-*.json`; update counts only by
  regenerating or via a guarded scoped write, never by hand-editing warnings.
