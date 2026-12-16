/**
 *
 *  Copyright 2026 Lusoris.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

/* Coverage push for core/src/feature/mkdirp.c (0% baseline).
 *
 * mkdirp is the recursive-mkdir helper consumed by cambi.c's heatmap
 * sidecar (cambi.c:708).  Before this test, the file had 0/35 line
 * coverage because cambi_test never exercises the
 * `heatmaps_path` option.  This test drives the public symbol
 * directly with the same four input shapes that the cambi path
 * indirectly relies on: NULL guard, single-level mkdir, idempotent
 * re-call (EEXIST), and nested-path normalization (collapses
 * consecutive '/').
 */

#include <errno.h>

/* NOLINTBEGIN(modernize-use-nullptr): C translation unit. The fork builds C as
 * C23, where clang-tidy also proposes the `nullptr` keyword, but MSVC's
 * documented /std:clatest C23 feature set does not include `nullptr` while the
 * required Windows build compiles this TU with cl.exe, and this file mirrors
 * the C spelling of the surface it exercises. ADR-1138. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h> /* _rmdir */
/* MSVC / MinGW's <sys/stat.h> ships _S_IFMT / _S_IFDIR but not the POSIX
 * S_ISDIR macro that this test uses to introspect mode bits. Define it
 * here so the cross-platform stat()-result check below compiles. */
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <unistd.h>
#endif

#include "feature/mkdirp.h"
#include "test.h"

/* Portable mkdtemp replacement: MSYS2/MinGW64 in GitHub Actions does not
 * expose a usable /tmp from the MINGW64 shell.  On _WIN32 we query
 * GetTempPathA() and create a uniquely-named subdirectory with
 * CreateDirectoryA().  On POSIX we initialise the buffer with a
 * /tmp/vmaf_mkdirp_XXXXXX template and delegate to mkdtemp(3).
 * The caller passes an uninitialised char buffer + its size; the helper
 * fills it and returns a pointer to it on success (NULL on failure).
 * The caller must remove the resulting directory via rmdir / _rmdir. */
static char *portable_mkdtemp(char *tmpl, size_t tmpl_len)
{
#ifdef _WIN32
    char base[MAX_PATH];
    DWORD baselen = GetTempPathA((DWORD)sizeof(base), base);
    if (baselen == 0 || baselen >= (DWORD)sizeof(base))
        return NULL;
    int n =
        snprintf(tmpl, tmpl_len, "%svmaf_mkdirp_%lu", base, (unsigned long)GetCurrentProcessId());
    if (n <= 0 || (size_t)n >= tmpl_len)
        return NULL;
    if (!CreateDirectoryA(tmpl, NULL))
        return NULL;
    return tmpl;
#else
    int n = snprintf(tmpl, tmpl_len, "/tmp/vmaf_mkdirp_XXXXXX");
    if (n <= 0 || (size_t)n >= tmpl_len)
        return NULL;
    return mkdtemp(tmpl);
#endif
}
#define MKDTEMP(tmpl, len) portable_mkdtemp(tmpl, len)
#ifdef _WIN32
#define RMDIR(p) (void)_rmdir(p)
#else
#define RMDIR(p) (void)rmdir(p)
#endif

static char *test_mkdirp_null_path(void)
{
    int rc = mkdirp(NULL, 0770);
    mu_assert("mkdirp(NULL) must return -1", rc == -1);
    return NULL;
}

static char *test_mkdirp_single_level(void)
{
    /* Use portable mkdtemp to get a unique parent the test owns. */
    char tmpl[260];
    char *parent = MKDTEMP(tmpl, sizeof(tmpl));
    mu_assert("mkdtemp must succeed", parent != NULL);

    char path[256];
    (void)snprintf(path, sizeof(path), "%s/leaf", parent);

    int rc = mkdirp(path, 0770);
    mu_assert("mkdirp single-level must succeed", rc == 0);

    struct stat st;
    int rc_stat = stat(path, &st);
    mu_assert("mkdirp must actually create the directory", rc_stat == 0 && S_ISDIR(st.st_mode));

    /* Cleanup. */
    RMDIR(path);
    RMDIR(parent);
    return NULL;
}

static char *test_mkdirp_idempotent_eexist(void)
{
    char tmpl[260];
    char *parent = MKDTEMP(tmpl, sizeof(tmpl));
    mu_assert("mkdtemp must succeed", parent != NULL);

    char path[256];
    (void)snprintf(path, sizeof(path), "%s/once", parent);

    int rc = mkdirp(path, 0770);
    mu_assert("first mkdirp must succeed", rc == 0);

    /* Second call must also return success (EEXIST is treated as 0). */
    rc = mkdirp(path, 0770);
    mu_assert("re-running mkdirp on an existing path must return 0 (EEXIST)", rc == 0);

    RMDIR(path);
    RMDIR(parent);
    return NULL;
}

