#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Exercise comparison-base selection for pre-push checks with real Git."""

from __future__ import annotations

import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from scripts.lib.new_scanner_findings import default_branch
from scripts.lib.push_base import FALLBACK_BASE, resolve_push_base
from scripts.lib.safe_subprocess import run as run_command

SCRIPT = Path(__file__).resolve()
ROOT = SCRIPT.parents[2]
CLI = SCRIPT.with_name("push-base.py")
CONFIG = ROOT / ".pre-commit-config.yaml"
GIT = shutil.which("git") or "/usr/bin/git"
FIXTURE_IDENTITY = {
    "GIT_AUTHOR_NAME": "Fixture",
    "GIT_AUTHOR_EMAIL": "fixture@example.invalid",
    "GIT_COMMITTER_NAME": "Fixture",
    "GIT_COMMITTER_EMAIL": "fixture@example.invalid",
}


def fixture_environment(**extra: str) -> dict[str, str]:
    """Return an isolated Git environment for temporary repositories."""
    environment = {
        key: value
        for key, value in os.environ.items()
        if not key.startswith(("GIT_", "PRE_COMMIT_"))
    }
    environment.update(
        GIT_CONFIG_NOSYSTEM="1",
        GIT_CONFIG_GLOBAL=os.devnull,
        **FIXTURE_IDENTITY,
        **extra,
    )
    return environment


