set(third_party_folder "ThirdParty")

# Every third-party dependency is obtained the same way: an (url, sha256)
# archive fetched into ThirdParty/.cache and compiled from there. Build glue
# lives in ThirdParty/cmake so library sources stay byte-identical to upstream.
include("${CMAKE_CURRENT_LIST_DIR}/../Tools/CMake/NullusThirdParty.cmake")

option(NLS_ENABLE_AUTODESK_FBX_SDK
    "Enable Autodesk FBX SDK integration when the bundled SDK is available" OFF)
option(NLS_REQUIRE_BUNDLED_FBX_SDK
    "Require the bundled Autodesk FBX SDK package during configure" OFF)

foreach(_nls_tp_id miniaudio lua luasocket zstd meshoptimizer lmdb nanosvg monocypher json stb vma renderdoc)
    nls_third_party("${_nls_tp_id}")
endforeach()


function(nls_create_fbx_sdk_unavailable_target reason)
    if(TARGET Autodesk::FbxSdk)
        return()
    endif()

    set(_fbx_setup_guidance
        "Run SetupDependencies before configuring to download and prepare ThirdParty/FBX/sdk/<platform>.")

    if(NLS_REQUIRE_BUNDLED_FBX_SDK)
        message(FATAL_ERROR "${reason} ${_fbx_setup_guidance}")
    endif()

    add_library(Autodesk::FbxSdk INTERFACE IMPORTED GLOBAL)
    target_compile_definitions(Autodesk::FbxSdk INTERFACE NLS_HAS_AUTODESK_FBX_SDK=0)

    set(NLS_FBX_SDK_RESOLVED OFF CACHE INTERNAL "Autodesk FBX SDK target resolved" FORCE)
    set(NLS_BUNDLED_FBX_SDK_ROOT "" CACHE PATH "Resolved bundled Autodesk FBX SDK root" FORCE)
    set(NLS_BUNDLED_FBX_SDK_RUNTIME_LIBRARY "" CACHE FILEPATH "Resolved bundled Autodesk FBX SDK runtime library" FORCE)
    set(NLS_BUNDLED_FBX_SDK_DEBUG_RUNTIME_LIBRARY "" CACHE FILEPATH "Resolved bundled Autodesk FBX SDK debug runtime library" FORCE)

    message(WARNING
        "${reason} "
        "Autodesk FBX import will be unavailable in this build. "
        "${_fbx_setup_guidance} "
        "Set NLS_REQUIRE_BUNDLED_FBX_SDK=ON to make this a configure error.")
endfunction()

function(nls_find_fbx_sdk)
    if(TARGET Autodesk::FbxSdk)
        return()
    endif()

    if(NOT NLS_ENABLE_AUTODESK_FBX_SDK)
        nls_create_fbx_sdk_unavailable_target("Autodesk FBX SDK integration is disabled by NLS_ENABLE_AUTODESK_FBX_SDK=OFF.")
        return()
    endif()

    # Paths, link library and runtime library all come from the manifest via
    # ThirdParty/cmake/fbx.cmake. This function only keeps the build-option
    # gate and the version assertion, so there is one description of "where the
    # FBX SDK lives" instead of two.
    nls_third_party("autodesk-fbx-sdk")
    if(NOT NLS_FBX_SDK_RESOLVED)
        # The placeholder target keeps the same name as the real one, so this
        # flag is what distinguishes "SDK present" from "SDK missing".
        return()
    endif()

    set(_fbx_root "${NLS_BUNDLED_FBX_SDK_ROOT}")
    file(TO_CMAKE_PATH "${_fbx_root}" _fbx_root)

    if(NOT EXISTS "${_fbx_root}/include/fbxsdk/fbxsdk_version.h")
        message(FATAL_ERROR
            "FBX SDK root '${_fbx_root}' is missing include/fbxsdk/fbxsdk_version.h")
    endif()

    file(READ "${_fbx_root}/include/fbxsdk/fbxsdk_version.h" _fbx_version_header)
    if(NOT _fbx_version_header MATCHES "FBXSDK_VERSION_MAJOR[ \t]+2020"
        OR NOT _fbx_version_header MATCHES "FBXSDK_VERSION_MINOR[ \t]+3"
        OR NOT _fbx_version_header MATCHES "FBXSDK_VERSION_POINT[ \t]+9")
        message(FATAL_ERROR
            "FBX SDK root '${_fbx_root}' is not Autodesk FBX SDK 2020.3.9.")
    endif()

    set(_fbx_runtime_library "${NLS_BUNDLED_FBX_SDK_RUNTIME_LIBRARY}")
    set(_fbx_debug_runtime_library "${NLS_BUNDLED_FBX_SDK_DEBUG_RUNTIME_LIBRARY}")

    add_custom_target(AutodeskFbxSdkRuntime
        COMMAND ${CMAKE_COMMAND} -E make_directory "${NLS_RUNTIME_OUTPUT_PATH}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<IF:$<AND:$<BOOL:${WIN32}>,$<CONFIG:Debug>>,${_fbx_debug_runtime_library},${_fbx_runtime_library}>"
            "${NLS_RUNTIME_OUTPUT_PATH}/$<IF:$<BOOL:${WIN32}>,libfbxsdk.dll,$<IF:$<BOOL:${APPLE}>,libfbxsdk.dylib,libfbxsdk.so>>"
        COMMENT "Copying Autodesk FBX SDK runtime to ${NLS_RUNTIME_OUTPUT_PATH}"
        VERBATIM)
    set_target_properties(AutodeskFbxSdkRuntime PROPERTIES FOLDER ${third_party_folder}/FBX)
    if(WIN32)
        set(_fbx_runtime_file_name "libfbxsdk.dll")
    elseif(APPLE)
        set(_fbx_runtime_file_name "libfbxsdk.dylib")
    else()
        set(_fbx_runtime_file_name "libfbxsdk.so")
    endif()
    nls_register_external_runtime_file(
        FILE_NAME "${_fbx_runtime_file_name}"
        PRODUCER_TARGET AutodeskFbxSdkRuntime)

    message(STATUS "Autodesk FBX SDK 2020.3.9 root: ${_fbx_root}")
