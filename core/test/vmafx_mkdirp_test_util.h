/**
 *
 *  Copyright 2026 Lusoris.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

/*
 * Fixtures shared by the mkdirp tests: test_mkdirp.c on every platform and
 * test_mkdirp_unc.c on Windows.  Paths built here live on the heap (the
 * flawfinder-new gate refuses new fixed-size char arrays), formatting and
 * diagnostic output are checked, and a case spells every path its teardown
 * removes before the call under test, so every exit can remove the tree.
 * Fixture paths are UTF-8, as mkdirp() takes them; on Windows the fixtures
 * create and remove them through the wide Win32 calls.
 */

#ifndef VMAFX_MKDIRP_TEST_UTIL_H
#define VMAFX_MKDIRP_TEST_UTIL_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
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

/* NOLINTBEGIN(modernize-use-nullptr): C header. The fork builds C as C23,
 * where clang-tidy also proposes the `nullptr` keyword, but MSVC's documented
 * /std:clatest C23 feature set does not include `nullptr` while the required
 * Windows build compiles the tests including this header with cl.exe.
 * ADR-1138. */

/* Path buffer sizes in UTF-8 bytes.  GetTempPathW() returns at most
 * MAX_PATH + 1 (261) UTF-16 units, and one unit takes at most three UTF-8
 * bytes (a surrogate pair is two units and four bytes), so the temporary
 * directory needs up to 3 * 261 bytes; 64 more hold the
 * vmaf_mkdirp_<pid>_<seq> name and the NUL.  A case path adds at most 128
 * bytes below its directory.  A non-ASCII temporary directory of under
 * MAX_PATH units therefore always fits (test_mkdirp_non_ascii_parent). */
#define CASE_DIR_LEN (3 * (260 + 1) + 64)
#define CASE_PATH_LEN (CASE_DIR_LEN + 128)
#define MKDIRP_ERRTEXT_LEN 128

/* The two directories a tree case creates below its temporary directory. */
#ifdef _WIN32
#define MKDIRP_LEAF "\\leaf"
#define MKDIRP_LEAF_SUB "\\leaf\\sub"
#else
#define MKDIRP_LEAF "/leaf"
#define MKDIRP_LEAF_SUB "/leaf/sub"
#endif

#ifdef _WIN32
/* The errno for the Win32 error of a removal or lookup. */
static inline int win32_path_errno(DWORD err)
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
        return ENOENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
        return EACCES;
    case ERROR_DIR_NOT_EMPTY:
        return ENOTEMPTY;
    default:
        return EIO;
    }
}

/* The UTF-16 spelling of a UTF-8 case path in a new heap buffer of
 * CASE_PATH_LEN units, converted by vmaf_path_utf8_to_wide() in
 * path_utf8.c (a case path is shorter than CASE_PATH_LEN bytes, and its
 * UTF-16 spelling has no more units than it has bytes); NULL with the errno
 * of that call, or ENOMEM. */
static inline wchar_t *case_wide_path(const char *path)
{
    wchar_t *out = (wchar_t *)malloc(CASE_PATH_LEN * sizeof(wchar_t));
    if (out == NULL) {
        errno = ENOMEM;
        return NULL;
    }
    if (vmaf_path_utf8_to_wide(path, out, CASE_PATH_LEN) == 0)
        return out;
    const int err = errno;
    free(out);
    errno = err;
    return NULL;
}

/* The temporary directory, with its trailing separator, as UTF-8 in a new
 * heap buffer, or NULL.  GetTempPathW() returns at most MAX_PATH + 1
 * characters. */
static inline char *temp_base_utf8(void)
{
    wchar_t *wide = (wchar_t *)malloc((MAX_PATH + 2) * sizeof(wchar_t));
    if (wide == NULL)
        return NULL;
    char *out = NULL;
    const DWORD len = GetTempPathW((DWORD)(MAX_PATH + 2), wide);
    if (len > 0 && len < (DWORD)(MAX_PATH + 2)) {
        const int size =
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0, NULL, NULL);
        out = size > 0 ? (char *)malloc((size_t)size) : NULL;
        if (out != NULL && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, out, size,
                                               NULL, NULL) != size) {
            free(out);
            out = NULL;
        }
    }
    free(wide);
    return out;
}
#endif

