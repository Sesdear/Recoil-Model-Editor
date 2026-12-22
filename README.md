# Recoil Model Editor

**English** | [Русский](README.ru.md)

An independent 3D model editor for S3O models used by the Recoil Engine (Spring RTS). Not affiliated with or endorsed by the Recoil Engine developers.

## 2. Overview

Recoil Model Editor is a desktop application and command-line tool for creating, editing, converting and packaging S3O models for the Recoil Engine (Spring RTS). It combines a native S3O parser and writer, a hierarchy-aware model editor, texture and collision tools, an animation timeline, Lua script generators and a full Recoil package exporter.

The GUI is built with Qt 6 Widgets and an OpenGL 3.3 Core viewport. The CLI (`rmodel`) and all editing logic live in `rme_core`, which does not depend on Qt or OpenGL. Third-party model formats are imported through Assimp. The current version is 0.1.0.

## 3. Screenshot

![Recoil Model Editor main window](docs/screenshots/main-window.png)

The main window with the viewport, Scene Tree, Inspector and log/statistics docks.

## 4. Key features

**Scene editing**

- Hierarchy-aware piece tree: add pieces and empty markers, duplicate, delete, merge, split, reparent by drag and drop, toggle visibility and lock flags, rename.
- Move, rotate and scale gizmos; Edit Pivot tool; individual pivots; pivot presets (geometry center, bounds center, world origin, parent origin, selected vertex); multi-selection with several rotation modes.
- Primitives (cube, sphere, cylinder, cone, plane, capsule, torus, empty marker), geometry mirroring, grid/vertex/rotation snapping, local or world gizmo axes, and undo/redo.

**Viewport**

- Perspective and orthographic cameras, six fixed axis views, orbit/pan/zoom, free-look and WASD+QE free-fly navigation.
- Render modes: Solid, Wireframe, Textured, Textured+Wireframe, Collision, Normals and Team Color; configurable overlays; box selection in Visible Only or X-Ray mode.

**Formats and projects**

- Native S3O import and export, including piece hierarchy and pivots. Strips and quads are triangulated on import, and rotation/scale are baked on export.
- `.rmodel` project format (ZIP container with `manifest.json` and embedded textures), atomic saves, crash-recovery autosave and recent projects.
- Import of OBJ+MTL, FBX, STL (ASCII and binary), glTF/GLB and DAE. Animations from these formats are not imported.
- Export of S3O, `.rmodel` and complete Recoil packages containing S3O, textures and Lua files.

**Texturing**

- S3O `texture1`/`texture2` slots and a texture asset list; create, import, export, optimize (resize) and delete textures.
- Team-color mask editing and preview, RGBA channel and alpha-mask tools, Texture2 presets and generation, UV preview, texture atlas builder, PNG/TGA/original export options. Texture operations are undoable.

**Collision, animation and scripting**

- Unit, selection and per-piece collision volumes, automatic generation, viewport editing and UnitDef Lua output.
- Animation timeline with keyframes, templates and playback preview; animations can be exported into the unit script.
- Scripts panel with a Lua editor (syntax highlighting, completion, find/replace), generators for `unit_def`, `unit_script`, `weapon_defs`, `collision`, `animations`, `feature_defs` and other files, a visual UnitDef form, static validation and game-project export.
- Detachable Visual Editor window.

**CLI and tests**

- `rmodel` commands: `convert`, `package`, `info`, `validate`, `optimize` and `batch`.
- GoogleTest suites for the core, renderer and CLI, plus offscreen QtTest GUI tests.

