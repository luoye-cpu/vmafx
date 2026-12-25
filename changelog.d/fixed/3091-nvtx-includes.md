- **Build:** NVTX builds take the toolkit include directory from the `nvcc`
  on `PATH` (`targets/x86_64-linux/include` under the toolkit root, else
  `include`), instead of hardcoding `/usr/local/cuda/include` for both NVTX
  consumers. Meson's `dependency('cuda')` must also find a toolkit, or the
  configure step stops with an error. The Ubuntu CUDA
  build-matrix leg now configures `-Denable_nvtx=true` (issue 3091).
  See [`test_cuda_pin_single_source.py`](scripts/ci/tests/test_cuda_pin_single_source.py).
