# Build glue for the Vulkan SDK.
#
# The SDK is a toolchain installed by SetupDependencies, not a library to
# compile. This script publishes Vulkan::Vulkan as an imported target whose
# include directory, loader library, runtime DLL and shader tools all come from
# the manifest's validation block. When the SDK is absent, find_package(Vulkan)
# remains the fallback so a host-installed SDK still works.
get_property(_nls_vk_entry GLOBAL PROPERTY NLS_TP_CURRENT_ENTRY)

set(_nls_vk_platform "windows")
if(APPLE)
    set(_nls_vk_platform "macos")
elseif(UNIX)
    set(_nls_vk_platform "linux")
endif()

# sdkRoot is declared per platform; never rebuild the path by hand here.
string(JSON _nls_vk_sdk_root ERROR_VARIABLE _sre
    GET "${_nls_vk_entry}" platforms "${_nls_vk_platform}" sdkRoot)
if(_sre MATCHES "not found")
    message(FATAL_ERROR "Vulkan SDK entry declares no sdkRoot for '${_nls_vk_platform}'.")
endif()
set(NLS_VULKAN_SDK_ROOT "${CMAKE_SOURCE_DIR}/${_nls_vk_sdk_root}")

# The Windows installer always places the loader in System32, so a pinned copy
# can only ever hold headers, import library and tools. Discovery therefore
# falls back to a host install: the pinned version first, then the usual hints.
string(JSON _nls_vk_version ERROR_VARIABLE _vre GET "${_nls_vk_entry}" version)
if(NOT _vre MATCHES "not found")
    set(_nls_vk_host_candidates "")
    if(DEFINED ENV{VULKAN_SDK} AND NOT "$ENV{VULKAN_SDK}" STREQUAL "")
        list(APPEND _nls_vk_host_candidates "$ENV{VULKAN_SDK}")
    endif()
    if(DEFINED ENV{VK_SDK_PATH} AND NOT "$ENV{VK_SDK_PATH}" STREQUAL "")
        list(APPEND _nls_vk_host_candidates "$ENV{VK_SDK_PATH}")
    endif()
    if(WIN32)
        # LunarG installs into C:/VulkanSDK/<version>; accept the pinned one and
        # the "latest" alias it maintains.
        file(TO_CMAKE_PATH "C:/VulkanSDK/${_nls_vk_version}" _nls_vk_win_root)
        list(APPEND _nls_vk_host_candidates "${_nls_vk_win_root}")
        list(APPEND _nls_vk_host_candidates "C:/VulkanSDK/latest")
    endif()
    foreach(_host_root IN LISTS _nls_vk_host_candidates)
        if(NOT EXISTS "${NLS_VULKAN_SDK_ROOT}"
           AND EXISTS "${_host_root}/Include/vulkan/vulkan.h")
            set(NLS_VULKAN_SDK_ROOT "${_host_root}")
            message(STATUS
                "Vulkan SDK: using the host install at ${_host_root} (pinned "
                "version ${_nls_vk_version}); SetupDependencies would place a "
                "repo-local copy for a hermetic build.")
            break()
        endif()
    endforeach()
endif()

if(NOT EXISTS "${NLS_VULKAN_SDK_ROOT}")
    # Not installed: leave discovery to the host SDK path set up in the root
    # project, and say so once.
    message(STATUS
        "Vulkan SDK not installed at ${NLS_VULKAN_SDK_ROOT}; using the host "
        "find_package(Vulkan) result if any. Run SetupDependencies "
        "--dependency vulkan-sdk to provision the pinned version.")
    return()
endif()

# Candidate lists come from the manifest in priority order, because each
# platform lays the payload out differently.
function(_nls_vk_collect out_var field)
    string(JSON _count ERROR_VARIABLE _ce LENGTH
        "${_nls_vk_entry}" platforms "${_nls_vk_platform}" validation "${field}")
    if(_count MATCHES "not found" OR _count EQUAL 0)
        # An empty list is legitimate: the Windows loader lives in System32, so
        # the manifest declares no runtime library there. Guarding on count 0
        # avoids a RANGE 0 -1 walk that reads past the array.
        set(${out_var} "" PARENT_SCOPE)
        return()
    endif()
    set(_paths "")
    math(EXPR _last "${_count} - 1")
    foreach(_index RANGE 0 ${_last})
        string(JSON _item GET "${_nls_vk_entry}" platforms "${_nls_vk_platform}" validation "${field}" ${_index})
        list(APPEND _paths "${NLS_VULKAN_SDK_ROOT}/${_item}")
    endforeach()
    set(${out_var} "${_paths}" PARENT_SCOPE)
