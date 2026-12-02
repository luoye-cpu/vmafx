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
 * directly with the input shapes that the cambi path indirectly
 * relies on: NULL guard, single-level mkdir, idempotent re-call
 * (EEXIST), and nested-path normalization (collapses consecutive
 * '/').  It also pins the errno contract for an entry that is not a
 * directory (a regular file, a symlink loop, a dangling symlink) in
 * the middle of the path, at the leaf and before a trailing
 * separator, for a real mkdir failure (an over-long name, a missing
 * prefix below a read-only directory), and for the errno text helper
 * the failure messages use.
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
#include <direct.h> /* Windows directory helpers */
/* MSVC / MinGW's <sys/stat.h> ships _S_IFMT / _S_IFDIR but not the POSIX
 * S_ISDIR macro that this test uses to introspect mode bits. Define it
 * here so the cross-platform stat()-result check below compiles. */
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <unistd.h>
#endif

#include "compat/crt_portable.h"
#include "compat/path_utf8.h"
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
 * The caller must remove the resulting directory via remove_dir(). */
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

/* Report a mkdirp() call that did not give the expected result: print the
 * path, the return code and the errno with its text to stderr, then hand the
 * expectation back as the mu_assert message.  The message is the caller's
 * string literal, so the runner frees nothing.  The errno text lives on the
 * heap (the flawfinder-new gate refuses new fixed-size char arrays). */
#define MKDIRP_ERRTEXT_LEN 128

/* Print every prefix of path with its lookup result, so a failed mkdirp()
 * names the component that is not a directory or cannot be looked up.  The
 * public mkdirp() surface does not return the failing prefix; a diagnostic
 * that walks the same boundaries is the most a test can report. */
static void print_prefix_diagnostics(const char *path)
{
    char *copy = VMAF_STRDUP(path);
    if (copy == NULL) {
        fprintf(stderr, "  prefix diagnostics unavailable: strdup failed\n");
        return;
    }
    fprintf(stderr, "  prefix diagnostics:\n");
    for (char *p = copy + 1;; ++p) {
        if (*p != '/' && *p != '\\' && *p != '\0')
            continue;
        const char saved = *p;
        *p = '\0';
        if (copy[0] != '\0') {
            VmafPathInfo info = {0};
            errno = 0;
            const int rc = vmaf_path_info_utf8(copy, &info);
            const int lookup_errno = errno;
            if (rc == 0) {
                fprintf(stderr, "    \"%s\": %s\n", copy,
                        info.is_directory ? "directory" : "not a directory");
            } else {
                fprintf(stderr, "    \"%s\": lookup failed with errno %d\n", copy, lookup_errno);
            }
        }
        *p = saved;
        if (saved == '\0')
            break;
    }
    free(copy);
}

static char *mkdirp_failure(const char *expect, const char *path, int rc, int err)
{
    char *errbuf = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    const char *text = vmaf_strerror_portable(err, errbuf, errbuf != NULL ? MKDIRP_ERRTEXT_LEN : 0);
    const int written = fprintf(stderr, "%s: mkdirp(\"%s\") returned %d with errno %d (%s)\n",
                                expect, path, rc, err, text);
    free(errbuf);
    if (written < 0)
        return "mkdirp failed and its path and errno could not be written to stderr";
    print_prefix_diagnostics(path);
    return (char *)expect;
}

/* Remove an empty directory; 0 on success, -1 with errno set on failure. */
static int remove_dir(const char *path)
{
#ifdef _WIN32
    /* RemoveDirectoryA can return success while the directory is still
     * delete-pending: a scanner or the filesystem may hold it briefly.  Wait
     * for the name to disappear before the caller removes its parent. */
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (RemoveDirectoryA(path)) {
            for (int poll = 0; poll < 50; ++poll) {
                if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
                    return 0;
                Sleep(10);
            }
            errno = EACCES;
            return -1;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return 0;
        if (err != ERROR_DIR_NOT_EMPTY && err != ERROR_ACCESS_DENIED)
            break;
        Sleep(10);
    }
    errno = EACCES;
    return -1;
#else
    return rmdir(path);
#endif
}

