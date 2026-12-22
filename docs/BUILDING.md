# Building

Use a C++23 compiler with `<print>` support, such as GCC 14+ on Linux or Apple
Clang 16+ on macOS. You also need CMake 3.20+ and Conan 2.10+. To install Conan
with uv, run `uv tool install conan`.

## C++ build

```bash
scripts/configure.sh build --with=unit_tests --with=tools
scripts/setup_build.sh build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The first script records options in `build/.buildconfig`. The second installs
dependencies and configures CMake. Repeat setup after changing options or
dependencies. For source edits, repeat the build and tests.

Use `scripts/configure.sh build --show` to see the settings. Pass
`--build-type Debug` to `setup_build.sh` for a debug build. For an aarch64 Linux
cross-build, install an aarch64 GCC 14+ toolchain and pass `--target linux-aarch64`.

### Options

| Flag for `configure.sh` | What it enables |
|---|---|
| `--with=unit_tests` | Unit tests, integration tests and processing benchmarks |
| `--with=tools` | `kickcam_dump`, `kickcam_receive` and, on Linux, `kickcam_bridge` |
| `--with=viewer` | `kickcam_viewer` and `kickcam_ui` with Dear ImGui, GLFW, stb and OpenGL |
| `--with=examples` | Programs in `build/examples/` |
| `--with=vulkan` | Linux GPU processing. glslang compiles the shader at build time. The library loads Vulkan at run time. |
| `--with=jpeg` | CPU JPEG decoding with libjpeg-turbo. On by default on Linux. Use `--without=jpeg` to omit it. |
| `--with=asan`, `--with=ubsan`, `--with=tsan` | Sanitizers. Use TSan in a separate build from ASan and UBSan. |
| `--with=fuzz` | Linux libFuzzer targets with Clang, ASan and UBSan |
| `--with=coverage` | GCC coverage counters at `-O0` |

### Fuzzing

```bash
scripts/configure.sh build_fuzz --with=fuzz
scripts/setup_build.sh build_fuzz
cmake --build build_fuzz -j
ctest --test-dir build_fuzz -j4 --output-on-failure
```

CTest runs each target for `FUZZ_SECONDS` (default 30). Seeds live in
`tests/fuzz/seeds/<target>/`. The growing corpus lives in
`build_fuzz/corpus/<target>/`. To replay a crash, pass its file to the same
`build_fuzz/fuzz_<target>` executable.

### Coverage

```bash
scripts/configure.sh build_cov --with=unit_tests --with=coverage
scripts/setup_build.sh build_cov
scripts/coverage.sh build_cov
genhtml -o build_cov/html build_cov/coverage.info
```

The coverage script uses lcov 2.x and reports line coverage under `src/`.

## Python wheel

The wheel needs CMake 3.30+ and exposes `kickcam.__version__` and the
[ColorChecker functions](guide/processing.md#calibrate-colour-with-a-colorchecker).
Point the build at the dependencies from setup.

```bash
scripts/setup_build.sh build
uv build --wheel \
    -Ccmake.define.CMAKE_TOOLCHAIN_FILE="$PWD/build/toolchain.cmake" \
    -Ccmake.define.CMAKE_FIND_ROOT_PATH="$PWD/build"
```

`uv pip install .` accepts the same settings. CI builds stable-ABI wheels for
CPython 3.12+ on Linux x86_64 and aarch64, and on macOS arm64.

## Conan package

With a default Conan profile, create a local package with:

```bash
conan create conan/all --version=0.0.0 --build=missing -s compiler.cppstd=23
```

## Documentation site

From the repository root, run the same strict build as CI:

```bash
uvx zensical@0.1.1 build --clean --strict
```

The generated site is in `build/docs-site/`. Page order is set in `zensical.toml`.
