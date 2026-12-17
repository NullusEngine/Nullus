# DirectXTex: optional Windows-only BC encoder built from upstream sources.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../DirectXTex")
endif()

set(NLS_DIRECTXTEX_VERSION "jul2025" CACHE STRING "Pinned DirectXTex source drop.")
set(NLS_DIRECTXTEX_COMMIT "32b2a8e" CACHE STRING "Pinned DirectXTex commit prefix.")
option(NLS_ENABLE_DIRECTXTEX "Build the vendored DirectXTex encoder when available." ON)

if(NLS_ENABLE_DIRECTXTEX AND WIN32 AND EXISTS "${NLS_TP_LIB_DIR}/DirectXTex/DirectXTex.h")
    set(BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
    set(BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(BUILD_DX11 OFF CACHE BOOL "" FORCE)
    set(BUILD_DX12 OFF CACHE BOOL "" FORCE)
    set(BUILD_BC7ENC OFF CACHE BOOL "" FORCE)
    set(ENABLE_OPENEXR_SUPPORT OFF CACHE BOOL "" FORCE)
    set(ENABLE_LIBJPEG_SUPPORT OFF CACHE BOOL "" FORCE)
    set(ENABLE_LIBPNG_SUPPORT OFF CACHE BOOL "" FORCE)
    if(MSVC)
        # nls_third_party() includes this file inside a function, so this Debug
        # flag override is inherited by DirectXTex's subdirectory only. Keep its
        # PDBs while avoiding /Od and /RTC1 for CPU-bound texture compression.
        string(REPLACE "/RTC1" "" _nls_directxtex_debug_flags "${CMAKE_CXX_FLAGS_DEBUG}")
        string(REPLACE "/Od" "/O2" _nls_directxtex_debug_flags "${_nls_directxtex_debug_flags}")
        string(REPLACE "/Ob0" "/Ob2" _nls_directxtex_debug_flags "${_nls_directxtex_debug_flags}")
        set(CMAKE_CXX_FLAGS_DEBUG "${_nls_directxtex_debug_flags}")
    endif()
    add_subdirectory("${NLS_TP_LIB_DIR}" "${CMAKE_BINARY_DIR}/third-party/directxtex" EXCLUDE_FROM_ALL)
    set_target_properties(DirectXTex PROPERTIES FOLDER ThirdParty/DirectXTex)
    if(NOT TARGET DirectXTex::DirectXTex)
        add_library(DirectXTex::DirectXTex ALIAS DirectXTex)
    endif()
    target_compile_definitions(DirectXTex INTERFACE
        NLS_HAS_DIRECTXTEX=1
        NLS_DIRECTXTEX_VERSION="${NLS_DIRECTXTEX_VERSION}")
else()
    add_library(DirectXTex::DirectXTex INTERFACE IMPORTED GLOBAL)
    target_compile_definitions(DirectXTex::DirectXTex INTERFACE
        NLS_HAS_DIRECTXTEX=0
        NLS_DIRECTXTEX_VERSION="${NLS_DIRECTXTEX_VERSION}")
endif()
