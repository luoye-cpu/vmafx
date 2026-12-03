/**
 *
 *  Copyright 2026 Lusoris.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

/* mkdirp() through a plain UNC path (Windows only).
 *
 * The local administrative share \\localhost\<drive>$ names the temporary
 * directory of the case without a second host.  The case checks that the
 * directory exists locally, then probes the share in two steps
 * (unc_probe_verdict() in vmafx_mkdirp_test_util.h, whose forced results
 * test_mkdirp.c pins).  GetVolumeInformationW() on the share root
 * \\localhost\<drive>$\ asks whether this host serves the share to this
 * account: only its share, host and network errors (no Server or
 * Workstation service, no administrative shares, a sandbox without SMB, a
 * non-administrator) make the test print skip and the executable exit 77,
 * and any other share-root error fails.  Once the share root answered,
 * GetFileAttributesW() on the UNC spelling of the existing directory must
 * find a directory; any lookup error below the share root fails, access
 * denied included.  The Windows CI runners serve the share, so the case
 * runs there.  When it runs, mkdirp() must create <tmp>\leaf\sub through
 * the share, and the share root itself, with and without a trailing
 * separator, must return 0.  The root parser stays covered by the
 * static_asserts in mkdirp.cpp, the EINVAL cases in test_mkdirp.c and the
 * lookup counts in test_mkdirp_root_lookups.c.  Every exit after the
 * temporary directory exists removes the tree.  Its own executable keeps a
 * skip here from hiding the test_mkdirp results.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#include "mu_table.h"
#include "test.h"
#include "vmafx_mkdirp_test_util.h"

/* NOLINTBEGIN(modernize-use-nullptr): C translation unit. The fork builds C as
 * C23, where clang-tidy also proposes the `nullptr` keyword, but MSVC's
 * documented /std:clatest C23 feature set does not include `nullptr` while the
 * required Windows build compiles this TU with cl.exe. ADR-1138. */

#ifdef _WIN32
/* "\\localhost\<drive>$<rest><suffix>" in a new heap buffer for a
 * drive-rooted dir (`C:\...`, rest = dir without its drive), or NULL. */
static char *unc_path(const char *dir, const char *suffix)
{
    if (dir[0] == '\0' || dir[1] != ':' || !mkdirp_is_separator(dir[2]))
        return NULL;
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    const int n = snprintf(out, CASE_PATH_LEN, "\\\\localhost\\%c$%s%s", dir[0], dir + 2, suffix);
    if (n > 0 && n < CASE_PATH_LEN)
        return out;
    free(out);
    return NULL;
}

/* "\\localhost\<drive>$" plus sep in a new heap buffer, or NULL. */
static char *unc_root(char drive, const char *sep)
{
    char *out = (char *)malloc(CASE_PATH_LEN);
    if (out == NULL)
        return NULL;
    const int n = snprintf(out, CASE_PATH_LEN, "\\\\localhost\\%c$%s", drive, sep);
    if (n > 0 && n < CASE_PATH_LEN)
        return out;
    free(out);
    return NULL;
}

/* mkdirp() on the share root, spelled with sep after the share name, must
 * return 0: the root exists and nothing is left to create. */
static char *check_unc_root(char drive, const char *sep)
{
    char *root = unc_root(drive, sep);
    if (root == NULL)
        return "spelling the UNC share root must succeed";
    errno = 0;
    const int rc = mkdirp(root, 0770);
    const int err = errno;
    char *msg = rc == 0 ? NULL :
                          mkdirp_failure("mkdirp on an existing UNC share root must return 0", root,
                                         rc, err);
    free(root);
    return msg;
}

/* Run the UNC checks on an open tree case whose directory the share reaches:
 * NULL, or the first failure message. */
static char *check_unc_tree(const struct entry_case *c, const char *target)
{
    mu_assert_msg(check_tree_mkdirp(c, target, "mkdirp on a plain UNC path must succeed"));
    mu_assert_msg(check_unc_root(c->dir[0], ""));
    return check_unc_root(c->dir[0], "\\");
}

/* Fill p from the two lookups: the share root wroot first, then, only when
 * it answered, wdir, the UNC spelling of the case directory. */
static void look_up_unc(const wchar_t *wroot, const wchar_t *wdir, struct unc_probe *p)
{
    p->share_ok = GetVolumeInformationW(wroot, NULL, 0, NULL, NULL, NULL, NULL, 0) ? 1 : 0;
    if (!p->share_ok) {
        p->share_err = GetLastError();
        return;
    }
    p->attrs = GetFileAttributesW(wdir);
    if (p->attrs == INVALID_FILE_ATTRIBUTES)
        p->attr_err = GetLastError();
}

/* Probe the share of drive and probe, the UNC spelling of the case
 * directory, and return the verdict of unc_probe_verdict() on the result. */
static char *probe_unc_dir(char drive, const char *probe, int *skip)
{
    *skip = 0;
    char *root = unc_root(drive, "\\");
    wchar_t *wroot = root != NULL ? case_wide_path(root) : NULL;
    wchar_t *wdir = case_wide_path(probe);
    char *msg = "spelling the UNC probe paths in UTF-16 must succeed";
    if (wroot != NULL && wdir != NULL) {
        struct unc_probe p = {0, ERROR_SUCCESS, INVALID_FILE_ATTRIBUTES, ERROR_SUCCESS};
        look_up_unc(wroot, wdir, &p);
        msg = unc_probe_verdict(&p, probe, skip);
    }
    free(wdir);
    free(wroot);
    free(root);
    return msg;
}

/* The checks of the UNC case once its paths are spelled: NULL, or the first
 * failure message.  Sets mu_skipped when the share is unavailable. */
static char *run_unc_case(const struct entry_case *c, const char *probe, const char *target)
{
    if (!dir_exists(c->dir))
        return "the temporary directory of the UNC case must exist locally";
    int skip = 0;
    mu_assert_msg(probe_unc_dir(c->dir[0], probe, &skip));
    if (skip) {
        mu_skipped = 1;
        return NULL;
    }
    return check_unc_tree(c, target);
}

static char *test_mkdirp_unc_path(void)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the UNC case must succeed", open_tree_case(&c) == 0);
    char *probe = unc_path(c.dir, "");
    char *target = unc_path(c.dir, MKDIRP_LEAF_SUB);
    char *msg = "the temporary directory must be drive-rooted and its UNC paths must fit";
    if (probe != NULL && target != NULL)
        msg = run_unc_case(&c, probe, target);
    free(target);
    free(probe);
    return finish_case(close_tree_case(&c), msg, "removing the UNC tree must succeed");
}

static const MuTest unc_tests[] = {
    MU_TEST(test_mkdirp_unc_path),
};
#endif

char *run_tests(void)
{
#ifdef _WIN32
    return mu_run_table(unc_tests, MU_TABLE_LEN(unc_tests));
#else
    /* meson registers this executable on Windows only. */
    mu_skipped = 1;
    return NULL;
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