/* Portable mkdtemp replacement: MSYS2/MinGW64 in GitHub Actions does not
 * expose a usable /tmp from the MINGW64 shell.  On _WIN32 the helper takes
 * the temporary directory from GetTempPathW() as UTF-8 and creates a
 * uniquely named subdirectory with vmaf_mkdir_utf8(), so a non-ASCII
 * temporary path reaches mkdirp() in the encoding it expects.  On POSIX it
 * fills the buffer with a /tmp/vmaf_mkdirp_XXXXXX template and delegates to
 * mkdtemp(3).  The caller passes a buffer and its size; the helper fills it
 * and returns it on success (NULL on failure).  The caller removes the
 * directory with remove_dir(). */
static inline char *portable_mkdtemp(char *tmpl, size_t tmpl_len)
{
#ifdef _WIN32
    /* Windows can defer the delete of a parent until after its removal
     * returns.  A per-call sequence keeps later tests from colliding with
     * that delete-pending name even when the PID is unchanged, and a name
     * that already exists (left by an earlier run under the same PID) moves
     * on to the next number, at most 100 times. */
    static unsigned long mkdtemp_seq;
    char *base = temp_base_utf8();
    if (base == NULL)
        return NULL;
    char *made = NULL;
    for (int attempt = 0; attempt < 100 && made == NULL; ++attempt) {
        const int n = snprintf(tmpl, tmpl_len, "%svmaf_mkdirp_%lu_%lu", base,
                               (unsigned long)GetCurrentProcessId(), ++mkdtemp_seq);
        if (n <= 0 || (size_t)n >= tmpl_len)
            break;
        if (vmaf_mkdir_utf8(tmpl, 0700) == 0)
            made = tmpl;
        else if (errno != EEXIST)
            break;
    }
    free(base);
    return made;
#else
    int n = snprintf(tmpl, tmpl_len, "/tmp/vmaf_mkdirp_XXXXXX");
    if (n <= 0 || (size_t)n >= tmpl_len)
        return NULL;
    return mkdtemp(tmpl);
#endif
}
#define MKDTEMP(tmpl, len) portable_mkdtemp(tmpl, len)

/* A path separator as the platform's mkdirp() splits on it. */
static inline int mkdirp_is_separator(char c)
{
#ifdef _WIN32
    return c == '\\' || c == '/';
#else
    return c == '/';
#endif
}

/* Report a mkdirp() call that did not give the expected result: print the
 * path, the return code and the errno with its text to stderr, then hand the
 * expectation back as the mu_assert message.  The message is the caller's
 * string literal, so the runner frees nothing.  The public mkdirp() surface
 * does not return the prefix that failed, so the report names the input
 * path only. */
static inline char *mkdirp_failure(const char *expect, const char *path, int rc, int err)
{
    char *errbuf = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    const char *text = vmaf_strerror_portable(err, errbuf, errbuf != NULL ? MKDIRP_ERRTEXT_LEN : 0);
    const int written = fprintf(stderr, "%s: mkdirp(\"%s\") returned %d with errno %d (%s)\n",
                                expect, path != NULL ? path : "(null)", rc, err, text);
    free(errbuf);
    if (written < 0) {
        return "mkdirp failed and its path and errno could not be written to "
               "stderr";
    }
    return (char *)expect;
}

#ifdef _WIN32
/* Wait until a directory RemoveDirectoryW() or a file DeleteFileW()
 * accepted is gone: 0 once its lookup reports the name missing.  Both calls
 * only mark the name for deletion, which happens when the last handle to it
 * closes (a scanner or an indexer can hold one); until then opening the
 * name fails with ERROR_ACCESS_DENIED (RemoveDirectoryW and DeleteFileW
 * documentation), and the parent directory is not empty yet.  That error
 * is the expected sign of the pending delete, not proof of it, so polling
 * goes on.  Any other lookup error ends the wait.  On failure errno is set
 * and *sys_err holds the last Win32 error, ERROR_SUCCESS (errno EBUSY) when
 * the name still looked up after the last poll. */
static inline int wait_path_gone(const wchar_t *path, DWORD *sys_err)
{
    DWORD last = ERROR_SUCCESS;
    for (int poll = 0; poll < 100; ++poll) {
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
            last = GetLastError();
            if (last == ERROR_FILE_NOT_FOUND || last == ERROR_PATH_NOT_FOUND)
                return 0;
            if (last != ERROR_ACCESS_DENIED)
                break;
        } else {
            last = ERROR_SUCCESS;
        }
        Sleep(10);
    }
    *sys_err = last;
    errno = last == ERROR_SUCCESS ? EBUSY : win32_path_errno(last);
    return -1;
}

