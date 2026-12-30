#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Contract tests for the bash probe used by Windows-capable CI test modules."""

from __future__ import annotations

import os
import shutil
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from scripts.ci.tests import bash_test_support as shells
from scripts.lib.safe_subprocess import BinaryCommandResult, CommandTimedOut
from scripts.lib.safe_subprocess import run as run_command


def command_result(
    returncode: int, stdout: bytes = b"", stderr: bytes = b""
) -> BinaryCommandResult:
    return BinaryCommandResult(("bash", "probe.sh"), returncode, stdout, stderr)


class BashProbeSupportTest(unittest.TestCase):
    """Reject named-only bash launchers, keep failures visible and name skip reasons."""

    def test_missing_bash_skips_on_windows_and_fails_on_posix(self) -> None:
        with mock.patch.object(shutil, "which", return_value=None):
            self.assertEqual(shells.probe_bash(), (None, "bash not on PATH"))
            expected = RuntimeError if os.name == "posix" else unittest.SkipTest
            with self.assertRaises(expected) as ctx:
                shells.usable_bash_or_skip()
        self.assertIn("no usable bash: bash not on PATH", str(ctx.exception))

    def test_non_working_candidate_is_rejected_by_probe(self) -> None:
        candidate = sys.executable
        failure = shells.bash_probe_failure(candidate)
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn(candidate, failure)
        self.assertIn("did not run a probe script", failure)
        with mock.patch.object(shutil, "which", return_value=candidate):
            bash, reason = shells.probe_bash()
            self.assertIsNone(bash)
            self.assertIn(candidate, reason)
            self.assertIn("did not run a probe script", reason)
            expected = RuntimeError if os.name == "posix" else unittest.SkipTest
            with self.assertRaises(expected) as ctx:
                shells.usable_bash_or_skip()
        self.assertIn("no usable bash", str(ctx.exception))
        self.assertIn(candidate, str(ctx.exception))

    def test_probe_accepts_script_marker(self) -> None:
        result = command_result(0, stdout=f"{shells.PROBE_MARKER}\n".encode())
        with mock.patch("scripts.ci.tests.bash_test_support.run_command", return_value=result):
            self.assertIsNone(shells.bash_probe_failure("bash"))
            with mock.patch.object(shutil, "which", return_value="bash"):
                self.assertEqual(shells.probe_bash(), ("bash", ""))
                self.assertEqual(shells.usable_bash_or_skip(), "bash")

    def test_probe_rejects_zero_exit_without_marker(self) -> None:
        result = command_result(0)
        with mock.patch("scripts.ci.tests.bash_test_support.run_command", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("missing probe output", failure)

    def test_probe_keeps_nonzero_failure_with_marker(self) -> None:
        result = command_result(7, stdout=f"{shells.PROBE_MARKER}\n".encode())
        with mock.patch("scripts.ci.tests.bash_test_support.run_command", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("exit 7", failure)

    def test_probe_rejects_non_text_output(self) -> None:
        result = command_result(1, stdout=b"\x02\x90\x00\xff")
        with mock.patch("scripts.ci.tests.bash_test_support.run_command", return_value=result):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn("bytes of non-text output", failure)

    def test_probe_timeout_returns_reason(self) -> None:
        expired = CommandTimedOut(("bash", "probe.sh"), shells.PROBE_TIMEOUT_SECONDS, b"", b"")
        with mock.patch("scripts.ci.tests.bash_test_support.run_command", side_effect=expired):
            failure = shells.bash_probe_failure("bash")
        self.assertIsNotNone(failure)
        assert failure is not None
        self.assertIn(f"within {shells.PROBE_TIMEOUT_SECONDS}s", failure)

    @unittest.skipUnless(os.name == "posix", "a real bash probe contract applies to POSIX hosts")
    def test_posix_bash_probe_is_not_a_skip_and_failures_propagate(self) -> None:
        bash, reason = shells.probe_bash()
        self.assertIsNotNone(bash, reason)
        assert bash is not None
        with mock.patch.object(shutil, "which", return_value=bash):
            self.assertEqual(shells.usable_bash_or_skip(), bash)
        result = run_command(
            [bash, "-c", "exit 3"],
            allowed_executables=(bash,),
            capture_output=True,
            timeout_seconds=10,
        )
        self.assertEqual(result.returncode, 3)


if __name__ == "__main__":
    unittest.main()
