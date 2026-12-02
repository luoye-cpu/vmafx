/**
 *
 *  Copyright 2026 Lusoris.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

/* mkdirp() volume roots over a fake filesystem (Windows only).
 *
 * This executable links mkdirp.cpp without path_utf8.c: the two calls
 * mkdirp() makes, vmaf_path_info_utf8() and vmaf_mkdir_utf8(), are defined
 * below over a fixed table that holds at most the volume root of the case
 * and the directories mkdirp() creates, and they count their calls.  Each
 * case pins the result, the errno, the number of lookups and creates, and
 * the spelling of the first lookup:
 *   - a root-only path (`C:\`, `\\server\share`, `\\server\share\`, a
 *     share spelled with a doubled separator, `\\?\C:\`, `\\?\UNC\...`)
 *     looks up its root once and creates nothing;
 *   - a missing root fails with ENOENT, and a root that is a file with
 *     ENOTDIR, after that one lookup;
 *   - a missing leaf below an existing root takes a second lookup and one
 *     create;
 *   - an incomplete root (`\\`, `\\server\`, `\\?\C:`) or a device path
 *     (`\\.`, `\\.\`, `\\.\C:\child`, `\\.\pipe\name`) fails with EINVAL
 *     before any lookup.
 * The real filesystem never sees these paths, so `\\server\share` needs no
 * network and no case can skip.
 */

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat/path_utf8.h"
#include "feature/mkdirp.h"
#include "mu_table.h"
#include "test.h"

/* NOLINTBEGIN(modernize-use-nullptr): C translation unit. The fork builds C as
 * C23, where clang-tidy also proposes the `nullptr` keyword, but MSVC's
 * documented /std:clatest C23 feature set does not include `nullptr` while the
 * required Windows build compiles this TU with cl.exe. ADR-1138. */

#define FAKE_PATH_LEN 64
#define FAKE_ENTRIES 4

enum fake_kind { FAKE_NONE, FAKE_DIR, FAKE_FILE };

/* Paths live on the heap: the flawfinder-new gate refuses new fixed-size
 * char arrays. */
struct fake_entry {
    char *path;
    enum fake_kind kind;
};

/* The fake filesystem and the calls mkdirp() made on it. */
static struct fake_fs {
    struct fake_entry entries[FAKE_ENTRIES];
    int count;
    int lookups;
    int creates;
    char *first_lookup;
} fake;

/* A copy of src in a new FAKE_PATH_LEN heap buffer, or NULL when it does not
 * fit or the allocation fails. */
static char *fake_copy(const char *src)
{
    char *dst = (char *)malloc(FAKE_PATH_LEN);
    if (dst == NULL)
        return NULL;
    const int n = snprintf(dst, FAKE_PATH_LEN, "%s", src);
    if (n >= 0 && n < FAKE_PATH_LEN)
        return dst;
    free(dst);
    return NULL;
}

/* Free every path the fake filesystem holds and zero it. */
static void fake_clear(void)
{
    for (int i = 0; i < fake.count; i++)
        free(fake.entries[i].path);
    free(fake.first_lookup);
    memset(&fake, 0, sizeof(fake));
}

/* The entry spelled exactly path, or NULL. */
static const struct fake_entry *fake_find(const char *path)
{
    for (int i = 0; i < fake.count; i++) {
        if (strcmp(fake.entries[i].path, path) == 0)
            return &fake.entries[i];
    }
    return NULL;
}

/* Add path as kind: 0, or -1 when the table is full or the path too long. */
static int fake_add(const char *path, enum fake_kind kind)
{
    if (fake.count >= FAKE_ENTRIES)
        return -1;
    char *copy = fake_copy(path);
    if (copy == NULL)
        return -1;
    fake.entries[fake.count].path = copy;
    fake.entries[fake.count].kind = kind;
    fake.count++;
    return 0;
}

int vmaf_path_info_utf8(const char *path, VmafPathInfo *info)
{
    if (fake.lookups++ == 0) {
        fake.first_lookup = fake_copy(path);
        if (fake.first_lookup == NULL) {
            errno = ENAMETOOLONG;
            return -1;
        }
    }
    const struct fake_entry *entry = fake_find(path);
    if (entry == NULL) {
        errno = ENOENT;
        return -1;
    }
    info->size = 0;
    info->is_regular = entry->kind == FAKE_FILE;
    info->is_directory = entry->kind == FAKE_DIR;
    return 0;
}

int vmaf_mkdir_utf8(const char *path, mode_t mode)
{
    (void)mode;
    fake.creates++;
    if (fake_find(path) != NULL) {
        errno = EEXIST;
        return -1;
    }
    if (fake_add(path, FAKE_DIR) != 0) {
        errno = ENOSPC;
        return -1;
    }
    return 0;
}

#ifdef _WIN32
/* Empty the table and the counters, then hold root as kind unless kind is
 * FAKE_NONE: 0, or -1 when root does not fit. */
