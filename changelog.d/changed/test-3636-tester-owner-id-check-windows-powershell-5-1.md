- The CI now runs the tester owner-ID PowerShell check of the Windows zip page
  under Windows PowerShell 5.1: a new job
  (`.github/workflows/tester-owner-id-ps51.yml`) extracts both
  `$att = @(( ... ))` statements from
  [`docs/usage/tester-image.md`](../docs/usage/tester-image.md), stubs `gh`,
  and requires an empty `[]` result to throw, the owner ID `340303765` to pass,
  the stale owner ID `288567244` and a non-zero `gh` exit to throw
  (`scripts/ci/tests/test-tester-owner-id-check.ps1`); a planted statement
  without the inner parentheses must silently pass the `[]` case, so a change
  to the page that breaks Windows PowerShell 5.1 turns the job red
  (issue 3636).
