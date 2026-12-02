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
#else
#include <unistd.h>
#endif

#include "compat/crt_portable.h"
#include "feature/mkdirp.h"
#include "test.h"
#include "test_fopen.h"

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
    /* Windows can defer the delete of a parent until after _rmdir returns.
     * A per-call sequence keeps later tests from colliding with that
     * delete-pending name even when the PID is unchanged. */
    static unsigned long mkdtemp_seq;
    int n = snprintf(tmpl, tmpl_len, "%svmaf_mkdirp_%lu_%lu", base,
                     (unsigned long)GetCurrentProcessId(), ++mkdtemp_seq);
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

static int remove_dir(const char *p)
{
#ifdef _WIN32
    return _rmdir(p);
#else
    return rmdir(p);
#endif
}
#define RMDIR(p) (void)remove_dir(p)

/* A mu_assert message for a mkdirp() call that failed: the expectation, the
 * path and the errno with its text.  mu_assert returns the message out of the
 * test, so it lives on the heap (the flawfinder-new gate also refuses new
 * fixed-size char arrays); a failing run prints it and exits.  A message
 * longer than the buffer is cut, never overrun. */
#define MKDIRP_FAILURE_LEN 1024
#define MKDIRP_ERRTEXT_LEN 128

static char *mkdirp_failure(const char *expect, const char *path, int err)
{
    char *errbuf = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    const char *text = vmaf_strerror_portable(err, errbuf, errbuf != NULL ? MKDIRP_ERRTEXT_LEN : 0);
    char *msg = (char *)malloc(MKDIRP_FAILURE_LEN);
    if (msg != NULL) {
        (void)snprintf(msg, MKDIRP_FAILURE_LEN, "%s: mkdirp(\"%s\") failed with errno %d (%s)",
                       expect, path, err, text);
    }
    free(errbuf);
    return msg != NULL ? msg : (char *)expect;
}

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

    errno = 0;
    int rc = mkdirp(path, 0770);
    if (rc != 0)
        return mkdirp_failure("mkdirp single-level must succeed", path, errno);

    /* Cleanup. */
    const int rc_rm = remove_dir(path);
    RMDIR(parent);
    mu_assert("mkdirp must actually create the directory", rc_rm == 0);
    return NULL;
}

static char *test_mkdirp_existing_drive_root(void)
{
#ifdef _WIN32
    /* A drive root already exists, but _wmkdir("C:\\") reports EACCES rather
     * than EEXIST.  mkdirp must recognize the directory instead of trusting
     * the mkdir errno.  Use the drive that owns the Windows directory so the
     * case is deterministic without creating a temporary parent. */
    char *windir = (char *)malloc(MAX_PATH);
    mu_assert("allocating the Windows directory buffer must succeed", windir != NULL);
    UINT n = GetWindowsDirectoryA(windir, (UINT)MAX_PATH);
    mu_assert("GetWindowsDirectoryA must succeed", n > 2 && n < (UINT)MAX_PATH);
    mu_assert("Windows directory must start with a drive letter", windir[1] == ':');

    char *root = (char *)malloc(4);
    mu_assert("allocating the drive-root buffer must succeed", root != NULL);
    root[0] = windir[0];
    root[1] = ':';
    root[2] = '\\';
    root[3] = '\0';
    errno = 0;
    int rc = mkdirp(root, 0770);
    char *msg = NULL;
    if (rc != 0)
        msg = mkdirp_failure("mkdirp on an existing drive root must return 0", root, errno);
    free(root);
    free(windir);
    if (msg != NULL)
        return msg;
#endif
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

    /* Cleanup deepest-first. A 0 return from remove_dir(clean) proves mkdirp
     * created the normalized leaf, so the test needs no separate check on the
     * name. */
    char d2[512];
    char d1[512];
    (void)snprintf(d2, sizeof(d2), "%s/a/b", parent);
    (void)snprintf(d1, sizeof(d1), "%s/a", parent);
    const int rc_rm = remove_dir(clean);
    RMDIR(d2);
    RMDIR(d1);
    RMDIR(parent);
    mu_assert("mkdirp must create the normalized nested path", rc_rm == 0);
    return NULL;
}

#ifdef _WIN32
/* With the cwd at X:\, the old walk resolves X: to the root, where mkdir
 * fails with EACCES. This reproduces issue 3724 on Windows even when the
 * original cwd and the temp directory share a drive. */
