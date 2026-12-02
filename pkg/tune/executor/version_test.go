// Copyright 2026 Lusoris
// SPDX-License-Identifier: EUPL-1.2

package executor

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
)

// writeScoreReport writes the JSON report the scoring driver reads, carrying
// whatever top-level version the case needs. A piped run has no banner on
// stderr, which is the condition #3733 is about.
func writeScoreReport(t *testing.T, argv []string, version any) {
	t.Helper()
	for i, a := range argv {
		if a != "--output" || i+1 >= len(argv) {
			continue
		}
		payload := map[string]any{
			"pooled_metrics": map[string]any{
				"vmaf": map[string]any{"mean": 91.5},
			},
		}
		if version != nil {
			payload["version"] = version
		}
		raw, err := json.Marshal(payload)
		if err != nil {
			t.Fatalf("marshal report: %v", err)
		}
		if err := os.WriteFile(argv[i+1], raw, 0o600); err != nil {
			t.Fatalf("write report: %v", err)
		}
	}
}

func scoreRequest(t *testing.T) ScoreRequest {
	t.Helper()
	dir := t.TempDir()
	return ScoreRequest{
		Reference: filepath.Join(dir, "ref.yuv"),
		Distorted: filepath.Join(dir, "dist.yuv"),
		Width:     320,
		Height:    240,
		PixFmt:    "yuv420p",
	}
}

// TestRunScoreReadsVersionFromReport is the regression the issue is named for:
// a piped run has no stderr banner, so the version must come from the JSON
// report the binary writes. The runner fails the test if it is asked to probe.
func TestRunScoreReadsVersionFromReport(t *testing.T) {
	t.Parallel()

	const want = "v1.0.0-rc.3-858-g7a1f53bbca"
	run := func(_ context.Context, argv []string) (CommandResult, error) {
		if len(argv) > 1 && argv[1] == "--version" {
			t.Fatal("the probe must not run when the report carries a version")
		}
		writeScoreReport(t, argv, want)
		return CommandResult{Stderr: "", ExitCode: 0}, nil
	}

	got := RunScore(context.Background(), scoreRequest(t), "vmaf-report-test", t.TempDir(), run)
	if got.BinaryVersion != want {
		t.Errorf("binary version = %q, want %q", got.BinaryVersion, want)
	}
	if got.ExitStatus != 0 {
		t.Errorf("exit status = %d, want 0", got.ExitStatus)
	}
}

// TestRunScoreAcceptsVMAFXBanner pins the VMAFx spelling, which the old
// `VMAF version` pattern never matched even on a terminal.
func TestRunScoreAcceptsVMAFXBanner(t *testing.T) {
	t.Parallel()

	run := func(_ context.Context, argv []string) (CommandResult, error) {
		writeScoreReport(t, argv, nil)
		return CommandResult{Stderr: "VMAFX version 3.2.1 (precision=max)\n", ExitCode: 0}, nil
	}

	got := RunScore(context.Background(), scoreRequest(t), "vmaf-banner-test", t.TempDir(), run)
	if got.BinaryVersion != "3.2.1" {
		t.Errorf("binary version = %q, want 3.2.1", got.BinaryVersion)
	}
}

// TestRunScoreProbesVersionWhenNoReportExists covers the crash row: scoring
// failed before a report was written, so the `--version` probe supplies the
// value and the row records which binary actually ran.
func TestRunScoreProbesVersionWhenNoReportExists(t *testing.T) {
	t.Parallel()

	const want = "v1.0.0-rc.3-858-g7a1f53bbca"
	probes := 0
	run := func(_ context.Context, argv []string) (CommandResult, error) {
		if len(argv) > 1 && argv[1] == "--version" {
			probes++
			return CommandResult{Stderr: "VMAFX " + want + " (auto-backend, precision=max)\n"}, nil
		}
		return CommandResult{Stderr: "", ExitCode: 1}, nil
	}

	got := RunScore(context.Background(), scoreRequest(t), "vmaf-probe-test", t.TempDir(), run)
	if got.BinaryVersion != want {
		t.Errorf("binary version = %q, want %q", got.BinaryVersion, want)
	}
	if probes != 1 {
		t.Errorf("probe ran %d times, want 1", probes)
	}

	// A second failed row must reuse the cached probe.
	_ = RunScore(context.Background(), scoreRequest(t), "vmaf-probe-test", t.TempDir(), run)
	if probes != 1 {
		t.Errorf("probe ran %d times after a second row; it must be cached", probes)
	}
}

// TestRunScoreKeepsUnknownWhenNothingReportsAVersion pins the terminal case:
// no report, no banner, failing probe -> "unknown", not a fabricated value.
func TestRunScoreKeepsUnknownWhenNothingReportsAVersion(t *testing.T) {
	t.Parallel()

	run := func(_ context.Context, argv []string) (CommandResult, error) {
		if len(argv) > 1 && argv[1] == "--version" {
			return CommandResult{ExitCode: 1}, nil
		}
		return CommandResult{Stderr: "", ExitCode: 1}, nil
	}

	got := RunScore(context.Background(), scoreRequest(t), "vmaf-silent-test", t.TempDir(), run)
	if got.BinaryVersion != "unknown" {
		t.Errorf("binary version = %q, want unknown", got.BinaryVersion)
	}
}

// TestParseVMAFVersionText pins the three shapes `vmaf --version` can take
// plus the empty case.
func TestParseVMAFVersionText(t *testing.T) {
	t.Parallel()

	cases := []struct {
		name string
		text string
		want string
	}{
		{name: "stock bare version", text: "v1.0.0-rc.3-858-g7a1f53bbca\n", want: "v1.0.0-rc.3-858-g7a1f53bbca"},
		{name: "stock semver", text: "3.2.0\n", want: "3.2.0"},
		{name: "vmafx mode", text: "VMAFX v1.0.0-rc.3-858-g7a1f53bbca (auto-backend, precision=max)\n",
			want: "v1.0.0-rc.3-858-g7a1f53bbca"},
		{name: "banner form", text: "VMAFX version 3.2.1\n", want: "3.2.1"},
		{name: "leading noise", text: "warning: something\n3.1.0\n", want: "3.1.0"},
		{name: "empty", text: "", want: ""},
		{name: "no version", text: "usage: vmaf [options]\n", want: ""},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			if got := ParseVMAFVersionText(tc.text); got != tc.want {
				t.Errorf("ParseVMAFVersionText(%q) = %q, want %q", tc.text, got, tc.want)
			}
		})
	}
}

// TestVMAFVersionFromReportRejectsNonStrings keeps a malformed report from
// leaking a non-string type into the JSONL row.
func TestVMAFVersionFromReportRejectsNonStrings(t *testing.T) {
	t.Parallel()

	if got := VMAFVersionFromReport(map[string]any{"version": 3}); got != "" {
		t.Errorf("numeric version = %q, want empty", got)
	}
	if got := VMAFVersionFromReport(map[string]any{"version": "  3.2.1  "}); got != "3.2.1" {
		t.Errorf("padded version = %q, want 3.2.1", got)
	}
	if got := VMAFVersionFromReport(map[string]any{}); got != "" {
		t.Errorf("missing version = %q, want empty", got)
	}
}
