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
 * separator, for a real mkdir failure (an over-long name), and for the
 * errno text helper the failure messages use.  On Windows it returns 0
 * for the existing drive root, creates a tree and pins ENOTDIR below a
 * temporary directory spelled with 100 non-ASCII characters, pins EINVAL
 * for a path that starts with two separators but holds no complete volume
 * root (device paths included), creates a tree through an extended-length
 * path, and pins the verdict of the UNC probe on forced share and lookup
 * results: skip only when the share root reports the share unavailable,
 * a failure for any other result.  test_mkdirp_unc.c covers the plain UNC
 * spelling, test_mkdirp_root_lookups.c the lookups a volume root takes,
 * and test_mkdirp_read_only.c the prefix below a read-only directory,
 * which it reports as skipped under root.  Every
 * case spells the paths its teardown removes before the call under test,
 * so every exit removes its tree.  The fixtures live in
 * vmafx_mkdirp_test_util.h.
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
#else
#include <unistd.h>
#endif

#include "compat/crt_portable.h"
#include "compat/path_utf8.h"
#include "feature/mkdirp.h"
#include "mu_table.h"
#include "test.h"
#include "vmafx_mkdirp_test_util.h"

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
    /* The case spells its leaf before the call (entry and below name the
     * same directory), so every exit removes the tree. */
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the single-level case must succeed",
              open_entry_case(&c, MKDIRP_LEAF, MKDIRP_LEAF) == 0);
    char *msg = check_tree_mkdirp(&c, c.below, "mkdirp single-level must succeed");
    return finish_case(close_tree_case(&c), msg, "removing the single-level case must succeed");
}

#ifdef _WIN32
static char *test_mkdirp_existing_drive_root(void)
{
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
    return msg;
}
#endif

static char *test_mkdirp_idempotent_eexist(void)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the idempotence case must succeed",
              open_entry_case(&c, MKDIRP_LEAF, MKDIRP_LEAF) == 0);
    char *msg = check_tree_mkdirp(&c, c.below, "first mkdirp must succeed");
    /* A second call on the existing leaf must also return 0 (EEXIST). */
    if (msg == NULL) {
        msg = check_tree_mkdirp(&c, c.below,
                                "re-running mkdirp on an existing path must return 0 (EEXIST)");
    }
    return finish_case(close_tree_case(&c), msg, "removing the idempotence case must succeed");
}

static char *test_mkdirp_normalize_double_slash(void)
{
    /* path_normalize must collapse consecutive separators; the walk must
     * create one nested directory regardless.  Every directory the
     * teardown removes (dir/a/b/c, dir/a/b, dir/a) is spelled before the
     * call. */
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the redundant-separator case must succeed",
              open_entry_case(&c, "/a", "/a/b/c") == 0);
    char *middle = case_path(c.dir, "/a/b");
    char *target = case_path(c.dir, "//a///b///c");
    char *msg = "spelling the redundant-separator paths must succeed";
    if (middle != NULL && target != NULL)
        msg = check_tree_mkdirp(&c, target, "mkdirp with redundant '/' must succeed");
    free(target);
    const int closed = close_tree_case_with(&c, middle);
    free(middle);
    return finish_case(closed, msg, "removing the redundant-separator tree must succeed");
}

/* Remove the entry (a file or link, if the case created it) and the
 * directory of an entry case, then free its buffers.  0 when both are gone,
 * else the first teardown_failure() result.  The entry goes first, in its
 * own statement: the order in which a call evaluates its arguments is
 * unspecified, and the directory is not empty until the entry is gone. */
static int close_entry_case(struct entry_case *c)
{
    const int entry_status = teardown_remove(c->entry, 1, 1);
    const int status = teardown_merge(entry_status, teardown_remove(c->dir, 0, 0));
    free_entry_case(c);
    return status;
}

/* Close an entry case after its checks: msg, the first failed check, when
 * there is one, else cleanup_msg when the case could not be removed, else
 * NULL.  The checks report while the paths still exist. */
static char *finish_entry_case(struct entry_case *c, char *msg, const char *cleanup_msg)
{
    return finish_case(close_entry_case(c), msg, cleanup_msg);
}

