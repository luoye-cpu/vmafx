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
 * temporary directory whose UTF-8 spelling exceeds MAX_PATH, pins EINVAL
 * for a path that starts with two separators but holds no complete volume
 * root (device paths included), creates a tree through an extended-length
 * path, and pins the verdict of the UNC probe on forced share and lookup
 * results, including the descendant lookup after a denied enumeration.
 * test_mkdirp_unc.c covers the plain UNC spelling, test_mkdirp_root_lookups.c
 * the lookups a volume root takes,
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
#include <wchar.h>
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

/* Fill the first n bytes of buf with ch. */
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

/* System error 1203 can mean an invalid path as well as no network provider. */
#define UNC_AMBIGUOUS_PATH 1203u

#define UNC_CALL_BITS 2u
enum unc_call {
    UNC_FIND = 1u,
    UNC_CLOSE = 2u,
    UNC_ATTRIBUTES = 3u,
    UNC_FIND_CLOSE = (UNC_FIND << UNC_CALL_BITS) | UNC_CLOSE,
    UNC_FIND_ATTRIBUTES = (UNC_FIND << UNC_CALL_BITS) | UNC_ATTRIBUTES,
    UNC_FIND_CLOSE_ATTRIBUTES = (UNC_FIND_CLOSE << UNC_CALL_BITS) | UNC_ATTRIBUTES,
};

struct unc_probe_case {
    DWORD find_err, close_err, attrs, attr_err;
    unsigned calls;
    int skip, fail;
};

#define UNC_SHARE_REFUSED(err, skip)                                                               \
    {(err), 0, INVALID_FILE_ATTRIBUTES, 0, UNC_FIND, (skip), !(skip)}
#define UNC_ENUM_DENIED(attrs, err, skip, fail)                                                    \
    {ERROR_ACCESS_DENIED, 0, (attrs), (err), UNC_FIND_ATTRIBUTES, (skip), (fail)}
#define UNC_BELOW_SHARE(attrs, err, fail)                                                          \
    {0, 0, (attrs), (err), UNC_FIND_CLOSE_ATTRIBUTES, 0, (fail)}

static const struct unc_probe_case unc_probe_cases[] = {
    UNC_BELOW_SHARE(FILE_ATTRIBUTE_DIRECTORY, ERROR_SUCCESS, 0),
    {ERROR_FILE_NOT_FOUND, 0, FILE_ATTRIBUTE_DIRECTORY, 0, UNC_FIND_ATTRIBUTES, 0, 0},
    {ERROR_FILE_NOT_FOUND, 0, INVALID_FILE_ATTRIBUTES, ERROR_ACCESS_DENIED, UNC_FIND_ATTRIBUTES, 0,
     1},
    UNC_SHARE_REFUSED(ERROR_NO_MORE_FILES, 0),
    {0, ERROR_ACCESS_DENIED, INVALID_FILE_ATTRIBUTES, 0, UNC_FIND_CLOSE, 0, 1},
    UNC_ENUM_DENIED(FILE_ATTRIBUTE_DIRECTORY, ERROR_SUCCESS, 0, 0),
    UNC_ENUM_DENIED(INVALID_FILE_ATTRIBUTES, ERROR_ACCESS_DENIED, 1, 0),
    UNC_ENUM_DENIED(INVALID_FILE_ATTRIBUTES, ERROR_BAD_NET_NAME, 1, 0),
    UNC_ENUM_DENIED(INVALID_FILE_ATTRIBUTES, ERROR_FILE_NOT_FOUND, 0, 1),
    UNC_ENUM_DENIED(INVALID_FILE_ATTRIBUTES, ERROR_GEN_FAILURE, 0, 1),
    UNC_ENUM_DENIED(FILE_ATTRIBUTE_NORMAL, ERROR_SUCCESS, 0, 1),
    UNC_SHARE_REFUSED(ERROR_LOGON_FAILURE, 1),
    UNC_SHARE_REFUSED(ERROR_BAD_NETPATH, 1),
    UNC_SHARE_REFUSED(ERROR_BAD_NET_NAME, 1),
    UNC_SHARE_REFUSED(ERROR_NETNAME_DELETED, 1),
    UNC_SHARE_REFUSED(ERROR_NO_NETWORK, 1),
    UNC_SHARE_REFUSED(ERROR_NETWORK_UNREACHABLE, 1),
    UNC_SHARE_REFUSED(ERROR_HOST_UNREACHABLE, 1),
    UNC_SHARE_REFUSED(UNC_AMBIGUOUS_PATH, 0),
    UNC_SHARE_REFUSED(ERROR_REM_NOT_LIST, 0),
    UNC_SHARE_REFUSED(ERROR_BAD_DEV_TYPE, 0),
    UNC_SHARE_REFUSED(ERROR_INVALID_NAME, 0),
    UNC_SHARE_REFUSED(ERROR_PATH_NOT_FOUND, 0),
    UNC_SHARE_REFUSED(ERROR_DIR_NOT_ROOT, 0),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_ACCESS_DENIED, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_LOGON_FAILURE, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_BAD_NET_NAME, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_NETNAME_DELETED, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_NO_NETWORK, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_NETWORK_UNREACHABLE, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_HOST_UNREACHABLE, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, UNC_AMBIGUOUS_PATH, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_BAD_NETPATH, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_FILE_NOT_FOUND, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_PATH_NOT_FOUND, 1),
    UNC_BELOW_SHARE(INVALID_FILE_ATTRIBUTES, ERROR_INVALID_NAME, 1),
    UNC_BELOW_SHARE(FILE_ATTRIBUTE_NORMAL, ERROR_SUCCESS, 1),
};

