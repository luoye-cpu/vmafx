/**
 *
 *  Copyright 2026 Lusoris.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

/* mkdirp() below a read-only directory (POSIX only).
 *
 * A missing prefix below a read-only directory: mkdir of the prefix fails
 * with EACCES while its lookup fails with ENOENT, so mkdirp() must report
 * EACCES, the mkdir errno, and leave both descendants absent.  Root may write a
 * read-only directory, so under root the case cannot run: it prints skip
 * and the executable exits 77, which meson reports as SKIP.  Its own
 * executable keeps that skip from hiding the test_mkdirp results.  The
 * static_asserts on mkdirp_error() in mkdirp.cpp pin the same mapping on
 * every platform.  The fixtures live in vmafx_mkdirp_test_util.h.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "mu_table.h"
#include "test.h"
#include "vmafx_mkdirp_test_util.h"

/* NOLINTBEGIN(modernize-use-nullptr): C translation unit. The fork builds C as
 * C23, where clang-tidy also proposes the `nullptr` keyword, but MSVC's
 * documented /std:clatest C23 feature set does not include `nullptr` while the
 * required Windows build compiles the tests with cl.exe. ADR-1138. */

#ifndef _WIN32
/* The checks of the read-only case: NULL, or the first failure message.
 * Sets mu_skipped under root. */
static char *run_read_only_case(const struct entry_case *c, const char *sub)
{
    if (mkdir(c->entry, 0500) != 0)
        return "creating the read-only directory must succeed";
    if (geteuid() != 0) {
        mu_assert_msg(check_mkdirp_errno(
            c->below, EACCES, "mkdirp below a read-only directory must fail with EACCES"));
        struct stat info;
        const int sub_status = lstat(sub, &info);
        const int sub_errno = errno;
        const int leaf_status = lstat(c->below, &info);
        const int leaf_errno = errno;
        mu_assert("the read-only case must leave both descendants absent",
                  sub_status == -1 && sub_errno == ENOENT && leaf_status == -1 &&
                      leaf_errno == ENOENT);
        return NULL;
    }
    if (fprintf(stderr, "test_mkdirp_read_only_prefix: root may write a read-only "
                        "directory, skipping\n") < 0)
        return "the note that the read-only case was skipped could not be written to stderr";
    mu_skipped = 1;
    return NULL;
}

static char *test_mkdirp_read_only_prefix(void)
{
    struct entry_case c = {NULL, NULL, NULL};
    mu_assert("preparing the read-only case must succeed",
              open_entry_case(&c, "/entry", "/entry/sub/leaf") == 0);
    char *sub = case_path(c.dir, "/entry/sub");
    char *msg = sub != NULL ? run_read_only_case(&c, sub) :
                              "spelling the read-only case paths must succeed";
    /* The teardown also removes entry/sub/leaf and entry/sub, which only a
     * process that may write the 0500 entry (root, or one whose capabilities
     * override the mode) could have created, and that process may remove
     * them again.  The entry keeps mode 0500: removing an empty directory
     * needs write permission on its parent only. */
    const int closed = close_tree_case_with(&c, sub);
    free(sub);
    return finish_case(closed, msg, "removing the read-only case must succeed");
}

static const MuTest read_only_tests[] = {
    MU_TEST(test_mkdirp_read_only_prefix),
};
#endif

char *run_tests(void)
{
#ifndef _WIN32
    return mu_run_table(read_only_tests, MU_TABLE_LEN(read_only_tests));
#else
    /* meson registers this executable on POSIX hosts only. */
    mu_skipped = 1;
    return NULL;
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