endfunction()

nls_find_fbx_sdk()

if(WIN32 AND NOT TARGET NLS_DbgHelpLock)
    add_library(NLS_DbgHelpLock STATIC "${CMAKE_CURRENT_SOURCE_DIR}/NullusDbgHelpLock.cpp")
    target_compile_options(NLS_DbgHelpLock PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/Z7>)
    set_target_properties(NLS_DbgHelpLock PROPERTIES FOLDER ${third_party_folder})
endif()

nls_third_party("tracy")
# glfw is deliberately absent: every window backend the engine builds (Win32, X11, Cocoa) is native,
# ImGui no longer exists, and the Vulkan WSI is created from the platform's own handle. The dependency
# stays in dependencies.json only because Tests/InputPerformance compiles it from source to verify the
# patched input ABI -- that standalone project adds its own subdirectory and does not need a target here.

if(NLS_BUILD_TRACY_PROFILER)
    include(ExternalProject)

    set(_nls_tracy_profiler_build_dir "${CMAKE_BINARY_DIR}/Tools/TracyProfiler")
    set(_nls_tracy_profiler_output_dir "${NLS_APP_OUTPUT_PATH}/Tools")

    if(CMAKE_CONFIGURATION_TYPES)
        set(_nls_tracy_profiler_binary "${_nls_tracy_profiler_build_dir}/$<CONFIG>/tracy-profiler.exe")
        set(_nls_tracy_profiler_build_config_args --config $<CONFIG>)
    else()
        set(_nls_tracy_profiler_binary "${_nls_tracy_profiler_build_dir}/tracy-profiler.exe")
        set(_nls_tracy_profiler_build_config_args)
    endif()

    nls_third_party_dir("tracy" _nls_tracy_profiler_root)
    set(_nls_tracy_profiler_source "${_nls_tracy_profiler_root}/profiler")

    ExternalProject_Add(TracyProfilerExternal
        SOURCE_DIR "${_nls_tracy_profiler_source}"
        BINARY_DIR "${_nls_tracy_profiler_build_dir}"
        CMAKE_ARGS
            -DCMAKE_INSTALL_PREFIX=${CMAKE_BINARY_DIR}/Tools/TracyProfilerInstall
            -DCMAKE_C_FLAGS=/utf-8
            -DCMAKE_CXX_FLAGS=/utf-8
            -DLEGACY=ON
        BUILD_COMMAND
            ${CMAKE_COMMAND} --build "${_nls_tracy_profiler_build_dir}" ${_nls_tracy_profiler_build_config_args} --target tracy-profiler
        INSTALL_COMMAND ""
        BUILD_BYPRODUCTS "${_nls_tracy_profiler_binary}"
    )
    set_target_properties(TracyProfilerExternal PROPERTIES FOLDER ${third_party_folder}/Tracy)

    add_custom_target(TracyProfiler
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_nls_tracy_profiler_output_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_nls_tracy_profiler_binary}"
            "${_nls_tracy_profiler_output_dir}/tracy-profiler.exe"
        DEPENDS TracyProfilerExternal
        COMMENT "Copying tracy-profiler.exe to ${_nls_tracy_profiler_output_dir}"
    )
    set_target_properties(TracyProfiler PROPERTIES FOLDER ${third_party_folder}/Tracy)
elseif(NLS_BUILD_TRACY_PROFILER)
    message(WARNING "NLS_BUILD_TRACY_PROFILER is ON but ThirdParty/Tracy/profiler is not present.")
endif()

nls_third_party("assimp")

nls_third_party("physx")
nls_third_party("box2d")
nls_third_party("spirv-cross")
nls_third_party("directxtex")

# The Vulkan SDK is optional: glue degrades to the host SDK when the pinned copy
# is absent, so this never blocks a DX12/Metal build.
nls_third_party("vulkan-sdk")

# Yoga backs Runtime/UI's retained layout, so it is a hard third-party
# dependency: Runtime/UI links NLS_Yoga in every configuration.
nls_third_party("yoga")
if(TARGET NLS_Yoga)
    # Runtime consumers use the same bare static library name in every MSVC
    # configuration; keep Yoga's static output consistent with that contract.
    set_target_properties(NLS_Yoga PROPERTIES DEBUG_POSTFIX "")
endif()