/* Write "<dir><suffix>" into out; 0 when it fits in len bytes, -1 when it
 * was cut or could not be formatted. */
static int join_path(char *out, size_t len, const char *dir, const char *suffix)
{
    const int n = snprintf(out, len, "%s%s", dir, suffix);
    return n > 0 && (size_t)n < len ? 0 : -1;
}

/* Set the first n bytes of buf to ch: a bounded loop in place of memset(),
 * whose returned pointer every caller would discard. */
static void fill_bytes(char *buf, size_t n, char ch)
{
    for (size_t i = 0; i < n; ++i)
        buf[i] = ch;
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
    mu_assert("the leaf path must fit its buffer",
              join_path(path, sizeof(path), parent, "/leaf") == 0);

    errno = 0;
    int rc = mkdirp(path, 0770);
    if (rc != 0)
        return mkdirp_failure("mkdirp single-level must succeed", path, rc, errno);

    struct stat st;
    int rc_stat = stat(path, &st);
    mu_assert("mkdirp must actually create the directory", rc_stat == 0 && S_ISDIR(st.st_mode));

    /* Cleanup.  Attempt both removals even if the first one fails. */
    const int leaf_gone = remove_dir(path) == 0;
    const int parent_gone = remove_dir(parent) == 0;
    mu_assert("removing the leaf must succeed", leaf_gone);
    mu_assert("removing the parent must succeed", parent_gone);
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
    if (windir == NULL)
        return "allocating the Windows directory buffer must succeed";
    UINT n = GetWindowsDirectoryA(windir, (UINT)MAX_PATH);
    if (n <= 2 || n >= (UINT)MAX_PATH || windir[1] != ':') {
        free(windir);
        return "GetWindowsDirectoryA must return a drive-rooted directory";
    }
    const char drive = windir[0];
    free(windir);

    char *root = (char *)malloc(4);
    if (root == NULL)
        return "allocating the drive-root buffer must succeed";
    root[0] = drive;
    root[1] = ':';
    root[2] = '\\';
    root[3] = '\0';
    errno = 0;
    int rc = mkdirp(root, 0770);
    char *msg = NULL;
    if (rc != 0)
        msg = mkdirp_failure("mkdirp on an existing drive root must return 0", root, rc, errno);
    free(root);
    if (msg != NULL)
        return msg;
#endif
    return NULL;
}

static char *test_mkdirp_extended_path(void)
{
#ifdef _WIN32
    /* The prefix walk must skip the \\?\ namespace marker and the drive root;
     * it must not call mkdir on \\? or \\?\C:.  A local extended-length path
     * reaches a real volume without needing a network share. */
    char tmpl[260];
    char *parent = MKDTEMP(tmpl, sizeof(tmpl));
    mu_assert("mkdtemp must succeed", parent != NULL);

    char path[512];
    const int n = snprintf(path, sizeof(path), "\\\\?\\%s\\leaf\\sub", parent);
    mu_assert("the extended-length path must fit its buffer", n > 0 && (size_t)n < sizeof(path));

    errno = 0;
    int rc = mkdirp(path, 0770);
    if (rc != 0)
        return mkdirp_failure("mkdirp on an extended-length path must succeed", path, rc, errno);

    const DWORD attrs = GetFileAttributesA(path);
    mu_assert("mkdirp must create the extended-length leaf",
              attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);

    /* Remove the leaf, its parent, and the temporary directory.  The extended
     * path names the same directories as parent\leaf\sub. */
    char sub[512];
    mu_assert("the sub directory path must fit its buffer",
              join_path(sub, sizeof(sub), parent, "\\leaf\\sub") == 0);
    char mid[512];
    mu_assert("the middle directory path must fit its buffer",
              join_path(mid, sizeof(mid), parent, "\\leaf") == 0);

    const int sub_gone = remove_dir(sub) == 0;
    const int mid_gone = remove_dir(mid) == 0;
    const int parent_gone = remove_dir(parent) == 0;
    mu_assert("removing the extended-length path must succeed", sub_gone);
    mu_assert("removing the extended-length middle directory must succeed", mid_gone);
    mu_assert("removing the extended-length parent must succeed", parent_gone);
#else
    (void)0;
#endif
    return NULL;
}