static const wchar_t *const fake_unc_dir = L"\\\\localhost\\C$\\case";

static struct unc_probe_trace {
    const struct unc_probe_case *row;
    unsigned calls;
    size_t count;
    int args_ok;
} unc_trace;

static void record_unc_call(unsigned call, int args_ok)
{
    if (unc_trace.count >= 3u) {
        unc_trace.args_ok = 0;
        return;
    }
    unc_trace.calls = (unc_trace.calls << UNC_CALL_BITS) | call;
    ++unc_trace.count;
    unc_trace.args_ok = unc_trace.args_ok && args_ok;
}

static HANDLE fake_unc_find(LPCWSTR path, LPWIN32_FIND_DATAW data)
{
    record_unc_call(UNC_FIND, wcscmp(path, L"\\\\localhost\\C$\\*") == 0 && data != NULL);
    SetLastError(unc_trace.row->find_err);
    return unc_trace.row->find_err == ERROR_SUCCESS ? &unc_trace : INVALID_HANDLE_VALUE;
}

static BOOL fake_unc_close(HANDLE handle)
{
    record_unc_call(UNC_CLOSE, handle == &unc_trace);
    SetLastError(unc_trace.row->close_err);
    return unc_trace.row->close_err == ERROR_SUCCESS;
}

static DWORD fake_unc_attributes(LPCWSTR path)
{
    record_unc_call(UNC_ATTRIBUTES, wcscmp(path, fake_unc_dir) == 0);
    SetLastError(unc_trace.row->attr_err);
    return unc_trace.row->attrs;
}