See [Known limitations](#18-known-limitations) for the boundaries of these features.

## 5. UI gallery

| Screenshot | Description |
| --- | --- |
| ![Main window, light theme](docs/screenshots/main-window-light.png) | Main window with the light theme. |
| ![Collision panel](docs/screenshots/collision-panel.png) | Collision panel: unit collision, selection volume and per-piece collision. |
| ![Textures panel](docs/screenshots/textures-panel.png) | Textures panel: S3O slots, texture assets, preview and UV/atlas tools. |
| ![Animation timeline](docs/screenshots/animation-timeline.png) | Animation timeline during playback of a turret rotation. |

Additional notes about the screenshots are in [docs/screenshots/README.md](docs/screenshots/README.md).

## 6. Supported formats

| Format | Import | Export | Notes |
| --- | --- | --- | --- |
| S3O | Yes | Yes | Native parser and writer. One material and at most two textures; strip and quad primitives are triangulated on import; rotation/scale are baked on export; piece hierarchy and pivots are preserved. |
| `.rmodel` project | Yes | Yes | Native project file: ZIP container with `manifest.json` and embedded texture assets (format version 1). |
| Recoil Lua package | No | Yes | UnitDef, unit script, weapon definitions, collision, animations and feature definitions Lua, together with S3O and textures. Existing Lua files are protected from overwriting. |
| OBJ + MTL | Yes | No | Geometry, hierarchy, materials and optional textures. |
| FBX | Yes | No | Through Assimp; static geometry, materials and textures. |
| STL (ASCII/binary) | Yes | No | Geometry only; no materials. |
| glTF / GLB | Yes | No | Through Assimp; geometry, materials and textures. |
| DAE / Collada | Yes | No | Through Assimp; geometry, materials and textures. |
| PNG, JPEG, TGA, BMP, DDS textures | Yes (decode) | PNG, TGA or original via the package exporter | DDS is decoded for editing and preview but is not encoded by the editor. |
| FBX/glTF/DAE animations | No | No | Not imported. Animations are authored in the editor and exported to Lua. |

Import options include scale, length units, axis conversion, axis inversion, triangulation, normal recomputation, vertex welding, piece merging, texture loading and model centering.

## 7. Supported platforms

| Platform | Status | Notes |
| --- | --- | --- |
| Linux x86_64 | Supported; primary platform | Primary development target. Build, test and packaging instructions are verified for Linux x86_64. |
| Windows x86_64 (MSYS2 MINGW64/UCRT64) | Supported target, not verified here | GUI and CLI build/package instructions and scripts are provided (the automated test suite is POSIX/Linux-only). Not verified in this repository snapshot or CI yet. |
| macOS | Not officially supported | Untested; no build, packaging or CI configuration is provided. |

## 8. System requirements

**Build requirements**

- A C++20-capable compiler (GCC or Clang; MSVC is not verified).
- CMake 3.24 or newer; Ninja is recommended.
- Qt 6.5 or newer for the GUI (`Widgets`, `OpenGL`, `OpenGLWidgets`, `Concurrent`; `Test` for the GUI tests).
- OpenGL development headers.
- Assimp, GLM, nlohmann-json and zlib.
- GoogleTest for the test targets.

**Runtime requirements**

- A GPU and driver exposing OpenGL 3.3 Core for the GUI viewport.
- Qt 6 runtime libraries, plus Assimp and other shared dependencies when linked dynamically.
- The CLI does not require Qt or OpenGL.

No specific RAM or disk-space figures are published; they depend on the build configuration and the size of the models and textures being edited.

## 9. Quick start

On Linux, with the dependencies installed (see [Building on Linux](#11-building-on-linux)):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

./build/recoil-model-editor
./build/rmodel --help
```

Typical workflow: import a model with `Ctrl+I` or open a `.rmodel` project with `Ctrl+O`, edit it, validate with `F7`, save with `Ctrl+S`, then export S3O or a Recoil package from the File menu.

The CLI can perform the same conversion without the GUI:

```bash
./build/rmodel convert model.obj model.s3o
```

More details: [Building on Linux](#11-building-on-linux), [Using the application](#13-using-the-application) and [CLI](#14-cli).

## 10. Dependencies

| Dependency | Version | Purpose | Scope |
| --- | --- | --- | --- |
| C++20 compiler (GCC or Clang; MSVC untested) | C++20 support | Builds all targets | Build |
| CMake | >= 3.24 | Build system | Build |
| Ninja | Recent version | Recommended CMake generator | Build (optional) |
| Qt 6 | >= 6.5 | GUI: Widgets, OpenGL, OpenGLWidgets, Concurrent; Test for GUI tests | Required for the GUI |
| OpenGL | 3.3 Core | Viewport rendering; development headers are needed to build | Runtime (GUI) |
| Assimp | CMake config package | Import of OBJ, FBX, STL, glTF/GLB and DAE | Required |
| GLM | CMake config package | Vector, matrix and quaternion math | Required |
| nlohmann-json | CMake config package | `.rmodel` manifest JSON | Required |
| zlib | Any compatible version | ZIP compression in `.rmodel` | Required |
| GoogleTest | CMake config package | Core, renderer and CLI tests (Linux/POSIX test harness) | Build/test only |
| stb_image, stb_image_write | Vendored (v2.34 and v1.19) | Texture decoding and PNG encoding | Vendored in `third_party/stb` |

## 11. Building on Linux

**Install dependencies**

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

Qt 6.5 or newer is required. Ubuntu 24.04 ships Qt 6.4.2 in `qt6-base-dev`, which is too old, so use Ubuntu 26.04 or newer (Qt 6.11) or install a newer Qt 6 separately. A headless build of the core, CLI and tests can use `-DRME_BUILD_GUI=OFF` without Qt (see the headless build section below).

Package names differ between distributions and releases. If a dependency is installed in a non-standard prefix, pass `-DCMAKE_PREFIX_PATH=<prefix>` to CMake.

**Configure, build and test**

```bash
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_GUI=ON \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

**CMake options**

| Option | Default | Description |
| --- | --- | --- |
| `RME_BUILD_GUI` | `ON` | Build the Qt 6 desktop application and renderer. Requires Qt >= 6.5 and OpenGL. |
| `RME_BUILD_CLI` | `ON` | Build the `rmodel` command-line tool. |
| `RME_BUILD_TESTS` | `ON` on Linux/macOS, `OFF` on Windows | Build the GoogleTest and QtTest test targets (uses a POSIX test harness). Requires GoogleTest. |
| `RME_ENABLE_WARNINGS` | `ON` | Enable `-Wall -Wextra -Wpedantic` (MSVC flags are defined but MSVC is not verified). |

If `CMAKE_BUILD_TYPE` is not set for a single-configuration generator, `CMakeLists.txt` selects `Release` automatically.

With the Ninja generator, the binaries are written directly to the build directory: `build/recoil-model-editor`, `build/rmodel`, `build/rme_tests`, `build/rme_renderer_tests` and `build/rme_gui_tests` (the last two when their sources and Qt Test are available). Multi-configuration generators place them in a configuration subdirectory.

**Headless build without the GUI**

```bash
cmake -S . -B build-cli -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_GUI=OFF \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_TESTS=ON
cmake --build build-cli --parallel
```

With `RME_BUILD_GUI=OFF`, Qt and OpenGL are not required. The core library, the CLI and the core tests are still built; the renderer and GUI test targets are not.

## 12. Building on Windows

The documented and supported route is MSYS2 (MINGW64 or UCRT64). Install the toolchain and dependencies from the MSYS2 shell:

```bash
pacman -S --needed \
    mingw-w64-x86_64-gcc \
    mingw-w64-x86_64-cmake \
    mingw-w64-x86_64-ninja \
    mingw-w64-x86_64-qt6-base \
    mingw-w64-x86_64-assimp \
    mingw-w64-x86_64-glm \
    mingw-w64-x86_64-nlohmann-json \
    mingw-w64-x86_64-zlib
```

For UCRT64, replace the `mingw-w64-x86_64-` prefix with `mingw-w64-ucrt-x86_64-` and use the UCRT64 shell. Then, from the repository directory:

```bash
cmake -S . -B build-windows -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DRME_BUILD_GUI=ON \
    -DRME_BUILD_CLI=ON \
    -DRME_BUILD_TESTS=OFF
cmake --build build-windows --parallel
```

On Windows the build covers the GUI and CLI. The automated test suite currently uses POSIX
process APIs and is built and run on Linux; `RME_BUILD_TESTS` defaults to `OFF` on Windows.

Qt runtime libraries must be deployed next to the GUI executable, for example with `windeployqt` (it may be named `windeployqt6`), and the MinGW/Assimp runtime DLLs must be available. See [packaging/windows/README.md](packaging/windows/README.md) for deployment and portable ZIP packaging.

As a vcpkg alternative, install the dependencies with vcpkg and configure CMake with the vcpkg toolchain:

```bash
vcpkg install qtbase assimp glm nlohmann-json zlib
cmake -S . -B build-vcpkg -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake
```

The Windows build and the packaging scripts are not verified in this repository snapshot.

## 13. Using the application

Start `recoil-model-editor`, then:

1. Create a project (`Ctrl+N`), open an existing `.rmodel` (`Ctrl+O`) or import a model (`Ctrl+I`).
2. Select pieces in the viewport or the Scene Tree and edit them. The Scene Tree handles hierarchy operations; the Inspector edits model, transform, appearance, material, collision, animation and export fields.
3. Configure S3O header values, textures, collision volumes, scripts and animations in their panels.
4. Validate the model with `F7`, then save with `Ctrl+S` (or `Ctrl+Shift+S` for Save As).
5. Export a single S3O or a full Recoil package from the File menu. Optimization and LOD creation are available from the Model menu.

**Editing shortcuts**

| Action | Shortcut |
| --- | --- |
| Select tool | `Q` |
| Move / Rotate / Scale | `W` / `E` / `R` |
| Edit Pivot | `T` |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |
| Duplicate selected pieces | `Ctrl+D` |
| Delete selected pieces | `Delete` |
| Select all / deselect all | `A` or `Ctrl+A` / `Alt+A` or `Ctrl+Shift+A` |
| Validate model | `F7` |
| Cancel drag or return to Select | `Esc` |
| Focus selection / frame all | `F` / `Home` |

**Camera controls**

| Action | Input |
| --- | --- |
| Orbit | Middle mouse button drag |
| Pan | `Shift`+middle mouse button, or `Alt`+left mouse button |
| Free-look | Right mouse button drag |
| Free-fly (FPS navigation) | Hold the right mouse button and use `W`, `A`, `S`, `D` to move; `Q`/`E` move down/up |
| Zoom | Mouse wheel or trackpad scroll |
| Fixed axis views | Numeric keypad `1`, `3`, `7`; hold `Ctrl` for the opposite direction |
| Toggle perspective/orthographic | Numeric keypad `5` |

**Panels and workspace**

Scene Tree, Inspector, Collision, Textures, Scripts, Visual Editor, Animations, Timeline, Logs and Statistics are dock widgets. They can be moved, floated or tabbed, and the workspace profile menu offers Default, Modeling, Animation, Scripting, Texturing and Minimal layouts. Dark and light themes are available, panel sections can be collapsed, and the Settings dialog configures move/rotation snap steps and camera behavior.

The user interface is currently mostly in Russian, with some English technical terms; see [Known limitations](#18-known-limitations).

## 14. CLI

The `rmodel` executable does not require Qt or OpenGL and shares the importers, exporters, validation, optimizer and project format with the GUI.

| Command | Purpose |
| --- | --- |
| `rmodel convert <input> <output>` | Import a model and write S3O or `.rmodel`. With `--package <dir>`, write a full Recoil package instead. |
| `rmodel package <input> <output-dir>` | Export a complete Recoil package. |
| `rmodel info <file>` | Print model metadata, statistics, hierarchy and validation summary (`--json` for machine-readable output). |
| `rmodel validate <file>` | Validate structure, geometry and S3O export compatibility (`--strict`, `--json`). |
| `rmodel optimize <input> [output]` | Weld/clean geometry, optimize textures and optionally write a separate LOD. |
| `rmodel batch <input-dir> <output-dir>` | Convert every supported model recursively, preserving relative paths. |

Examples:

```bash
rmodel convert tank.obj tank.s3o --axis z-up-to-y-up --scale 2.0
rmodel convert tank.glb tank.rmodel --overwrite
rmodel package tank.glb out/tank --name tank --side ARM
rmodel info tank.s3o --json
rmodel validate tank.s3o --strict
rmodel optimize tank.s3o tank_optimized.s3o --overwrite
```

| Exit code | Meaning |
| --- | --- |
| `0` | Success (for `validate`: no errors; for `batch`: no file failed). |
| `1` | Runtime failure: import/export error, validation error, strict-mode failure, existing output without permission to overwrite, or a failed file in `batch`. |
| `2` | Command-line usage error: unknown command or option, missing or invalid argument. |

The full option reference is in [docs/CLI.md](docs/CLI.md); built-in help is available with `rmodel --help` and `rmodel <command> --help`.

## 15. Documentation

- [docs/README.md](docs/README.md) - documentation index.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) - layers, build targets and modules.
- [docs/CLI.md](docs/CLI.md) - complete `rmodel` reference.
- [docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) - verified compatibility and constraints.
- [docs/PROJECT_FORMAT.md](docs/PROJECT_FORMAT.md) - `.rmodel` container and manifest schema.
- [docs/S3O_AND_RECOIL.md](docs/S3O_AND_RECOIL.md) - S3O binary format and Recoil conventions.
- [docs/SCRIPTING.md](docs/SCRIPTING.md) - script workspace, generators, UnitDef form and game-project export.
- [docs/TESTING.md](docs/TESTING.md) - test layout, commands and integration checks.
- [docs/VERIFICATION.md](docs/VERIFICATION.md) - recorded verification results.
- [docs/screenshots/README.md](docs/screenshots/README.md) - screenshot descriptions.
- [packaging/README.md](packaging/README.md) and [packaging/windows/README.md](packaging/windows/README.md) - Linux desktop integration and Windows packaging.
- [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This README is available in English and Russian; some detailed documents under `docs/` are currently Russian-only.

## 16. Project structure

```text
.
├── CMakeLists.txt
├── README.md
├── README.ru.md
├── CONTRIBUTING.md
├── SECURITY.md
├── THIRD_PARTY_NOTICES.md
├── .editorconfig
├── .gitattributes
├── .gitignore
├── .github/
│   ├── ISSUE_TEMPLATE/
│   ├── workflows/          # build.yml, tests.yml, release.yml
│   └── pull_request_template.md
├── docs/
│   ├── README.md, ARCHITECTURE.md, CLI.md, COMPATIBILITY.md, PROJECT_FORMAT.md
│   ├── S3O_AND_RECOIL.md, SCRIPTING.md, TESTING.md, VERIFICATION.md
│   └── screenshots/
├── packaging/              # desktop entry, AppStream metadata, icon, Windows notes
├── resources/              # resources.qrc and icons
├── scripts/                # package-linux.sh, package-windows.ps1
├── src/
│   ├── app/                # Qt 6 GUI: main window, panels, dialogs
│   ├── cli/                # rmodel
│   ├── core/               # types, model, geometry, validation
│   ├── scene/              # piece-tree and transform operations
│   ├── editor/             # document/undo history, tool state
│   ├── formats/s3o/        # S3O parser and writer
│   ├── importers/          # Assimp-based and S3O import
│   ├── exporters/          # S3O, package and Lua export
│   ├── collision/          # collision volume helpers
│   ├── animation/          # animation data and sampling
│   ├── materials/          # texture assets, atlas, conversion
│   ├── optimization/       # mesh and texture optimization, LOD
│   ├── project/            # .rmodel ZIP container and manifest
│   ├── renderer/           # OpenGL viewport, camera, gizmos, picking
│   └── scripting/          # Lua generators, validation, game project
├── tests/                  # GoogleTest/QtTest suites and test data
└── third_party/stb/        # vendored stb_image and stb_image_write
```

## 17. Testing

The test targets are:

- `rme_tests` - core library and CLI tests (GoogleTest).
- `rme_renderer_tests` - renderer math, picking and selection tests (GoogleTest; built with the GUI).
- `rme_gui_tests` - QtTest scenarios for the GUI, registered in CTest with `QT_QPA_PLATFORM=offscreen`.

The test targets are built on Linux/POSIX systems. On Windows `RME_BUILD_TESTS` defaults to `OFF` because the test utilities use POSIX process APIs.

Run the registered tests with:

```bash
ctest --test-dir build --output-on-failure
```

The CLI tests launch a separate `rmodel` process. For a normal in-tree build, CMake passes the `rmodel` target path to the tests by default (`RME_CLI_DEFAULT_PATH`), so no environment variable is required. `RME_CLI_BIN` is an optional override, for example to test a binary from another build directory:

```bash
RME_CLI_BIN="$PWD/build/rmodel" ctest --test-dir build --output-on-failure
```

If no `rmodel` binary is available, the CLI tests are skipped. The GUI tests can also be run directly offscreen:

```bash
QT_QPA_PLATFORM=offscreen ./build/rme_gui_tests
```

CI is defined by the GitHub Actions workflows in `.github/workflows` (`build.yml` and `tests.yml`; `release.yml` handles releases). CI results have not been verified locally in this snapshot. Test layout, fixtures and integration checks are described in [docs/TESTING.md](docs/TESTING.md).

## 18. Known limitations

- S3O supports one material and at most two textures. Per-piece materials and PBR parameters are not native to S3O and may be dropped with diagnostics; an atlas can combine materials.
- S3O stores no per-piece rotation or scale. These are baked into vertex positions, normals and winding on export; piece origins and hierarchy are preserved through offsets.
- Animations from FBX, glTF, DAE and other imported formats are not imported. Animations are authored in the editor and exported to Lua.
- Per-piece selection volumes are not exported, because Recoil's Lua API does not expose them. Some UnitDef flags are written with warnings only.
- Compatibility with Recoil Engine has been established against a specific engine revision. Custom engine forks or modified behavior are not fully verified.
- `.rmodel` supports only ZIP32; ZIP64 archives are rejected.
- Manual bounding boxes are stored only in `.rmodel`, not in S3O.
- LOD files are exported separately and are not loaded automatically by Recoil.
- DDS textures are decoded but not encoded by the editor.
- The user interface is mostly Russian, with some English technical terms, and there is no translation system yet.
- The Windows build and packaging scripts, and CI results, have not been verified in this repository snapshot. On Windows only the GUI and CLI are built; the automated test suite is currently POSIX/Linux-only.
- No performance or benchmark claims are made, because performance has not been measured and published.
- No project license has been selected yet; see [Licensing](#20-licensing).

## 19. Contributing

Contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) for build steps, code style and pull-request expectations.

- Bug reports: [.github/ISSUE_TEMPLATE/bug_report.yml](.github/ISSUE_TEMPLATE/bug_report.yml).
- Feature requests: [.github/ISSUE_TEMPLATE/feature_request.yml](.github/ISSUE_TEMPLATE/feature_request.yml).
- Pull requests: follow [.github/pull_request_template.md](.github/pull_request_template.md).

In short: keep changes focused, match the existing style, add tests for fixes and new features, keep `rme_core` independent of Qt and OpenGL, do not commit secrets or build directories, and include a screenshot or short recording for GUI changes. Because no project license has been chosen yet, do not contribute code or assets you cannot license compatibly.

## 20. Licensing

As of this snapshot, no project license has been chosen or added. There is no `LICENSE` file, so the project's source code is not licensed for use, modification or redistribution until a license is added. Choosing and adding a license is a publication blocker that must be resolved before the project is distributed or described as open source.

Third-party components and their licenses are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Those notices apply to the third-party components only and do not grant a license for the project's own code.

Recoil Model Editor is an independent project and is not affiliated with or endorsed by the Recoil Engine developers or the Spring RTS project. Recoil Engine, Spring and related names are trademarks of their respective owners.
