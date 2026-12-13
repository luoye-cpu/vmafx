# Copyright 2026 Lusoris
# SPDX-License-Identifier: EUPL-1.2
"""Grain tuning profiles #3171 / #3176: registry token to codec argv."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest

_HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(_HERE.parent / "src"))

from vmaftune.bisect import _bisect_encode_request, bisect_target_vmaf
from vmaftune.codec_adapters import get_adapter
from vmaftune.encode import EncodeRequest, build_ffmpeg_command
from vmaftune.encoder_runtime import parse_encoder_runtime_token
from vmaftune.ladder import _default_sampler_preset


@pytest.mark.parametrize("adapter", ["libx264", "libx265"])
def test_grain_variant_builds_tune_grain_argv(adapter: str) -> None:
    spec = parse_encoder_runtime_token(f"{adapter}@grain")
    req = EncodeRequest(
        source=Path("ref.yuv"),
        width=1920,
        height=1080,
        pix_fmt="yuv420p",
        framerate=24.0,
        encoder=adapter,
        preset="medium",
        crf=28,
        output=Path("out.mkv"),
        variant_codec_args=spec.codec_args,
    )
    cmd = build_ffmpeg_command(req, ffmpeg_bin="ffmpeg")
    assert cmd[cmd.index("-c:v") + 1] == adapter
    assert cmd[cmd.index("-crf") + 1] == "28"
    assert cmd[cmd.index("-tune") + 1] == "grain"
    assert cmd[-1] == "out.mkv"


@pytest.mark.parametrize("adapter", ["libx264", "libx265"])
def test_bisect_request_carries_variant_args(adapter: str) -> None:
    spec = parse_encoder_runtime_token(f"{adapter}@grain")
    req = _bisect_encode_request(
        Path("ref.yuv"),
        (get_adapter(adapter), spec.token, "medium", 28, Path("out.mkv")),
        (1920, 1080, "yuv420p", 24.0),
        (0.0, 0.0, 0, 0),
    )
    assert req.encoder == adapter
    assert req.variant_codec_args == ("-tune", "grain")


@pytest.mark.parametrize("adapter", ["libx264", "libx265"])
def test_plain_token_has_no_variant_args(adapter: str) -> None:
    spec = parse_encoder_runtime_token(adapter)
    assert spec.codec_args == ()


def test_planned_variant_fails_before_encode() -> None:
    result = bisect_target_vmaf(
        Path("missing.yuv"),
        "libx264@psy-rd",
        95.0,
        width=1920,
        height=1080,
    )
    assert result.ok is False
    assert "planned, not implemented" in result.error


def test_runtime_fork_has_no_codec_args() -> None:
    spec = parse_encoder_runtime_token("libsvtav1@svt-av1-hdr")
    assert spec.codec_args == ()


@pytest.mark.parametrize("adapter", ["libx264", "libx265"])
def test_ladder_default_preset_accepts_grain_token(adapter: str) -> None:
    assert _default_sampler_preset(f"{adapter}@grain") == "medium"
