#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Select the comparison base for pre-push checks.

Pre-push checks used to compare every branch with ``origin/master``. A maintenance
branch tracking its own release branch should compare with that release branch
instead. The branch's configured upstream target is therefore the comparison base
when it is unambiguous, resolved locally and has a merge base with ``HEAD``.
Anything else keeps ``origin/master`` and writes the reason to stderr so the log
shows which base was used and why.
"""

from __future__ import annotations

import os
import shutil
import sys
from collections.abc import Callable, Mapping
from pathlib import Path

from scripts.lib.safe_subprocess import run as run_command

FALLBACK_BASE = "origin/master"
GIT_TIMEOUT_SECONDS = 60.0


def _git(
    root: Path,
    args: tuple[str, ...],
    env: Mapping[str, str],
) -> tuple[int, str, str]:
    """Run a read-only Git command and return ``(returncode, stdout, stderr)``."""
    git = shutil.which("git", path=env.get("PATH"))
    if git is None:
        raise RuntimeError("git executable not found on PATH")
    child_env = {key: value for key, value in env.items() if not key.startswith("GIT_")}
    result = run_command(
        [git, "-C", str(root), *args],
        allowed_executables=(git,),
        env=child_env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
        timeout_seconds=GIT_TIMEOUT_SECONDS,
    )
    return result.returncode, result.stdout, result.stderr


def _normalize_branch(value: str) -> str:
    """Strip surrounding whitespace and an optional ``refs/heads/`` prefix."""
    branch = value.strip()
    if branch.startswith("refs/heads/"):
        branch = branch[len("refs/heads/") :]
    return branch


def _pushed_branch(root: Path, env: Mapping[str, str]) -> tuple[str | None, str | None]:
    """Return ``(local_branch, problem)`` for the ref currently being pushed."""
    local_branch = env.get("PRE_COMMIT_LOCAL_BRANCH")
    if local_branch is not None:
        if not local_branch.strip():
            return None, "no local branch for the pushed ref"
        branch = _normalize_branch(local_branch)
        if not branch or branch.startswith("refs/"):
            return None, "the pushed ref is not a local branch"
        return branch, None
    status, stdout, _ = _git(root, ("symbolic-ref", "--quiet", "--short", "HEAD"), env)
    branch = stdout.strip()
    if status != 0 or not branch:
        return None, "detached HEAD has no local branch to compare"
    return branch, None


def _config_values(root: Path, branch: str, key: str, env: Mapping[str, str]) -> list[str]:
    """Return every configured value of ``branch.<branch>.<key>``."""
    status, stdout, _ = _git(root, ("config", "--get-all", f"branch.{branch}.{key}"), env)
    if status != 0:
        return []
    return [line.strip() for line in stdout.splitlines() if line.strip()]


def _upstream_target(
    root: Path, branch: str, env: Mapping[str, str]
) -> tuple[str | None, str | None]:
    """Return ``(upstream_ref, problem)`` for ``branch``'s configured upstream."""
    remotes = _config_values(root, branch, "remote", env)
    merges = _config_values(root, branch, "merge", env)
    if not remotes and not merges:
        return None, f"target unknown: branch '{branch}' has no upstream"
    if len(remotes) != 1 or len(merges) != 1:
        return (
            None,
            f"target ambiguous: branch '{branch}' has {len(remotes)} upstream "
            f"remote(s) and {len(merges)} merge ref(s)",
        )
    status, stdout, _ = _git(
        root,
        ("for-each-ref", "--format=%(upstream)", f"refs/heads/{branch}"),
        env,
    )
    upstream = stdout.strip()
    if status == 0 and upstream:
        return upstream, None
    remote = remotes[0]
    merge = merges[0]
    if remote == "." and merge.startswith("refs/heads/"):
        return merge, None
    if remote != "." and merge.startswith("refs/heads/"):
        short = merge[len("refs/heads/") :]
        if short:
            return f"refs/remotes/{remote}/{short}", None
    return (
        None,
        f"target unknown: upstream of branch '{branch}' does not resolve locally",
    )


def _display_ref(root: Path, upstream: str, env: Mapping[str, str]) -> str:
    """Return a short human-readable name for ``upstream`` when Git can supply one."""
    status, stdout, _ = _git(root, ("rev-parse", "--abbrev-ref", upstream), env)
    display = stdout.strip()
    if status == 0 and display and display != "HEAD":
        return display
    return upstream


def resolve_push_base(
    root: Path | str,
    *,
    env: Mapping[str, str] | None = None,
    log: Callable[[str], None] | None = None,
) -> str:
    """Return the comparison base ref for a push from ``root``.

    The local branch's configured upstream is used only when it names a single
    local branch target (or remote branch) that resolves to a commit with a merge
    base against ``HEAD``. Otherwise ``origin/master`` is kept and the reason is
    written through ``log`` (stderr by default).
    """
    initial_root = Path(root)
    environ: Mapping[str, str] = os.environ if env is None else env

    def write_log(message: str) -> None:
        if log is not None:
            log(message)
        else:
            print(message, file=sys.stderr)

    def fallback(reason: str) -> str:
        write_log(f"push-base: {reason}; keeping {FALLBACK_BASE}")
        return FALLBACK_BASE

    try:
        status, stdout, _ = _git(initial_root, ("rev-parse", "--show-toplevel"), environ)
        repo_root = Path(stdout.strip()) if status == 0 and stdout.strip() else initial_root
        branch, problem = _pushed_branch(repo_root, environ)
        if problem is not None or branch is None:
            return fallback(problem or "no local branch")
        upstream, problem = _upstream_target(repo_root, branch, environ)
        if problem is not None or upstream is None:
            return fallback(problem or "target unknown")
        status, _, _ = _git(
            repo_root, ("rev-parse", "--verify", "--quiet", f"{upstream}^{{commit}}"), environ
        )
        if status != 0:
            display = upstream.removeprefix("refs/remotes/").removeprefix("refs/heads/")
            return fallback(
                f"target unknown: upstream '{display}' of branch '{branch}' does not resolve"
            )
        status, stdout, _ = _git(repo_root, ("merge-base", upstream, "HEAD"), environ)
        if status != 0 or not stdout.strip():
            display = _display_ref(repo_root, upstream, environ)
            return fallback(
                f"target unknown: upstream '{display}' of branch '{branch}' has no merge base with HEAD"
            )
        return _display_ref(repo_root, upstream, environ)
    except Exception as exc:
        return fallback(f"target unknown: {exc}")


__all__ = ["FALLBACK_BASE", "resolve_push_base"]
