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
 * diagnostic output are checked, and a tree case spells its cleanup paths
 * before the call under test so every exit can remove the tree.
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

#define CASE_DIR_LEN 260
#define CASE_PATH_LEN 512
#define MKDIRP_ERRTEXT_LEN 128

/* The two directories a tree case creates below its temporary directory. */
#ifdef _WIN32
#define MKDIRP_LEAF "\\leaf"
#define MKDIRP_LEAF_SUB "\\leaf\\sub"
#else
#define MKDIRP_LEAF "/leaf"
#define MKDIRP_LEAF_SUB "/leaf/sub"
#endif

/* Portable mkdtemp replacement: MSYS2/MinGW64 in GitHub Actions does not
 * expose a usable /tmp from the MINGW64 shell.  On _WIN32 we query
 * GetTempPathA() and create a uniquely-named subdirectory with
 * CreateDirectoryA().  On POSIX we initialise the buffer with a
 * /tmp/vmaf_mkdirp_XXXXXX template and delegate to mkdtemp(3).
 * The caller passes an uninitialised char buffer + its size; the helper
 * fills it and returns a pointer to it on success (NULL on failure).
 * The caller must remove the resulting directory via remove_dir(). */
static inline char *portable_mkdtemp(char *tmpl, size_t tmpl_len)
{
#ifdef _WIN32
    /* Windows can defer the delete of a parent until after _rmdir returns.
   * A per-call sequence keeps later tests from colliding with that
   * delete-pending name even when the PID is unchanged. */
    static unsigned long mkdtemp_seq;
    char *base = (char *)malloc(MAX_PATH);
    if (base == NULL)
        return NULL;
    const DWORD baselen = GetTempPathA((DWORD)MAX_PATH, base);
    char *out = NULL;
    if (baselen > 0 && baselen < (DWORD)MAX_PATH) {
        const int n = snprintf(tmpl, tmpl_len, "%svmaf_mkdirp_%lu_%lu", base,
                               (unsigned long)GetCurrentProcessId(), ++mkdtemp_seq);
        if (n > 0 && (size_t)n < tmpl_len && CreateDirectoryA(tmpl, NULL))
            out = tmpl;
    }
    free(base);
    return out;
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

/* Print one prefix with its lookup result; 0, or -1 when stderr refused it. */
static inline int print_prefix_lookup(const char *prefix)
{
    VmafPathInfo info = {0};
    errno = 0;
    const int rc = vmaf_path_info_utf8(prefix, &info);
    const int lookup_errno = errno;
    int written = 0;
    if (rc == 0) {
        written = fprintf(stderr, "    \"%s\": %s\n", prefix,
                          info.is_directory ? "directory" : "not a directory");
    } else {
        written =
            fprintf(stderr, "    \"%s\": lookup failed with errno %d\n", prefix, lookup_errno);
    }
    return written < 0 ? -1 : 0;
}

/* Print the raw prefix of path at each platform separator with its lookup
 * result, so a failed mkdirp() names the component that is not a directory
 * or cannot be looked up.  The public mkdirp() surface does not return the
 * failing prefix.  The prefixes are raw text: mkdirp() normalizes the path
 * first and never looks up a prefix inside a Windows volume root (`\\?`,
 * `\\server`).  0, or -1 when stderr refused the report. */
static inline int print_prefix_diagnostics(const char *path)
{
    if (path == NULL || path[0] == '\0')
        return fprintf(stderr, "  prefix diagnostics: no path\n") < 0 ? -1 : 0;
    char *copy = VMAF_STRDUP(path);
    if (copy == NULL)
        return fprintf(stderr, "  prefix diagnostics unavailable: strdup failed\n") < 0 ? -1 : 0;
    int status = 0;
    if (fprintf(stderr, "  raw prefixes at each separator (mkdirp() looks up those past "
                        "the volume root):\n") < 0)
        status = -1;
    /* copy holds at least one character before its terminator. */
    for (char *p = copy + 1; status == 0; ++p) {
        if (!mkdirp_is_separator(*p) && *p != '\0')
            continue;
        const char saved = *p;
        *p = '\0';
        status = print_prefix_lookup(copy);
        *p = saved;
        if (saved == '\0')
            break;
    }
    free(copy);
    return status;
}

/* Report a mkdirp() call that did not give the expected result: print the
 * path, the return code and the errno with its text to stderr, then hand the
 * expectation back as the mu_assert message.  The message is the caller's
 * string literal, so the runner frees nothing. */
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
    if (print_prefix_diagnostics(path) != 0) {
        return "mkdirp failed and its prefix diagnostics could not be written to "
               "stderr";
    }
    return (char *)expect;
}

