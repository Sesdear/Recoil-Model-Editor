#!/usr/bin/env bash
# Build, test (optional) and stage a portable Linux tar.gz of Recoil Model Editor.
# Uses only CMake targets from CMakeLists.txt (no CMakeLists modifications, no CPack).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

usage() {
    cat <<'EOF'
Usage: scripts/package-linux.sh [options] [-- <extra cmake configure args>]

Builds Recoil Model Editor (GUI + CLI) in Release mode (unless --build-type is
given), optionally runs ctest, stages the install tree with desktop entry, icon
and AppStream metainfo, and creates
RecoilModelEditor-v<version>-linux-<arch>.tar.gz in the dist directory.

Options:
  --build-dir DIR     Build directory (default: <repo>/build-release)
  --dist-dir DIR      Output directory for the staged package and tar.gz
                      (default: <repo>/dist)
  --version VER       Package version (default: VERSION from CMakeLists.txt)
  --build-type TYPE   CMake build type (default: Release)
  --jobs N            Parallel build jobs (default: nproc)
  --skip-tests        Do not run ctest before packaging
  --keep-stage        Keep an existing staged package directory instead of
                      recreating it (default: recreated from scratch)
  -h, --help          Show this help

Environment:
  CMAKE_ARGS          Extra arguments appended to cmake configure
  CTEST_ARGS          Extra arguments appended to ctest
  CC / CXX            Optional compiler overrides

Notes:
  - The script calls `cmake --install <build-dir> --prefix <stage>/usr`; the
    staged tree contains QUICKSTART.md and THIRD_PARTY_NOTICES.md at the archive
    root, usr/bin/{recoil-model-editor,rmodel},
    usr/share/applications/recoil-model-editor.desktop,
    usr/share/icons/hicolor/scalable/apps/recoil-model-editor.svg,
    usr/share/metainfo/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml
    and usr/share/doc/RecoilModelEditor/ (README.md, README.ru.md and
    THIRD_PARTY_NOTICES.md when present in the repo, QUICKSTART.md, PACKAGING.md,
    BUILD_INFO.txt and docs/*.md).
  - --version accepts either 1.2.3 or v1.2.3; archive names always use vX.Y.Z.
  - Qt 6, Assimp, GLM, nlohmann-json, zlib and GTest must be discoverable by
    CMake (system packages or -DCMAKE_PREFIX_PATH via `-- <args>`).
  - Qt and other shared-library runtime dependencies are NOT bundled by this
    script. Native packages and AppImage are built by the Release workflow.
EOF
}

die() {
    echo "error: $*" >&2
    exit 1
}

log() {
    echo "==> $*"
}

# Copy a documentation file when it exists in the source tree.
copy_doc_if_exists() {
    local src="$1" dest_dir="$2"
    if [ -f "$src" ]; then
        install -Dm644 "$src" "${dest_dir}/$(basename -- "$src")"
    fi
}

BUILD_DIR="${ROOT_DIR}/build-release"
DIST_DIR="${ROOT_DIR}/dist"
BUILD_TYPE="Release"
VERSION=""
JOBS="$( (command -v nproc >/dev/null 2>&1 && nproc) || echo 4 )"
RUN_TESTS=1
RECREATE_STAGE=1
EXTRA_CMAKE_ARGS=()

while [ "$#" -gt 0 ]; do
    case "$1" in
        --build-dir)
            [ "$#" -ge 2 ] || die "--build-dir requires a value"
            BUILD_DIR="$2"
            shift 2
            ;;
        --dist-dir)
            [ "$#" -ge 2 ] || die "--dist-dir requires a value"
            DIST_DIR="$2"
            shift 2
            ;;
        --version)
            [ "$#" -ge 2 ] || die "--version requires a value"
            VERSION="$2"
            shift 2
            ;;
        --build-type)
            [ "$#" -ge 2 ] || die "--build-type requires a value"
            BUILD_TYPE="$2"
            shift 2
            ;;
        --jobs)
            [ "$#" -ge 2 ] || die "--jobs requires a value"
            JOBS="$2"
            shift 2
            ;;
        --skip-tests)
            RUN_TESTS=0
            shift
            ;;
        --keep-stage)
            RECREATE_STAGE=0
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            EXTRA_CMAKE_ARGS+=("$@")
            break
            ;;
        *)
            die "unknown option '$1' (use --help)"
            ;;
    esac
done

case "$JOBS" in
    ''|*[!0-9]*) die "--jobs must be a positive integer" ;;
esac
[ "$JOBS" -ge 1 ] || die "--jobs must be a positive integer"

if [ -z "$VERSION" ]; then
    VERSION="$(sed -n 's/^[[:space:]]*project([^)]*VERSION[[:space:]]\+\([0-9][0-9A-Za-z._-]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"
    [ -n "$VERSION" ] || die "could not parse project VERSION from CMakeLists.txt; pass --version"
fi
VERSION_TAG="v${VERSION#v}"

command -v cmake >/dev/null 2>&1 || die "cmake not found in PATH"
[ -f "${ROOT_DIR}/CMakeLists.txt" ] || die "CMakeLists.txt not found in ${ROOT_DIR}"
for required in \
    "${ROOT_DIR}/packaging/recoil-model-editor.desktop" \
    "${ROOT_DIR}/packaging/icons/recoil-model-editor.svg" \
    "${ROOT_DIR}/packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml" \
    "${ROOT_DIR}/packaging/QUICKSTART.md" \
    "${ROOT_DIR}/THIRD_PARTY_NOTICES.md"; do
    [ -f "$required" ] || die "missing packaging file: $required"
done

mkdir -p -- "$BUILD_DIR" "$DIST_DIR"
BUILD_DIR="$(cd -- "$BUILD_DIR" && pwd)"
DIST_DIR="$(cd -- "$DIST_DIR" && pwd)"
ROOT_DIR="$(cd -- "$ROOT_DIR" && pwd)"

log "Configuring ${ROOT_DIR} -> ${BUILD_DIR} (${BUILD_TYPE})"
CONFIGURE_ARGS=(
    -S "$ROOT_DIR"
    -B "$BUILD_DIR"
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    -DRME_BUILD_GUI=ON
    -DRME_BUILD_CLI=ON
    -DRME_BUILD_TESTS=ON
)
if command -v ninja >/dev/null 2>&1; then
    case " ${EXTRA_CMAKE_ARGS[*]-} ${CMAKE_ARGS-} " in
        *" -G "*|*" -G"*) ;;
        *) CONFIGURE_ARGS+=(-G Ninja) ;;
    esac
fi

# Intentional word splitting for user-provided CMake argument strings.
if [ -n "${CMAKE_ARGS:-}" ]; then
    # shellcheck disable=SC2206
    CONFIGURE_ARGS+=(${CMAKE_ARGS})
fi
if [ "${#EXTRA_CMAKE_ARGS[@]}" -gt 0 ]; then
    CONFIGURE_ARGS+=("${EXTRA_CMAKE_ARGS[@]}")
fi

cmake "${CONFIGURE_ARGS[@]}"

log "Building with ${JOBS} job(s)"
cmake --build "$BUILD_DIR" --parallel "$JOBS"

if [ "$RUN_TESTS" -eq 1 ]; then
    log "Running ctest"
    CTEST_CMD=(ctest --test-dir "$BUILD_DIR" --output-on-failure)
    if [ -n "${CTEST_ARGS:-}" ]; then
        # shellcheck disable=SC2206
        CTEST_CMD+=(${CTEST_ARGS})
    fi
    "${CTEST_CMD[@]}"
else
    log "Skipping tests (--skip-tests)"
fi

ARCH="$(uname -m)"
PKG_NAME="RecoilModelEditor-${VERSION_TAG}-linux-${ARCH}"
PKG_DIR="${DIST_DIR}/${PKG_NAME}"
ARCHIVE_PATH="${DIST_DIR}/${PKG_NAME}.tar.gz"

if [ -e "$PKG_DIR" ]; then
    if [ "$RECREATE_STAGE" -eq 1 ]; then
        log "Removing previous stage ${PKG_DIR}"
        rm -rf -- "$PKG_DIR"
    fi
fi
mkdir -p -- "$PKG_DIR"

log "Installing staged files into ${PKG_DIR}/usr"
cmake --install "$BUILD_DIR" --prefix "${PKG_DIR}/usr"

[ -x "${PKG_DIR}/usr/bin/recoil-model-editor" ] || [ -f "${PKG_DIR}/usr/bin/recoil-model-editor" ] \
    || die "GUI binary was not installed (was RME_BUILD_GUI disabled in cache?)"
[ -x "${PKG_DIR}/usr/bin/rmodel" ] || [ -f "${PKG_DIR}/usr/bin/rmodel" ] \
    || die "CLI binary was not installed (was RME_BUILD_CLI disabled in cache?)"

install -Dm644 "${ROOT_DIR}/packaging/recoil-model-editor.desktop" \
    "${PKG_DIR}/usr/share/applications/recoil-model-editor.desktop"
install -Dm644 "${ROOT_DIR}/packaging/icons/recoil-model-editor.svg" \
    "${PKG_DIR}/usr/share/icons/hicolor/scalable/apps/recoil-model-editor.svg"
install -Dm644 "${ROOT_DIR}/packaging/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml" \
    "${PKG_DIR}/usr/share/metainfo/io.github.recoil_model_editor.RecoilModelEditor.metainfo.xml"

DOC_DIR="${PKG_DIR}/usr/share/doc/RecoilModelEditor"
mkdir -p -- "${DOC_DIR}/docs"
if [ -d "${ROOT_DIR}/docs" ]; then
    find "${ROOT_DIR}/docs" -maxdepth 1 -type f -name '*.md' -exec install -m644 {} \
        "${DOC_DIR}/docs/" \;
fi
for doc in README.md README.ru.md; do
    copy_doc_if_exists "${ROOT_DIR}/${doc}" "$DOC_DIR"
done
install -m644 "${ROOT_DIR}/THIRD_PARTY_NOTICES.md" "${DOC_DIR}/THIRD_PARTY_NOTICES.md"
install -m644 "${ROOT_DIR}/packaging/QUICKSTART.md" "${DOC_DIR}/QUICKSTART.md"
install -m644 "${ROOT_DIR}/packaging/README.md" "${DOC_DIR}/PACKAGING.md"
install -m644 "${ROOT_DIR}/packaging/QUICKSTART.md" "${PKG_DIR}/QUICKSTART.md"
install -m644 "${ROOT_DIR}/THIRD_PARTY_NOTICES.md" "${PKG_DIR}/THIRD_PARTY_NOTICES.md"

{
    echo "Recoil Model Editor ${VERSION_TAG}"
    echo "Build type: ${BUILD_TYPE}"
    echo "Built: $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    echo "Host: $(uname -srm)"
    if command -v "${CXX:-c++}" >/dev/null 2>&1; then
        echo "Compiler: $("${CXX:-c++}" --version | head -n 1)"
    fi
} > "${DOC_DIR}/BUILD_INFO.txt"

if find "$PKG_DIR" \( -name 'CMakeCache.txt' -o -name '*.log' -o -name '*.tmp' \
        -o -name '*.dmp' -o -name '*.bak' -o -name '*.swp' \) -print -quit | grep -q .; then
    die "staging directory contains build or local files"
fi

log "Creating archive ${ARCHIVE_PATH}"
rm -f -- "$ARCHIVE_PATH"
tar -C "$DIST_DIR" -czf "$ARCHIVE_PATH" "$PKG_NAME"

log "Done"
echo "Staged directory: ${PKG_DIR}"
echo "Archive:          ${ARCHIVE_PATH}"
echo "Runtime note: Qt 6 and Assimp runtime libraries are expected from the system (not bundled)."
