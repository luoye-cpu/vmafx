- **Runs that share a finished affected-suite test environment no longer wait for each other.**
  [`scripts/ci/run_affected_suites.py`](scripts/ci/run_affected_suites.py) records the checkout and editable package
  metadata in `.vmafx-editable` and skips re-pointing when it matches; matching finished venvs run under a shared
  lock, while building or re-pointing takes the exclusive lock (#4044).