class PushBaseTests(unittest.TestCase):
    """The resolver picks an upstream target when valid and falls back loudly."""

    def setUp(self) -> None:
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / "repo"
        self.root.mkdir()
        self.env = fixture_environment()
        self.git("init", "-q", "--initial-branch=master")
        self.git("remote", "add", "origin", "https://example.invalid/repo.git")
        self.write("README.md", "base\n")
        self.git("add", "README.md")
        self.git("commit", "-qm", "base")
        self.git("update-ref", "refs/remotes/origin/master", "HEAD")
        self.git("config", "user.name", "Fixture")
        self.git("config", "user.email", "fixture@example.invalid")

    def git(self, *args: str) -> str:
        """Run Git in the fixture and return stdout."""
        result = run_command(
            [GIT, *args],
            allowed_executables=(GIT,),
            cwd=self.root,
            env=self.env,
            capture_output=True,
            text=True,
            check=True,
            timeout_seconds=60,
        )
        return result.stdout

    def write(self, relative: str, content: str) -> None:
        """Write a file under the fixture repository."""
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def configure_upstream(self, branch: str, remote: str, merge: str) -> None:
        """Configure branch.<branch>.remote and branch.<branch>.merge."""
        self.git("config", f"branch.{branch}.remote", remote)
        self.git("config", f"branch.{branch}.merge", merge)

    def create_maintenance_branch(self) -> str:
        """Create maintenance/release-0.1.x from a release branch ahead of master."""
        self.git("switch", "-qc", "release-0.1.x")
        self.write("release_only.txt", "release change\n")
        self.git("add", "release_only.txt")
        self.git("commit", "-qm", "release change")
        self.git("update-ref", "refs/remotes/origin/release-0.1.x", "HEAD")
        self.git("switch", "-qc", "maintenance/release-0.1.x")
        self.write("maintenance_only.txt", "maintenance change\n")
        self.git("add", "maintenance_only.txt")
        self.git("commit", "-qm", "maintenance change")
        self.configure_upstream("maintenance/release-0.1.x", "origin", "refs/heads/release-0.1.x")
        return "maintenance/release-0.1.x"

    def test_branch_without_upstream_keeps_master_and_logs_reason(self) -> None:
        """No configured upstream keeps origin/master and says why in the log."""
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, FALLBACK_BASE)
        self.assertTrue(messages)
        self.assertIn("target unknown", messages[-1])
        self.assertIn("no upstream", messages[-1])
        self.assertIn(FALLBACK_BASE, messages[-1])

    def test_branch_tracking_release_branch_uses_release_base(self) -> None:
        """A maintenance branch tracking a release branch compares with that branch."""
        self.create_maintenance_branch()
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, "origin/release-0.1.x")
        self.assertEqual(messages, [])

    def test_pushed_branch_from_environment_is_used_for_detached_head(self) -> None:
        """Detached HEAD pushes still select the branch named by pre-commit."""
        branch = self.create_maintenance_branch()
        self.git("switch", "--detach", "HEAD")
        environment = dict(self.env)
        environment["PRE_COMMIT_LOCAL_BRANCH"] = branch
        messages: list[str] = []
        base = resolve_push_base(self.root, env=environment, log=messages.append)
        self.assertEqual(base, "origin/release-0.1.x")
        self.assertEqual(messages, [])

    def test_detached_head_without_pushed_branch_keeps_master_and_logs(self) -> None:
        """A detached HEAD with no pushed branch has an unknown target."""
        self.create_maintenance_branch()
        self.git("switch", "--detach", "HEAD")
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, FALLBACK_BASE)
        self.assertIn("detached HEAD", messages[-1])
        self.assertIn(FALLBACK_BASE, messages[-1])

    def test_ambiguous_upstream_keeps_master_and_logs_reason(self) -> None:
        """Multiple configured upstream values are ambiguous and keep master."""
        self.configure_upstream("master", "origin", "refs/heads/master")
        self.git("config", "--add", "branch.master.remote", "fork")
        self.git("config", "--add", "branch.master.merge", "refs/heads/other")
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, FALLBACK_BASE)
        self.assertIn("target ambiguous", messages[-1])
        self.assertIn(FALLBACK_BASE, messages[-1])

    def test_unresolvable_upstream_keeps_master_and_logs_reason(self) -> None:
        """An upstream ref missing from local refs is unknown and keeps master."""
        self.configure_upstream("master", "origin", "refs/heads/release-0.1.x")
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, FALLBACK_BASE)
        self.assertIn("does not resolve", messages[-1])
        self.assertIn(FALLBACK_BASE, messages[-1])

    def test_upstream_without_merge_base_keeps_master_and_logs_reason(self) -> None:
        """An upstream with no merge base with HEAD keeps master and logs it."""
        self.git("switch", "--orphan", "orphan")
        self.write("orphan.txt", "orphan\n")
        self.git("add", "-A")
        self.git("commit", "-qm", "orphan")
        self.configure_upstream("orphan", "origin", "refs/heads/master")
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, FALLBACK_BASE)
        self.assertIn("no merge base", messages[-1])
        self.assertIn(FALLBACK_BASE, messages[-1])

    def test_local_upstream_uses_local_branch(self) -> None:
        """A branch tracking a local branch compares with that local branch."""
        self.git("branch", "release-local")
        self.git("branch", "maintenance-local")
        self.git("switch", "-q", "maintenance-local")
        self.configure_upstream("maintenance-local", ".", "refs/heads/release-local")
        messages: list[str] = []
        base = resolve_push_base(self.root, env=self.env, log=messages.append)
        self.assertEqual(base, "release-local")
        self.assertEqual(messages, [])

    def test_scanner_default_branch_uses_upstream_target(self) -> None:
        """Scanner comparison hooks use the same selected base as other pre-push hooks."""
        self.create_maintenance_branch()
        self.assertEqual(default_branch(GIT, self.root), "origin/release-0.1.x")

    def test_cli_prints_release_base_for_maintenance_branch(self) -> None:
        """The hook-facing CLI prints the selected base and no fallback log."""
        self.create_maintenance_branch()
        result = run_command(
            [sys.executable, str(CLI)],
            allowed_executables=(sys.executable,),
            cwd=self.root,
            env=self.env,
            capture_output=True,
            text=True,
            check=True,
            timeout_seconds=60,
        )
        self.assertEqual(result.stdout.strip(), "origin/release-0.1.x")
        self.assertEqual(result.stderr, "")

    def test_cli_prints_master_and_logs_fallback_for_unknown_target(self) -> None:
        """The hook-facing CLI falls back to master with a stderr reason."""
        result = run_command(
            [sys.executable, str(CLI)],
            allowed_executables=(sys.executable,),
            cwd=self.root,
            env=self.env,
            capture_output=True,
            text=True,
            check=True,
            timeout_seconds=60,
        )
        self.assertEqual(result.stdout.strip(), FALLBACK_BASE)
        self.assertIn("push-base:", result.stderr)
        self.assertIn("target unknown", result.stderr)

    def test_pre_push_entries_resolve_the_base_at_push_time(self) -> None:
        """Hook entries that compared with origin/master now resolve the base."""
        text = CONFIG.read_text(encoding="utf-8")
        for script in (
            "scripts/ci/check-dco.py --merge-base",
            "scripts/ci/run_affected_suites.py --focused --merge-base",
            "scripts/ci/check_exit_code_only_tests.py --changed-against",
        ):
            matching = [line for line in text.splitlines() if script in line]
            self.assertEqual(len(matching), 1, script)
            self.assertIn("$(python3 scripts/git-hooks/push-base.py)", matching[0])
            self.assertNotIn("origin/master", matching[0])


if __name__ == "__main__":
    unittest.main()