static char *test_mkdirp_unc_path(void)
{
#ifdef _WIN32
    /* A plain UNC path has no \\?\ prefix: the walk must treat the server and
     * share as one root and start creating directories below the share.  Use
     * the local administrative share so the test does not need a second host;
     * when that share is unavailable the pure root parser is still covered by
     * the static_asserts in mkdirp.cpp. */
    char parent[260];
    mu_assert("mkdtemp must return a drive-rooted directory",
              MKDTEMP(parent, sizeof(parent)) != NULL && strlen(parent) > 2 &&
                  parent[1] == ':' && (parent[2] == '\\' || parent[2] == '/'));

    char root[32];
    (void)snprintf(root, sizeof(root), "\\\\localhost\\%c$", parent[0]);
    if (GetFileAttributesA(root) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "  plain UNC share %s is unavailable; skipping\n", root);
        (void)remove_dir(parent);
        return NULL;
    }

    char path[512];
    (void)snprintf(path, sizeof(path), "%s%s\\leaf\\sub", root, parent + 2);
    errno = 0;
    const int rc = mkdirp(path, 0770);
    if (rc != 0)
        return mkdirp_failure("mkdirp on a plain UNC path must succeed", path, rc, errno);

    const DWORD attrs = GetFileAttributesA(path);
    mu_assert("mkdirp must create the UNC leaf",
              attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);

    char sub[512];
    char mid[512];
    (void)snprintf(sub, sizeof(sub), "%s\\leaf\\sub", parent);
    (void)snprintf(mid, sizeof(mid), "%s\\leaf", parent);
    int removed = 1;
    removed &= (remove_dir(sub) == 0);
    removed &= (remove_dir(mid) == 0);
    removed &= (remove_dir(parent) == 0);
    mu_assert("removing the UNC tree must succeed", removed);
#else
    (void)0;
#endif
    return NULL;
}