/* RemoveDirectoryW() with retries: 1 once it accepted the removal, else 0
 * with *err holding its last error.  A scanner or a child's pending delete
 * can refuse the removal briefly, so access, sharing and not-empty refusals
 * are retried. */
static inline int remove_dir_attempts(const wchar_t *path, DWORD *err)
{
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (RemoveDirectoryW(path))
            return 1;
        *err = GetLastError();
        if (*err != ERROR_DIR_NOT_EMPTY && *err != ERROR_ACCESS_DENIED &&
            *err != ERROR_SHARING_VIOLATION)
            return 0;
        Sleep(10);
    }
    return 0;
}
#endif

/* Remove an empty directory; 0 on success, -1 with errno set on failure and
 * *sys_err holding the Win32 error behind it (0 on POSIX, and when the path
 * could not be converted).  A missing directory fails with ENOENT, so a
 * caller cannot take a directory that was never created for one it
 * removed. */
static inline int remove_dir_status(const char *path, unsigned long *sys_err)
{
    *sys_err = 0;
#ifdef _WIN32
    wchar_t *wpath = case_wide_path(path);
    if (wpath == NULL)
        return -1;
    DWORD err = ERROR_SUCCESS;
    int rc = -1;
    if (remove_dir_attempts(wpath, &err))
        rc = wait_path_gone(wpath, &err);
    else
        errno = win32_path_errno(err);
    const int saved = errno;
    free(wpath);
    errno = saved;
    if (rc != 0)
        *sys_err = (unsigned long)err;
    return rc;
#else
    return rmdir(path);
#endif
}

/* remove_dir_status() without the Win32 error. */
static inline int remove_dir(const char *path)
{
    unsigned long sys_err = 0;
    return remove_dir_status(path, &sys_err);
}

/* Remove a file (a symbolic link itself on POSIX); 0 on success, -1 with
 * errno and *sys_err set as remove_dir_status() sets them.  On Windows it
 * waits until the name is gone, so the teardown can remove the directory
 * that held the file. */
static inline int remove_file_status(const char *path, unsigned long *sys_err)
{
    *sys_err = 0;
#ifdef _WIN32
    wchar_t *wpath = case_wide_path(path);
    if (wpath == NULL)
        return -1;
    DWORD err = ERROR_SUCCESS;
    int rc = -1;
    if (DeleteFileW(wpath)) {
        rc = wait_path_gone(wpath, &err);
    } else {
        err = GetLastError();
        errno = win32_path_errno(err);
    }
    if (rc != 0)
        *sys_err = (unsigned long)err;
    const int saved = errno;
    free(wpath);
    errno = saved;
    return rc;
#else
    return remove(path);
#endif
}

/* Print a failed teardown step: what it did ("removing", ...), its path,
 * the errno with its text and the Win32 error (0 on POSIX).  -1, or -2 when
 * stderr refused the report. */
static inline int teardown_failure(const char *what, const char *path, int err,
                                   unsigned long sys_err)
{
    char *errbuf = (char *)malloc(MKDIRP_ERRTEXT_LEN);
    const char *text = vmaf_strerror_portable(err, errbuf, errbuf != NULL ? MKDIRP_ERRTEXT_LEN : 0);
    const int written =
        fprintf(stderr, "  teardown: %s \"%s\" failed with errno %d (%s), Win32 error %lu\n", what,
                path, err, text, sys_err);
    free(errbuf);
    return written < 0 ? -2 : -1;
}

/* Remove one directory (is_file 0) or file (is_file 1) of a teardown.  0
 * when it is gone; a missing path counts as gone when may_be_missing (a
 * call that failed may not have created it; the checks prove creation
 * before teardown) and when path is NULL (never spelled, never created).
 * Else the teardown_failure() result. */
static inline int teardown_remove(const char *path, int is_file, int may_be_missing)
{
    if (path == NULL)
        return 0;
    unsigned long sys_err = 0;
    const int rc = is_file ? remove_file_status(path, &sys_err) : remove_dir_status(path, &sys_err);
    if (rc == 0)
        return 0;
    const int err = errno;
    if (may_be_missing && err == ENOENT)
        return 0;
    return teardown_failure("removing", path, err, sys_err);
}

