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
#include "mu_table.h"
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

/* Report a mkdirp() call that failed: print the path and the errno with its
 * text to stderr, then hand the expectation back as the mu_assert message.
 * The message is the caller's string literal, so the runner frees nothing.
 * The errno text lives on the heap (the flawfinder-new gate refuses new
 * fixed-size char arrays). */
#define MKDIRP_ERRTEXT_LEN 128

static char *mkdirp_failure(const char *expect, const char *path, int err)
{
    char *errbuf = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    const char *text = vmaf_strerror_portable(err, errbuf, errbuf != NULL ? MKDIRP_ERRTEXT_LEN : 0);
    const int written =
        fprintf(stderr, "%s: mkdirp(\"%s\") failed with errno %d (%s)\n", expect, path, err, text);
    free(errbuf);
    if (written < 0)
        return "mkdirp failed and its path and errno could not be written to stderr";
    return (char *)expect;
}

/* Remove an empty directory; 0 on success, -1 with errno set on failure. */
static int remove_dir(const char *path)
{
#ifdef _WIN32
    return _rmdir(path);
#else
    return rmdir(path);
#endif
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

<<<<<<< HEAD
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
=======
#define CASE_DIR_LEN 260
#define CASE_PATH_LEN 512

/* One temporary directory holding one entry: dir, dir/<entry> and a path
 * below the entry.  Every member is NULL or a heap buffer the case owns. */
struct entry_case {
    char *dir;
    char *entry;
    char *below;
};

/* "<dir><suffix>" in a new heap buffer; NULL on allocation failure or when
 * the path does not fit. */
static char *case_path(const char *dir, const char *suffix)
>>>>>>> 892ba359c (fix(core): keep the lookup errno for a mid-path link in mkdirp)
{
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    const int n = snprintf(out, CASE_PATH_LEN, "%s%s", dir, suffix);
    if (n > 0 && n < CASE_PATH_LEN)
        return out;
    free(out);
    return NULL;
}

static void free_entry_case(struct entry_case *c)
{
    free(c->below);
    free(c->entry);
    free(c->dir);
    c->below = NULL;
    c->entry = NULL;
    c->dir = NULL;
}

/* Create the temporary directory of an entry case and the paths
 * dir<entry_suffix> and dir<below_suffix>.  0 on success; -1 on failure,
 * after which the directory is gone and every buffer is freed (-2 when the
 * directory could not be removed either). */
static int open_entry_case(struct entry_case *c, const char *entry_suffix, const char *below_suffix)
{
    c->entry = NULL;
    c->below = NULL;
    c->dir = (char *)malloc(CASE_DIR_LEN);
    if (c->dir == NULL)
        return -1;
    if (MKDTEMP(c->dir, CASE_DIR_LEN) == NULL) {
        free_entry_case(c);
        return -1;
    }
    c->entry = case_path(c->dir, entry_suffix);
    c->below = case_path(c->dir, below_suffix);
    if (c->entry != NULL && c->below != NULL)
        return 0;
    const int removed = remove_dir(c->dir);
    free_entry_case(c);
    return removed == 0 ? -1 : -2;
}

/* Remove the entry (if any) and the directory of an entry case, then free its
 * buffers.  0 when both are gone, -1 otherwise. */
static int close_entry_case(struct entry_case *c)
{
    errno = 0;
    const int entry_gone = remove(c->entry) == 0 || errno == ENOENT;
    const int dir_gone = remove_dir(c->dir) == 0;
    free_entry_case(c);
    return entry_gone && dir_gone ? 0 : -1;
}

/* A regular file at path; 0 on success, -1 on failure. */
static int create_regular_file(const char *path)
{
    FILE *fp = vmaf_test_fopen(path, "w");
    if (fp == NULL)
        return -1;
    return fclose(fp) == 0 ? 0 : -1;
}

static char *test_mkdirp_regular_file_prefix(void)
{
    /* A regular file is not a directory: mkdirp must fail on the file itself
   * (EEXIST, as `mkdir -p` reports) and on any path below it (ENOTDIR).
   * Setup and teardown live in helpers so every failure path owns no
   * buffer and the test body stays within the tidy branch threshold. */
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the regular-file prefix case must succeed",
              open_entry_case(&c, "/file", "/file/leaf") == 0);
    if (create_regular_file(c.entry) != 0) {
        mu_assert("removing the regular-file prefix case must succeed", close_entry_case(&c) == 0);
        return "creating the regular file must succeed";
    }

    errno = 0;
    const int rc_file = mkdirp(c.entry, 0770);
    const int errno_file = errno;
    errno = 0;
    const int rc_below = mkdirp(c.below, 0770);
    const int errno_below = errno;
    const int closed = close_entry_case(&c);

    mu_assert("mkdirp on a regular file must fail with EEXIST",
              rc_file == -1 && errno_file == EEXIST);
    mu_assert("mkdirp below a regular file must fail with ENOTDIR",
              rc_below == -1 && errno_below == ENOTDIR);
    mu_assert("removing the regular-file prefix case must succeed", closed == 0);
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

#ifndef _WIN32
/* A symbolic link to target in the middle of the path.  When the link does
 * not resolve to a directory, mkdirp below it must fail with the errno of the
 * failed lookup (what mkdir on the next component reports), and mkdirp on the
 * link itself must fail with EEXIST.  Windows skips these cases: creating a
 * symbolic link there needs SeCreateSymbolicLinkPrivilege or developer mode,
 * which CI runners do not grant; the static_asserts on mkdirp_error() in
 * mkdirp.cpp pin the same errno mapping on every platform. */
static char *check_link_prefix(const char *target, int expect_below, const char *expect_msg)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the symlink prefix case must succeed",
              open_entry_case(&c, "/link", "/link/leaf") == 0);
    if (symlink(target, c.entry) != 0) {
        mu_assert("removing the symlink prefix case must succeed", close_entry_case(&c) == 0);
        return "creating the symbolic link must succeed";
    }

    errno = 0;
    const int rc_link = mkdirp(c.entry, 0770);
    const int errno_link = errno;
    errno = 0;
    const int rc_below = mkdirp(c.below, 0770);
    const int errno_below = errno;
    const int closed = close_entry_case(&c);

    mu_assert("mkdirp on a symlink that is not a directory must fail with EEXIST",
              rc_link == -1 && errno_link == EEXIST);
    if (rc_below != -1 || errno_below != expect_below)
        return (char *)expect_msg;
    mu_assert("removing the symlink prefix case must succeed", closed == 0);
    return NULL;
}

