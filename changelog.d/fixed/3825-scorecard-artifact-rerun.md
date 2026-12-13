- **CI:** the scorecard gate downloads the analysis artifact by the name the
  analysis job published, not by recomputing it from `github.run_attempt`;
  re-running only the failed gate job now finds the attempt-1 artifact instead
  of asking for an attempt-2 artifact that was never uploaded. The artifact
  step checker refuses a download whose `name:` or `pattern:` contains
  `github.run_attempt` (issue 3825).
