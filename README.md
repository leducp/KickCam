# KickCam

KickCam is a C++23 library to configure cameras and stream frames into caller-owned buffers.
It reads GenICam XML from GigE Vision cameras. On Linux it also supports USB3 Vision, V4L2 capture
(UVC and Tegra), the RealSense D455, the Player One Saturn-C SQR and the Touptek Altair 178C3.

Status: early development. Documentation: <https://leducp.github.io/KickCam/> (sources in
[docs/](docs/index.md)), with [examples](examples/) of the general flow. The scope and the roadmap
are in [docs/PLAN.md](docs/PLAN.md).

## Installation

The Python package exposes the version and the ColorChecker fit (`find_corners`, `measure`,
`fit`) of the [processing guide](docs/guide/processing.md):

```bash
uv pip install kickcam
```

For C++, see [docs/BUILDING.md](docs/BUILDING.md) or use the Conan recipe in
[`conan/all`](conan/all/conanfile.py).

## Building

```bash
scripts/configure.sh build --with=unit_tests   # record the option set
scripts/setup_build.sh build                   # conan install + cmake configure
cmake --build build
ctest --test-dir build --output-on-failure
```

Details, options and the Python wheel build: [docs/BUILDING.md](docs/BUILDING.md).

## License

[CeCILL-C](LICENSE)