static char *test_mkdirp_idempotent_eexist(void)
{
    char tmpl[260];
    char *parent = MKDTEMP(tmpl, sizeof(tmpl));
    mu_assert("mkdtemp must succeed", parent != NULL);

    char path[256];
    mu_assert("the leaf path must fit its buffer",
              join_path(path, sizeof(path), parent, "/once") == 0);

    int rc = mkdirp(path, 0770);
    mu_assert("first mkdirp must succeed", rc == 0);

    /* Second call must also return success (EEXIST is treated as 0). */
    rc = mkdirp(path, 0770);
    mu_assert("re-running mkdirp on an existing path must return 0 (EEXIST)", rc == 0);

    const int leaf_gone = remove_dir(path) == 0;
    const int parent_gone = remove_dir(parent) == 0;
    mu_assert("removing the leaf must succeed", leaf_gone);
    mu_assert("removing the parent must succeed", parent_gone);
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
    mu_assert("the redundant-separator path must fit its buffer",
              join_path(path, sizeof(path), parent, "//a///b///c") == 0);

    int rc = mkdirp(path, 0770);
    mu_assert("mkdirp with redundant '/' must succeed", rc == 0);

    char clean[512];
    mu_assert("the normalized path must fit its buffer",
              join_path(clean, sizeof(clean), parent, "/a/b/c") == 0);

    struct stat st;
    int rc_stat = stat(clean, &st);
    mu_assert("mkdirp must create the normalized nested path", rc_stat == 0 && S_ISDIR(st.st_mode));

    /* Cleanup deepest-first. */
    char d2[512];
    char d1[512];
    mu_assert("the cleanup paths must fit their buffers",
              join_path(d2, sizeof(d2), parent, "/a/b") == 0 &&
                  join_path(d1, sizeof(d1), parent, "/a") == 0);
    /* Attempt every removal deepest-first; do not stop at the first failure. */
    const int clean_gone = remove_dir(clean) == 0;
    const int d2_gone = remove_dir(d2) == 0;
    const int d1_gone = remove_dir(d1) == 0;
    const int parent_gone = remove_dir(parent) == 0;
    mu_assert("removing the nested path must succeed", clean_gone);
    mu_assert("removing the middle nested path must succeed", d2_gone);
    mu_assert("removing the first nested path must succeed", d1_gone);
    mu_assert("removing the temporary parent must succeed", parent_gone);
    return NULL;
}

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
{
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    if (join_path(out, CASE_PATH_LEN, dir, suffix) == 0)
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

/* Close an entry case after its checks: msg, the first failed check, when
 * there is one, else cleanup_msg when the case could not be removed, else
 * NULL.  The checks report while the paths still exist. */
static char *finish_entry_case(struct entry_case *c, char *msg, const char *cleanup_msg)
{
    const int closed = close_entry_case(c);
    if (msg != NULL)
        return msg;
    return closed == 0 ? NULL : (char *)cleanup_msg;
}

/* Run mkdirp(path) and expect it to fail with errno expect: NULL when it
 * does, else the expect_msg report of mkdirp_failure() with the path, the
 * return code and the errno mkdirp() left. */
static char *check_mkdirp_errno(const char *path, int expect, const char *expect_msg)
{
    errno = 0;
    const int rc = mkdirp(path, 0770);
    const int err = errno;
    if (rc == -1 && err == expect)
        return NULL;
    return mkdirp_failure(expect_msg, path, rc, err);
}

/* Create the entry of a case at path: a symbolic link to target, or a
 * regular file when target is NULL.  0 on success, -1 on failure (always -1
 * for a link on Windows, which has no POSIX symlink()). */
static int create_entry(const char *path, const char *target)
{
    if (target != NULL) {
#ifndef _WIN32
        return symlink(target, path) == 0 ? 0 : -1;
#else
        return -1;
#endif
    }
    FILE *fp = vmaf_test_fopen(path, "w");
    if (fp == NULL)
        return -1;
    return fclose(fp) == 0 ? 0 : -1;
}

/* An entry that is not a directory at dir/entry: a regular file when target
 * is NULL, else a symbolic link to target.  mkdirp on the entry itself must
 * fail with EEXIST, as mkdir() reports it; mkdirp on dir<below_suffix> must
 * fail with expect_below, else expect_msg is the failure message.  Setup and
 * teardown live in helpers so every failure path owns no buffer and the
 * body stays within the tidy branch threshold. */
static char *check_entry(const char *target, const char *below_suffix, int expect_below,
                         const char *expect_msg)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the entry case must succeed",
              open_entry_case(&c, "/entry", below_suffix) == 0);
    if (create_entry(c.entry, target) != 0) {
        mu_assert("removing the entry case must succeed", close_entry_case(&c) == 0);
        return "creating the entry must succeed";
    }

    char *msg = check_mkdirp_errno(
        c.entry, EEXIST, "mkdirp on an entry that is not a directory must fail with EEXIST");
    if (msg == NULL)
        msg = check_mkdirp_errno(c.below, expect_below, expect_msg);
    return finish_entry_case(&c, msg, "removing the entry case must succeed");
}

static char *test_mkdirp_regular_file_prefix(void)
{
    /* A regular file in the middle of the path is not a directory. */
    return check_entry(NULL, "/entry/leaf", ENOTDIR,
                       "mkdirp below a regular file must fail with ENOTDIR");
}

