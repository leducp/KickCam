# Building

## Prerequisites

- A C++23 compiler whose standard library has `<print>`, which the tools, examples and tests
  use: GCC 14+ on Linux, Apple Clang 16+ on macOS (CI builds on `macos-15`).
- CMake 3.20+ (3.30+ for the Python wheel).
- Conan 2.10+, and uv for the Python side. Install Conan with `uv tool install conan`.

## C++ build

The scripts install the dependencies and configure CMake together:

```bash
scripts/configure.sh build --with=unit_tests --with=tools   # record the option set in build/.buildconfig
scripts/setup_build.sh build                   # conan install + cmake configure
cmake --build build -j
ctest --test-dir build --output-on-failure
```

`configure.sh build --show` prints the current options. `setup_build.sh` takes
`--build-type Debug` and `--target linux-aarch64` (cross-compilation, needs an aarch64
GCC 14 or newer, such as `gcc-14-aarch64-linux-gnu` and `g++-14-aarch64-linux-gnu`; the newest
installed is used).

After source changes, run `cmake --build build`. Rerun `setup_build.sh` after changing the
recorded options or the Conan dependencies.

### Options

| Feature (`--with=`) | CMake option | Description |
|---|---|---|
| `unit_tests` | `BUILD_UNIT_TESTS` | Build `kickcam_unit`, `kickcam_integration` (GoogleTest; the latter uses loopback sockets) and the processing benchmarks |
| `tools` | `BUILD_TOOLS` | Build `kickcam_dump` |
| `viewer` | `BUILD_VIEWER` | Build [`kickcam_viewer`](TOOLS.md#kickcam_viewer) (Dear ImGui, GLFW, OpenGL) |
| `examples` | `BUILD_EXAMPLES` | Build the [examples](EXAMPLES.md) |
| `vulkan` | `BUILD_VULKAN` | Build the Vulkan processing backend, Linux only (shaders compiled by Conan's glslang; `libvulkan.so.1` opened at run time) |
| `jpeg` | `ENABLE_JPEG` | Decode JPEG frames with libjpeg-turbo from Conan; without it they fail with `not_implemented`. On by default on Linux; Linux-only for now, as macOS dependencies are built universal and libjpeg-turbo's assembly refuses that |
| `asan` | `ENABLE_ASAN` | AddressSanitizer |
| `ubsan` | `ENABLE_UBSAN` | UndefinedBehaviorSanitizer |
| `tsan` | `ENABLE_TSAN` | ThreadSanitizer, not with `asan` or `ubsan` |
| `fuzz` | `BUILD_FUZZERS` | Build the [fuzz targets](#fuzzing) with ASan and UBSan, Linux only; `setup_build.sh` then takes the newest clang |
| `coverage` | `ENABLE_COVERAGE` | Instrument with gcov at `-O0`, GCC only, for [`scripts/coverage.sh`](#coverage) |

### Fuzzing

Each parser of device or network input has a libFuzzer target in `tests/fuzz/`, with seeds in
`tests/fuzz/seeds/<target>/`. ctest runs each target for `FUZZ_SECONDS` (30 by default) over its seeds
and the corpus it grows in `<build>/corpus/<target>/`:

```bash
scripts/configure.sh build_fuzz --with=fuzz && scripts/setup_build.sh build_fuzz
cmake --build build_fuzz -j && ctest --test-dir build_fuzz -j4 --output-on-failure
build_fuzz/fuzz_genapi_xml build_fuzz/corpus/genapi_xml tests/fuzz/seeds/genapi_xml   # one target, until it fails
```

A crash leaves its input as `build_fuzz/crash-*`; `build_fuzz/fuzz_<target> crash-...` replays it.

### Coverage

`scripts/coverage.sh` builds, runs ctest from zeroed counters and prints the line coverage of
`src/` per directory, with lcov 2.x:

```bash
scripts/configure.sh build_cov --with=unit_tests --with=coverage && scripts/setup_build.sh build_cov
scripts/coverage.sh build_cov
genhtml -o build_cov/html build_cov/coverage.info   # per line
```

## Python wheel

The wheel build takes its C++ dependencies from Conan. Set up a build directory first, then
point the wheel build at it:

```bash
scripts/setup_build.sh build
uv build --wheel \
    -Ccmake.define.CMAKE_TOOLCHAIN_FILE=$PWD/build/toolchain.cmake \
    -Ccmake.define.CMAKE_FIND_ROOT_PATH=$PWD/build
```

`uv pip install .` takes the same `-C` options.

CI builds one stable-ABI wheel per platform with cibuildwheel and the uv build frontend, for
CPython 3.12 and later: manylinux_2_34 x86_64 and aarch64, and macOS arm64 for macOS 14.0
and later. Pushing a tag `v<major>.<minor>.<patch>` of a commit on master publishes them to
PyPI and creates a GitHub release. The release fails for another tag starting with `v` or for a
commit not on master; other tags only build.

## Conan package

With a default Conan profile, build the package with:

```bash
conan create conan/all --version=0.0.0 --build=missing -s compiler.cppstd=23
```