static char *test_mkdirp_unc_probe_verdict(void)
{
    static const struct unc_lookup_ops ops = {fake_unc_find, fake_unc_close, fake_unc_attributes};
    wchar_t *other_drive = unc_root_pattern('D');
    mu_assert("spelling the share pattern must succeed", other_drive != NULL);
    const int matches_drive = wcscmp(other_drive, L"\\\\localhost\\D$\\*") == 0;
    free(other_drive);
    mu_assert("the share pattern uses the requested drive", matches_drive);
    for (size_t i = 0; i < sizeof(unc_probe_cases) / sizeof(unc_probe_cases[0]); ++i) {
        const struct unc_probe_case *pc = &unc_probe_cases[i];
        unc_trace = (struct unc_probe_trace){pc, 0, 0, 1};
        const struct unc_probe probe = look_up_unc('C', fake_unc_dir, &ops);
        mu_assert("UNC enumeration, close and lookup must use the expected arguments and order",
                  unc_trace.args_ok && unc_trace.calls == pc->calls);
        int skip = -1;
        const char *msg = unc_probe_verdict(&probe, "(forced probe)", &skip);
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

/* Check an open regular-file or symlink case, then remove its tree. */
static char *check_open_entry(struct entry_case *c, const char *target, int expect_below,
                              const char *expect_msg)
{
    char *msg = create_entry(c->entry, target) == 0 ? NULL : "creating the entry must succeed";
    if (msg == NULL) {
        msg = check_mkdirp_errno(
            c->entry, EEXIST, "mkdirp on an entry that is not a directory must fail with EEXIST");
    }
    if (msg == NULL)
        msg = check_mkdirp_errno(c->below, expect_below, expect_msg);
    return finish_entry_case(c, msg, "removing the entry case must succeed");
}

static char *check_entry(const char *target, const char *below_suffix, int expect_below,
                         const char *expect_msg)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the entry case must succeed",
              open_entry_case(&c, "/entry", below_suffix) == 0);
    return check_open_entry(&c, target, expect_below, expect_msg);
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
#define TMP_VALUE_LEN (32767u + 1u)

/* On success NULL represents a missing TMP, and L"" represents an empty TMP. */
static int save_tmp(wchar_t **saved)
{
    *saved = (wchar_t *)malloc(TMP_VALUE_LEN * sizeof(wchar_t));
    if (*saved == NULL)
        return -1;
    SetLastError(ERROR_SUCCESS);
    const DWORD n = GetEnvironmentVariableW(L"TMP", *saved, TMP_VALUE_LEN);
    const DWORD err = n == 0 ? GetLastError() : ERROR_SUCCESS;
    if (n < TMP_VALUE_LEN && err == ERROR_SUCCESS) {
        (*saved)[n] = L'\0';
        return 0;
    }
    free(*saved);
    *saved = NULL;
    return err == ERROR_ENVVAR_NOT_FOUND ? 0 : -1;
}

static int set_tmp(const wchar_t *value)
{
    if (SetEnvironmentVariableW(L"TMP", value))
        return 0;
    const DWORD err = GetLastError();
    return value == NULL && err == ERROR_ENVVAR_NOT_FOUND ? 0 : -1;
}

static int tmp_matches(const wchar_t *expected)
{
    wchar_t *value = NULL;
    const int saved = save_tmp(&value);
    const int matches =
        saved == 0 &&
        (expected != NULL ? value != NULL && wcscmp(value, expected) == 0 : value == NULL);
    free(value);
    return matches;
}

static char *check_tmp_round_trip(const wchar_t *initial)
{
    wchar_t *saved = NULL;
    if (set_tmp(initial) != 0 || save_tmp(&saved) != 0)
        return "setting and saving the fixture TMP must succeed";
    char *msg = NULL;
    if (set_tmp(L"replacement") != 0 || set_tmp(saved) != 0)
        msg = "changing and restoring the fixture TMP must succeed";
    else if (!tmp_matches(initial))
        msg = "restored TMP must match the initial value and presence";
    free(saved);
    return msg;
}

static char *test_save_tmp(void)
{
    static const wchar_t *const values[] = {NULL, L"", L"original"};
    wchar_t *original = NULL;
    mu_assert("saving the original TMP must succeed", save_tmp(&original) == 0);
    char *msg = NULL;
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]) && msg == NULL; ++i)
        msg = check_tmp_round_trip(values[i]);
    const int restored = set_tmp(original);
    free(original);
    if (restored != 0) {
        if (fprintf(stderr, "restoring the original TMP failed\n") < 0 && msg == NULL)
            return "the TMP restoration failure could not be written to stderr";
        if (msg == NULL)
            return "restoring the original TMP must succeed";
    }
    return msg;
}

