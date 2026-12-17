# Build glue for the Autodesk FBX SDK.
#
# The SDK is a prebuilt binary drop installed by SetupDependencies; there is no
# source to compile. This script therefore publishes an INTERFACE target whose
# include directory, link library and runtime library all come from the
# manifest's validation block, so the paths are declared once in
# ThirdParty/dependencies.json instead of being repeated as a hand-written
# foreach here.
get_property(_nls_fbx_entry GLOBAL PROPERTY NLS_TP_CURRENT_ENTRY)

# The unified entry hands back installRoot, which is the directory the vendor
# installer writes into; the target must point at the per-platform sdkRoot
# inside it. Both are declared in the manifest, so neither is rebuilt by hand.
set(_nls_fbx_platform "windows")
if(APPLE)
    set(_nls_fbx_platform "macos")
elseif(UNIX)
    set(_nls_fbx_platform "linux")
endif()

string(JSON _sdk_root ERROR_VARIABLE _sre GET "${_nls_fbx_entry}" platforms "${_nls_fbx_platform}" sdkRoot)
if(_sdk_root MATCHES "-NOTFOUND$" OR _sdk_root STREQUAL "")
    message(FATAL_ERROR
        "FBX SDK entry declares no sdkRoot for platform '${_nls_fbx_platform}'.")
endif()
set(NLS_FBX_ROOT "${CMAKE_SOURCE_DIR}/${_sdk_root}")

# The installed payload is what the target points at.
if(NOT EXISTS "${NLS_FBX_ROOT}/include/fbxsdk.h")
    nls_create_fbx_sdk_unavailable_target(
        "FBX SDK root '${NLS_FBX_ROOT}' is incomplete; run SetupDependencies --dependency autodesk-fbx-sdk.")
    return()
endif()

set(_nls_fbx_platform "windows")
if(APPLE)
    set(_nls_fbx_platform "macos")
elseif(UNIX)
    set(_nls_fbx_platform "linux")
endif()

# Link and runtime libraries are candidates, in priority order, because the
# Windows and Linux drops place the shared library in different subdirectories.
# The validation block sits under platforms.<host>, not at the entry top level.
set(_nls_fbx_link_candidates "")
set(_nls_fbx_runtime_candidates "")
string(JSON _nls_fbx_count ERROR_VARIABLE _ce LENGTH
    "${_nls_fbx_entry}" platforms "${_nls_fbx_platform}" validation linkLibraries)
if(NOT _ce MATCHES "not found")
    math(EXPR _nls_fbx_last "${_nls_fbx_count} - 1")
    foreach(_index RANGE 0 ${_nls_fbx_last})
        string(JSON _item GET "${_nls_fbx_entry}" platforms "${_nls_fbx_platform}" validation linkLibraries ${_index})
        list(APPEND _nls_fbx_link_candidates "${NLS_FBX_ROOT}/${_item}")
    endforeach()
endif()
string(JSON _nls_fbx_rcount ERROR_VARIABLE _re LENGTH
    "${_nls_fbx_entry}" platforms "${_nls_fbx_platform}" validation runtimeLibraries)
if(NOT _re MATCHES "not found")
    math(EXPR _nls_fbx_rlast "${_nls_fbx_rcount} - 1")
    foreach(_index RANGE 0 ${_nls_fbx_rlast})
        string(JSON _item GET "${_nls_fbx_entry}" platforms "${_nls_fbx_platform}" validation runtimeLibraries ${_index})
        list(APPEND _nls_fbx_runtime_candidates "${NLS_FBX_ROOT}/${_item}")
    endforeach()
endif()

set(_nls_fbx_link_library "")
foreach(_candidate IN LISTS _nls_fbx_link_candidates)
    if(EXISTS "${_candidate}")
        set(_nls_fbx_link_library "${_candidate}")
        break()
    endif()
endforeach()

set(_nls_fbx_runtime_library "")
foreach(_candidate IN LISTS _nls_fbx_runtime_candidates)
    if(EXISTS "${_candidate}")
        set(_nls_fbx_runtime_library "${_candidate}")
        break()
    endif()
endforeach()

# A debug runtime is optional: the release payload must still work when the
# vendor drop ships only one configuration.
set(_nls_fbx_debug_runtime_library "${_nls_fbx_runtime_library}")
if(WIN32 AND _nls_fbx_runtime_library)
    get_filename_component(_runtime_dir "${_nls_fbx_runtime_library}" DIRECTORY)
    string(REPLACE "/release/" "/debug/" _debug_candidate "${_nls_fbx_runtime_library}")
    if(NOT _debug_candidate STREQUAL _nls_fbx_runtime_library AND EXISTS "${_debug_candidate}")
        set(_nls_fbx_debug_runtime_library "${_debug_candidate}")
    endif()
endif()
if(NOT EXISTS "${_nls_fbx_debug_runtime_library}")
    set(_nls_fbx_debug_runtime_library "${_nls_fbx_runtime_library}")
endif()

if(NOT _nls_fbx_link_library)
    nls_create_fbx_sdk_unavailable_target(
        "FBX SDK root '${NLS_FBX_ROOT}' has no library listed in the manifest validation block.")
    return()
endif()

add_library(Autodesk::FbxSdk INTERFACE IMPORTED GLOBAL)
target_include_directories(Autodesk::FbxSdk INTERFACE "${NLS_FBX_ROOT}/include")
# FBXSDK_SHARED is required: the SDK headers use it to declare class members
# (FbxClassId and friends) as dllimport. Without it they resolve as definitions
# that only the SDK's own DLL provides, so every consumer fails to link.
target_compile_definitions(Autodesk::FbxSdk INTERFACE
    FBXSDK_SHARED
    NLS_HAS_AUTODESK_FBX_SDK=1)
target_link_libraries(Autodesk::FbxSdk INTERFACE "${_nls_fbx_link_library}")
if(UNIX AND NOT APPLE)
    target_link_libraries(Autodesk::FbxSdk INTERFACE stdc++)
endif()

# An explicit success marker: the placeholder target created when the SDK is
# absent reuses the same name, so "TARGET exists" cannot tell the two apart.
set(NLS_FBX_SDK_RESOLVED ON CACHE INTERNAL "Autodesk FBX SDK target resolved" FORCE)

set(NLS_BUNDLED_FBX_SDK_ROOT "${NLS_FBX_ROOT}" CACHE PATH
    "Resolved Autodesk FBX SDK root" FORCE)
set(NLS_BUNDLED_FBX_SDK_RUNTIME_LIBRARY "${_nls_fbx_runtime_library}" CACHE FILEPATH
    "Resolved Autodesk FBX SDK runtime library" FORCE)
set(NLS_BUNDLED_FBX_SDK_DEBUG_RUNTIME_LIBRARY "${_nls_fbx_debug_runtime_library}" CACHE FILEPATH
    "Resolved Autodesk FBX SDK debug runtime library" FORCE)
set(_nls_fbx_platform "${_nls_fbx_platform}")
