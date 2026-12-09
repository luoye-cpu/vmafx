- **Semgrep rule vmaf-py-cleanup-process-control-oserror.** Adds a Semgrep rule
  ([`.semgrep.yml`](.semgrep.yml)) that refuses unguarded process-control calls
  (`terminate`, `kill`, `send_signal`, `os.kill`, `os.killpg`) inside `except`
  handlers and `finally` blocks in
  [`safe_subprocess.py`](scripts/lib/safe_subprocess.py) and its
  [vendored `rc1-tester` copy](tools/rc1-tester/src/vmaf_rc1_tester/_safe_subprocess.py).
  Requiring cleanup paths to catch or suppress `OSError` prevents a cleanup
  failure from replacing the exception being handled. The planted-defect and
  real-module checks live in
  [`test_semgrep_cleanup_process_control.py`](scripts/ci/tests/test_semgrep_cleanup_process_control.py).