#define EURO_UTF8 "\xE2\x82\xAC"
#define EURO_EXPECTED_PREFIX "C:\\\xE2\x82\xAC\xE2\x82\xAC"
#define EURO_TREE_DIR "\\tree"
#define EURO_FILE_DIR "\\file"
#define EURO_FILE_BELOW "/entry/leaf"
/* The file case has the longest suffix below the unique parent. */
#define EURO_CASE_SUFFIX_LEN (sizeof(EURO_FILE_DIR) + sizeof(EURO_FILE_BELOW) - 2u)
/* Directory creation must leave room for an 8.3 name after the deepest directory. */
#define EURO_TREE_SUFFIX_LEN (sizeof(EURO_TREE_DIR) + sizeof(MKDIRP_LEAF_SUB) - 2u)
#define EURO_MAX_DIR_UNITS (MAX_PATH - 12u)

static int advance_euro_offset(int written, size_t capacity, size_t *used)
{
    if (written < 0 || (size_t)written >= capacity - *used)
        return -1;
    *used += (size_t)written;
    return 0;
}

static int format_euro_prefix(char *out, size_t capacity, const char *base, size_t euro_count)
{
    size_t used = 0;
    const int base_written = snprintf(out, capacity, "%s", base);
    if (advance_euro_offset(base_written, capacity, &used) != 0)
        return -1;
    for (size_t i = 0; i < euro_count && i < MAX_PATH; ++i) {
        const int written = snprintf(&out[used], capacity - used, "%s", EURO_UTF8);
        if (advance_euro_offset(written, capacity, &used) != 0)
            return -1;
    }
    return euro_count <= MAX_PATH ? 0 : -1;
}

static int euro_path_fits(size_t base_units, size_t component_units)
{
    return base_units < MAX_PATH && component_units < MAX_PATH &&
           base_units + component_units + EURO_CASE_SUFFIX_LEN < MAX_PATH;
}

/* A zero budget selects the short base. The UTF-8 prefix alone must exceed
 * MAX_PATH, regardless of the process ID or sequence in the unique suffix. */
static size_t euro_count_for_base(size_t base_units, size_t base_bytes)
{
    const size_t count =
        base_bytes > MAX_PATH ? 1u : (MAX_PATH - base_bytes) / (sizeof(EURO_UTF8) - 1u) + 1u;
    const size_t component = count + MKDIRP_UNIQUE_NAME_MAX;
    if (!euro_path_fits(base_units, component) ||
        base_units + component + EURO_TREE_SUFFIX_LEN > EURO_MAX_DIR_UNITS)
        return 0u;
    return count;
}

static char *test_euro_parent_budget(void)
{
    const size_t short_units = sizeof("C:\\") - 1u + MKDIRP_UNIQUE_NAME_MAX + 1u;
    mu_assert("the 216-unit ASCII temp base must select the short base",
              euro_count_for_base(216u, 216u) == 0u);
    const size_t count = euro_count_for_base(short_units, short_units);
    mu_assert("the short base must allow a UTF-8 prefix above MAX_PATH",
              short_units + count * (sizeof(EURO_UTF8) - 1u) > MAX_PATH);
    mu_assert("all paths below the short base must fit in UTF-16",
              short_units + count + MKDIRP_UNIQUE_NAME_MAX + EURO_CASE_SUFFIX_LEN < MAX_PATH);

    const size_t limit = EURO_MAX_DIR_UNITS - EURO_TREE_SUFFIX_LEN - MKDIRP_UNIQUE_NAME_MAX - 1u;
    mu_assert("an exact directory budget fits one Euro",
              euro_count_for_base(limit, MAX_PATH) == 1u);
    mu_assert("one unit over the directory budget selects the short base",
              euro_count_for_base(limit + 1u, MAX_PATH) == 0u);
    const size_t multibyte_units = 120u;
    mu_assert("one Euro ending at MAX_PATH bytes is insufficient",
              euro_count_for_base(multibyte_units, MAX_PATH - 3u) == 2u);
    mu_assert("one Euro ending above MAX_PATH bytes is sufficient",
              euro_count_for_base(multibyte_units, MAX_PATH - 2u) == 1u);
    return NULL;
}

