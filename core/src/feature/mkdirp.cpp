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

/* A drive-relative designator can name a root, where mkdir reports EACCES. */
[[nodiscard]] constexpr bool is_drive_designator(std::string_view prefix) noexcept
{
    return prefix.size() == 2 && prefix[1] == ':' &&
           ((prefix[0] >= 'A' && prefix[0] <= 'Z') || (prefix[0] >= 'a' && prefix[0] <= 'z'));
}

static_assert(is_drive_designator("C:"));
static_assert(is_drive_designator("z:"));
static_assert(!is_drive_designator("C:\\"));
static_assert(!is_drive_designator("C"));
static_assert(!is_drive_designator("1:"));
static_assert(!is_drive_designator(":"));
static_assert(!is_drive_designator("CC"));
static_assert(!is_drive_designator("C:x"));
static_assert(!is_drive_designator(""));
#else
constexpr char kPathSep = '/';

[[nodiscard]] constexpr bool is_path_separator(char ch) noexcept
{
    return ch == '/';
}
#endif

#ifdef _WIN32
/*
 * Return the length of the structural root prefix of a normalized path —
 * the part that already exists by construction and must never be passed
 * to mkdir:
 *
 *   - UNC paths ("\\\\server\\share\\...") and extended-length paths
 *     ("\\\\?\\C:\\..."): the leading "\\\\server\\share" (or "\\\\?\\C:\\")
 *     section is the volume root. Creating "\\\\server" as a directory fails
 *     with a bad network path error, so the walk must start after the share.
 *     A path that consists of the root alone ("\\\\server\\share", "\\\\?\\C:\\")
 *     has nothing below it to create.
 *   - Drive paths ("X:\\dir\\..."): the drive root "X:\\" already exists, so
 *     the walk starts after it instead of trying to mkdir the drive itself.
 *
 * Any other normalized (non-empty) path returns 1: every component including
 * the first is creatable.
 */
[[nodiscard]] static std::size_t root_component_end(std::string_view path) noexcept
{
    if (starts_unc_prefix(path, 0)) {
        std::size_t pos = 2;
        while (pos < path.size() && !is_path_separator(path[pos]))
            ++pos;
        if (pos == path.size())
            return pos; /* "\\\\server" (or "\\\\") alone: no share, nothing creatable. */
        ++pos;          /* step past the separator closing the server component. */
        while (pos < path.size() && !is_path_separator(path[pos]))
            ++pos;
        if (pos == path.size())
            return pos; /* exactly "\\\\server\\share": the root already exists. */
        return pos + 1; /* include the separator closing the share. */
    }
    if (path.size() == 2 && path[1] == ':')
        return path.size(); /* bare drive "X:" — nothing below to create. */
    if (path.size() >= 3 && path[1] == ':' && is_path_separator(path[2]))
        return 3; /* "X:\\dir" — skip the existing drive root "X:\\". */
    return 1;
}
#endif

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
#ifdef _WIN32
    /* Skip the structural root (drive or UNC server\share): it already
     * exists or must never be mkdir'ed (issue 3741). */
    const std::size_t start = root_component_end(pathname);
    if (start >= pathname.size()) {
        /* The path is a structural root alone; nothing to create. */
        return 0;
    }
#else
    const std::size_t start = 1;
#endif
    for (std::size_t pos = start; pos <= pathname.size(); ++pos) {
        if (pos < pathname.size() && pathname[pos] != kPathSep)
            continue;
        /* Create the prefix [0, pos). */
        const std::string prefix = pathname.substr(0, pos);
#ifdef _WIN32
        /* A bare drive designator names that drive's current directory, which
         * can be the root when the process runs on another drive. mkdir on the
         * root reports EACCES, while the walk only tolerates EEXIST.
         * Skip creation of the drive itself (issue 3724). */
        if (is_drive_designator(prefix))
            continue;
#endif
        const int rc = vmaf_mkdir_utf8(prefix.c_str(), mode);
        if (rc != 0 && errno != EEXIST)
            return -1;
    }
    return 0;
}