static char *drive_root_cwd_case(char *parent, char *saved_cwd, char *path)
{
    mu_assert("mkdtemp must succeed", MKDTEMP(parent, MAX_PATH) != NULL);

    const char drive = parent[0];
    const int has_drive_letter = (drive >= 'A' && drive <= 'Z') || (drive >= 'a' && drive <= 'z');
    mu_assert("temp directory must have a drive letter", has_drive_letter && parent[1] == ':');

    mu_assert("_getcwd must save the current directory", _getcwd(saved_cwd, MAX_PATH) != NULL);

    const char root[] = {drive, ':', '\\', '\0'};
    const int chdir_rc = _chdir(root);
    const int n = snprintf(path, MAX_PATH, "%s\\leaf", parent);
    const int path_fits = n >= 0 && (size_t)n < MAX_PATH;
    const int rc = chdir_rc == 0 && path_fits ? mkdirp(path, 0770) : -1;
    const int restore_rc = _chdir(saved_cwd);

    mu_assert("_chdir must switch to the temp drive root", chdir_rc == 0);
    mu_assert("_chdir must restore the current directory", restore_rc == 0);
    mu_assert("leaf path must fit in the buffer", path_fits);
    mu_assert("mkdirp of an absolute path must succeed with the cwd at its drive root", rc == 0);

    const int remove_leaf_rc = _rmdir(path);
    const int remove_parent_rc = _rmdir(parent);
    mu_assert("mkdirp must actually create the directory", remove_leaf_rc == 0);
    mu_assert("test directories must be removed", remove_leaf_rc == 0 && remove_parent_rc == 0);
    return NULL;
}

static char *test_mkdirp_from_drive_root_cwd(void)
{
    char *parent = (char *)malloc(MAX_PATH);
    char *saved_cwd = (char *)malloc(MAX_PATH);
    char *path = (char *)malloc(MAX_PATH);
    char *message = "test buffers must be allocated";
    if (parent != NULL && saved_cwd != NULL && path != NULL)
        message = drive_root_cwd_case(parent, saved_cwd, path);
    free(path);
    free(saved_cwd);
    free(parent);
    return message;
}
#endif
static int prepare_regular_file_prefix_case(char **tmpl_out, char **file_out, char **below_out)
{
    char *tmpl = (char *)malloc(260);
    if (tmpl == NULL)
        return -1;

    if (MKDTEMP(tmpl, 260) == NULL) {
        free(tmpl);
        return -1;
    }

    char *file = (char *)malloc(512);
    if (file == NULL) {
        free(tmpl);
        return -1;
    }

    char *below = (char *)malloc(512);
    if (below == NULL) {
        free(file);
        free(tmpl);
        return -1;
    }
    (void)snprintf(file, 512, "%s/file", tmpl);
    (void)snprintf(below, 512, "%s/file/leaf", tmpl);

    FILE *fp = vmaf_test_fopen(file, "w");
    if (fp == NULL) {
        free(file);
        free(below);
        free(tmpl);
        return -1;
    }
    if (fclose(fp) != 0) {
        (void)remove(file);
        free(file);
        free(below);
        free(tmpl);
        return -1;
    }

    *tmpl_out = tmpl;
    *file_out = file;
    *below_out = below;
    return 0;
}

static void cleanup_regular_file_prefix_case(char *tmpl, char *file, char *below)
{
    (void)remove(file);
    RMDIR(tmpl);
    free(file);
    free(below);
    free(tmpl);
}

static char *test_mkdirp_regular_file_prefix(void)
{
    /* A regular file is not a directory: mkdirp must fail on the file itself
     * (EEXIST, as `mkdir -p` reports) and on any path below it (ENOTDIR).
     * Keep setup and teardown in helpers so every failure path owns no
     * buffer and the test body stays within the tidy branch threshold. */
    char *tmpl = NULL;
    char *file = NULL;
    char *below = NULL;
    const int setup = prepare_regular_file_prefix_case(&tmpl, &file, &below);
    mu_assert("preparing the regular-file prefix case must succeed", setup == 0);

    errno = 0;
    const int rc_file = mkdirp(file, 0770);
    const int errno_file = errno;
    errno = 0;
    const int rc_below = mkdirp(below, 0770);
    const int errno_below = errno;

    cleanup_regular_file_prefix_case(tmpl, file, below);

    mu_assert("mkdirp on a regular file must fail with EEXIST",
              rc_file == -1 && errno_file == EEXIST);
    mu_assert("mkdirp below a regular file must fail with ENOTDIR",
              rc_below == -1 && errno_below == ENOTDIR);
    return NULL;
}

char *run_tests(void)
{
    mu_run_test(test_mkdirp_null_path);
    mu_run_test(test_mkdirp_existing_drive_root);
    mu_run_test(test_mkdirp_single_level);
    mu_run_test(test_mkdirp_idempotent_eexist);
    mu_run_test(test_mkdirp_normalize_double_slash);
#ifdef _WIN32
    mu_run_test(test_mkdirp_from_drive_root_cwd);
#endif
    mu_run_test(test_mkdirp_regular_file_prefix);
    return NULL;
}

/* NOLINTEND(modernize-use-nullptr) */