#ifdef _WIN32
/* The errno for the Win32 error of a directory removal or lookup. */
static inline int win32_dir_errno(DWORD err)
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

/* Wait until a directory RemoveDirectoryA() accepted is gone: 0 once its
 * lookup reports the name missing.  A lookup refused with
 * ERROR_ACCESS_DENIED is a delete still pending (a scanner can hold the
 * directory), so polling goes on; any other lookup error ends the wait with
 * its errno, and a name still there after the last poll gives EBUSY. */
static inline int wait_dir_gone(const char *path)
{
    int err = EBUSY;
    for (int poll = 0; poll < 100; ++poll) {
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) {
            err = EBUSY;
        } else {
            const DWORD lookup = GetLastError();
            if (lookup == ERROR_FILE_NOT_FOUND || lookup == ERROR_PATH_NOT_FOUND)
                return 0;
            if (lookup != ERROR_ACCESS_DENIED) {
                errno = win32_dir_errno(lookup);
                return -1;
            }
            err = EACCES;
        }
        Sleep(10);
    }
    errno = err;
    return -1;
}
#endif

/* Remove an empty directory; 0 on success, -1 with errno set on failure.  A
 * missing directory fails with ENOENT, so a caller cannot take a directory
 * that was never created for one it removed. */
static inline int remove_dir(const char *path)
{
#ifdef _WIN32
    /* A scanner or a child's pending delete can refuse the removal briefly;
   * retry those, keep the last error, and confirm the name is gone. */
    DWORD err = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (RemoveDirectoryA(path))
            return wait_dir_gone(path);
        err = GetLastError();
        if (err != ERROR_DIR_NOT_EMPTY && err != ERROR_ACCESS_DENIED &&
            err != ERROR_SHARING_VIOLATION)
            break;
        Sleep(10);
    }
    errno = win32_dir_errno(err);
    return -1;
#else
    return rmdir(path);
#endif
}

/* 1 when path names an existing directory, else 0. */
static inline int dir_exists(const char *path)
{
    VmafPathInfo info = {0};
    return vmaf_path_info_utf8(path, &info) == 0 && info.is_directory;
}

/* Write "<dir><suffix>" into out; 0 when it fits in len bytes, -1 when it
 * was cut or could not be formatted. */
static inline int join_path(char *out, size_t len, const char *dir, const char *suffix)
{
    const int n = snprintf(out, len, "%s%s", dir, suffix);
    return n > 0 && (size_t)n < len ? 0 : -1;
}

/* "<dir><suffix>" in a new heap buffer; NULL on allocation failure or when
 * the path does not fit. */
static inline char *case_path(const char *dir, const char *suffix)
{
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    if (join_path(out, CASE_PATH_LEN, dir, suffix) == 0)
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
 * not be removed either). */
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
    const int removed = remove_dir(c->dir);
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
 * buffers.  A failed call under test may have created neither directory
 * below the temporary one, so ENOENT counts as gone for those two; the
 * checks prove creation before teardown.  0 when the tree is gone, -1
 * otherwise. */
static inline int close_tree_case(struct entry_case *c)
{
    const int below_gone = remove_dir(c->below) == 0 || errno == ENOENT;
    const int entry_gone = remove_dir(c->entry) == 0 || errno == ENOENT;
    const int dir_gone = remove_dir(c->dir) == 0;
    free_entry_case(c);
    return below_gone && entry_gone && dir_gone ? 0 : -1;
}

/* The result of a closed case: msg, the first failed check, when there is
 * one, else cleanup_msg when teardown failed (closed != 0), else NULL.  The
 * checks report while the paths still exist. */
static inline char *finish_case(int closed, char *msg, const char *cleanup_msg)
{
    if (msg != NULL)
        return msg;
    return closed == 0 ? NULL : (char *)cleanup_msg;
}

/* Run mkdirp(target) on an open tree case and check that it returned 0 and
 * created the case's deepest directory, c->below: NULL, or the failure
 * message.  target may spell c->below another way (extended-length, UNC). */
static inline char *check_tree_mkdirp(const struct entry_case *c, const char *target,
                                      const char *expect_msg)
{
    errno = 0;
    const int rc = mkdirp(target, 0770);
    const int err = errno;
    if (rc != 0)
        return mkdirp_failure(expect_msg, target, rc, err);
    return dir_exists(c->below) ? NULL : "mkdirp must create the leaf directory";
}

/* NOLINTEND(modernize-use-nullptr) */

#endif /* VMAFX_MKDIRP_TEST_UTIL_H */
