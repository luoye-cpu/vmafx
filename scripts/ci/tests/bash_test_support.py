#!/usr/bin/env python3
# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Probe a host bash before a test runs shell scripts through it.

On Windows ``shutil.which("bash")`` can return ``C:\\Windows\\System32\\bash.exe``,
the WSL launcher. Without an installed distribution it exits nonzero and writes
UTF-16 diagnostics, so its name on PATH does not make it a usable interpreter
for the POSIX fixtures. Run a small script before using bash; skip with the
probe reason when it cannot run one.
"""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

PROBE_MARKER = "vmafx-bash-probe-ok"
PROBE_TIMEOUT_SECONDS = 10


def _output_excerpt(data: bytes) -> str:
    """Return one printable line from captured bytes, or a byte-count placeholder."""
    if not data:
        return ""
    text = data.decode("utf-8", errors="replace").replace("\x00", " ").strip()
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines:
        return ""
    first = lines[0]
    if "\ufffd" in first or any(ord(char) < 32 for char in first):
        return f"{len(data)} bytes of non-text output"
    return first[:160]


def bash_probe_failure(candidate: str) -> str | None:
    """Return why ``candidate`` cannot run a small script, or None when it works."""
    with tempfile.TemporaryDirectory(prefix="bash-probe-") as directory:
        script = Path(directory) / "probe.sh"
        script.write_text(f"printf '%s\\n' {PROBE_MARKER}\n", encoding="utf-8", newline="\n")
        try:
            result = subprocess.run(  # noqa: S603 - candidate comes from PATH or a test fake
                [candidate, str(script)],
                capture_output=True,
                check=False,
                stdin=subprocess.DEVNULL,
                timeout=PROBE_TIMEOUT_SECONDS,
            )
        except subprocess.TimeoutExpired:
            return f"{candidate} did not run the probe script within {PROBE_TIMEOUT_SECONDS}s"
        except OSError as error:
            return f"{candidate} could not be executed: {error}"
    stdout = result.stdout.decode("utf-8", errors="replace").strip()
    if result.returncode == 0 and stdout == PROBE_MARKER:
        return None
    detail = f"exit {result.returncode}"
    output = _output_excerpt(result.stdout or result.stderr)
    if output:
        detail += f", output: {output}"
    if result.returncode == 0:
        detail = f"missing probe output ({detail})"
    return f"{candidate} did not run a probe script ({detail})"


def probe_bash() -> tuple[str | None, str]:
    """Return ``(path, "")`` for a bash that runs a script, else ``(None, reason)``."""
    candidate = shutil.which("bash")
    if candidate is None:
        return None, "bash not on PATH"
    failure = bash_probe_failure(candidate)
    if failure is not None:
        return None, failure
    return candidate, ""


def usable_bash_or_skip() -> str:
    """Return a probed bash path or raise :class:`unittest.SkipTest` with the reason."""
    bash, reason = probe_bash()
    if bash is None:
        raise unittest.SkipTest(f"no usable bash: {reason}")
    return bash
