- **CI** The affected-suite test fixture helper writes exact UTF-8 bytes in
  [`build()`](scripts/ci/tests/test_run_affected_suites.py), so Windows no longer
  translates LF to CRLF before committing candidate blobs and
  `test_head_candidates_use_one_binary_batch` passes there.
