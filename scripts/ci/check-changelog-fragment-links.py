#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Require a new changelog fragment to link tracked evidence.

Principle 8.29 asks root Markdown to document behavior with reproducible
commands and tracked evidence links.  The Unreleased block is rendered from
the fragments under ``changelog.d/``, so the fragment is the right place to
enforce the rule before the render copies an unlinked claim into CHANGELOG.md.

Only fragments added by the pull request are checked.  The accumulated
Unreleased block predates this gate, and rewriting it is a separate change;
existing fragments stay as they are.

Exit: 0 clean, 1 finding, 2 usage error.
"""

from __future__ import annotations

import argparse
import posixpath
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Sequence

FRAGMENT_ROOT = "changelog.d"
FRAGMENT_PARTS = 3
SECTIONS = frozenset({"added", "changed", "deprecated", "removed", "fixed", "security"})
FENCED_CODE = re.compile(r"(?ms)^[ \t]*(`{3,}|~{3,}).*?^[ \t]*\1[ \t]*$")
INLINE_CODE = re.compile(r"(`+)(.*?)\1", re.DOTALL)
HTML_COMMENT = re.compile(r"<!--.*?-->", re.DOTALL)
INLINE_LINK = re.compile(r"(?<!!)\[[^\]]*\]\(([^)]+)\)")
REFERENCE_LINK = re.compile(r"(?<!!)\[([^\]]*)\]\[([^\]]*)\]")
SHORTCUT_LINK = re.compile(r"(?<![!\]])\[([^\]\n]+)\](?!\s*(?:[\(\[]|:))")
REFERENCE_DEFINITION = re.compile(r"(?m)^[ \t]{0,3}\[([^\]]+)\]:[ \t]*(?:<([^>]+)>|(\S+))")
GIT = shutil.which("git")


def _git(root: Path, *args: str) -> subprocess.CompletedProcess[str]:
    if GIT is None:
        raise RuntimeError("git is not on PATH")
    return subprocess.run(  # noqa: S603 - fixed git argv in the checked repository
        [GIT, "-C", str(root), *args],
        check=False,
        capture_output=True,
        text=True,
    )


def _tracked_paths(root: Path) -> set[str]:
    result = _git(root, "ls-files", "-z")
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or "git ls-files failed")
    return {path for path in result.stdout.split("\0") if path}


def _new_fragments(root: Path, base_ref: str) -> list[str]:
    result = _git(
        root,
        "diff",
        "--name-only",
        "--diff-filter=A",
        "-z",
        f"{base_ref}...HEAD",
        "--",
        FRAGMENT_ROOT,
    )
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip() or f"cannot diff against {base_ref}")
    return sorted(path for path in result.stdout.split("\0") if _is_fragment(path))


def _is_fragment(relative: str) -> bool:
    parts = relative.split("/")
    if len(parts) != FRAGMENT_PARTS or parts[0] != FRAGMENT_ROOT or parts[1] not in SECTIONS:
        return False
    name = parts[2]
    return name.endswith(".md") and not name.startswith(".") and name != "_pre_fragment_legacy.md"


def _without_code(text: str) -> str:
    """Drop fenced blocks, inline code and HTML comments before link scanning."""
    text = FENCED_CODE.sub("", text)
    text = INLINE_CODE.sub("", text)
    return HTML_COMMENT.sub("", text)


def _normalize_label(label: str) -> str:
    return re.sub(r"\s+", " ", label.strip()).casefold()


def _reference_definitions(text: str) -> dict[str, str]:
    """Map reference labels to their destinations (first definition wins)."""
    definitions: dict[str, str] = {}
    for match in REFERENCE_DEFINITION.finditer(text):
        label = _normalize_label(match.group(1))
        target = match.group(2) or match.group(3) or ""
        if label and target and label not in definitions:
            definitions[label] = target
    return definitions


def _markdown_links(text: str) -> list[str]:
    """Return inline, full/collapsed and shortcut reference link destinations."""
    definitions = _reference_definitions(text)
    links = [_link_target(match) for match in INLINE_LINK.findall(text)]
    for text_label, reference_label in REFERENCE_LINK.findall(text):
        label = _normalize_label(reference_label or text_label)
        target = definitions.get(label)
        if target is not None:
            links.append(_link_target(target))
    for text_label in SHORTCUT_LINK.findall(text):
        target = definitions.get(_normalize_label(text_label))
        if target is not None:
            links.append(_link_target(target))
    return links


def _link_target(raw: str) -> str:
    raw = raw.strip()
    if raw.startswith("<") and ">" in raw:
        return raw[1 : raw.index(">")]
    return raw.split(maxsplit=1)[0] if raw else ""


def _candidate_paths(fragment: Path, root: Path, target: str) -> list[str]:
    """Return repository-relative paths to try for a Markdown link target.

    Fragments render at the repository root, so both ``docs/...`` and
    ``../../docs/...`` appear in existing fragments.  Try the render-root
    reading first, then the fragment-relative reading.
    """
    target = target.split("#", 1)[0].split("?", 1)[0].replace("\\", "/")
    if not target or target.startswith("#"):
        return []
    if target.lower().startswith(("http://", "https://", "mailto:", "www.")):
        return []
    if target.startswith("/"):
        # A leading slash is a site-root link, not a repository-relative path.
        return []

    candidates: list[str] = []
    normalized = posixpath.normpath(target)
    if normalized not in {"", ".", ".."} and not normalized.startswith("../"):
        candidates.append(normalized)

    try:
        relative = (fragment.parent / target).resolve().relative_to(root.resolve())
    except ValueError:
        pass
    else:
        candidates.append(relative.as_posix())

    unique: list[str] = []
    for candidate in candidates:
        if candidate not in unique:
            unique.append(candidate)
    return unique


def _is_tracked(candidate: str, tracked: set[str]) -> bool:
    return candidate in tracked


def _is_evidence(candidate: str, tracked: set[str]) -> bool:
    """A fragment cannot use itself or another fragment as its evidence."""
    if candidate in ("CHANGELOG.md", FRAGMENT_ROOT):
        return False
    if candidate.startswith(FRAGMENT_ROOT + "/"):
        return False
    return _is_tracked(candidate, tracked)


def _finding(path: Path, root: Path, tracked: set[str]) -> str | None:
    text = _without_code(path.read_text(encoding="utf-8"))
    links = _markdown_links(text)
    evidence = [
        target
        for target in links
        if any(
            _is_evidence(candidate, tracked) for candidate in _candidate_paths(path, root, target)
        )
    ]
    if evidence:
        return None
    relative = path.relative_to(root).as_posix()
    if not links:
        return f"{relative}: no Markdown link; link the tracked file, workflow, test or ADR it describes"
    return (
        f"{relative}: none of its links points at a tracked file, workflow, test or ADR "
        f"(checked {len(links)} link(s))"
    )


def check(root: Path, base_ref: str) -> list[str]:
    tracked = _tracked_paths(root)
    findings: list[str] = []
    for relative in _new_fragments(root, base_ref):
        path = root / relative
        if not path.is_file():
            findings.append(f"{relative}: added fragment is missing from the working tree")
            continue
        finding = _finding(path, root, tracked)
        if finding is not None:
            findings.append(finding)
    return findings


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parents[2],
        help="repository root (default: derived from this script)",
    )
    parser.add_argument(
        "--base-ref",
        required=True,
        help="base revision for the pull request diff, e.g. the base branch SHA",
    )
    args = parser.parse_args(argv)
    if not args.root.is_dir():
        print(f"check-changelog-fragment-links: root not found: {args.root}", file=sys.stderr)
        return 2

    try:
        findings = check(args.root, args.base_ref)
    except (OSError, RuntimeError) as exc:
        print(f"check-changelog-fragment-links: {exc}", file=sys.stderr)
        return 2

    if findings:
        print(
            "::error title=changelog fragment evidence::new fragments need a tracked evidence link",
            file=sys.stderr,
        )
        for finding in findings:
            print(f"  {finding}", file=sys.stderr)
        return 1

    print("check-changelog-fragment-links: OK (no unlinked new fragments)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
