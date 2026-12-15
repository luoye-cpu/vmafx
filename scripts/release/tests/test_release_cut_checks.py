# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Positive, negative and boundary cases for the release cut checks.

`upgrade_check` and `dogfood_check` are driven through their module-level
wrappers, so every case here runs without Docker or network access: a
matching pair passes, a planted score drift fails, a missing bearer token is
rejected, and the previous-release asset fetch refuses a bad digest, a
missing `models.tar.gz` and a missing tag.
"""
from __future__ import annotations

import io
import json
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))

from scripts.release import dogfood_check, upgrade_check  # noqa: E402


def cli_output(scores: list[float]) -> str:
    """A CLI --output json document with one metric per frame."""
    return json.dumps({"frames": [{"metrics": [{"name": "vmaf", "value": s}]}
                                  for s in scores]})


def mcp_response(score: float) -> dict:
    """An MCP vmaf_score response carrying the score in JSON content."""
    return {"result": {"content": [{"type": "text", "text": json.dumps({"score": score})}]}}


def make_model_tar(directory: Path, name: str = "models.tar.gz") -> Path:
    """Write a models.tar.gz carrying vmaf_v0.6.1.json into `directory`."""
    path = directory / name
    with tarfile.open(path, "w:gz") as tar:
        payload = json.dumps({"name": "vmaf_v0.6.1"}).encode()
        info = tarfile.TarInfo(name="vmaf_v0.6.1.json")
        info.size = len(payload)
        tar.addfile(info, io.BytesIO(payload))
    return path


class CompareScoresTest(unittest.TestCase):
    def test_matching_pair_passes_with_zero_difference(self) -> None:
        detail = upgrade_check.compare_scores([1.0, 2.0], [1.0, 2.0])
        self.assertEqual(detail, "2 frames, max difference 0")

    def test_frame_count_mismatch_fails(self) -> None:
        with self.assertRaises(upgrade_check.CheckError):
            upgrade_check.compare_scores([1.0], [1.0, 2.0])

    def test_planted_drift_fails(self) -> None:
        with self.assertRaisesRegex(upgrade_check.CheckError, "max frame difference"):
            upgrade_check.compare_scores([1.0, 2.0], [1.0, 2.5])


class ParseScoresTest(unittest.TestCase):
    def test_round_trip(self) -> None:
        self.assertEqual(upgrade_check.parse_scores(cli_output([3.0, 4.0])), [3.0, 4.0])

    def test_empty_output_fails(self) -> None:
        with self.assertRaisesRegex(upgrade_check.CheckError, "no per-frame scores"):
            upgrade_check.parse_scores(json.dumps({"frames": []}))


class FetchReleaseAssetsTest(unittest.TestCase):
    def release_body(self, names: list[str]) -> bytes:
        return json.dumps({"assets": [{"name": n, "browser_download_url": f"https://x/{n}"}
                                      for n in names]}).encode()

    def test_missing_models_tar_gz_fails(self) -> None:
        fetch = lambda url: self.release_body(["SHA256SUMS"])  # noqa: E731
        with self.assertRaisesRegex(upgrade_check.CheckError, "no models.tar.gz"):
            upgrade_check.fetch_release_assets("v9.9.9", "o/o", fetch=fetch)

    def test_no_release_fails(self) -> None:
        import urllib.error

        def fetch(url: str) -> bytes:
            raise urllib.error.HTTPError(url, 404, "not found", None, io.BytesIO(b"{}"))

        with self.assertRaisesRegex(upgrade_check.CheckError, "HTTP 404"):
            upgrade_check.fetch_release_assets("v9.9.9", "o/o", fetch=fetch)

    def test_digest_mismatch_fails(self) -> None:
        import hashlib

        model_payload = b"model-bytes"
        good = hashlib.sha256(model_payload).hexdigest()
        release_url = "https://api.github.com/repos/o/o/releases/tags/v9.9.9"
        body_map = {
            release_url: self.release_body(["models.tar.gz", "SHA256SUMS"]),
            "https://x/models.tar.gz": model_payload,
            "https://x/SHA256SUMS": f"{'0' * 64}  models.tar.gz\n".encode(),
        }
        fetch = lambda url: body_map.get(url, b"")  # noqa: E731
        with self.assertRaisesRegex(upgrade_check.CheckError, "digest mismatch"):
            upgrade_check.fetch_release_assets("v9.9.9", "o/o", fetch=fetch)


class ExtractModelTest(unittest.TestCase):
    def test_extracts_the_expected_model(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = make_model_tar(Path(tmp))
            out = Path(tmp) / "out"
            out.mkdir()
            model = upgrade_check.extract_model(archive, out)
            self.assertEqual(model.name, upgrade_check.EXPECTED_MODEL)
            self.assertTrue(model.exists())

    def test_extracts_the_client_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "cli.tar.gz"
            with tarfile.open(archive, "w:gz") as tar:
                payload = b"#!/bin/sh\necho vmafx 9.9\n"
                info = tarfile.TarInfo(name="bin/vmaf")
                info.size = len(payload)
                info.mode = 0o755
                tar.addfile(info, io.BytesIO(payload))
            out = Path(tmp) / "out"
            out.mkdir()
            client = upgrade_check.extract_previous_client(archive, out)
            self.assertEqual(client.name, "vmaf")
            self.assertTrue(client.exists())

    def test_missing_client_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "cli.tar.gz"
            with tarfile.open(archive, "w:gz") as tar:
                info = tarfile.TarInfo(name="lib/libvmaf.so.3")
                payload = b"\x7fELF"
                info.size = len(payload)
                tar.addfile(info, io.BytesIO(payload))
            out = Path(tmp) / "out"
            out.mkdir()
            with self.assertRaisesRegex(upgrade_check.CheckError, "does not contain"):
                upgrade_check.extract_previous_client(archive, out)


    def test_missing_model_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "models.tar.gz"
            with tarfile.open(archive, "w:gz") as tar:
                info = tarfile.TarInfo(name="other.json")
                payload = b"{}"
                info.size = len(payload)
                tar.addfile(info, io.BytesIO(payload))
            out = Path(tmp) / "out"
            out.mkdir()
            with self.assertRaisesRegex(upgrade_check.CheckError, "does not contain"):
                upgrade_check.extract_model(archive, out)


class RunUpgradeChecksTest(unittest.TestCase):
    def test_matching_pair_lines_are_ok(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            make_model_tar(Path(tmp))
            run = lambda img, *a, **k: cli_output([5.0, 6.0])  # noqa: E731
            lines = upgrade_check.run_upgrade_checks(Path(tmp), "new:img", run=run)
            self.assertTrue(all(ok for _, ok, _ in lines))
            self.assertIn(("reference pair scores match", True, "2 frames, max difference 0"),
                          [(n, o, d) for n, o, d in lines])

    def test_planted_drift_fails_the_score_line(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            make_model_tar(Path(tmp))
            import itertools

            outputs = itertools.cycle([cli_output([5.0, 6.0]), cli_output([5.0, 7.0])])
            run = lambda img, *a, **k: next(outputs)  # noqa: E731
            lines = upgrade_check.run_upgrade_checks(Path(tmp), "new:img", run=run)
            score_lines = [(n, o) for n, o, _ in lines if n == "reference pair scores match"]
            self.assertEqual(score_lines, [("reference pair scores match", False)])


class RunDogfoodChecksTest(unittest.TestCase):
    def fake_stack(self, http_score: float, mcp_score: float, cli_score: float,
                   http_status: int = 200, ready: int = 200):
        containers: list[str] = []

        def start(image: str, port: int, token: str) -> str:
            name = f"fake-{len(containers)}"
            containers.append(name)
            return name

        def stop(name: str) -> None:
            if name in containers:
                containers.remove(name)

        def get(url: str) -> tuple[int, str]:
            return ready, ""

        def post(url: str, token: str | None = None, body=None):
            if "v1/score" in url and token is None:
                return 401, "Unauthorized"
            return http_status, json.dumps({"score": http_score})

        def stdio(image: str, requests: list[dict]) -> list[dict]:
            return [mcp_response(mcp_score) for _ in requests]

        def run(image: str, *a, **k) -> str:
            return cli_output([cli_score])

        return start, stop, get, post, stdio, run, containers

    def lines(self, start, stop, get, post, stdio, run):
        return dogfood_check.run_dogfood_checks(
            "img:ref", 8080, "tok", run=run, post=post, get=get, stdio=stdio,
            start=start, stop=stop, ready_tries=1)

    def test_matching_surface_scores_pass(self) -> None:
        start, stop, get, post, stdio, run, containers = self.fake_stack(7.0, 7.0, 7.0)
        lines = self.lines(start, stop, get, post, stdio, run)
        ok_names = {n for n, ok, _ in lines if ok}
        self.assertIn("server /readyz", ok_names)
        self.assertIn("HTTP score with token", ok_names)
        self.assertIn("HTTP score without token rejected", ok_names)
        self.assertIn("MCP stdio score equals HTTP score", ok_names)
        self.assertIn("CLI score equals MCP score", ok_names)
        self.assertEqual(containers, [], "the server container must be cleaned up")

    def test_planted_score_drift_fails(self) -> None:
        start, stop, get, post, stdio, run, _ = self.fake_stack(7.0, 8.0, 8.0)
        lines = self.lines(start, stop, get, post, stdio, run)
        failed = [(n, d) for n, ok, d in lines if not ok]
        self.assertTrue(failed, "a score drift must fail a check")
        self.assertTrue(any("!= " in d for _, d in failed), lines)

    def test_missing_token_is_rejected(self) -> None:
        start, stop, get, post, stdio, run, _ = self.fake_stack(7.0, 7.0, 7.0)
        lines = self.lines(start, stop, get, post, stdio, run)
        rejected = [(n, ok) for n, ok, _ in lines if n == "HTTP score without token rejected"]
        self.assertEqual(rejected, [("HTTP score without token rejected", True)])

    def test_unready_server_fails_fast(self) -> None:
        start, stop, get, post, stdio, run, containers = self.fake_stack(7.0, 7.0, 7.0, ready=503)
        lines = self.lines(start, stop, get, post, stdio, run)
        self.assertIn(("server /readyz", False), [(n, ok) for n, ok, _ in lines])
        self.assertEqual(containers, [])


if __name__ == "__main__":
    unittest.main()