static char *test_euro_parent_bounds(void)
{
    const size_t component = MKDIRP_UNIQUE_NAME_MAX + 1u;
    const size_t limit = MAX_PATH - component - EURO_CASE_SUFFIX_LEN;
    mu_assert("the complete fixture may use MAX_PATH minus one units",
              euro_path_fits(limit - 1u, component));
    mu_assert("the complete fixture cannot use MAX_PATH units", !euro_path_fits(limit, component));

    const size_t capacity = sizeof(EURO_EXPECTED_PREFIX);
    char *prefix = (char *)malloc(capacity);
    mu_assert("allocating the Euro prefix must succeed", prefix != NULL);
    const int formatted = format_euro_prefix(prefix, capacity, "C:\\", 2) == 0 &&
                          strcmp(prefix, EURO_EXPECTED_PREFIX) == 0;
    const int refused = formatted && format_euro_prefix(prefix, capacity - 1u, "C:\\", 2) == -1;
    free(prefix);
    mu_assert("formatting must fit the full prefix and terminator", formatted);
    mu_assert("formatting must refuse a truncated Euro write", refused);
    size_t used = sizeof("C:\\") - 1u;
    mu_assert("a negative write result must leave the offset unchanged",
              advance_euro_offset(-1, capacity, &used) == -1 && used == sizeof("C:\\") - 1u);
    return NULL;
}

static char *make_euro_parent(const char *base, size_t euro_count, char *out)
{
    char *prefix = (char *)malloc(CASE_DIR_LEN);
    if (prefix == NULL)
        return "allocating the non-ASCII directory prefix must succeed";
    char *msg = NULL;
    if (format_euro_prefix(prefix, CASE_DIR_LEN, base, euro_count) != 0)
        msg = "formatting the non-ASCII directory prefix must succeed";
    else if (windows_mkdtemp(out, CASE_DIR_LEN, prefix) == NULL)
        msg = "creating the non-ASCII temporary directory must succeed";
    free(prefix);
    return msg;
}

static int open_euro_case(struct entry_case *c, const char *parent, const char *dir_suffix,
                          const char *entry_suffix, const char *below_suffix)
{
    c->dir = case_path(parent, dir_suffix);
    if (c->dir == NULL || vmaf_mkdir_utf8(c->dir, 0700) != 0) {
        free_entry_case(c);
        return -1;
    }
    return prepare_entry_case(c, entry_suffix, below_suffix);
}

static char *run_euro_cases(const char *parent)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing a tree case below the non-ASCII parent must succeed",
              open_euro_case(&c, parent, EURO_TREE_DIR, MKDIRP_LEAF, MKDIRP_LEAF_SUB) == 0);
    char *msg =
        check_tree_mkdirp(&c, c.below, "mkdirp below a non-ASCII temporary directory must succeed");
    mu_assert_msg(
        finish_case(close_tree_case(&c), msg, "removing the non-ASCII tree must succeed"));
    mu_assert("preparing a file case below the non-ASCII parent must succeed",
              open_euro_case(&c, parent, EURO_FILE_DIR, "/entry", EURO_FILE_BELOW) == 0);
    return check_open_entry(&c, NULL, ENOTDIR,
                            "mkdirp below a regular file in a non-ASCII temporary directory must "
                            "fail with ENOTDIR");
}

