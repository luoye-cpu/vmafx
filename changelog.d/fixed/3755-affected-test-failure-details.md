- **Tooling:** the pre-push affected-tests runner now reports each failed
  test's assertion or setup-error message and a bounded tail of its traceback,
  instead of only the test name, so a failure that does not reproduce still
  leaves evidence in the log (issue 3755).
