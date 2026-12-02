- **Core:** `mkdirp()` parses the Windows volume root before the prefix walk,
  so it no longer calls `mkdir` on a UNC server name, the `\\?\` namespace
  marker or `\\?\UNC\server`. A plain UNC path (`\\server\share\leaf`) and an
  extended-length path (`\\?\C:\...`, `\\?\UNC\server\share\...`) start at the
  volume root, and a path that is only its root returns 0 after one lookup. A
  path that starts with two separators but has no complete root (`\\`,
  `\\server`, `\\server\`, `\\?\`, `\\?\UNC\server`) now fails with `EINVAL`
  before any lookup. Tests cover those refusals and a tree created through an
  extended-length drive path; `test_mkdirp_unc` creates a tree through the local
  administrative share and reports SKIP where that share is unavailable. The
  extended-length UNC form is covered by the parser assertions in `mkdirp.cpp`
  only (issue 3741, PR 3725; [mkdirp.cpp](core/src/feature/mkdirp.cpp),
  [test_mkdirp.c](core/test/test_mkdirp.c),
  [test_mkdirp_unc.c](core/test/test_mkdirp_unc.c)).
