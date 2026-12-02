/*
 * SPDX-License-Identifier: MIT
 */

//
// mkdirp.cpp
//
// Original C implementation: Copyright (c) 2013 Stephen Mathieson, MIT licensed.
// C++23 conversion: Copyright 2026 Lusoris (ADR-0731 / cpp23 Wave 3 part B).
//
// Migration note (ADR-0731):
//   - `git mv mkdirp.c mkdirp.cpp` preserves blame.
//   - The public C API `mkdirp()` is unchanged; mkdirp.h declares it under
//     `extern "C"` so every C caller links without modification.
//   - `path_normalize` is rewritten using `std::string`, eliminating the
//     manual `strdup` + pointer arithmetic and the two separate `free()` calls
//     that the C version required for both success and goto-fail paths.
//   - RAII (`std::string`) replaces the `goto fail` cleanup pattern, making
//     every exit path — including early returns — leak-free by construction.
//   - Recursion replaced with an iterative prefix-walk (Power of 10 #1;
//     adversarial review 2026-05-28 finding #11).
//   - `nullptr` replaces `NULL` in C++ code.
//   - `std::string_view` is used for the normalized path to avoid copies when
//     finding the last separator.
//

#include <cerrno>
#include <cstring>
#include <string>
#include <string_view>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "compat/path_utf8.h"
#include "mkdirp.h"

namespace
{

#ifdef _WIN32
constexpr char kPathSep = '\\';

[[nodiscard]] constexpr bool is_path_separator(char ch) noexcept
{
    return ch == '/' || ch == '\\';
}

[[nodiscard]] constexpr bool starts_unc_prefix(std::string_view path, std::size_t pos) noexcept
{
    return pos == 0 && path.size() > 1 && is_path_separator(path[0]) && is_path_separator(path[1]);
}

static_assert(starts_unc_prefix("\\\\server\\share", 0));
#else
constexpr char kPathSep = '/';

[[nodiscard]] constexpr bool is_path_separator(char ch) noexcept
{
    return ch == '/';
}
#endif

/* Look up a path prefix: 0 when it is a directory, ENOTDIR when it exists as
 * something else, or the errno of the failed lookup (ELOOP for a symbolic-link
 * loop, ENOENT for a dangling link or a missing entry). */
[[nodiscard]] static int prefix_lookup_error(const std::string &path) noexcept
{
    VmafPathInfo info{};
    const char *lookup = path.c_str();
#ifdef _WIN32
    /* _wstat64("C:") fails because the drive-relative form has no unique
     * directory entry; stat the rooted form instead. */
    std::string root;
    if (path.size() == 2 && path[1] == ':' &&
        ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))) {
        root = std::string(1, path[0]) + ":\\";
        lookup = root.c_str();
    }
#endif
    if (vmaf_path_info_utf8(lookup, &info) != 0)
        return errno;
    return info.is_directory ? 0 : ENOTDIR;
}

/* The errno mkdirp() reports after mkdir(prefix) failed with mkdir_errno and
 * the second lookup returned lookup_error (from prefix_lookup_error()), or 0
 * when that lookup found a directory: a concurrent creator, or a scanner
 * holding the new directory, made mkdir fail after the directory existed,
 * and the walk goes on.  Only EEXIST in the middle of the path is replaced:
 * by ENOTDIR for an entry that is not a directory, as `mkdir -p` reports it,
 * or by the lookup errno for a link that does not resolve, as mkdir on the
 * next component reports it.  The leaf keeps EEXIST, as mkdir() reports it. */
[[nodiscard]] constexpr int mkdirp_error(int mkdir_errno, int lookup_error, bool mid_path) noexcept
{
    if (lookup_error == 0)
        return 0;
    if (mkdir_errno != EEXIST || !mid_path)
        return mkdir_errno;
    return lookup_error;
}

static_assert(mkdirp_error(EEXIST, 0, true) == 0);
static_assert(mkdirp_error(EACCES, 0, false) == 0);
static_assert(mkdirp_error(EEXIST, ENOTDIR, true) == ENOTDIR);
static_assert(mkdirp_error(EEXIST, ELOOP, true) == ELOOP);
static_assert(mkdirp_error(EEXIST, ENOENT, true) == ENOENT);
static_assert(mkdirp_error(EEXIST, ENOENT, false) == EEXIST);
static_assert(mkdirp_error(EACCES, ENOENT, true) == EACCES);

/*
 * Collapse consecutive path separators to a single separator.
 * Returns the normalized path, or an empty string on allocation failure.
 */
[[nodiscard]] static std::string path_normalize(std::string_view path)
{
    if (path.empty())
        return {};

    std::string out;
    out.reserve(path.size());

    std::size_t i = 0;
    while (i < path.size()) {
        const bool separator = is_path_separator(path[i]);
        out += separator ? kPathSep : path[i];
        if (separator) {
            /* A leading separator pair is structural on Windows: it starts a
             * UNC path (\\\\server\\share) or an extended-length path
             * (\\\\?\\...). Preserve the pair while still collapsing any
             * additional leading separators and all later redundant runs. */
#ifdef _WIN32
            if (starts_unc_prefix(path, i)) {
                ++i;
                continue;
            }
#endif
            while (i + 1 < path.size() && is_path_separator(path[i + 1]))
                ++i;
        }
        ++i;
    }
    return out;
}

/* One past the last character of the leaf, the last path component.  A
 * trailing separator belongs to the leaf: `file/` names the leaf `file`, so
 * mkdir on `file` is not in the middle of the path.  0 when the path holds
 * only separators. */
[[nodiscard]] static std::size_t leaf_end(const std::string &path) noexcept
{
    const std::size_t last = path.find_last_not_of(kPathSep);
    return last == std::string::npos ? 0 : last + 1;
}

} // namespace

extern "C" int mkdirp(const char *path, mode_t mode)
{
    if (!path)
        return -1;

    std::string pathname = path_normalize(path);
    if (pathname.empty())
        return -1;

    /* Iterative path-component creation (Power of 10 #1 — no recursion).
     * Walk the normalised path left-to-right, creating each prefix component
     * before attempting the final directory.  Bounded by the number of '/'
     * separators, which is at most strlen(path) — statically verifiable
     * upper bound (adversarial review 2026-05-28 finding #11). */
    const std::size_t leaf = leaf_end(pathname);
    for (std::size_t pos = 1; pos <= pathname.size(); ++pos) {
        if (pos < pathname.size() && pathname[pos] != kPathSep)
            continue;
        /* Create the prefix [0, pos).  An existing directory is already the
         * desired state; skip mkdir so Windows cannot report EACCES for a
         * directory another process is scanning. */
        const std::string prefix = pathname.substr(0, pos);
        if (prefix_lookup_error(prefix) == 0)
            continue;
        const int rc = vmaf_mkdir_utf8(prefix.c_str(), mode);
        if (rc != 0) {
            const int mkdir_errno = errno;
            /* Look again: a prefix that is a directory now is accepted (see
             * mkdirp_error()); a file or a real failure keeps its errno. */
            const int err = mkdirp_error(mkdir_errno, prefix_lookup_error(prefix), pos < leaf);
            if (err == 0)
                continue;
            errno = err;
            return -1;
        }
    }
    return 0;
}
