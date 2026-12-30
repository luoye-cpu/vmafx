# Research-3875: Ticked deliverables must reference surviving research digests

Date: 2026-12-22

Issue [#3875](https://github.com/vidiko/vmafx/issues/3875) follows two review
comments on PR #3859. Both identify false positives in
[`scripts/ci/deliverables-check.sh`](../../scripts/ci/deliverables-check.sh):
the diff's path list includes deletions, and its numeric-prefix match also
accepts files nested below a numbered research directory.

## Finding

The gate uses `git diff --name-only`, which includes deleted paths. Its research
checks then match only `^docs/research/[0-9]+-`, so a deleted digest or a path
such as `docs/research/123-notes/data.txt` can satisfy either the ticked
Research digest checkbox or the Decision matrix checkbox. The existing ADR path
already checks that its blob exists at the head revision; the research-digest
path does not.

## Decision

Use one research-record candidate for both checkboxes. A changed path counts
only if it is a direct child named `docs/research/NNNN-*.md` and resolves to a
blob at the proposed head. Keep the ADR alternative unchanged. The local PR-body
validator uses a sentinel head name, so the digest lookup resolves that case at
`HEAD`, as the existing ADR lookup does.

This repairs the existing ADR-0108 contract; it does not add or change a
deliverable policy. No ADR is needed for this one-way bug fix.

## Verification

```bash
python -m unittest scripts.ci.tests.test_deliverables_matrix_record -v
```

The two regression cases fail against the original gate: deleted and nested
research paths both exit 0 for ticked boxes. With the fix, both shapes are
refused for Research digest and Decision matrix; a valid direct-child digest
continues to pass, including through the local validator.
