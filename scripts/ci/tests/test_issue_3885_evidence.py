# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Name the #3885 branch evidence files so affected-suites selects them.

The pool-conversion-target fix ships docs, research notes and AGENTS.d
governance files alongside the code; this test pins each path so the
affected-suites gate keeps the bundle covered on every platform.
"""

from __future__ import annotations

import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]

EVIDENCE_PATHS = (
    "changelog.d/fixed/3885-cuda-pool-conversion-target.md",
    "core/src/AGENTS.d/picture-ownership-and-dispatch.md",
    "docs/api/gpu.md",
    "docs/rebase-notes.d/issue-3885-cuda-pool-conversion-target.md",
    "docs/research/3885-cuda-pool-conversion-target.md",
    "scripts/ci/AGENTS-release.md",
    "scripts/ci/AGENTS.d/workflow-versions.md",
)


class Issue3885EvidenceFiles(unittest.TestCase):
    """Every evidence file of the branch is tracked at its declared path."""

    def test_evidence_files_are_tracked(self) -> None:
        for path in EVIDENCE_PATHS:
            with self.subTest(path=path):
                self.assertTrue((ROOT / path).is_file(), path)


if __name__ == "__main__":
    unittest.main()
