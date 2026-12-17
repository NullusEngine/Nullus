#!/bin/bash

# Use portable "[ ... ]" tests: "test \( ... \) -a \( ... \)" relies on the
# grouping that bash < 5.3 accepts and newer bash rejects.
if [ "$#" -gt 2 ];
then
    echo "Usage: ./build_linux.sh config [build-tool]"
    echo ""
    echo "config:"
    echo "  debug   -   build with the debug configuration"
    echo "  release -   build with the release configuration"
    echo ""
    echo "build-tool:"
    echo "  make    -   build with Unix Make"
    echo "  ninja   -   build with Ninja"
    echo ""
    exit 1
fi

if [ "$#" -eq 1 ] ;then
    if command -v ninja &> /dev/null; then
        BUILD_GENERATOR="Ninja"
    else
        BUILD_GENERATOR="Unix Makefiles"
    fi
elif [ "${2:-}" = "make" ];then
    BUILD_GENERATOR="Unix Makefiles"
elif [ "${2:-}" = "ninja" ];then
    BUILD_GENERATOR="Ninja"
else
    echo "The build-tool \"${2:-}\" is not supported!"
    exit 1
fi

if [ "${1:-}" = "debug" ];then
    BUILD_CONFIG="Debug"
elif [ "${1:-}" = "release" ];then
    BUILD_CONFIG="Release"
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
BUILD_DIR="${MY_DIR}/build/linux"
cd "${MY_DIR}"

if [ -z "${CC}" ] && command -v gcc >/dev/null 2>&1; then
    export CC=gcc
fi
if [ -z "${CXX}" ] && command -v g++ >/dev/null 2>&1; then
    export CXX=g++
fi

CMAKE_CACHE="${BUILD_DIR}/CMakeCache.txt"
NLS_CMAKE_OPTIONS_STAMP="${BUILD_DIR}/.nls-cmake-options"
NEED_CMAKE_CONFIGURE=0
if [ ! -f "${CMAKE_CACHE}" ]; then
    NEED_CMAKE_CONFIGURE=1
elif ! grep -Fqx -- "CMAKE_GENERATOR:INTERNAL=${BUILD_GENERATOR}" "${CMAKE_CACHE}"; then
    echo "The existing ${BUILD_DIR} cache uses another generator. Choose a separate build directory to switch generators." >&2
    exit 1
elif ! grep -Fqx -- "CMAKE_BUILD_TYPE:STRING=${BUILD_CONFIG}" "${CMAKE_CACHE}"; then
    NEED_CMAKE_CONFIGURE=1
elif ! grep -Fqx -- "CMAKE_EXPORT_COMPILE_COMMANDS:BOOL=ON" "${CMAKE_CACHE}"; then
    NEED_CMAKE_CONFIGURE=1
elif [ ! -f "${NLS_CMAKE_OPTIONS_STAMP}" ] || ! cmp -s "${NLS_CMAKE_OPTIONS_STAMP}" <(printf '%s' "${NLS_CMAKE_OPTIONS:-}"); then
    NEED_CMAKE_CONFIGURE=1
fi
if [ "${NLS_FORCE_CMAKE_CONFIGURE:-}" = "1" ]; then
    NEED_CMAKE_CONFIGURE=1
fi

if [ "${NEED_CMAKE_CONFIGURE}" = "1" ]; then
    echo "[Build] Configuring CMake in ${BUILD_DIR}."
    cmake -S . -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE="${BUILD_CONFIG}" -G "${BUILD_GENERATOR}" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ${NLS_CMAKE_OPTIONS:-}
    CMAKE_RESULT=$?
    if [ "${CMAKE_RESULT}" -ne 0 ]; then
        exit "${CMAKE_RESULT}"
    fi
    printf '%s' "${NLS_CMAKE_OPTIONS:-}" > "${NLS_CMAKE_OPTIONS_STAMP}"
else
    echo "[Build] Reusing CMake cache in ${BUILD_DIR}."
fi
BUILD_JOBS="${NLS_BUILD_JOBS:-$(nproc)}"
if [ -n "${NLS_BUILD_TARGETS}" ]; then
    cmake --build "${BUILD_DIR}" --target ${NLS_BUILD_TARGETS} -j"${BUILD_JOBS}"
else
    cmake --build "${BUILD_DIR}" -- all -j"${BUILD_JOBS}"
fi
