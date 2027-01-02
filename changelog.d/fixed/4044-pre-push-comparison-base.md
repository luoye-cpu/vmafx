- **Pre-push checks compare maintenance branches with their release branch instead of always using `origin/master`.**
  [`scripts/lib/push_base.py`](scripts/lib/push_base.py) selects the current branch's configured upstream target when it
  is unambiguous, resolves locally and has a merge base with `HEAD`; unknown or ambiguous targets keep `origin/master`
  and print the reason to stderr. Pre-push mypy, scanner, affected-test, DCO, exit-code-only, PR-body and mkdocs checks
  use the helper (#4044).