static char *run_euro_fixture(const char *base, size_t euro_count)
{
    char *parent = (char *)malloc(CASE_DIR_LEN);
    char *other = (char *)malloc(CASE_DIR_LEN);
    if (parent == NULL || other == NULL) {
        free(other);
        free(parent);
        return "allocating the non-ASCII parents must succeed";
    }
    char *msg = make_euro_parent(base, euro_count, parent);
    const int made = msg == NULL;
    if (made) {
        msg = make_euro_parent(base, euro_count, other);
        if (msg == NULL) {
            if (strcmp(parent, other) != 0) {
                msg = finish_case(teardown_remove(other, 0, 0), NULL,
                                  "removing the second non-ASCII parent must succeed");
            } else {
                msg = "two fixture parents must have different names";
            }
        }
        if (msg == NULL) {
            msg = strnlen(parent, CASE_DIR_LEN) > MAX_PATH ?
                      run_euro_cases(parent) :
                      "the non-ASCII parent must exceed MAX_PATH in UTF-8 bytes";
        }
        msg = finish_case(teardown_remove(parent, 0, 0), msg,
                          "removing the non-ASCII parent must succeed");
    }
    free(other);
    free(parent);
    return msg;
}

/* A unique directory at the root of the temp drive, without a trailing separator. */
static char *make_short_euro_dir(const char *temp_base)
{
    if (strncmp(temp_base, "\\\\?\\", 4u) == 0)
        temp_base = &temp_base[4];
    if (strnlen(temp_base, 3u) < 3u || temp_base[1] != ':' || !mkdirp_is_separator(temp_base[2]))
        return NULL;
    const size_t root_len = sizeof("C:\\");
    char *root = (char *)malloc(root_len);
    if (root == NULL)
        return NULL;
    const int n = snprintf(root, root_len, "%c:\\", temp_base[0]);
    char *dir = n == (int)root_len - 1 ? (char *)malloc(CASE_DIR_LEN) : NULL;
    if (dir != NULL && windows_mkdtemp(dir, CASE_DIR_LEN, root) == NULL) {
        free(dir);
        dir = NULL;
    }
    free(root);
    return dir;
}

static char *euro_base_failure(size_t temp_units, size_t temp_bytes)
{
    if (fprintf(stderr,
                "non-ASCII fixture: temporary base has %zu UTF-16 units and %zu UTF-8 "
                "bytes; no usable short base on its drive\n",
                temp_units, temp_bytes) < 0)
        return "the non-ASCII fixture path lengths could not be written to stderr";
    return "creating a short base with room for the non-ASCII fixture must succeed";
}

static char *run_euro_fixture_at_base(const char *temp_base)
{
    wchar_t *wide = case_wide_path(temp_base);
    if (wide == NULL)
        return "the temporary base must have a valid UTF-16 spelling";
    const size_t temp_units = wcsnlen(wide, CASE_PATH_LEN);
    const size_t temp_bytes = strnlen(temp_base, CASE_DIR_LEN);
    free(wide);
    const size_t count = euro_count_for_base(temp_units, temp_bytes);
    if (count != 0u)
        return run_euro_fixture(temp_base, count);

    char *short_dir = make_short_euro_dir(temp_base);
    if (short_dir == NULL)
        return euro_base_failure(temp_units, temp_bytes);
    char *short_base = case_path(short_dir, "\\");
    const size_t short_len = short_base != NULL ? strnlen(short_base, CASE_PATH_LEN) : 0u;
    const size_t short_count = short_len != 0u ? euro_count_for_base(short_len, short_len) : 0u;
    char *msg = short_count != 0u ? run_euro_fixture(short_base, short_count) :
                                    euro_base_failure(temp_units, temp_bytes);
    const int closed = teardown_remove(short_dir, 0, 0);
    free(short_base);
    free(short_dir);
    return finish_case(closed, msg, "removing the short non-ASCII fixture base must succeed");
}

static char *test_mkdirp_non_ascii_parent(void)
{
    char *base = temp_base_utf8();
    mu_assert("reading the temporary directory must succeed", base != NULL);
    char *msg = run_euro_fixture_at_base(base);
    free(base);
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
    MU_TEST(test_euro_parent_bounds),         MU_TEST(test_save_tmp),
    MU_TEST(test_mkdirp_extended_path),       MU_TEST(test_mkdirp_incomplete_root),
    MU_TEST(test_mkdirp_unc_probe_verdict),   MU_TEST(test_euro_parent_budget),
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