static char *test_mkdirp_regular_file_trailing_separator(void)
{
    /* A trailing separator belongs to the leaf: `file/` and `file//` name the
   * file itself, so mkdirp keeps EEXIST, as mkdir("file/") reports it. */
    char *msg = check_entry(NULL, "/entry/", EEXIST,
                            "mkdirp on a regular file with a trailing separator must fail "
                            "with EEXIST");
    if (msg != NULL)
        return msg;
    return check_entry(NULL, "/entry//", EEXIST,
                       "mkdirp on a regular file with two trailing separators must fail "
                       "with EEXIST");
}

#ifndef _WIN32
/* The link cases run on POSIX only: creating a symbolic link on Windows needs
 * SeCreateSymbolicLinkPrivilege or developer mode, which CI runners do not
 * grant; the static_asserts on mkdirp_error() in mkdirp.cpp pin the same
 * errno mapping on every platform.  A link in the middle of the path that
 * does not resolve to a directory reports the errno of the failed lookup
 * (what mkdir on the next component reports). */
static char *test_mkdirp_symlink_loop_prefix(void)
{
    /* The link names itself, so every lookup through it fails with ELOOP. */
    return check_entry("entry", "/entry/leaf", ELOOP,
                       "mkdirp below a symlink loop must fail with ELOOP");
}

static char *test_mkdirp_dangling_symlink_prefix(void)
{
    return check_entry("missing", "/entry/leaf", ENOENT,
                       "mkdirp below a dangling symlink must fail with ENOENT");
}

static char *test_mkdirp_dangling_symlink_trailing_separator(void)
{
    /* `link/` names the link itself, as mkdir("link/") reports it. */
    char *msg = check_entry("missing", "/entry/", EEXIST,
                            "mkdirp on a dangling symlink with a trailing separator must fail "
                            "with EEXIST");
    if (msg != NULL)
        return msg;
    return check_entry("missing", "/entry//", EEXIST,
                       "mkdirp on a dangling symlink with two trailing separators must fail "
                       "with EEXIST");
}

#define LONG_NAME_LEN 300

static char *test_mkdirp_name_too_long(void)
{
    /* A component longer than NAME_MAX (255 on Linux and macOS) makes mkdir
   * fail with ENAMETOOLONG and leaves the prefix missing.  The lookup of
   * that prefix fails with ENAMETOOLONG too, so this case pins the errno
   * for over-long names only; test_mkdirp_read_only_prefix tells the mkdir
   * errno from the lookup errno.  Unlike a permission error, root cannot
   * bypass it. */
    char *suffix = (char *)malloc(LONG_NAME_LEN + 7);
    mu_assert("allocating the long-name suffix must succeed", suffix != NULL);
    /* "/", LONG_NAME_LEN times 'a', then the leaf "/aaaa". */
    fill_bytes(suffix, LONG_NAME_LEN + 6, 'a');
    suffix[0] = '/';
    suffix[1 + LONG_NAME_LEN] = '/';
    suffix[LONG_NAME_LEN + 6] = '\0';
    struct entry_case c = {NULL, NULL, NULL};
    const int opened = open_entry_case(&c, "/entry", suffix);
    free(suffix);
    mu_assert("preparing the long-name case must succeed", opened == 0);

    char *msg = check_mkdirp_errno(
        c.below, ENAMETOOLONG, "mkdirp through an over-long component must fail with ENAMETOOLONG");
    return finish_entry_case(&c, msg, "removing the long-name case must succeed");
}

static char *test_mkdirp_read_only_prefix(void)
{
    /* A missing prefix below a read-only directory: mkdir of the prefix
   * fails with EACCES while its lookup fails with ENOENT, so mkdirp must
   * report EACCES, the mkdir errno, not the lookup errno.  Root may write
   * a read-only directory, so under root the case cannot run and says so
   * on stderr; the static_asserts on mkdirp_error() in mkdirp.cpp pin the
   * same mapping on every platform. */
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the read-only case must succeed",
              open_entry_case(&c, "/entry", "/entry/sub/leaf") == 0);
    if (mkdir(c.entry, 0500) != 0) {
        mu_assert("removing the read-only case must succeed", close_entry_case(&c) == 0);
        return "creating the read-only directory must succeed";
    }

    char *msg = NULL;
    if (geteuid() != 0) {
        msg = check_mkdirp_errno(c.below, EACCES,
                                 "mkdirp below a read-only directory must fail with EACCES");
    } else if (fprintf(stderr, "test_mkdirp_read_only_prefix: not run, root may write a "
                               "read-only directory\n") < 0) {
        msg = "the note that the read-only case did not run could not be written to stderr";
    }
    return finish_entry_case(&c, msg, "removing the read-only case must succeed");
}
#endif