static int fake_reset(const char *root, enum fake_kind kind)
{
    fake_clear();
    return kind == FAKE_NONE ? 0 : fake_add(root, kind);
}

struct lookup_case {
    const char *path;    /* the mkdirp() argument */
    const char *root;    /* the root entry and the spelling of the first lookup */
    enum fake_kind kind; /* what the fake filesystem holds at root */
    int rc;
    int err; /* errno when rc is -1 */
    int lookups;
    int creates;
};

static const struct lookup_case lookup_cases[] = {
    /* path, root, kind, rc, errno, lookups, creates */
    {"C:\\", "C:\\", FAKE_DIR, 0, 0, 1, 0},
    {"C:/", "C:\\", FAKE_DIR, 0, 0, 1, 0},
    {"C:\\", "C:\\", FAKE_NONE, -1, ENOENT, 1, 0},
    {"C:\\leaf", "C:\\", FAKE_NONE, -1, ENOENT, 1, 0},
    {"C:\\", "C:\\", FAKE_FILE, -1, ENOTDIR, 1, 0},
    {"C:\\leaf", "C:\\", FAKE_DIR, 0, 0, 2, 1},
    {"\\\\server\\share", "\\\\server\\share", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\server\\share\\", "\\\\server\\share", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\server\\\\share", "\\\\server\\share", FAKE_DIR, 0, 0, 1, 0},
    {"//server/share/", "\\\\server\\share", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\server\\share", "\\\\server\\share", FAKE_NONE, -1, ENOENT, 1, 0},
    {"\\\\server\\share\\leaf", "\\\\server\\share", FAKE_FILE, -1, ENOTDIR, 1, 0},
    {"\\\\server\\share\\leaf", "\\\\server\\share", FAKE_DIR, 0, 0, 2, 1},
    {"\\\\.name\\share", "\\\\.name\\share", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\?\\C:\\", "\\\\?\\C:\\", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\?\\UNC\\server\\share", "\\\\?\\UNC\\server\\share", FAKE_DIR, 0, 0, 1, 0},
    {"\\\\?\\UNC\\server\\share\\leaf", "\\\\?\\UNC\\server\\share", FAKE_DIR, 0, 0, 2, 1},
    {"\\\\", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\\\", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\server", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\server\\", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\?\\C:", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\?\\UNC\\server\\", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\.", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\.\\", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\.\\C:\\child", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"//./C:/child", "", FAKE_NONE, -1, EINVAL, 0, 0},
    {"\\\\.\\pipe\\name", "", FAKE_NONE, -1, EINVAL, 0, 0},
};

/* Whether the last mkdirp() call returned rc with err and made the calls c
 * expects. */
static int lookup_case_matches(const struct lookup_case *c, int rc, int err)
{
    if (rc != c->rc || err != c->err)
        return 0;
    if (fake.lookups != c->lookups || fake.creates != c->creates)
        return 0;
    return c->lookups == 0 ||
           (fake.first_lookup != NULL && strcmp(fake.first_lookup, c->root) == 0);
}

/* Run mkdirp() on c->path over a fake filesystem that holds c->root as
 * c->kind: NULL, or the failure message after the calls on stderr. */
static char *run_lookup_case(const struct lookup_case *c)
{
    if (fake_reset(c->root, c->kind) != 0)
        return "preparing the fake filesystem must succeed";
    errno = 0;
    const int rc = mkdirp(c->path, 0770);
    const int err = rc == 0 ? 0 : errno;
    if (lookup_case_matches(c, rc, err))
        return NULL;
    if (fprintf(stderr,
                "  mkdirp(\"%s\"): rc %d, errno %d, %d lookups (first \"%s\"), %d creates; "
                "want rc %d, errno %d, %d lookups (first \"%s\"), %d creates\n",
                c->path, rc, err, fake.lookups, fake.first_lookup != NULL ? fake.first_lookup : "",
                fake.creates, c->rc, c->err, c->lookups, c->root, c->creates) < 0)
        return "a root case failed and the failure could not be written to stderr";
    return "mkdirp must look up a volume root once and refuse an incomplete root before any "
           "lookup";
}

static char *test_mkdirp_root_lookups(void)
{
    char *msg = NULL;
    for (size_t i = 0; i < MU_TABLE_LEN(lookup_cases) && msg == NULL; i++)
        msg = run_lookup_case(&lookup_cases[i]);
    fake_clear();
    return msg;
}

static const MuTest root_tests[] = {
    MU_TEST(test_mkdirp_root_lookups),
};
#endif

char *run_tests(void)
{
#ifdef _WIN32
    return mu_run_table(root_tests, MU_TABLE_LEN(root_tests));
#else
    /* meson registers this executable on Windows only. */
    mu_skipped = 1;
    return NULL;
#endif
}

/* NOLINTEND(modernize-use-nullptr) */