static char *test_mkdirp_symlink_loop_prefix(void)
{
    /* The link names itself, so every lookup through it fails with ELOOP. */
    return check_link_prefix("link", ELOOP, "mkdirp below a symlink loop must fail with ELOOP");
}

static char *test_mkdirp_dangling_symlink_prefix(void)
{
    return check_link_prefix("missing", ENOENT,
                             "mkdirp below a dangling symlink must fail with ENOENT");
}
#endif

static char *test_strerror_portable_no_buffer(void)
{
    /* Without a buffer the helper must return its fallback and write
   * nothing. */
    char *buf = (char *)malloc(8);
    mu_assert("allocating the errno text buffer must succeed", buf != NULL);
    memset(buf, 'x', 8);
    const char *no_buf = vmaf_strerror_portable(EINVAL, NULL, 8);
    const char *zero_len = vmaf_strerror_portable(EINVAL, buf, 0);
    const int untouched = buf[0] == 'x';
    free(buf);

    mu_assert("a NULL buffer must give the fallback text", strcmp(no_buf, "unknown error") == 0);
    mu_assert("a zero-length buffer must give the fallback text",
              strcmp(zero_len, "unknown error") == 0);
    mu_assert("a zero-length buffer must stay untouched", untouched);
    return NULL;
}

static char *test_strerror_portable_text_and_cut(void)
{
    /* A large buffer receives the errno text; a short one receives a cut,
   * NUL-terminated copy (or the fallback) and nothing past its length. */
    char *full = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    mu_assert("allocating the errno text buffer must succeed", full != NULL);
    const char *text = vmaf_strerror_portable(ENOENT, full, MKDIRP_ERRTEXT_LEN);
    const int text_ok = text == full && full[0] != '\0';
    free(full);
    mu_assert("a large buffer must receive the errno text", text_ok);

    char *cut = (char *)malloc(8);
    mu_assert("allocating the short errno text buffer must succeed", cut != NULL);
    memset(cut, 'x', 8);
    const char *short_text = vmaf_strerror_portable(ENOENT, cut, 4);
    const int cut_ok =
        short_text == cut ? cut[3] == '\0' : strcmp(short_text, "unknown error") == 0;
    const int tail_untouched = cut[4] == 'x' && cut[7] == 'x';
    free(cut);
    mu_assert("a short buffer must receive a NUL-terminated cut", cut_ok);
    mu_assert("a short buffer must not be written past its length", tail_untouched);
    return NULL;
}

/* Tables keep run_tests() within the tidy branch threshold (mu_table.h). */
static const MuTest common_tests[] = {
    MU_TEST(test_mkdirp_null_path),
    MU_TEST(test_mkdirp_existing_drive_root),
    MU_TEST(test_mkdirp_single_level),
    MU_TEST(test_mkdirp_idempotent_eexist),
    MU_TEST(test_mkdirp_normalize_double_slash),
    MU_TEST(test_mkdirp_regular_file_prefix),
#ifdef _WIN32
    MU_TEST(test_mkdirp_from_drive_root_cwd),
#endif
    MU_TEST(test_strerror_portable_no_buffer),
    MU_TEST(test_strerror_portable_text_and_cut),
};

#ifndef _WIN32
/* The link cases need POSIX symlink(). */
static const MuTest symlink_tests[] = {
    MU_TEST(test_mkdirp_symlink_loop_prefix),
    MU_TEST(test_mkdirp_dangling_symlink_prefix),
};
#endif

/* Run the mkdirp tests and return the first failure message, or NULL on success. */
char *run_tests(void)
{
<<<<<<< HEAD
    mu_run_test(test_mkdirp_null_path);
    mu_run_test(test_mkdirp_existing_drive_root);
    mu_run_test(test_mkdirp_single_level);
    mu_run_test(test_mkdirp_idempotent_eexist);
    mu_run_test(test_mkdirp_normalize_double_slash);
#ifdef _WIN32
    mu_run_test(test_mkdirp_from_drive_root_cwd);
#endif
    mu_run_test(test_mkdirp_regular_file_prefix);
=======
    char *msg = mu_run_table(common_tests, MU_TABLE_LEN(common_tests));
    if (msg)
        return msg;
#ifndef _WIN32
    return mu_run_table(symlink_tests, MU_TABLE_LEN(symlink_tests));
#else
>>>>>>> 892ba359c (fix(core): keep the lookup errno for a mid-path link in mkdirp)
    return NULL;
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
