#!/bin/bash
set -e

# Use portable "[ ... ]" tests: "test \( ... \) -a \( ... \)" relies on the
# grouping that bash < 5.3 accepts and newer bash rejects.
if [ "$#" -ne 1 ];
then
    echo "Usage: ./build_macos.sh config"
    echo ""
    echo "config:"
    echo "  debug   -   build with the debug configuration"
    echo "  release -   build with the release configuration"
    echo ""
    exit 1
fi

if [ "${1:-}" = "debug" ]; then
    CONFIG="Debug"
elif [ "${1:-}" = "release" ]; then
    CONFIG="Release"
else
    echo "The config \"${1:-}\" is not supported!"
    echo ""
    echo "Configs:"
    echo "  debug   -   build with the debug configuration"
    echo "  release -   build with the release configuration"
    echo ""
    exit 1
fi

MY_DIR="$(cd "$(dirname "$0")" 1>/dev/null 2>/dev/null && pwd)"
BUILD_DIR="${NLS_BUILD_DIR:-${MY_DIR}/build/macos}"
cd "${MY_DIR}"

if ! command -v cmake >/dev/null 2>&1 && [ -x /Applications/CMake.app/Contents/bin/cmake ]; then
    export PATH="/Applications/CMake.app/Contents/bin:$PATH"
fi
if [ -z "${DEVELOPER_DIR:-}" ] && [ "$(xcode-select -p)" = /Library/Developer/CommandLineTools ] && [ -d /Applications/Xcode.app/Contents/Developer ]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi

if command -v ninja >/dev/null 2>&1; then
    BUILD_GENERATOR="Ninja Multi-Config"
else
    BUILD_GENERATOR="Xcode"
fi

CMAKE_CACHE="${BUILD_DIR}/CMakeCache.txt"
NLS_CMAKE_OPTIONS_STAMP="${BUILD_DIR}/.nls-cmake-options"
NEED_CMAKE_CONFIGURE=0
if [ ! -f "${CMAKE_CACHE}" ]; then
    NEED_CMAKE_CONFIGURE=1
elif ! grep -Fqx -- "CMAKE_GENERATOR:INTERNAL=${BUILD_GENERATOR}" "${CMAKE_CACHE}"; then
    echo "The existing ${BUILD_DIR} cache uses another generator. Set NLS_BUILD_DIR to a separate directory." >&2
    exit 1
elif [ ! -f "${NLS_CMAKE_OPTIONS_STAMP}" ] || ! cmp -s "${NLS_CMAKE_OPTIONS_STAMP}" <(printf '%s' "${NLS_CMAKE_OPTIONS:-}"); then
    NEED_CMAKE_CONFIGURE=1
fi
if [ "${NLS_FORCE_CMAKE_CONFIGURE:-}" = "1" ]; then
    NEED_CMAKE_CONFIGURE=1
fi

if [ "${NEED_CMAKE_CONFIGURE}" = "1" ]; then
    echo "[Build] Configuring CMake in ${BUILD_DIR}."
    cmake -S . -B "${BUILD_DIR}" -G "${BUILD_GENERATOR}" ${NLS_CMAKE_OPTIONS:-}
    printf '%s' "${NLS_CMAKE_OPTIONS:-}" > "${NLS_CMAKE_OPTIONS_STAMP}"
else
    echo "[Build] Reusing CMake cache in ${BUILD_DIR}."
fi
BUILD_JOBS="${NLS_BUILD_JOBS:-1}"
read -r -a BUILD_TARGETS <<< "${NLS_BUILD_TARGETS:-Editor Launcher Game}"
cmake --build "${BUILD_DIR}" --config "${CONFIG}" --target "${BUILD_TARGETS[@]}" --parallel "${BUILD_JOBS}" --verbose
