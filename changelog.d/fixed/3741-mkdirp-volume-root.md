- **Core:** `mkdirp()` parses the Windows volume root before the prefix walk,
  so it no longer calls `mkdir` on a UNC server name, the `\\?\` namespace
  marker or `\\?\UNC\server`. A plain UNC path (`\\server\share\leaf`) and an
  extended-length path (`\\?\C:\...`, `\\?\UNC\server\share\...`) start at the
  volume root; tests cover a local administrative share and the extended-length
  form (issue 3741, PR 3725; [mkdirp.cpp](core/src/feature/mkdirp.cpp),
  [test_mkdirp.c](core/test/test_mkdirp.c)).