/* The status of a teardown so far: the first failure wins. */
static inline int teardown_merge(int status, int next)
{
    return status != 0 ? status : next;
}

/* 1 when path names an existing directory, else 0. */
static inline int dir_exists(const char *path)
{
    VmafPathInfo info = {0};
    return vmaf_path_info_utf8(path, &info) == 0 && info.is_directory;
}

/* "<dir><suffix>" in a new heap buffer; NULL on allocation failure or when
 * the path does not fit. */
static inline char *case_path(const char *dir, const char *suffix)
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

/* One temporary directory and two paths below it: an entry and a path below
 * the entry, or for a tree case <dir>/leaf and <dir>/leaf/sub.  Every member
 * is NULL or a heap buffer the case owns. */
struct entry_case {
    char *dir;
    char *entry;
    char *below;
};

static inline void free_entry_case(struct entry_case *c)
{
    free(c->below);
    free(c->entry);
    free(c->dir);
    c->below = NULL;
    c->entry = NULL;
    c->dir = NULL;
}

/* Create the temporary directory of a case and the paths dir<entry_suffix>
 * and dir<below_suffix>.  0 on success; -1 on failure, after which the
 * directory is gone and every buffer is freed (-2 when the directory could
 * not be removed either; the removal reports its error). */
static inline int open_entry_case(struct entry_case *c, const char *entry_suffix,
                                  const char *below_suffix)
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
    const int removed = teardown_remove(c->dir, 0, 0);
    free_entry_case(c);
    return removed == 0 ? -1 : -2;
}

/* Create a tree case: its temporary directory and the local spellings of
 * dir/leaf (entry) and dir/leaf/sub (below), the paths its teardown
 * removes.  Returns what open_entry_case() returns. */
static inline int open_tree_case(struct entry_case *c)
{
    return open_entry_case(c, MKDIRP_LEAF, MKDIRP_LEAF_SUB);
}

/* Remove a tree case deepest-first, attempting every removal, then free its
 * buffers: below, then middle (a directory between below and entry, or
 * NULL), then entry, then the temporary directory.  A failed call under
 * test may have created none of the directories below the temporary one,
 * so those may be missing.  0 when the tree is gone; else the first
 * teardown_failure() result, after every failure was reported. */
static inline int close_tree_case_with(struct entry_case *c, const char *middle)
{
    int status = teardown_remove(c->below, 0, 1);
    status = teardown_merge(status, teardown_remove(middle, 0, 1));
    status = teardown_merge(status, teardown_remove(c->entry, 0, 1));
    status = teardown_merge(status, teardown_remove(c->dir, 0, 0));
    free_entry_case(c);
    return status;
}

static inline int close_tree_case(struct entry_case *c)
{
    return close_tree_case_with(c, NULL);
}

/* The result of a closed case: msg, the first failed check, when there is
 * one, else cleanup_msg when teardown failed (closed != 0), else NULL.  The
 * checks report while the paths still exist, and every teardown failure is
 * printed with its path and error. */
static inline char *finish_case(int closed, char *msg, const char *cleanup_msg)
{
    if (msg != NULL)
        return msg;
    if (closed == 0)
        return NULL;
    if (closed == -2)
        return "removing the case failed and the failure could not be written to stderr";
    return (char *)cleanup_msg;
}

/* Run mkdirp(target) and check that it returned 0 and that created is a
 * directory afterwards: NULL, or the failure message. */
static inline char *check_mkdirp_creates(const char *target, const char *created,
                                         const char *expect_msg)
{
    errno = 0;
    const int rc = mkdirp(target, 0770);
    const int err = errno;
    if (rc != 0)
        return mkdirp_failure(expect_msg, target, rc, err);
    return dir_exists(created) ? NULL : "mkdirp must create the leaf directory";
}

/* Run mkdirp(target) on an open tree case and check that it returned 0 and
 * created the case's deepest directory, c->below: NULL, or the failure
 * message.  target may spell c->below another way (extended-length, UNC). */
static inline char *check_tree_mkdirp(const struct entry_case *c, const char *target,
                                      const char *expect_msg)
{
    return check_mkdirp_creates(target, c->below, expect_msg);
}

/* Run mkdirp(path) and expect it to fail with errno expect: NULL when it
 * does, else the expect_msg report of mkdirp_failure() with the path, the
 * return code and the errno mkdirp() left. */