endfunction()

function(_nls_vk_first_existing out_var)
    set(${out_var} "" PARENT_SCOPE)
    foreach(_path IN LISTS ARGN)
        if(EXISTS "${_path}")
            set(${out_var} "${_path}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
endfunction()

_nls_vk_collect(_nls_vk_headers headers)
_nls_vk_collect(_nls_vk_links linkLibraries)
_nls_vk_collect(_nls_vk_runtimes runtimeLibraries)
_nls_vk_collect(_nls_vk_tools executables)

_nls_vk_first_existing(_nls_vk_header ${_nls_vk_headers})
_nls_vk_first_existing(_nls_vk_link ${_nls_vk_links})
_nls_vk_first_existing(_nls_vk_runtime ${_nls_vk_runtimes})

if(NOT _nls_vk_header OR NOT _nls_vk_link)
    message(FATAL_ERROR
        "Vulkan SDK at ${NLS_VULKAN_SDK_ROOT} is incomplete: expected the manifest's "
        "headers and linkLibraries to exist. Re-run SetupDependencies "
        "--dependency vulkan-sdk --force.")
endif()

get_filename_component(_nls_vk_include_dir "${_nls_vk_header}" DIRECTORY)
get_filename_component(_nls_vk_include_dir "${_nls_vk_include_dir}" DIRECTORY)

if(NOT TARGET Vulkan::Vulkan)
    add_library(Vulkan::Vulkan UNKNOWN IMPORTED GLOBAL)
    set_target_properties(Vulkan::Vulkan PROPERTIES
        IMPORTED_LOCATION "${_nls_vk_link}"
        INTERFACE_INCLUDE_DIRECTORIES "${_nls_vk_include_dir}")
endif()

# Shader tools are consumed as executables, not linked.
_nls_vk_first_existing(_nls_vk_glslc ${_nls_vk_tools})
foreach(_tool IN LISTS _nls_vk_tools)
    if(_tool MATCHES "glslangValidator")
        if(EXISTS "${_tool}")
            set(NLS_VULKAN_GLSLANG_VALIDATOR "${_tool}" CACHE FILEPATH
                "Vulkan glslang validator from the pinned SDK" FORCE)
        endif()
    elseif(_tool MATCHES "glslc")
        if(EXISTS "${_tool}")
            set(NLS_VULKAN_GLSLC "${_tool}" CACHE FILEPATH
                "Vulkan glslc from the pinned SDK" FORCE)
        endif()
    endif()
endforeach()

set(Vulkan_FOUND TRUE)
set(Vulkan_INCLUDE_DIR "${_nls_vk_include_dir}" CACHE PATH
    "Vulkan include directory from the pinned SDK" FORCE)
set(Vulkan_LIBRARY "${_nls_vk_link}" CACHE FILEPATH
    "Vulkan loader library from the pinned SDK" FORCE)
set(Vulkan_GLSLC_EXECUTABLE "${NLS_VULKAN_GLSLC}" CACHE FILEPATH
    "Vulkan glslc executable" FORCE)
set(Vulkan_GLSLANG_VALIDATOR_EXECUTABLE "${NLS_VULKAN_GLSLANG_VALIDATOR}" CACHE FILEPATH
    "Vulkan glslang validator executable" FORCE)

# The runtime DLL travels with the executable like any other SDK payload.
if(_nls_vk_runtime AND WIN32)
    get_filename_component(_nls_vk_runtime_name "${_nls_vk_runtime}" NAME)
    add_custom_target(NLSVulkanSdkRuntime
        COMMAND ${CMAKE_COMMAND} -E make_directory "${NLS_RUNTIME_OUTPUT_PATH}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_nls_vk_runtime}" "${NLS_RUNTIME_OUTPUT_PATH}/${_nls_vk_runtime_name}"
        COMMENT "Copying Vulkan loader to ${NLS_RUNTIME_OUTPUT_PATH}"
        VERBATIM)
    set_target_properties(NLSVulkanSdkRuntime PROPERTIES FOLDER ThirdParty/vulkan-sdk)
    nls_register_external_runtime_file(
        FILE_NAME "${_nls_vk_runtime_name}"
        PRODUCER_TARGET NLSVulkanSdkRuntime)
endif()

message(STATUS "Vulkan SDK ${_nls_vk_platform} root: ${NLS_VULKAN_SDK_ROOT}")
