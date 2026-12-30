#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Contract tests for the bash probe used by Windows-capable CI test modules."""

from __future__ import annotations

import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from scripts.ci.tests import bash_test_support as shells  # noqa: E402


class BashProbeSupportTest(unittest.TestCase):
    """Reject named-only bash launchers, keep failures visible and name skip reasons."""

    def test_missing_bash_skips_with_reason(self) -> None:
        with mock.patch.object(shells.shutil, "which", return_value=None):
            self.assertEqual(shells.probe_bash(), (None, "bash not on PATH"))
            with self.assertRaises(unittest.SkipTest) as ctx:
                shells.usable_bash_or_skip()
        self.assertIn("bash not on PATH", str(ctx.exception))

    def test_non_working_candidate_is_rejected_by_probe(self) -> None:
        candidate = sys.executable
        failure = shells.bash_probe_failure(candidate)
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn(candidate, failure)
        self.assertIn("did not run a probe script", failure)
        with mock.patch.object(shells.shutil, "which", return_value=candidate):
            bash, reason = shells.probe_bash()
            self.assertIsNone(bash)
            self.assertIn(candidate, reason)
            self.assertIn("did not run a probe script", reason)
            with self.assertRaises(unittest.SkipTest) as ctx:
                shells.usable_bash_or_skip()
        self.assertIn("no usable bash", str(ctx.exception))
        self.assertIn(candidate, str(ctx.exception))

    def test_probe_accepts_script_marker(self) -> None:
        result = subprocess.CompletedProcess(
            ["bash", "probe.sh"], 0, stdout=f"{shells.PROBE_MARKER}\n".encode(), stderr=b""
        )
        with mock.patch.object(shells.subprocess, "run", return_value=result):
            self.assertIsNone(shells.bash_probe_failure("bash"))
            with mock.patch.object(shells.shutil, "which", return_value="bash"):
                self.assertEqual(shells.probe_bash(), ("bash", ""))
                self.assertEqual(shells.usable_bash_or_skip(), "bash")

    def test_probe_rejects_zero_exit_without_marker(self) -> None:
        result = subprocess.CompletedProcess(["bash", "probe.sh"], 0, stdout=b"", stderr=b"")
        with mock.patch.object(shells.subprocess, "run", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("missing probe output", failure)

    def test_probe_keeps_nonzero_failure_with_marker(self) -> None:
        result = subprocess.CompletedProcess(
            ["bash", "probe.sh"], 7, stdout=f"{shells.PROBE_MARKER}\n".encode(), stderr=b""
        )
        with mock.patch.object(shells.subprocess, "run", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("exit 7", failure)

    def test_probe_rejects_non_text_output(self) -> None:
        result = subprocess.CompletedProcess(
            ["bash", "probe.sh"], 1, stdout=b"\x02\x90\x00\xff", stderr=b""
        )
        with mock.patch.object(shells.subprocess, "run", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("bytes of non-text output", failure)

    def test_probe_timeout_returns_reason(self) -> None:
        expired = subprocess.TimeoutExpired(["bash", "probe.sh"], shells.PROBE_TIMEOUT_SECONDS)
        with mock.patch.object(shells.subprocess, "run", side_effect=expired):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn(f"within {shells.PROBE_TIMEOUT_SECONDS}s", failure)

    @unittest.skipUnless(os.name == "posix", "a real bash probe contract applies to POSIX hosts")
    def test_posix_bash_probe_is_not_a_skip_and_failures_propagate(self) -> None:
        bash, reason = shells.probe_bash()
        self.assertIsNotNone(bash, reason)
        assert bash is not None
        with mock.patch.object(shells.shutil, "which", return_value=bash):
            self.assertEqual(shells.usable_bash_or_skip(), bash)
        result = subprocess.run(  # noqa: S603 - probed host bash runs a planted failing script
            [bash, "-c", "exit 3"], capture_output=True, check=False, timeout=10
        )
        self.assertEqual(result.returncode, 3)


if __name__ == "__main__":
    unittest.main()
