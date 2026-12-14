//go:build apicompatgate

// SPDX-FileCopyrightText: 2026 lusoris <lusoris@pm.me>
//
// SPDX-License-Identifier: EUPL-1.2

package main

import (
	"context"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

// fixture commits a small history in dir and returns the shas of its commits:
//
//	A — B (master tip, the base branch moved on) — M (the merge ref, first parent B)
//	     \--------------------------------------/
//	The explicit base the workflow passes is A, the merge-base GitHub reports.
func fixtureCommits(t *testing.T, dir string) (mergeBase, masterTip, head string) {
	t.Helper()
	run := func(args ...string) string {
		t.Helper()
		cmd := exec.Command("git", args...)
		cmd.Dir = dir
		out, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s: %v: %s", strings.Join(args, " "), err, out)
		}
		return strings.TrimSpace(string(out))
	}
	config := []string{"-c", "user.name=apicompat", "-c", "user.email=apicompat@example.invalid", "-c", "commit.gpgSign=false"}
	run(append([]string{"init", "--quiet"}, dir)...)
	write := func(name, content string) {
		if err := os.WriteFile(filepath.Join(dir, name), []byte(content), 0o600); err != nil {
			t.Fatal(err)
		}
	}
	write("base.txt", "base\n")
	run(append(config[:2:2], "add", "--all")...)
	run(append(config[:2:2], "commit", "--quiet", "-m", "A")...)
	mergeBase = run("rev-parse", "HEAD")

	write("master.txt", "master removes pkg/tune\n")
	run(append(config[:2:2], "add", "--all")...)
	run(append(config[:2:2], "commit", "--quiet", "-m", "B: retire pkg/tune")...)
	masterTip = run("rev-parse", "HEAD")

	run("checkout", "--quiet", "-b", "pr")
	write("pr.txt", "a CI-only pull request\n")
	run(append(config[:2:2], "add", "--all")...)
	run(append(config[:2:2], "commit", "--quiet", "-m", "C: a CI rule")...)

	run("checkout", "--quiet", "master")
	run(append(config[:2:2], "merge", "--quiet", "--no-ff", "--no-edit", "pr")...)
	head = run("rev-parse", "HEAD")
	return mergeBase, masterTip, head
}

// The pull_request event's base.sha is the merge-base: behind the base branch once master
// moved on. The gate must compare from the merge ref's first parent, so master's own
// commits (the pkg/tune removal) stay out of the range.
func TestResolveRepositoryOnAMergeRefComparesFromTheFirstParent(t *testing.T) {
	dir := t.TempDir()
	mergeBase, masterTip, head := fixtureCommits(t, dir)

	repo, err := resolveRepository(context.Background(), options{repo: dir, base: mergeBase})
	if err != nil {
		t.Fatalf("resolveRepository: %v", err)
	}
	if repo.head != head {
		t.Errorf("head = %s, want %s", repo.head, head)
	}
	if repo.base != masterTip {
		t.Errorf("base = %s, want the merge ref's first parent %s", repo.base, masterTip)
	}
}

// A single-parent HEAD is no merge ref: an up-to-date merge ref, a push or a local run keeps
// the base revision the caller gave, whose range already holds only its own changes.
func TestResolveRepositoryOnASingleParentHeadKeepsTheGivenBase(t *testing.T) {
	dir := t.TempDir()
	mergeBase, _, _ := fixtureCommits(t, dir)

	run := func(args ...string) {
		t.Helper()
		cmd := exec.Command("git", args...)
		cmd.Dir = dir
		if out, err := cmd.CombinedOutput(); err != nil {
			t.Fatalf("git %s: %v: %s", strings.Join(args, " "), err, out)
		}
	}
	// A PR up to date with its base: the merge ref is the head itself, single-parent.
	run("checkout", "--quiet", "-B", "pr", "master~1")

	repo, err := resolveRepository(context.Background(), options{repo: dir, base: mergeBase})
	if err != nil {
		t.Fatalf("resolveRepository: %v", err)
	}
	if repo.base != mergeBase {
		t.Errorf("base = %s, want the given base %s", repo.base, mergeBase)
	}
}

// A merge ref whose first parent already is the given base resolves to the same commit, so
// the range is unchanged.
func TestResolveRepositoryOnAMergeRefWithTheFirstParentAsBase(t *testing.T) {
	dir := t.TempDir()
	_, masterTip, _ := fixtureCommits(t, dir)

	repo, err := resolveRepository(context.Background(), options{repo: dir, base: masterTip})
	if err != nil {
		t.Fatalf("resolveRepository: %v", err)
	}
	if repo.base != masterTip {
		t.Errorf("base = %s, want %s", repo.base, masterTip)
	}
}
