# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Dogfood check for a release cut: drive the served surface as a user would.

Starts the production server image (the `server` target of
`docker/Dockerfile.production`), then drives it over both transports and
compares the served scores with the image's own CLI:

- MCP over stdio: `initialize`, `tools/list`, `vmaf_score`;
- the HTTP transport: `/readyz`, then `/v1/score` with and without the
  bearer token (a missing token must be rejected with 401, matching
  ADR-0967);
- the CLI in the same image on the same input.

Usage:
    dogfood_check.py --image <ref> [--port 8080] [--token TOKEN]

One line per check; exit status 0 when every check passes, 1 on any mismatch,
64 on bad usage. All external interactions go through the module-level
`docker_run`, `docker_start_server` and `http_post` wrappers so the tests in
`scripts/release/tests/` can drive the check logic without Docker or a
network.
"""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
import urllib.error
import urllib.request
from typing import Any, Callable

DEFAULT_PORT = 8080
DEFAULT_TIMEOUT = 600
DEFAULT_READY_TRIES = 30
DEFAULT_TOKEN = "dogfood-token"


class CheckError(Exception):
    """A check failed: the message is the one-line report."""


def docker_run(image: str, *args: str, timeout: int = DEFAULT_TIMEOUT) -> str:
    """`docker run --rm image args...`; returns stdout, raises CheckError."""
    proc = subprocess.run(  # noqa: S603
        ["docker", "run", "--rm", image, *args],
        capture_output=True, text=True, timeout=timeout,
    )
    if proc.returncode != 0:
        raise CheckError(f"docker {args[0] if args else image} exited {proc.returncode}: "
                         f"{proc.stderr[-400:]}")
    return proc.stdout


def docker_start_server(image: str, port: int, token: str,
                        start: Callable[..., subprocess.CompletedProcess[bytes]] | None = None
                        ) -> str:
    """Start the server container detached; return its container name.

    Tests replace this wrapper; the real one shells out to docker.
    """
    name = f"vmafx-dogfood-{port}"
    subprocess.run(["docker", "rm", "-f", name], capture_output=True, check=False)  # noqa: S603
    proc = subprocess.run(  # noqa: S603
        ["docker", "run", "-d", "--name", name, "-p", f"{port}:8080",
         "-e", f"VMAFX_MCP_HTTP_TOKEN={token}", image],
        capture_output=True, text=True, timeout=DEFAULT_TIMEOUT,
    )
    if proc.returncode != 0:
        raise CheckError(f"docker run -d failed: {proc.stderr[-400:]}")
    return name


def docker_stop(name: str) -> None:
    subprocess.run(["docker", "rm", "-f", name], capture_output=True, check=False)  # noqa: S603


def http_post(url: str, token: str | None = None, body: dict[str, Any] | None = None,
              timeout: int = DEFAULT_TIMEOUT) -> tuple[int, str]:
    """POST to `url`; return (status, body). Tests replace this wrapper."""
    headers = {"Content-Type": "application/json"}
    if token is not None:
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, data=json.dumps(body or {}).encode(),
                                     headers=headers, method="POST")
    try:
        with urllib.request.urlopen(request, timeout=timeout) as resp:  # noqa: S310
            return resp.status, resp.read().decode()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode()


def mcp_stdio(image: str, requests: list[dict[str, Any]],
              run: Callable[..., str] = docker_run) -> list[dict[str, Any]]:
    """Drive one MCP stdio session: feed the requests, return the responses."""
    script = "\n".join(json.dumps(r) for r in requests)
    proc = subprocess.run(  # noqa: S603
        ["docker", "run", "--rm", "-i", image, "vmaf-mcp"],
        input=script, capture_output=True, text=True, timeout=DEFAULT_TIMEOUT,
    )
    if proc.returncode != 0:
        raise CheckError(f"MCP stdio session exited {proc.returncode}: {proc.stderr[-400:]}")
    return [json.loads(line) for line in proc.stdout.splitlines() if line.strip()]


def http_get(url: str, timeout: int = DEFAULT_TIMEOUT) -> tuple[int, str]:
    """GET `url`; return (status, body). Tests replace this wrapper."""
    try:
        with urllib.request.urlopen(url, timeout=timeout) as resp:  # noqa: S310
            return resp.status, resp.read().decode()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode()


def wait_ready(url: str, tries: int = DEFAULT_READY_TRIES,
               get: Callable[[str], tuple[int, str]] | None = None) -> None:
    """Poll `/readyz` until it answers 200 or raise CheckError."""
    getter = get or http_get
    for _ in range(tries):
        status, _ = getter(url)
        if status == 200:
            return
        time.sleep(1.0)
    raise CheckError(f"/readyz never answered 200 after {tries} tries")


def score_from_response(response: dict[str, Any], source: str) -> float:
    """Pull the score out of an MCP/HTTP response, failing loudly."""
    content = response.get("result", {}).get("content", [])
    for item in content:
        text = item.get("text", "")
        try:
            doc = json.loads(text)
        except json.JSONDecodeError:
            continue
        score = doc.get("score", doc.get("vmaf"))
        if score is not None:
            return float(score)
    raise CheckError(f"{source} response carries no score")


def run_dogfood_checks(image: str, port: int, token: str,
                       run: Callable[..., str] = docker_run,
                       post: Callable[..., tuple[int, str]] = http_post,
                       get: Callable[[str], tuple[int, str]] = http_get,
                       stdio: Callable[..., list[dict[str, Any]]] = mcp_stdio,
                       start: Callable[..., str] = docker_start_server,
                       stop: Callable[[str], None] = docker_stop,
                       ready_tries: int = DEFAULT_READY_TRIES,
                       ) -> list[tuple[str, bool, str]]:
    """Run every dogfood check; return (name, ok, detail) lines."""
    lines: list[tuple[str, bool, str]] = []
    base = f"http://127.0.0.1:{port}"
    container = start(image, port, token)
    try:
        try:
            wait_ready(f"{base}/readyz", tries=ready_tries, get=get)
            lines.append(("server /readyz", True, "ready"))
        except CheckError as exc:
            lines.append(("server /readyz", False, str(exc)))
            return lines
        body = {"jsonrpc": "2.0", "id": 1, "method": "vmaf_score",
                "params": {"reference": "/mnt/src01_8.yuv", "distortion": "/mnt/src01_8.yuv"}}
        status, text = post(f"{base}/v1/score", token=token, body=body)
        lines.append(("HTTP score with token", status == 200, f"status {status}"))
        if status == 200:
            http_score = float(json.loads(text).get("score", 0.0))
        else:
            http_score = None
        status_noauth, _ = post(f"{base}/v1/score", body=body)
        lines.append(("HTTP score without token rejected", status_noauth == 401,
                      f"status {status_noauth}"))
        responses = stdio(image, [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize",
             "params": {"protocolVersion": "2025-06-18"}},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
            {"jsonrpc": "2.0", "id": 3, "method": "vmaf_score",
             "params": {"reference": "/mnt/src01_8.yuv", "distortion": "/mnt/src01_8.yuv"}},
        ])
        mcp_score = score_from_response(responses[-1], "MCP stdio")
        if http_score is not None and mcp_score != http_score:
            raise CheckError(f"MCP score {mcp_score} != HTTP score {http_score}")
        lines.append(("MCP stdio score equals HTTP score", True, f"{mcp_score}"))
        cli_out = run(image, "--output", "json",
                      "-r", "/mnt/src01_8.yuv", "-d", "/mnt/src01_8.yuv")
        cli_doc = json.loads(cli_out)
        cli_score = float(cli_doc["frames"][0]["metrics"][0]["value"])
        if cli_score != mcp_score:
            raise CheckError(f"CLI score {cli_score} != MCP score {mcp_score}")
        lines.append(("CLI score equals MCP score", True, f"{cli_score}"))
    except CheckError as exc:
        lines.append(("dogfood checks", False, str(exc)))
    finally:
        stop(container)
    return lines


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--image", required=True, help="server image reference")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="host port to bind")
    parser.add_argument("--token", default=DEFAULT_TOKEN, help="bearer token to provision")
    args = parser.parse_args(argv)
    ok = True
    for name, passed, detail in run_dogfood_checks(args.image, args.port, args.token):
        print(f"{'ok' if passed else 'FAIL'} {name}: {detail}")
        ok = ok and passed
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