static char *test_strerror_portable_no_buffer(void)
{
    /* Without a buffer the helper must return its fallback and write
   * nothing. */
    char *buf = (char *)malloc(8);
    mu_assert("allocating the errno text buffer must succeed", buf != NULL);
    fill_bytes(buf, 8, 'x');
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
    /* A large buffer receives the errno text; a four-byte buffer receives
   * the first three bytes of that text and a NUL, and nothing past its
   * length.  strerror_s documents the cut but not its return value, so
   * under MSVC the fallback text also passes. */
    char *full = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    mu_assert("allocating the errno text buffer must succeed", full != NULL);
    char *cut = (char *)malloc(8);
    if (cut == NULL) {
        free(full);
        return "allocating the short errno text buffer must succeed";
    }
    const char *text = vmaf_strerror_portable(ENOENT, full, MKDIRP_ERRTEXT_LEN);
    const int text_ok = text == full && full[0] != '\0';
    fill_bytes(cut, 8, 'x');
    const char *short_text = vmaf_strerror_portable(ENOENT, cut, 4);
    const int cut_ok = text_ok && short_text == cut && strncmp(cut, full, 3) == 0 && cut[3] == '\0';
#if defined(_MSC_VER)
    const int fallback_ok = strcmp(short_text, "unknown error") == 0;
#else
    const int fallback_ok = 0;
#endif
    const int tail_untouched = memcmp(cut + 4, "xxxx", 4) == 0;
    free(cut);
    free(full);
    mu_assert("a large buffer must receive the errno text", text_ok);
    mu_assert("a short buffer must receive a NUL-terminated cut of the errno text",
              cut_ok || fallback_ok);
    mu_assert("a short buffer must not be written past its length", tail_untouched);
    return NULL;
}

/* Tables keep run_tests() within the tidy branch threshold (mu_table.h). */
static const MuTest common_tests[] = {
    MU_TEST(test_mkdirp_null_path),
    MU_TEST(test_mkdirp_existing_drive_root),
    MU_TEST(test_mkdirp_unc_path),
    MU_TEST(test_mkdirp_extended_path),
    MU_TEST(test_mkdirp_single_level),
    MU_TEST(test_mkdirp_idempotent_eexist),
    MU_TEST(test_mkdirp_normalize_double_slash),
    MU_TEST(test_mkdirp_regular_file_prefix),
    MU_TEST(test_mkdirp_regular_file_trailing_separator),
    MU_TEST(test_strerror_portable_no_buffer),
    MU_TEST(test_strerror_portable_text_and_cut),
};

#ifndef _WIN32
/* The link cases need POSIX symlink(); the long-name case needs NAME_MAX;
 * the read-only case needs POSIX directory permissions. */
static const MuTest posix_tests[] = {
    MU_TEST(test_mkdirp_symlink_loop_prefix),
    MU_TEST(test_mkdirp_dangling_symlink_prefix),
    MU_TEST(test_mkdirp_dangling_symlink_trailing_separator),
    MU_TEST(test_mkdirp_name_too_long),
    MU_TEST(test_mkdirp_read_only_prefix),
};
#endif

/* Run the mkdirp tests and return the first failure message, or NULL on
 * success. */
char *run_tests(void)
{
    char *msg = mu_run_table(common_tests, MU_TABLE_LEN(common_tests));
    if (msg)
        return msg;
#ifndef _WIN32
    return mu_run_table(posix_tests, MU_TABLE_LEN(posix_tests));
#else
    return NULL;
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