static inline char *check_mkdirp_errno(const char *path, int expect, const char *expect_msg)
{
    errno = 0;
    const int rc = mkdirp(path, 0770);
    const int err = errno;
    if (rc == -1 && err == expect)
        return NULL;
    return mkdirp_failure(expect_msg, path, rc, err);
}

#ifdef _WIN32
/* 1 when err, the error of GetVolumeInformationW() on the administrative
 * share root \\localhost\<drive>$\, says this host does not serve that
 * share to this account, else 0.  The list holds the share, host and
 * network errors a runner without SMB, without the Server or Workstation
 * service or without administrative shares gives (no network provider
 * accepts the path: ERROR_NO_NET_OR_BAD_PATH; the share or host is not
 * there: ERROR_BAD_NETPATH, ERROR_BAD_NET_NAME and the rest), a name that
 * is not served as a disk share (ERROR_BAD_DEV_TYPE), and the refusals a
 * host gives an account it does not let use the administrative share
 * (ERROR_ACCESS_DENIED, ERROR_LOGON_FAILURE: a non-administrator, or a
 * token the remote UAC filter strips).  Any other error at the share root,
 * ERROR_DIR_NOT_ROOT and ERROR_INVALID_NAME included, means the fixture
 * spelled the root wrongly, so it fails. */
static inline int unc_share_unavailable(DWORD err)
{
    static const DWORD unavailable[] = {
        ERROR_ACCESS_DENIED,      ERROR_REM_NOT_LIST,  ERROR_BAD_NETPATH,
        ERROR_NETNAME_DELETED,    ERROR_BAD_DEV_TYPE,  ERROR_BAD_NET_NAME,
        ERROR_NO_NET_OR_BAD_PATH, ERROR_NO_NETWORK,    ERROR_NETWORK_UNREACHABLE,
        ERROR_HOST_UNREACHABLE,   ERROR_LOGON_FAILURE,
    };
    for (size_t i = 0; i < sizeof(unavailable) / sizeof(unavailable[0]); ++i) {
        if (unavailable[i] == err)
            return 1;
    }
    return 0;
}

/* What the UNC case's two lookups found.  share_ok is nonzero when
 * GetVolumeInformationW(), a call that supports share roots, answered for
 * the share root \\localhost\<drive>$\ with its trailing separator;
 * share_err is its GetLastError() value otherwise.  attrs is
 * GetFileAttributesW() on the UNC spelling of the case's existing
 * temporary directory, made only after the share root answered, and
 * attr_err its GetLastError() value when attrs is INVALID_FILE_ATTRIBUTES. */
struct unc_probe {
    int share_ok;
    DWORD share_err;
    DWORD attrs;
    DWORD attr_err;
};

/* The failure message for a probe that did not find the directory, or NULL
 * when the share root reported the share unavailable.  Once the share root
 * answered, the directory exists locally and the share must show it, so
 * every lookup error below the share root fails, ERROR_ACCESS_DENIED
 * included. */
static inline char *unc_probe_failure(const struct unc_probe *p)
{
    if (!p->share_ok) {
        return unc_share_unavailable(p->share_err) ?
                   NULL :
                   "the UNC share root lookup must succeed or report the share "
                   "unavailable";
    }
    return "the UNC share must show the existing temporary directory as a directory";
}

/* The UNC case's verdict on its probe: NULL with *skip 0 to run the checks;
 * NULL with *skip 1 when the share root reported the share unavailable;
 * else the failure message.  Every probe that does not find the directory
 * prints both lookups' results to stderr first. */
static inline char *unc_probe_verdict(const struct unc_probe *p, const char *probe, int *skip)
{
    *skip = 0;
    if (p->share_ok && p->attrs != INVALID_FILE_ATTRIBUTES &&
        (p->attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
        return NULL;
    char *failure = unc_probe_failure(p);
    const int written =
        fprintf(stderr,
                "  UNC probe of \"%s\": share root %s (Win32 error %lu), attributes 0x%lx, "
                "Win32 error %lu: %s\n",
                probe, p->share_ok ? "answered" : "refused", (unsigned long)p->share_err,
                (unsigned long)p->attrs, (unsigned long)p->attr_err,
                failure == NULL ? "share unavailable, skipping" : failure);
    if (written < 0)
        return "the UNC probe result could not be written to stderr";
    *skip = failure == NULL;
    return failure;
}
#endif

/* NOLINTEND(modernize-use-nullptr) */

#endif /* VMAFX_MKDIRP_TEST_UTIL_H */