#ifdef _WIN32
/* "\\?\<dir><suffix>" in a new heap buffer, or NULL. */
static char *extended_path(const char *dir, const char *suffix)
{
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    const int n = snprintf(out, CASE_PATH_LEN, "\\\\?\\%s%s", dir, suffix);
    if (n > 0 && n < CASE_PATH_LEN)
        return out;
    free(out);
    return NULL;
}

static char *test_mkdirp_extended_path(void)
{
    /* The prefix walk must skip the \\?\ namespace marker and the drive root;
     * it must not call mkdir on \\? or \\?\C:.  A local extended-length path
     * reaches a real volume without needing a network share.  The teardown
     * removes the extended spelling of leaf\sub and leaf, which name the
     * same directories as the local ones the check looks up. */
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the extended-length case must succeed", open_tree_case(&c) == 0);
    char *target = extended_path(c.dir, MKDIRP_LEAF_SUB);
    char *ext_entry = extended_path(c.dir, MKDIRP_LEAF);
    char *msg = "spelling the extended-length paths must succeed";
    if (target != NULL && ext_entry != NULL) {
        msg = check_tree_mkdirp(&c, target, "mkdirp on an extended-length path must succeed");
        free(c.below);
        free(c.entry);
        c.below = target;
        c.entry = ext_entry;
        target = NULL;
        ext_entry = NULL;
    }
    free(target);
    free(ext_entry);
    return finish_case(close_tree_case(&c), msg, "removing the extended-length tree must succeed");
}

/* Paths that start with two separators but hold no complete volume root: an
 * empty or missing server or share, a bare `\\?\` prefix, an
 * extended-length prefix without a drive or UNC root, or a `\\.\` device
 * path, which mkdirp() does not support.  mkdirp() refuses each with EINVAL
 * before it looks anything up, so it creates nothing.  Before the fix `\\`
 * and `//` returned 0, the server-only forms failed with ENOENT after a
 * lookup, and `\\.\C:\child` took `\\.\C:` for a UNC share root and
 * looked it up. */
static const char *const incomplete_roots[] = {
    "\\\\",
    "//",
    "\\\\localhost",
    "\\\\localhost\\",
    "//localhost/",
    "\\\\?",
    "\\\\?\\",
    "\\\\?\\C:",
    "\\\\?\\name\\leaf",
    "\\\\?\\UNC",
    "\\\\?\\UNC\\localhost",
    "\\\\?\\UNC\\localhost\\",
    "\\\\.",
    "\\\\.\\",
    "\\\\.\\C:\\child",
    "//./C:/child",
    "\\\\.\\pipe\\vmaf_mkdirp",
};

static char *test_mkdirp_incomplete_root(void)
{
    for (size_t i = 0; i < sizeof(incomplete_roots) / sizeof(incomplete_roots[0]); ++i) {
        mu_assert_msg(check_mkdirp_errno(incomplete_roots[i], EINVAL,
                                         "mkdirp on a path without a complete volume root "
                                         "must fail with EINVAL"));
    }
    return NULL;
}

/* A probe the UNC case can meet (test_mkdirp_unc.c) and the verdict it must
 * reach: skip only when the share root reports the share unavailable; fail
 * on any other share-root error, and on every lookup result below a share
 * root that answered except the directory itself.  The skip rows list every
 * error unc_share_unavailable() takes, in the order of its list; a change to
 * that list changes these rows. */
struct unc_probe_case {
    struct unc_probe probe;
    int skip;
    int fail;
};

/* A share root that refused with err; the directory was not looked up. */
#define UNC_SHARE_REFUSED(err) {0, (err), INVALID_FILE_ATTRIBUTES, ERROR_SUCCESS}
/* A share root that answered, then the directory lookup's attrs and err. */
#define UNC_BELOW_SHARE(attrs, err) {1, ERROR_SUCCESS, (attrs), (err)}

