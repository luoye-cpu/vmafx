#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Print the comparison base ref for pre-push checks.

The upstream target of the current branch is used when it is unambiguous and
resolves locally; otherwise ``origin/master`` is printed and the fallback reason
goes to stderr. Hook entries call this script before passing the result as their
base ref.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from scripts.lib.push_base import resolve_push_base


def main() -> int:
    """Print the selected base ref for the repository containing the current directory."""
    print(resolve_push_base(Path.cwd()))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
