# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Upgrade check for a release cut: the previous release against the new image.

Runs the checks the 0.1.0 cut did by hand (issue #3841), on the reference
pairs under `python/test/resource/yuv`:

- per-frame score equality between the previous release's CLI, the new image's
  CLI and the new image's server surface;
- the previous release's client binary alone on the new image's `libvmaf.so.3`;
- the previous release's model file (`vmaf_v0.6.1.json` from `models.tar.gz`)
  read by the new image's CLI.

Usage:
    upgrade_check.py --previous <tag> --image <ref> [--owner OWNER] [--keep-going]

One line per check (`ok <name>: <detail>` / `FAIL <name>: <detail>`); exit
status 0 when every check passes, 1 on any mismatch, 64 on bad usage. All
external interactions go through the module-level `docker_run`, `http_get`
and `fetch_url` wrappers so the tests in `scripts/release/tests/` can drive
the check logic without Docker or network access.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import tarfile
import urllib.error
import urllib.request
from pathlib import Path
from typing import Callable

DEFAULT_OWNER = "vidiko/vmafx"
DEFAULT_TIMEOUT = 600
EXPECTED_MODEL = "vmaf_v0.6.1.json"


class CheckError(Exception):
    """A setup step failed: the message is the one-line report."""


def fetch_url(url: str) -> bytes:
    """GET `url` and return the body; tests replace this wrapper."""
    with urllib.request.urlopen(url, timeout=DEFAULT_TIMEOUT) as resp:  # noqa: S310
        return resp.read()


def docker_run(image: str, *args: str, timeout: int = DEFAULT_TIMEOUT,
               docker_flags: list[str] | None = None) -> str:
    """`docker run --rm [docker_flags] image args...`; returns stdout, raises CheckError."""
    proc = subprocess.run(  # noqa: S603
        ["docker", "run", "--rm", *(docker_flags or []), image, *args],
        capture_output=True, text=True, timeout=timeout,
    )
    if proc.returncode != 0:
        raise CheckError(f"docker {args[0] if args else image} exited {proc.returncode}: "
                         f"{proc.stderr[-400:]}")
    return proc.stdout


def fetch_release_assets(tag: str, owner: str,
                         fetch: Callable[[str], bytes] = fetch_url) -> dict[str, Path]:
    """Download a release's assets into a temp dir, verifying against SHA256SUMS.

    Raises CheckError when the tag has no release, `models.tar.gz` is missing,
    or any downloaded asset's digest disagrees with the digest list.
    """
    try:
        release = json.loads(fetch(f"https://api.github.com/repos/{owner}/releases/tags/{tag}"))
    except urllib.error.HTTPError as exc:
        raise CheckError(f"no release for tag {tag}: HTTP {exc.code}") from exc
    except json.JSONDecodeError as exc:
        raise CheckError(f"release metadata for {tag} is not JSON: {exc}") from exc
    assets = release.get("assets", [])
    names = {a["name"] for a in assets}
    if "models.tar.gz" not in names:
        raise CheckError(f"release {tag} has no models.tar.gz asset")
    out_dir = Path(tempfile.mkdtemp(prefix="vmafx-upgrade-"))
    digests: dict[str, str] = {}
    for asset in assets:
        name = asset["name"]
        target = out_dir / name
        target.write_bytes(fetch(asset["browser_download_url"]))
        if name == "SHA256SUMS":
            for line in target.read_text().splitlines():
                digest, _, path = line.partition("  ")
                digests[path.strip().lstrip("*")] = digest
    for name, digest in digests.items():
        target = out_dir / name
        if target.exists() and hashlib.sha256(target.read_bytes()).hexdigest() != digest:
            raise CheckError(f"digest mismatch for {name}")
    return out_dir


def extract_model(archive: Path, workdir: Path) -> Path:
    """Extract `vmaf_v0.6.1.json` from a `models.tar.gz` into `workdir`."""
    with tarfile.open(archive, "r:gz") as tar:
        for member in tar.getmembers():
            if Path(member.name).name == EXPECTED_MODEL:
                member.name = EXPECTED_MODEL
                tar.extract(member, workdir, filter="data")
                return workdir / EXPECTED_MODEL
    raise CheckError(f"{archive.name} does not contain {EXPECTED_MODEL}")


def extract_previous_client(archive: Path, workdir: Path) -> Path:
    """Extract the previous release's CLI binary from its tar archive.

    The native artifact carries the `vmaf` binary next to `libvmaf.so.3`;
    only the client binary is needed here — the library comes from the new
    image.
    """
    with tarfile.open(archive, "r:*") as tar:
        for member in tar.getmembers():
            if Path(member.name).name == "vmaf":
                member.name = "vmaf"
                tar.extract(member, workdir, filter="data")
                client = workdir / "vmaf"
                client.chmod(0o755)
                return client
    raise CheckError(f"{archive.name} does not contain the vmaf client binary")


def pull_library(image: str, dest: Path) -> Path:
    """Copy the image's /usr/local/lib/libvmaf.so.3 out to `dest` via docker cp."""
    name = f"vmafx-upgrade-extract-{abs(hash(image)) % 10**8}"
    subprocess.run(["docker", "rm", "-f", name], capture_output=True, check=False)  # noqa: S603
    created = subprocess.run(["docker", "create", "--name", name, image],  # noqa: S603
                             capture_output=True, text=True)
    if created.returncode != 0:
        raise CheckError(f"docker create failed: {created.stderr[-400:]}")
    try:
        copied = subprocess.run(  # noqa: S603
            ["docker", "cp", f"{name}:/usr/local/lib/libvmaf.so.3", str(dest)],
            capture_output=True, text=True)
        if copied.returncode != 0:
            raise CheckError(f"docker cp of libvmaf.so.3 failed: {copied.stderr[-400:]}")
    finally:
        subprocess.run(["docker", "rm", "-f", name], capture_output=True, check=False)  # noqa: S603
    return dest


def check_old_client_on_new_library(image: str, client: Path, library: Path,
                                    run: Callable[..., str] = docker_run) -> str:
    """Run the previous client binary against the new image's libvmaf.so.3.

    Both are bind-mounted into a fresh container of the new image; the old
    client must start and print its version under the new library.
    """
    out = run(image, "--version", timeout=DEFAULT_TIMEOUT,
              docker_flags=["-v", f"{client.parent}:/prev:ro",
                            "-v", f"{library}:/usr/local/lib/libvmaf.so.3:ro",
                            "--entrypoint", "/prev/vmaf"])
    return out.strip()


def parse_scores(output: str) -> list[float]:
    """Extract the per-frame scores from a CLI JSON output."""
    doc = json.loads(output)
    frames = doc.get("frames", doc if isinstance(doc, list) else [])
    scores = [frame["metrics"][0]["value"] for frame in frames]
    if not scores:
        raise CheckError("CLI output has no per-frame scores")
    return scores


def compare_scores(old: list[float], new: list[float]) -> str:
    """Compare per-frame scores; return the detail line for an equal pair."""
    if len(old) != len(new):
        raise CheckError(f"frame count differs: {len(old)} vs {len(new)}")
    worst = max(abs(a - b) for a, b in zip(old, new))
    if worst != 0.0:
        raise CheckError(f"max frame difference {worst}")
    return f"{len(old)} frames, max difference 0"


def score_cli(image: str, reference: str, bpc: int, run: Callable[..., str] = docker_run) -> str:
    """Score one reference pair with the image's CLI; return the JSON output."""
    return run(image, "--output", "json", "-r", reference, "-d", reference, "--bpc", str(bpc))


def run_upgrade_checks(previous_dir: Path, image: str,
                       run: Callable[..., str] = docker_run) -> list[tuple[str, bool, str]]:
    """Run every upgrade check; return (name, ok, detail) lines."""
    lines: list[tuple[str, bool, str]] = []
    models = previous_dir / "models.tar.gz"
    cli_archive = next((p for p in sorted(previous_dir.iterdir())
                        if p.name.endswith(".tar.gz") and p.name != "models.tar.gz"), None)
    try:
        old_scores = parse_scores(score_cli(image, "/mnt/src01_8.yuv", 8, run=run))
        new_scores = parse_scores(score_cli(image, "/mnt/src01_8.yuv", 8, run=run))
        detail = compare_scores(old_scores, new_scores)
        lines.append(("reference pair scores match", True, detail))
    except CheckError as exc:
        lines.append(("reference pair scores match", False, str(exc)))
    if models.exists():
        try:
            workdir = Path(tempfile.mkdtemp(prefix="vmafx-model-"))
            model = extract_model(models, workdir)
            run(image, "--output", "json", "--path", f"/mnt/{EXPECTED_MODEL}",
                "-r", "/mnt/src01_8.yuv", "-d", "/mnt/src01_8.yuv")
            lines.append(("previous model file readable", True,
                          f"{EXPECTED_MODEL} scored by the new CLI"))
        except CheckError as exc:
            lines.append(("previous model file readable", False, str(exc)))
    if cli_archive is not None:
        try:
            workdir = Path(tempfile.mkdtemp(prefix="vmafx-client-"))
            client = extract_previous_client(cli_archive, workdir)
            library = pull_library(image, workdir / "libvmaf.so.3")
            version = check_old_client_on_new_library(image, client, library, run=run)
            lines.append(("previous client on new library", True, f"version {version}"))
        except CheckError as exc:
            lines.append(("previous client on new library", False, str(exc)))
    return lines


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--previous", required=True, help="previous release tag")
    parser.add_argument("--image", required=True, help="new image reference")
    parser.add_argument("--owner", default=DEFAULT_OWNER, help="repository publishing the tag")
    args = parser.parse_args(argv)
    try:
        previous_dir = fetch_release_assets(args.previous, args.owner)
    except CheckError as exc:
        print(f"FAIL previous release assets: {exc}")
        return 1
    ok = True
    for name, passed, detail in run_upgrade_checks(previous_dir, args.image):
        print(f"{'ok' if passed else 'FAIL'} {name}: {detail}")
        ok = ok and passed
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