static const struct unc_probe_case unc_probe_cases[] = {
    {UNC_BELOW_SHARE(FILE_ATTRIBUTE_DIRECTORY, ERROR_SUCCESS), 0, 0},
    {UNC_SHARE_REFUSED(ERROR_ACCESS_DENIED), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_REM_NOT_LIST), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_BAD_NETPATH), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_NETNAME_DELETED), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_BAD_DEV_TYPE), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_BAD_NET_NAME), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_NO_NET_OR_BAD_PATH), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_NO_NETWORK), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_NETWORK_UNREACHABLE), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_HOST_UNREACHABLE), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_LOGON_FAILURE), 1, 0},
    {UNC_SHARE_REFUSED(ERROR_INVALID_NAME), 0, 1},
    {UNC_SHARE_REFUSED(ERROR_PATH_NOT_FOUND), 0, 1},
    {UNC_SHARE_REFUSED(ERROR_FILE_NOT_FOUND), 0, 1},
    {UNC_SHARE_REFUSED(ERROR_DIR_NOT_ROOT), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_ACCESS_DENIED), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_NO_NET_OR_BAD_PATH), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_BAD_NETPATH), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_FILE_NOT_FOUND), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_PATH_NOT_FOUND), 0, 1},
    {UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_INVALID_NAME), 0, 1},
    {UNC_BELOW_SHARE(FILE_ATTRIBUTE_NORMAL, ERROR_SUCCESS), 0, 1},
};

static char *test_mkdirp_unc_probe_verdict(void)
{
    /* Forced probes, the unexpected errors included: the UNC case must never
     * turn a broken fixture, or a share that answered and then hid the
     * directory, into a skip. */
    for (size_t i = 0; i < sizeof(unc_probe_cases) / sizeof(unc_probe_cases[0]); ++i) {
        const struct unc_probe_case *pc = &unc_probe_cases[i];
        int skip = -1;
        const char *msg = unc_probe_verdict(&pc->probe, "(forced probe)", &skip);
        mu_assert("a forced UNC probe must reach its verdict",
                  skip == pc->skip && (msg != NULL) == pc->fail);
    }
    return NULL;
}
#endif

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
    FILE *fp = vmaf_fopen_utf8(path, "w");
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
    char *msg = create_entry(c.entry, target) == 0 ? NULL : "creating the entry must succeed";
    if (msg == NULL) {
        msg = check_mkdirp_errno(
            c.entry, EEXIST, "mkdirp on an entry that is not a directory must fail with EEXIST");
    }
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

#ifdef _WIN32
#define TMP_VALUE_LEN 32767
#define EURO_NAME_COUNT 100

/* The TMP value GetTempPathW() reads first, saved in a new heap buffer:
 * *saved is NULL when TMP is unset.  0 on success, -1 on failure. */
static int save_tmp(wchar_t **saved)
{
    *saved = (wchar_t *)malloc(TMP_VALUE_LEN * sizeof(wchar_t));
    if (*saved == NULL)
        return -1;
    const DWORD n = GetEnvironmentVariableW(L"TMP", *saved, TMP_VALUE_LEN);
    if (n > 0 && n < TMP_VALUE_LEN)
        return 0;
    free(*saved);
    *saved = NULL;
    return n == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND ? 0 : -1;
}

/* "<temporary directory><100 x U+20AC>" in a new heap buffer, created as a
 * directory: 300 UTF-8 bytes for 100 UTF-16 units, so the cases below it
 * pass a temporary directory whose UTF-8 spelling is longer than MAX_PATH
 * while its UTF-16 spelling stays short.  NULL on failure. */
static char *make_euro_parent(void)
{
    char *base = temp_base_utf8();
    char *out = base != NULL ? (char *)malloc(CASE_DIR_LEN) : NULL;
    int made = -1;
    if (out != NULL) {
        int n = snprintf(out, CASE_DIR_LEN, "%s", base);
        for (int i = 0; i < EURO_NAME_COUNT && n > 0 && n < CASE_DIR_LEN; ++i)
            n += snprintf(out + n, (size_t)(CASE_DIR_LEN - n), "\xE2\x82\xAC");
        if (n > 0 && n < CASE_DIR_LEN)
            made = vmaf_mkdir_utf8(out, 0700);
    }
    free(base);
    if (made == 0)
        return out;
    free(out);
    return NULL;
}

/* Point TMP at parent: 0 on success, -1 on failure. */
static int set_tmp_utf8(const char *parent)
{
    wchar_t *wide = case_wide_path(parent);
    if (wide == NULL)
        return -1;
    const int rc = SetEnvironmentVariableW(L"TMP", wide) ? 0 : -1;
    free(wide);
    return rc;
}

