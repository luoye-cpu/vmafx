- Windows: `mkdirp` no longer tries to create the UNC server name. The iterative
  prefix walk now treats `\\server\share` (and the `\\?\` extended-length root) as
  a structural root and starts creating components only after the share, so paths
  like `\\server\share\dir` no longer fail on `mkdir("\\server")`; the exact root
  `\\server\share` is reported as already existing. See
  [`test_mkdirp.c`](core/test/test_mkdirp.c).
