# Contributing

Thanks for your interest in Recoil Model Editor. This document covers the
practical steps for building the project, running tests and submitting changes.

## Project overview

Recoil Model Editor is a cross-platform 3D model editor for the Recoil Engine
(Spring RTS), written in C++20 with Qt 6. The build produces:

- `recoil-model-editor` - the Qt 6 desktop application;
- `rmodel` - a command line tool that links only against `rme_core`;
- `rme_core` - the GUI- and OpenGL-independent editing core;
- test binaries `rme_tests`, `rme_renderer_tests` and `rme_gui_tests`.

## Prerequisites

- A C++20-capable compiler (GCC or Clang; MSVC is not verified);
- CMake 3.24 or newer;
- Ninja (recommended);
- Qt 6.5 or newer for the GUI (`Widgets`, `OpenGL`, `OpenGLWidgets`,
  `Concurrent`; the `Test` component is needed for the automatic GUI tests);
- OpenGL development headers, with an OpenGL 3.3 Core driver at runtime;
- Assimp, GLM, nlohmann-json, zlib and GoogleTest;

The CLI and the core tests do not require Qt or OpenGL.

### Installing dependencies

Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build qt6-qtbase-devel assimp-devel glm-devel \
    gtest-devel json-devel zlib-devel mesa-libGL-devel
```

Ubuntu / Debian:

```bash
sudo apt install g++ cmake ninja-build qt6-base-dev libgl1-mesa-dev libassimp-dev \
    libglm-dev libgtest-dev nlohmann-json3-dev zlib1g-dev
```

Qt 6.5 or newer is required. Ubuntu 24.04 ships Qt 6.4.2 in `qt6-base-dev`, so use
Ubuntu 26.04 or newer (Qt 6.11), or install a newer Qt 6 separately. For a
headless build of the CLI and core tests, configure with `-DRME_BUILD_GUI=OFF`
and Qt is not required.

Package names differ between distributions and releases. If a dependency is
installed in a non-standard prefix, point CMake at it with
`-DCMAKE_PREFIX_PATH=<prefix>`.

## Building

Release build with GUI, CLI and tests:

```bash
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_GUI=ON \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_TESTS=ON
cmake --build build --parallel
```

Debug build:

```bash
cmake -S . -B build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug --parallel
```

Useful CMake options: `RME_BUILD_GUI`, `RME_BUILD_CLI`, `RME_BUILD_TESTS` and
`RME_ENABLE_WARNINGS` (all `ON` by default except `RME_BUILD_TESTS`, which is
`OFF` on Windows). With the Ninja generator the binaries are placed directly
in the build directory:

```bash
./build/recoil-model-editor
./build/rmodel --help
```

## Tests

Run the test suite through CTest:

```bash
ctest --test-dir build --output-on-failure
```

When `RME_BUILD_CLI=ON`, CMake passes the path of the built `rmodel` binary to
the tests (`RME_CLI_DEFAULT_PATH`), so the CLI tests run against your build
automatically. `RME_CLI_BIN` is an optional override, useful when testing a
binary from another build directory:

```bash
RME_CLI_BIN="$PWD/build/rmodel" ctest --test-dir build --output-on-failure
```

The test utilities use POSIX process APIs, so automated tests are built and run on
Linux/POSIX systems; on Windows `RME_BUILD_TESTS` defaults to `OFF`. The automatic
GUI tests run offscreen (`QT_QPA_PLATFORM=offscreen`, configured by CTest). You can also run the test binaries directly:

```bash
./build/rme_tests
./build/rme_renderer_tests
QT_QPA_PLATFORM=offscreen ./build/rme_gui_tests
```

GoogleTest filters work as usual, for example
`./build/rme_tests --gtest_filter='S3O*'`. See [docs/TESTING.md](docs/TESTING.md)
for the test layout, fixtures and integration checks.

## Code style

- C++20, four-space indentation; match the style of the file you are editing.
- Follow the existing naming conventions: Qt-style `PascalCase` classes and
  `camelCase` methods in the application and renderer code, `m_` for member
  fields where already used.
- Do not mass-reformat existing files; keep diffs focused.
- Keep the build warning-clean with `-Wall -Wextra -Wpedantic` (MSVC flags
  exist in CMake, but MSVC is not verified).
- `rme_core` must stay independent of Qt and OpenGL: use the C++ standard
  library and the existing core types, not Qt containers or widgets.
- Preserve existing public APIs unless the change requires modifying them;
  explain such changes in the pull request.

## Branches and pull requests

1. Fork the repository and create a feature branch from `main`, for example
   `feature/atlas-export` or `fix/s3o-offset-overflow`.
2. Make one logical change per pull request.
3. Write descriptive commit messages that explain what changed and why.
4. Do not commit secrets, machine-specific paths or build directories.
5. Keep the diff minimal and update documentation when behavior changes.
6. Add regression tests for bug fixes and tests for new features.
7. Include screenshots or a short recording for GUI changes.
8. In the pull request description, list the tests you ran and any backwards
   compatibility impact.

## Licensing

The project does not yet include a `LICENSE` file. Do not contribute code,
models, textures or other assets that you cannot license compatibly with the
project; for substantial third-party assets, discuss licensing with the
maintainer before opening the pull request.