/* The checks below the non-ASCII parent: a tree case that must lie below
 * it, and a regular file in the middle of a path.  NULL, or the first
 * failure message. */
static char *run_euro_cases(const char *parent)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing a case below a non-ASCII temporary directory must succeed",
              open_tree_case(&c) == 0);
    char *msg = strncmp(c.dir, parent, strnlen(parent, CASE_DIR_LEN)) == 0 ?
                    check_tree_mkdirp(&c, c.below,
                                      "mkdirp below a non-ASCII temporary directory must succeed") :
                    "the case directory must lie below the non-ASCII temporary directory";
    msg = finish_case(close_tree_case(&c), msg,
                      "removing the case below the non-ASCII temporary directory must succeed");
    if (msg != NULL)
        return msg;
    return check_entry(NULL, "/entry/leaf", ENOTDIR,
                       "mkdirp below a regular file in a non-ASCII temporary directory must "
                       "fail with ENOTDIR");
}

static char *test_mkdirp_non_ascii_parent(void)
{
    /* A temporary directory whose UTF-8 spelling is longer than MAX_PATH
     * bytes: a user profile with non-ASCII letters gives one.  The fixtures
     * must still spell every case path, and mkdirp() must take it.  TMP is
     * restored and the parent removed on every exit after they changed. */
    wchar_t *saved = NULL;
    mu_assert("saving TMP must succeed", save_tmp(&saved) == 0);
    char *parent = make_euro_parent();
    char *msg = "creating the non-ASCII temporary directory must succeed";
    if (parent != NULL) {
        msg = set_tmp_utf8(parent) == 0 ? run_euro_cases(parent) : "setting TMP must succeed";
        const int restored = SetEnvironmentVariableW(L"TMP", saved);
        if (msg == NULL && !restored)
            msg = "restoring TMP must succeed";
        msg = finish_case(teardown_remove(parent, 0, 0), msg,
                          "removing the non-ASCII temporary directory must succeed");
    }
    free(parent);
    free(saved);
    return msg;
}
#endif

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
   * for over-long names only; test_mkdirp_read_only.c tells the mkdir errno
   * from the lookup errno.  Unlike a permission error, root cannot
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

static const MuTest common_tests[] = {
    MU_TEST(test_mkdirp_null_path),
    MU_TEST(test_mkdirp_single_level),
    MU_TEST(test_mkdirp_idempotent_eexist),
    MU_TEST(test_mkdirp_normalize_double_slash),
    MU_TEST(test_mkdirp_regular_file_prefix),
    MU_TEST(test_mkdirp_regular_file_trailing_separator),
#ifdef _WIN32
    MU_TEST(test_mkdirp_from_drive_root_cwd),
#endif
    MU_TEST(test_strerror_portable_no_buffer),
    MU_TEST(test_strerror_portable_text_and_cut),
};

#ifdef _WIN32
/* The drive-root, volume-root and TMP cases need the Windows path syntax
 * and environment. */
static const MuTest windows_tests[] = {
    MU_TEST(test_mkdirp_existing_drive_root), MU_TEST(test_mkdirp_non_ascii_parent),
    MU_TEST(test_mkdirp_extended_path),       MU_TEST(test_mkdirp_incomplete_root),
    MU_TEST(test_mkdirp_unc_probe_verdict),
};
#else
/* The link cases need POSIX symlink(); the long-name case needs NAME_MAX.
 * The read-only case lives in test_mkdirp_read_only.c, so its skip under
 * root does not hide these results. */
static const MuTest posix_tests[] = {
    MU_TEST(test_mkdirp_symlink_loop_prefix),
    MU_TEST(test_mkdirp_dangling_symlink_prefix),
    MU_TEST(test_mkdirp_dangling_symlink_trailing_separator),
    MU_TEST(test_mkdirp_name_too_long),
};
#endif

/* Run the mkdirp tests and return the first failure message, or NULL on
 * success. */
char *run_tests(void)
{
    char *msg = mu_run_table(common_tests, MU_TABLE_LEN(common_tests));
    if (msg)
        return msg;
#ifdef _WIN32
    return mu_run_table(windows_tests, MU_TABLE_LEN(windows_tests));
#else
    return mu_run_table(posix_tests, MU_TABLE_LEN(posix_tests));
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