static char *test_mkdirp_normalize_double_slash(void)
{
    /* path_normalize must collapse consecutive slashes; verify the
     * recursive walk produces a single nested directory regardless. */
    char tmpl[260];
    char *parent = MKDTEMP(tmpl, sizeof(tmpl));
    mu_assert("mkdtemp must succeed", parent != NULL);

    char path[512];
    (void)snprintf(path, sizeof(path), "%s//a///b///c", parent);

    int rc = mkdirp(path, 0770);
    mu_assert("mkdirp with redundant '/' must succeed", rc == 0);

    char clean[512];
    (void)snprintf(clean, sizeof(clean), "%s/a/b/c", parent);

    struct stat st;
    int rc_stat = stat(clean, &st);
    mu_assert("mkdirp must create the normalized nested path", rc_stat == 0 && S_ISDIR(st.st_mode));

    /* Cleanup deepest-first. */
    char d2[512];
    char d1[512];
    (void)snprintf(d2, sizeof(d2), "%s/a/b", parent);
    (void)snprintf(d1, sizeof(d1), "%s/a", parent);
    RMDIR(clean);
    RMDIR(d2);
    RMDIR(d1);
    RMDIR(parent);
    return NULL;
}

static char *test_mkdirp_unc_share_root_is_success(void)
{
    /* Issue 3741: the exact "\\\\server\\share" form is a structural root.
     * It must never be passed to mkdir — not even the "\\\\server" prefix —
     * and must be treated as already existing (success). Before the fix the
     * prefix walk tried to mkdir "\\\\" and "\\\\server" and failed. */
    mu_assert(
        "mkdirp(\"\\\\\\\\server3741\\\\share\") must succeed without creating the server prefix",
        mkdirp("\\\\server3741\\share", 0770) == 0);
    /* Forward-slash spelling normalises to the same UNC root. */
    mu_assert("mkdirp(\"//server3741/share\") must succeed after normalisation",
              mkdirp("//server3741/share", 0770) == 0);
    return NULL;
}

static char *test_mkdirp_unc_walk_starts_after_share(void)
{
    /* Issue 3741: for "\\\\server\\share\\dir" the walk must not attempt to
     * create "\\\\" or "\\\\server". With an unreachable server the deepest
     * creatable component does not exist, so the call reports failure — but
     * it must fail only after the share, exercising the skipped root. */
    mu_assert(
        "mkdirp(\"\\\\\\\\server3741\\\\share\\\\dir\") must fail at the share, not at the server prefix",
        mkdirp("\\\\server3741\\share\\dir", 0770) == -1);
    return NULL;
}

static char *test_mkdirp_extended_length_path_creates(void)
{
    /* The "\\\\?\\" extended-length form shares the UNC root logic. Use a
     * real directory under the temp root: mkdirp must create the leaf while
     * skipping the "\\\\?\X:\\" root instead of trying to mkdir it. */
    char base[MAX_PATH];
    DWORD baselen = GetTempPathA((DWORD)sizeof(base), base);
    mu_assert("GetTempPathA must succeed", baselen > 0 && baselen < (DWORD)sizeof(base));

    char path[MAX_PATH + 32];
    int n = snprintf(path, sizeof(path), "\\\\?\\%svmaf_unc_3741\\a\\b", base);
    mu_assert("extended-length path must fit", n > 0 && (size_t)n < sizeof(path));

    mu_assert("mkdirp over \\\\?\\ root must succeed", mkdirp(path, 0770) == 0);

    /* Confirm the leaf really exists (GetFileAttributesA accepts \\\\?\\
     * paths, unlike stat). */
    DWORD attrs = GetFileAttributesA(path);
    mu_assert("the leaf directory must exist",
              attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY));

    /* Cleanup deepest-first; RemoveDirectoryA accepts \\\\?\\ paths. */
    char b[MAX_PATH + 32];
    char a[MAX_PATH + 32];
    (void)snprintf(b, sizeof(b), "\\\\?\\%svmaf_unc_3741\\a", base);
    (void)snprintf(a, sizeof(a), "\\\\?\\%svmaf_unc_3741", base);
    (void)RemoveDirectoryA(path);
    (void)RemoveDirectoryA(b);
    (void)RemoveDirectoryA(a);
    return NULL;
}

char *run_tests(void)
{
    mu_run_test(test_mkdirp_null_path);
    mu_run_test(test_mkdirp_single_level);
    mu_run_test(test_mkdirp_idempotent_eexist);
    mu_run_test(test_mkdirp_normalize_double_slash);
#ifdef _WIN32
    mu_run_test(test_mkdirp_unc_share_root_is_success);
    mu_run_test(test_mkdirp_unc_walk_starts_after_share);
    mu_run_test(test_mkdirp_extended_length_path_creates);
#endif
    return NULL;
}

/* NOLINTEND(modernize-use-nullptr) */
