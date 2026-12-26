# CMake 最低版本号要求
# ##############################################################################
cmake_minimum_required(VERSION 3.22)

# CMake must see this policy before project() to configure MSVC debug formats.
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

# 兼容第三方库
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# 设置CMake安装目录
# ##############################################################################
set(CMAKE_INSTALL_PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/Install CACHE PATH "set install path!" FORCE)

# 在生成的项目文件中使用文件夹。开启文件夹组织项
# ##############################################################################
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set(CMAKE_SUPPRESS_REGENERATION OFF)

# 设置项目名称
# ##############################################################################
project(Nullus VERSION 1.0.0 LANGUAGES C CXX)

# Engine identity shared by the editor, runtime, and packaging tools. This is
# deliberately a compile definition rather than a generated header so tools
# that do not run MetaParser still see the same version.
add_compile_definitions(NLS_ENGINE_VERSION_STRING="${PROJECT_VERSION}")

if(APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

include(CTest)
enable_testing()

# The pinned Vulkan SDK is a manifest dependency: when SetupDependencies has
# installed it, glue publishes Vulkan::Vulkan from the prepared root and the
# cache variables below point at that copy. A host-installed SDK (VULKAN_SDK /
# VK_SDK_PATH / C:/VulkanSDK) remains the fallback.
#
# LunarG's installer creates C:/VulkanSDK/<version> per SDK and a "latest"
# alias; only the alias was probed before, so a normal per-version install was
# invisible to the build.
set(NLS_VULKAN_SDK_HINTS "")
if(DEFINED ENV{VULKAN_SDK} AND NOT "$ENV{VULKAN_SDK}" STREQUAL "")
    list(APPEND NLS_VULKAN_SDK_HINTS "$ENV{VULKAN_SDK}")
endif()
if(DEFINED ENV{VK_SDK_PATH} AND NOT "$ENV{VK_SDK_PATH}" STREQUAL "")
    list(APPEND NLS_VULKAN_SDK_HINTS "$ENV{VK_SDK_PATH}")
endif()
if(WIN32)
    if(EXISTS "C:/VulkanSDK/latest")
        list(APPEND NLS_VULKAN_SDK_HINTS "C:/VulkanSDK/latest")
    endif()
    # Newest per-version install wins when the alias is absent.
    file(GLOB _nls_vulkan_versioned "C:/VulkanSDK/*")
    foreach(_candidate IN LISTS _nls_vulkan_versioned)
        if(IS_DIRECTORY "${_candidate}" AND EXISTS "${_candidate}/Include/vulkan/vulkan.h")
            list(APPEND NLS_VULKAN_SDK_HINTS "${_candidate}")
        endif()
    endforeach()
    # file(GLOB) order is not guaranteed; sort so the highest version is probed first.
    list(SORT NLS_VULKAN_SDK_HINTS COMPARE NATURAL ORDER DESCENDING)
endif()
list(REMOVE_DUPLICATES NLS_VULKAN_SDK_HINTS)
foreach(_nls_vulkan_sdk IN LISTS NLS_VULKAN_SDK_HINTS)
    if(EXISTS "${_nls_vulkan_sdk}/Include/vulkan/vulkan.h")
        set(Vulkan_ROOT "${_nls_vulkan_sdk}" CACHE PATH "Path to the Vulkan SDK root" FORCE)
        set(Vulkan_INCLUDE_DIR "${_nls_vulkan_sdk}/Include" CACHE PATH "Vulkan include directory" FORCE)
        if(EXISTS "${_nls_vulkan_sdk}/Lib/vulkan-1.lib")
            set(Vulkan_LIBRARY "${_nls_vulkan_sdk}/Lib/vulkan-1.lib" CACHE FILEPATH "Vulkan loader library" FORCE)
        endif()
        if(EXISTS "${_nls_vulkan_sdk}/Bin/glslc.exe")
            set(Vulkan_GLSLC_EXECUTABLE "${_nls_vulkan_sdk}/Bin/glslc.exe" CACHE FILEPATH "Vulkan GLSLC executable" FORCE)
        endif()
        if(EXISTS "${_nls_vulkan_sdk}/Bin/glslangValidator.exe")
            set(Vulkan_GLSLANG_VALIDATOR_EXECUTABLE "${_nls_vulkan_sdk}/Bin/glslangValidator.exe" CACHE FILEPATH "Vulkan glslang validator executable" FORCE)
        endif()
        list(PREPEND CMAKE_PREFIX_PATH "${_nls_vulkan_sdk}")
        break()
    endif()
endforeach()
find_package(Vulkan QUIET)
set(NLS_HAS_VULKAN OFF)
if(Vulkan_FOUND)
    set(NLS_HAS_VULKAN ON)
endif()

# 设置c++版本要求
# ##############################################################################
option(NLS_ENABLE_MSVC_MULTIPROCESSOR_COMPILATION "Enable MSVC /MP target-internal parallel compilation" ON)
set(NLS_MSVC_MP_JOBS "8" CACHE STRING "MSVC /MP process count; empty uses compiler default")

set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
if(MSVC)
    set(_nls_msvc_compile_options /bigobj /source-charset:utf-8 /execution-charset:utf-8)
    if(CMAKE_GENERATOR MATCHES "^Ninja")
        # Ninja runs one cl invocation per source. They share the target PDB.
        list(APPEND _nls_msvc_compile_options /FS)
    elseif(NLS_ENABLE_MSVC_MULTIPROCESSOR_COMPILATION)
        list(APPEND _nls_msvc_compile_options /FS)
        if(NLS_MSVC_MP_JOBS)
            if(NOT NLS_MSVC_MP_JOBS MATCHES "^[1-9][0-9]*$")
                message(FATAL_ERROR "NLS_MSVC_MP_JOBS must be empty or a positive integer.")
            endif()
            list(APPEND _nls_msvc_compile_options "/MP${NLS_MSVC_MP_JOBS}")
        else()
            list(APPEND _nls_msvc_compile_options /MP)
        endif()
    endif()
    add_compile_options(${_nls_msvc_compile_options})
    # Debug and Release need native symbols. sccache uses embedded symbols to
    # avoid concurrent writes to a shared MSVC compiler PDB.
    if(CMAKE_VERSION VERSION_LESS 3.25 OR
       NOT CMAKE_MSVC_DEBUG_INFORMATION_FORMAT STREQUAL "Embedded")
        add_compile_options(
            "$<$<CONFIG:Debug>:/Zi>"
            "$<$<CONFIG:RelWithDebInfo>:/Zi>"
            "$<$<CONFIG:Release>:/Zi>")
    endif()
    # A blank per-config cache variable stops CMake from ever applying the
    # compiler module's defaults for that configuration, which silently turns
    # RelWithDebInfo into an unoptimised build with assertions live. That
    # happened in this repository and invalidated a week of performance
    # measurements, so every flag variable the build depends on is asserted
    # here instead of assumed.
    foreach(_nls_flag_var IN ITEMS
        CMAKE_CXX_FLAGS CMAKE_C_FLAGS
        CMAKE_CXX_FLAGS_DEBUG CMAKE_C_FLAGS_DEBUG
        CMAKE_CXX_FLAGS_RELEASE CMAKE_C_FLAGS_RELEASE
        CMAKE_CXX_FLAGS_RELWITHDEBINFO CMAKE_C_FLAGS_RELWITHDEBINFO)
        if("${${_nls_flag_var}}" STREQUAL "")
            message(FATAL_ERROR
                "${_nls_flag_var} is empty. CMake only initialises this variable "
                "when it is absent, so an empty value in the cache removes the "
                "compiler defaults (/O2, /Ob1, /Zi, /DNDEBUG) and produces an "
                "unoptimised build that looks like a performance regression. "
                "Delete CMakeCache.txt and reconfigure, or set the flag "
                "explicitly on the command line.")
        endif()
    endforeach()
    # Same hazard for the linker: an empty linker-flag variable removes `/debug`,
    # so the build silently stops emitting PDBs and every crash report is
    # symbolised against a stale .pdb from an older binary - which is how one
    # use-after-free in this repository first appeared to be in unrelated code.
    foreach(_nls_link_flag_var IN ITEMS
        CMAKE_EXE_LINKER_FLAGS CMAKE_SHARED_LINKER_FLAGS CMAKE_MODULE_LINKER_FLAGS
        CMAKE_EXE_LINKER_FLAGS_DEBUG CMAKE_SHARED_LINKER_FLAGS_DEBUG CMAKE_MODULE_LINKER_FLAGS_DEBUG
        CMAKE_EXE_LINKER_FLAGS_RELEASE CMAKE_SHARED_LINKER_FLAGS_RELEASE CMAKE_MODULE_LINKER_FLAGS_RELEASE
        CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO)
        if("${${_nls_link_flag_var}}" STREQUAL "")
            message(FATAL_ERROR
                "${_nls_link_flag_var} is empty. CMake only initialises this variable "
                "when it is absent, so an empty value in the cache removes the linker "
                "defaults (/machine:x64, /debug, /INCREMENTAL) and the build stops "
                "producing usable PDBs. Delete CMakeCache.txt and reconfigure, or set "
                "the flag explicitly on the command line.")
        endif()
    endforeach()
    set(CMAKE_EXE_LINKER_FLAGS_DEBUG
        "${CMAKE_EXE_LINKER_FLAGS_DEBUG} /DEBUG")
    set(CMAKE_SHARED_LINKER_FLAGS_DEBUG
        "${CMAKE_SHARED_LINKER_FLAGS_DEBUG} /DEBUG")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE
        "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /DEBUG")
    set(CMAKE_SHARED_LINKER_FLAGS_RELEASE
        "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /DEBUG")
elseif(MINGW)
    # MetaParser can generate translation units that exceed the default
    # GNU assembler section limit on Windows.
    add_compile_options(-Wa,-mbig-obj)
endif()

# 确定编译目标为32位还是64位
# ##############################################################################
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(NLS_PLATFORM_X64 true)
else()
    set(NLS_PLATFORM_X64 false)
endif()

# Check for other platforms if needed
if(APPLE)
    set(NLS_PLATFORM_APPLE true)
    set(TARGET_PLATFORM_NAME "MacOS")
elseif(UNIX)
    set(NLS_PLATFORM_UNIX true)
    set(TARGET_PLATFORM_NAME "Linux")
elseif(WIN32)
    set(NLS_PLATFORM_WIN32 true)
endif()

if(NLS_PLATFORM_X64)
    if(WIN32)
        set(TARGET_PLATFORM_NAME "Win64")
    endif()
else()
    if(WIN32)
        set(TARGET_PLATFORM_NAME "Win32")
    endif()
endif()

# 可选的配置项
# ##############################################################################
option(NLS_USE_SHARED_LIBRARY "Use Shared Library : OFF|ON (default is ON)" ON)
option(NLS_ENABLE_PROFILING "Enable Nullus shared profiling instrumentation" ON)
option(NLS_ENABLE_TRACY "Enable Tracy profiler destination" OFF)
option(NLS_ENABLE_TIMELINE_PROFILER "Enable TimelineProfiler editor destination" OFF)
option(NLS_BUILD_TESTS "Build Nullus test targets" OFF)
option(NLS_BUILD_PERFORMANCE_TESTS "Build Nullus performance and stress tests" OFF)
option(NLS_ENABLE_CSHARP_SCRIPTING "Enable the optional CoreCLR scripting backend" ON)
option(NLS_ENABLE_LUA_SCRIPTING "Enable the optional Lua scripting backend" ON)
option(NLS_ENABLE_GAME_UI "Enable retained-mode game UI runtime and input injection" ON)
# The retained UI runtime and its Yoga layout dependency. It is a separate target
# so the layout engine is compiled only where it is used, not so that two UI
# implementations can coexist: the retained tree is the only UI path.
# LuaPanda is an Editor Debug dependency. Keep it opt-in so a fresh Release or
# Player configure cannot accidentally ship the debugger and LuaSocket.
option(NLS_ENABLE_LUAPANDA_DEBUGGING "Compile the optional LuaPanda debugger integration for Debug builds" OFF)
set(NLS_PROJECT_ASSETS_DIR "" CACHE PATH "Project Assets directory whose .cs files are included in GameScripts.dll")
set(NLS_ENABLE_TEST_HOOKS "AUTO" CACHE STRING "Expose test-only runtime hooks for Nullus tests: AUTO, ON, or OFF")
set_property(CACHE NLS_ENABLE_TEST_HOOKS PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${NLS_ENABLE_TEST_HOOKS}" _nls_enable_test_hooks_mode)
if(_nls_enable_test_hooks_mode STREQUAL "AUTO")
    if(NLS_BUILD_TESTS OR NLS_BUILD_PERFORMANCE_TESTS)
        set(_nls_enable_test_hooks_resolved ON)
    else()
        set(_nls_enable_test_hooks_resolved OFF)
    endif()
elseif(_nls_enable_test_hooks_mode MATCHES "^(ON|TRUE|YES|1)$")
    set(_nls_enable_test_hooks_resolved ON)
elseif(_nls_enable_test_hooks_mode MATCHES "^(OFF|FALSE|NO|0)$")
    set(_nls_enable_test_hooks_resolved OFF)
else()
    message(FATAL_ERROR "NLS_ENABLE_TEST_HOOKS must be AUTO, ON, or OFF; got '${NLS_ENABLE_TEST_HOOKS}'.")
endif()
set(NLS_ENABLE_TEST_HOOKS ${_nls_enable_test_hooks_resolved})
message(STATUS "Nullus test hooks: ${NLS_ENABLE_TEST_HOOKS} (mode: ${_nls_enable_test_hooks_mode})")
option(NLS_BUILD_TRACY_PROFILER "Build Tracy GUI profiler tool" ${NLS_ENABLE_TRACY})
option(NLS_ENABLE_PCH "Enable precompiled headers for supported C++ targets" ON)
option(NLS_ENABLE_EDITOR_ASSET_PCH "Cache measured asset headers in the private EditorProject PCH" OFF)
option(NLS_ENABLE_PARALLEL_REFLECTION_GENERATION "Schedule reflection generation separately from runtime compilation" ${WIN32})
option(NLS_ENABLE_CXX_MODULES "Enable experimental C++20 modules pilot targets" OFF)

if(NLS_ENABLE_PARALLEL_REFLECTION_GENERATION)
    # Resolve module dependencies after runtime, editor and plugin targets exist.
    cmake_language(DEFER CALL nls_finalize_reflection_generation)
endif()

set(NLS_RENDER_API_LIST "OpenGL" "Vulkan" "DX12" "Metal")
if(WIN32)
    set(_nls_default_render_api "DX12")
elseif(APPLE)
    set(_nls_default_render_api "Metal")
elseif(UNIX)
    set(_nls_default_render_api "Vulkan")
else()
    set(_nls_default_render_api "OpenGL")
endif()
set(NLS_RENDER_API "${_nls_default_render_api}" CACHE STRING "Choose render api")
set_property(CACHE NLS_RENDER_API PROPERTY STRINGS ${NLS_RENDER_API_LIST})

if(NLS_RENDER_API STREQUAL "Vulkan" AND NOT Vulkan_FOUND)
    message(FATAL_ERROR
        "Vulkan render API was explicitly requested, but the Vulkan SDK/loader was not found. "
        "Install the Vulkan SDK (including headers and vulkan-1.lib/libvulkan), or set "
        "VULKAN_SDK/VK_SDK_PATH. The Vulkan path does not silently fall back to another backend.")
endif()

if(NLS_USE_SHARED_LIBRARY)
    add_definitions(-DNLS_SHARED_LIB)
    set(NLS_LIBRARY_TYPE "Shared")
else()
    set(NLS_LIBRARY_TYPE "Static")
endif()

# 设置目录
# ##############################################################################
set(NLS_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(NLS_ThirdParty_DIR "${CMAKE_CURRENT_SOURCE_DIR}/ThirdParty")

# Third-party headers are published by Tools/CMake/NullusThirdParty.cmake into
# a generated facade root, so consumer #includes ("Json/json.hpp",
# <stb/stb_image.h>) stay valid while the libraries themselves live in the
# download cache. All include roots below point at that facade.
include("${NLS_ROOT_DIR}/Tools/CMake/NullusThirdParty.cmake")
set(NLS_ThirdParty_INCLUDE_DIR "${NLS_THIRD_PARTY_INCLUDE_ROOT}")

include("${NLS_ROOT_DIR}/Tools/CMake/NullusDotnet.cmake")
nls_resolve_dotnet()

function(nls_add_application_icon target_name)
    if(NOT WIN32)
        return()
    endif()

    set(_nls_app_icon_source "${NLS_ROOT_DIR}/App/Assets/Engine/Brand/NullusLogoMark.svg")
    if(ARGC GREATER 1)
        set(_nls_app_icon_source "${ARGV1}")
    endif()
    set(NLS_APP_ICON_ICO "${CMAKE_BINARY_DIR}/brand/${target_name}AppIcon.ico")
    if(NOT TARGET NullusBrandIconBaker)
        add_executable(NullusBrandIconBaker EXCLUDE_FROM_ALL
            "${NLS_ROOT_DIR}/Tools/Brand/bake_app_icon.cpp"
            "${NLS_ROOT_DIR}/Runtime/Base/Detail/SvgRasterizer.cpp")
        target_compile_features(NullusBrandIconBaker PRIVATE cxx_std_20)
        target_include_directories(NullusBrandIconBaker PRIVATE
            "${NLS_ROOT_DIR}/Runtime/Base" "${NLS_ThirdParty_INCLUDE_DIR}")
        set_target_properties(NullusBrandIconBaker PROPERTIES
            FOLDER "Tools/Brand" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/brand")
    endif()
    add_custom_command(OUTPUT "${NLS_APP_ICON_ICO}"
        COMMAND $<TARGET_FILE:NullusBrandIconBaker>
            "${_nls_app_icon_source}"
            "${NLS_APP_ICON_ICO}"
        DEPENDS NullusBrandIconBaker "${_nls_app_icon_source}"
        VERBATIM
        COMMENT "Generating ${target_name} application icon from the Nullus SVG logo")
    set(_nls_brand_assets_target "${target_name}BrandAssets")
    add_custom_target(${_nls_brand_assets_target} DEPENDS "${NLS_APP_ICON_ICO}")
    set_target_properties(${_nls_brand_assets_target} PROPERTIES FOLDER "Tools/Brand")
    set(_nls_app_icon_rc "${CMAKE_CURRENT_BINARY_DIR}/${target_name}NullusAppIcon.rc")
    configure_file(
        "${NLS_ROOT_DIR}/App/Resources/NullusAppIcon.rc.in"
        "${_nls_app_icon_rc}"
        @ONLY)
    target_sources(${target_name} PRIVATE "${_nls_app_icon_rc}")
    set_source_files_properties("${_nls_app_icon_rc}" PROPERTIES
        OBJECT_DEPENDS "${NLS_APP_ICON_ICO}")
    add_dependencies(${target_name} ${_nls_brand_assets_target})
endfunction()

# App Path
if(MSVC)
    set(NLS_APP_PATH "${NLS_ROOT_DIR}/App")
    if(NLS_USE_SHARED_LIBRARY)
    set(NLS_APP_OUTPUT_PATH "${NLS_APP_PATH}/${TARGET_PLATFORM_NAME}_$<CONFIGURATION>_Runtime_Shared")
    else()
    set(NLS_APP_OUTPUT_PATH "${NLS_APP_PATH}/${TARGET_PLATFORM_NAME}_$<CONFIGURATION>_Runtime_Static")
    endif()
else()
    set(NLS_APP_PATH "${NLS_ROOT_DIR}/App")
    if(NLS_USE_SHARED_LIBRARY)
        set(NLS_APP_OUTPUT_PATH "${NLS_APP_PATH}/${TARGET_PLATFORM_NAME}_$<CONFIG>_Shared")
    else()
        set(NLS_APP_OUTPUT_PATH "${NLS_APP_PATH}/${TARGET_PLATFORM_NAME}_$<CONFIG>_Static")
    endif()
endif()

# Shared libraries are build artifacts, so keep them isolated from other CMake
# build trees. Executable targets explicitly deploy this directory to App.
set(NLS_RUNTIME_OUTPUT_PATH "${CMAKE_BINARY_DIR}/runtime/$<CONFIGURATION>")

function(nls_configure_shared_runtime_output TARGET_NAME)
    set_target_properties(${TARGET_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${NLS_RUNTIME_OUTPUT_PATH}"
        LIBRARY_OUTPUT_DIRECTORY "${NLS_RUNTIME_OUTPUT_PATH}"
    )
    get_target_property(_nls_runtime_target_type ${TARGET_NAME} TYPE)
    if(_nls_runtime_target_type STREQUAL "SHARED_LIBRARY" OR
       _nls_runtime_target_type STREQUAL "MODULE_LIBRARY")
        if(APPLE)
            set_property(TARGET ${TARGET_NAME} APPEND PROPERTY BUILD_RPATH "@loader_path")
        endif()
        set_property(GLOBAL APPEND PROPERTY NLS_SHARED_RUNTIME_TARGETS ${TARGET_NAME})
    endif()
endfunction()

function(nls_register_external_runtime_file)
    set(options)
    set(oneValueArgs FILE_NAME PRODUCER_TARGET)
    cmake_parse_arguments(NLS_EXTERNAL "${options}" "${oneValueArgs}" "" ${ARGN})
    if(NLS_EXTERNAL_UNPARSED_ARGUMENTS OR
       NOT NLS_EXTERNAL_FILE_NAME OR
       NOT NLS_EXTERNAL_PRODUCER_TARGET)
        message(FATAL_ERROR
            "nls_register_external_runtime_file requires FILE_NAME and PRODUCER_TARGET")
    endif()
    if(NOT TARGET ${NLS_EXTERNAL_PRODUCER_TARGET})
        message(FATAL_ERROR
            "External runtime producer target does not exist: ${NLS_EXTERNAL_PRODUCER_TARGET}")
    endif()

    set_property(GLOBAL APPEND PROPERTY
        NLS_EXTERNAL_RUNTIME_FILES "${NLS_EXTERNAL_FILE_NAME}")
    set_property(GLOBAL APPEND PROPERTY
        NLS_EXTERNAL_RUNTIME_PRODUCERS "${NLS_EXTERNAL_PRODUCER_TARGET}")
endfunction()

function(nls_copy_shared_runtime_to_target TARGET_NAME)
    # App is shared by build trees; keep the linked executable for provenance checks.
    set(_nls_app_binary_archive "${CMAKE_BINARY_DIR}/app-binaries/$<CONFIG>")
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_nls_app_binary_archive}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${TARGET_NAME}>"
            "${_nls_app_binary_archive}/$<TARGET_FILE_NAME:${TARGET_NAME}>"
        VERBATIM
        COMMENT "Archiving linked binary for ${TARGET_NAME}"
    )
    if(NLS_USE_SHARED_LIBRARY)
        if(APPLE)
            set_property(TARGET ${TARGET_NAME} APPEND PROPERTY BUILD_RPATH "@loader_path")
        endif()
        set_property(GLOBAL APPEND PROPERTY NLS_SHARED_RUNTIME_CONSUMERS ${TARGET_NAME})
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DSTAGE_DIR=${NLS_RUNTIME_OUTPUT_PATH}"
                "-DDEST_DIR=$<TARGET_FILE_DIR:${TARGET_NAME}>"
                "-DCONFIG=$<CONFIG>"
                "-DCONSUMER=${TARGET_NAME}"
                "-DPRESERVE_FILE=$<TARGET_FILE_NAME:${TARGET_NAME}>"
                "-DEXPECTED_MANIFEST=${CMAKE_BINARY_DIR}/runtime-manifests/${TARGET_NAME}-$<CONFIG>.txt"
                -P "${NLS_ROOT_DIR}/Tools/CMake/DeployRuntime.cmake"
            VERBATIM
            COMMENT "Deploying Nullus runtime libraries for ${TARGET_NAME}"
        )
    endif()
endfunction()

function(nls_collect_link_closure target output)
    set(_pending "${target}")
    set(_visited "")
    while(_pending)
        list(POP_FRONT _pending _current)
        if(_current IN_LIST _visited OR NOT TARGET "${_current}")
            continue()
        endif()
        list(APPEND _visited "${_current}")
        get_target_property(_direct "${_current}" LINK_LIBRARIES)
        get_target_property(_interface "${_current}" INTERFACE_LINK_LIBRARIES)
        # Inspect target tokens inside LINK_ONLY/BUILD_INTERFACE/configuration
        # expressions too. Conditional dependencies are conservatively retained.
        string(REGEX MATCHALL "[A-Za-z_][-A-Za-z0-9_.]*(::[A-Za-z_][-A-Za-z0-9_.]*)*" _tokens "${_direct};${_interface}")
        foreach(_token IN LISTS _tokens)
            if(TARGET "${_token}" AND NOT _token IN_LIST _visited)
                list(APPEND _pending "${_token}")
            endif()
        endforeach()
    endwhile()
    set(${output} "${_visited}" PARENT_SCOPE)
endfunction()

function(nls_generate_shared_runtime_manifests)
    if(NOT NLS_USE_SHARED_LIBRARY)
        return()
    endif()

    get_property(_nls_runtime_targets GLOBAL PROPERTY NLS_SHARED_RUNTIME_TARGETS)
    get_property(_nls_runtime_consumers GLOBAL PROPERTY NLS_SHARED_RUNTIME_CONSUMERS)
    get_property(_nls_external_runtime_files GLOBAL PROPERTY NLS_EXTERNAL_RUNTIME_FILES)
    get_property(_nls_external_runtime_producers GLOBAL PROPERTY NLS_EXTERNAL_RUNTIME_PRODUCERS)
    list(REMOVE_DUPLICATES _nls_runtime_targets)
    list(REMOVE_DUPLICATES _nls_runtime_consumers)
    list(REMOVE_DUPLICATES _nls_external_runtime_files)
    list(REMOVE_DUPLICATES _nls_external_runtime_producers)

    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/runtime-manifests")
    foreach(_nls_runtime_consumer IN LISTS _nls_runtime_consumers)
        nls_collect_link_closure("${_nls_runtime_consumer}" _closure)
        set(_nls_expected_runtime_files "")
        foreach(_nls_runtime_target IN LISTS _nls_runtime_targets)
            if(NOT _nls_runtime_target IN_LIST _closure)
                continue()
            endif()
            string(APPEND _nls_expected_runtime_files "$<TARGET_FILE_NAME:${_nls_runtime_target}>\n")
            if(WIN32 AND CMAKE_GENERATOR MATCHES "^Ninja")
                # A DLL-only change can leave its import library untouched and skip POST_BUILD deployment.
                set_property(TARGET ${_nls_runtime_consumer} APPEND PROPERTY
                    LINK_DEPENDS "$<TARGET_FILE:${_nls_runtime_target}>")
            endif()
            get_target_property(_nls_runtime_companions ${_nls_runtime_target} NLS_RUNTIME_COMPANION_FILES)
            if(_nls_runtime_companions)
                foreach(_nls_runtime_companion IN LISTS _nls_runtime_companions)
                    string(APPEND _nls_expected_runtime_files "${_nls_runtime_companion}\n")
                endforeach()
            endif()
            get_target_property(_nls_runtime_target_type ${_nls_runtime_target} TYPE)
            if(UNIX AND _nls_runtime_target_type STREQUAL "SHARED_LIBRARY")
                string(APPEND _nls_expected_runtime_files "$<TARGET_SONAME_FILE_NAME:${_nls_runtime_target}>\n")
                string(APPEND _nls_expected_runtime_files "$<TARGET_LINKER_FILE_NAME:${_nls_runtime_target}>\n")
            endif()
        endforeach()
        foreach(_nls_external_runtime_file IN LISTS _nls_external_runtime_files)
            string(APPEND _nls_expected_runtime_files "${_nls_external_runtime_file}\n")
        endforeach()
        if(_nls_external_runtime_producers)
            add_dependencies(${_nls_runtime_consumer} ${_nls_external_runtime_producers})
        endif()
        file(GENERATE
            OUTPUT "${CMAKE_BINARY_DIR}/runtime-manifests/${_nls_runtime_consumer}-$<CONFIG>.txt"
            CONTENT "${_nls_expected_runtime_files}")
    endforeach()
endfunction()

function(nls_copy_app_assets_to_target TARGET_NAME)
    set(_nls_app_assets_source "${NLS_ROOT_DIR}/App/Assets")
    if(NOT EXISTS "${_nls_app_assets_source}")
        return()
    endif()

    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_DIR=${_nls_app_assets_source}"
            "-DDEST_DIR=$<TARGET_FILE_DIR:${TARGET_NAME}>/Assets"
            "-DLOCK_DIR=$<TARGET_FILE_DIR:${TARGET_NAME}>"
            -DREMOVE_LEGACY_BRAND=ON
            -P "${NLS_ROOT_DIR}/Tools/CMake/DeployResources.cmake"
        VERBATIM
        COMMENT "Copying Nullus app assets for ${TARGET_NAME}"
    )
endfunction()

function(nls_copy_script_api_to_target TARGET_NAME)
    # The manifest is the ABI contract for the assemblies from this build.
    # It is runtime data and must travel with the executable.
    add_dependencies(${TARGET_NAME} NLS_Engine)
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/Scripts/Api"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${NLS_ROOT_DIR}/Library/ScriptApi/ScriptApi.json"
            "${NLS_ROOT_DIR}/Library/ScriptApi/ScriptApi.bin"
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/Scripts/Api"
        VERBATIM
        COMMENT "Deploying Script API contract for ${TARGET_NAME}")
endfunction()

function(nls_copy_editor_resources_to_target TARGET_NAME)
    nls_copy_app_assets_to_target(${TARGET_NAME})
    set(_nls_engine_scripts_source "${NLS_ROOT_DIR}/Managed/Nullus.EngineScripts/Scripts")
    if(EXISTS "${_nls_engine_scripts_source}")
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DSOURCE_DIR=${_nls_engine_scripts_source}"
                "-DDEST_DIR=$<TARGET_FILE_DIR:${TARGET_NAME}>/Assets/Engine/Scripts"
                "-DLOCK_DIR=$<TARGET_FILE_DIR:${TARGET_NAME}>"
                -P "${NLS_ROOT_DIR}/Tools/CMake/DeployResources.cmake"
            VERBATIM
            COMMENT "Copying Nullus built-in scripts for ${TARGET_NAME}"
        )
    endif()
endfunction()

# Tracy tools are installed by
# .agents/skills/nullus-tracy-performance/scripts/Prepare-NullusTracy.ps1 and
# must match the vendored client version. Only the tool executables are
# deployed: the version directory may also contain a large local tool build
# tree from the source fallback.
function(nls_copy_tracy_tools_to_target TARGET_NAME)
    if(NOT WIN32)
        return()
    endif()

    set(_nls_tracy_version_header "${NLS_ROOT_DIR}/ThirdParty/Tracy/public/common/TracyVersion.hpp")
    if(NOT EXISTS "${_nls_tracy_version_header}")
        return()
    endif()

    file(READ "${_nls_tracy_version_header}" _nls_tracy_version_contents)
    set(_nls_tracy_version "")
    foreach(_nls_tracy_component Major Minor Patch)
        if(_nls_tracy_version_contents MATCHES "${_nls_tracy_component}[ \t]*=[ \t]*([0-9]+)")
            if(_nls_tracy_version STREQUAL "")
                set(_nls_tracy_version "${CMAKE_MATCH_1}")
            else()
                set(_nls_tracy_version "${_nls_tracy_version}.${CMAKE_MATCH_1}")
            endif()
        endif()
    endforeach()

    if(_nls_tracy_version STREQUAL "")
        message(WARNING "Unable to parse the vendored Tracy version from ${_nls_tracy_version_header}; Tracy tools will not be deployed.")
        return()
    endif()

    set(_nls_tracy_tools_source "${NLS_ROOT_DIR}/Tools/Tracy/${_nls_tracy_version}")
    set(_nls_tracy_tool_files "")
    foreach(_nls_tracy_tool tracy-profiler.exe tracy-capture.exe tracy-csvexport.exe)
        if(EXISTS "${_nls_tracy_tools_source}/${_nls_tracy_tool}")
            list(APPEND _nls_tracy_tool_files "${_nls_tracy_tools_source}/${_nls_tracy_tool}")
        endif()
    endforeach()

    if(NOT _nls_tracy_tool_files)
        message(STATUS
            "Tracy tools ${_nls_tracy_version} were not found in Tools/Tracy. "
            "Run .agents/skills/nullus-tracy-performance/scripts/Prepare-NullusTracy.ps1 to deploy them next to the editor.")
        return()
    endif()

    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/Tracy/${_nls_tracy_version}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${_nls_tracy_tool_files}
            "$<TARGET_FILE_DIR:${TARGET_NAME}>/Tracy/${_nls_tracy_version}"
        VERBATIM
        COMMENT "Deploying Tracy ${_nls_tracy_version} tools for ${TARGET_NAME}"
    )
endfunction()

if(EXISTS "${NLS_ROOT_DIR}/App/Assets")
    install(
        DIRECTORY "${NLS_ROOT_DIR}/App/Assets/"
        DESTINATION "Assets")
endif()
if(EXISTS "${NLS_ROOT_DIR}/Managed/Nullus.EngineScripts/Scripts")
    install(
        DIRECTORY "${NLS_ROOT_DIR}/Managed/Nullus.EngineScripts/Scripts/"
        DESTINATION "Assets/Engine/Scripts")
endif()

function(nls_target_precompile_headers TARGET_NAME PCH_HEADER)
    if(NOT NLS_ENABLE_PCH)
        return()
    endif()

    if(NOT TARGET ${TARGET_NAME})
        message(FATAL_ERROR "Cannot apply PCH to missing target: ${TARGET_NAME}")
    endif()

    if(NOT EXISTS "${PCH_HEADER}")
        message(FATAL_ERROR "PCH header does not exist: ${PCH_HEADER}")
    endif()

    set(_nls_private_pch_headers "$<$<COMPILE_LANGUAGE:CXX>:${PCH_HEADER}>")
    if(MSVC)
        # The reflection headers pull in the full JSON implementation. Only
        # larger targets amortize its extra PCH creation and memory cost.
        get_target_property(_nls_pch_sources ${TARGET_NAME} SOURCES)
        list(FILTER _nls_pch_sources INCLUDE REGEX "[.](cpp|cc|cxx)$")
        list(LENGTH _nls_pch_sources _nls_pch_source_count)
        if(_nls_pch_source_count GREATER_EQUAL 48)
            list(APPEND _nls_private_pch_headers
                "$<$<COMPILE_LANGUAGE:CXX>:${NLS_ThirdParty_INCLUDE_DIR}/Json/json.hpp>")
        endif()
    endif()
    if(NLS_ENABLE_EDITOR_ASSET_PCH AND TARGET_NAME STREQUAL "EditorProject")
        list(APPEND _nls_private_pch_headers
            "$<$<COMPILE_LANGUAGE:CXX>:${NLS_ROOT_DIR}/Project/Editor/Assets/AssetDatabase.h>")
    endif()
    target_precompile_headers(${TARGET_NAME} PRIVATE ${_nls_private_pch_headers})
endfunction()

if(NLS_ENABLE_CXX_MODULES)
    if(MSVC AND CMAKE_GENERATOR MATCHES "Visual Studio")
        set(_nls_modules_pilot_source_dir "${NLS_ROOT_DIR}/Runtime/Math/_DISABLED/ModulesPilot")
        file(GLOB _nls_modules_pilot_interface_files CONFIGURE_DEPENDS
            "${_nls_modules_pilot_source_dir}/*.ixx"
        )
        file(GLOB _nls_modules_pilot_consumer_files CONFIGURE_DEPENDS
            "${_nls_modules_pilot_source_dir}/*.cpp"
        )
        list(LENGTH _nls_modules_pilot_interface_files _nls_modules_pilot_interface_count)
        list(LENGTH _nls_modules_pilot_consumer_files _nls_modules_pilot_consumer_count)
        if(NOT _nls_modules_pilot_interface_count EQUAL 1 OR NOT _nls_modules_pilot_consumer_count EQUAL 1)
            message(FATAL_ERROR "Modules pilot expects exactly one .ixx interface and one .cpp consumer in ${_nls_modules_pilot_source_dir}.")
        endif()
        list(GET _nls_modules_pilot_interface_files 0 _nls_modules_pilot_interface_source)
        list(GET _nls_modules_pilot_consumer_files 0 _nls_modules_pilot_consumer_source)
        get_filename_component(_nls_modules_pilot_interface_stem "${_nls_modules_pilot_interface_source}" NAME_WE)
        get_filename_component(_nls_modules_pilot_consumer_stem "${_nls_modules_pilot_consumer_source}" NAME_WE)
        set(_nls_modules_pilot_binary_dir "${CMAKE_BINARY_DIR}/ModulesPilot/$<CONFIG>")
        set(_nls_modules_pilot_ifc "${_nls_modules_pilot_binary_dir}/${_nls_modules_pilot_interface_stem}.ifc")
        set(_nls_modules_pilot_interface_obj "${_nls_modules_pilot_binary_dir}/${_nls_modules_pilot_interface_stem}.obj")
        set(_nls_modules_pilot_consumer_obj "${_nls_modules_pilot_binary_dir}/${_nls_modules_pilot_consumer_stem}.obj")

        add_custom_command(
            OUTPUT
                "${_nls_modules_pilot_ifc}"
                "${_nls_modules_pilot_interface_obj}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_nls_modules_pilot_binary_dir}"
            COMMAND
                "${CMAKE_CXX_COMPILER}"
                /nologo
                /std:c++20
                /EHsc
                /c
                "${_nls_modules_pilot_interface_source}"
                "/Fo${_nls_modules_pilot_interface_obj}"
                "/ifcOutput"
                "${_nls_modules_pilot_ifc}"
            DEPENDS "${_nls_modules_pilot_interface_source}"
            VERBATIM
            COMMENT "Building Nullus C++20 modules pilot interface"
        )

        add_custom_command(
            OUTPUT "${_nls_modules_pilot_consumer_obj}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_nls_modules_pilot_binary_dir}"
            COMMAND
                "${CMAKE_CXX_COMPILER}"
                /nologo
                /std:c++20
                /EHsc
                /c
                "${_nls_modules_pilot_consumer_source}"
                "/Fo${_nls_modules_pilot_consumer_obj}"
                "/reference"
                "nullus.math.pilot=${_nls_modules_pilot_ifc}"
            DEPENDS
                "${_nls_modules_pilot_consumer_source}"
                "${_nls_modules_pilot_ifc}"
            VERBATIM
            COMMENT "Building Nullus C++20 modules pilot consumer"
        )

        add_custom_target(NLS_ModulesPilot
            DEPENDS
                "${_nls_modules_pilot_interface_obj}"
                "${_nls_modules_pilot_consumer_obj}"
        )
        set_target_properties(NLS_ModulesPilot PROPERTIES FOLDER Experimental)
    else()
        message(WARNING "NLS_ENABLE_CXX_MODULES is ON, but the pilot currently supports only MSVC with the Visual Studio generator. No module pilot target will be generated.")
    endif()
endif()

add_subdirectory("ThirdParty")

# The engine publishes immutable snapshots through the free std::atomic_load/
# std::atomic_store shared_ptr overloads. That is deliberate: the free
# functions keep these headers buildable on libc++ toolchains that do not yet
# expose the C++20 atomic<shared_ptr> specialization. MSVC's STL marks that
# supported use as deprecated (STL4029), so silence only that advisory for the
# first-party targets configured below. ThirdParty is configured above and
# stays untouched by this definition.
if(MSVC)
    add_compile_definitions(_SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING)
endif()

# Vulkan is an explicit runtime choice on both Linux and Windows. Fail during
# configure when a required WSI or shader tool is absent instead of producing a
# binary that can only fail later while compiling shaders or creating a window.
if(NLS_RENDER_API STREQUAL "Vulkan")
    # No GLFW target is required on any platform: the surface comes from vkCreateWin32SurfaceKHR on
    # Windows and vkCreateXlibSurfaceKHR on Linux, both fed by the engine's own window backends, and
    # macOS has no Vulkan driver without MoltenVK (which this repository does not bundle) so it does
    # not request an instance extension at all. The bundled GLFW target is no longer created, so
    # requiring it here would fail every Vulkan configure.

    # DXC is a host toolchain described in the unified manifest, so its location
    # is resolved the same way as any other dependency: an explicit DXC_PATH
    # wins, otherwise the cached toolchain is used.
    if(DEFINED ENV{DXC_PATH} AND NOT "$ENV{DXC_PATH}" STREQUAL "")
        set(_nls_dxc_env_path "$ENV{DXC_PATH}")
    endif()
    set(_nls_dxc_candidates "")
    if(_nls_dxc_env_path)
        list(APPEND _nls_dxc_candidates "${_nls_dxc_env_path}")
    endif()
    # A toolchain entry resolves through the manifest when it is provisioned.
    if(COMMAND nls_third_party_dir)
        nls_third_party_dir(dxc _nls_dxc_dir)
        if(_nls_dxc_dir)
            if(WIN32)
                list(APPEND _nls_dxc_candidates
                    "${_nls_dxc_dir}/bin/x64/dxc.exe"
                    "${_nls_dxc_dir}/bin/arm64/dxc.exe")
            else()
                list(APPEND _nls_dxc_candidates "${_nls_dxc_dir}/bin/dxc")
            endif()
        endif()
    endif()
    # An explicit DXC_PATH names the executable itself, so take it as-is; the manifest and
    # a host install are searched as directories.
    set(NLS_VULKAN_DXC_EXECUTABLE "")
    if(_nls_dxc_env_path AND EXISTS "${_nls_dxc_env_path}")
        set(NLS_VULKAN_DXC_EXECUTABLE "${_nls_dxc_env_path}")
    else()
        # A preinstalled SDK on the host remains a legitimate fallback.
        find_program(NLS_VULKAN_DXC_EXECUTABLE NAMES dxc.exe dxc
            HINTS ${_nls_dxc_candidates})
    endif()
    if(NOT NLS_VULKAN_DXC_EXECUTABLE)
        message(FATAL_ERROR
            "Vulkan requires a native dxc executable for SPIR-V shader compilation. "
            "Set DXC_PATH, or let the unified third-party entry provision the "
            "pinned toolchain (ThirdParty/dependencies.json -> dxc).")
    endif()
    set(DXC_PATH "${NLS_VULKAN_DXC_EXECUTABLE}" CACHE FILEPATH
        "Native DXC executable used by the Vulkan shader compiler" FORCE)

    if(NOT WIN32)
        find_program(NLS_SPIRV_VALIDATOR_EXECUTABLE
            NAMES spirv-val spirvValidator glslangValidator)
        if(NOT NLS_SPIRV_VALIDATOR_EXECUTABLE)
            message(FATAL_ERROR
                "Linux Vulkan requires a SPIR-V validation tool (spirv-val or glslangValidator). "
                "Install spirv-tools or the Vulkan SDK.")
        endif()
        set(NLS_SPIRV_VALIDATOR_EXECUTABLE "${NLS_SPIRV_VALIDATOR_EXECUTABLE}" CACHE FILEPATH
            "SPIR-V validation tool used by the Vulkan build" FORCE)
    endif()
endif()

add_subdirectory("Tools")
add_subdirectory("Runtime")
if(NLS_ENABLE_CSHARP_SCRIPTING)
    # Managed artifact commands consume the Engine-generated Script API. Keep
    # this directory after Runtime so the file-level producer is already in
    # the CMake graph when the command is declared.
    add_subdirectory("Managed")
endif()
include("${NLS_ROOT_DIR}/Tools/CMake/NullusPlugins.cmake")
add_subdirectory("Tools/Plugins")
nls_prepare_source_plugins()
add_subdirectory("Tools/NullusBuild")
add_subdirectory("Project")
if(NLS_BUILD_TESTS OR NLS_BUILD_PERFORMANCE_TESTS)
    add_subdirectory("Tests")
endif()
nls_generate_shared_runtime_manifests()

# Describe the existing CMake/Visual Studio build graph for project-scoped
# mixed debugging. The generated project solution references these projects;
# it never creates a second native build tree or copies native sources.
set(_nls_engine_workspace_projects
    "Editor|Project/Editor/Editor.vcxproj|Project/Editor"
    "EditorProject|Project/Editor/EditorProject.vcxproj|Project/Editor"
    "NLS_Base|Runtime/Base/NLS_Base.vcxproj|Runtime/Base"
    "NLS_Core|Runtime/Core/NLS_Core.vcxproj|Runtime/Core"
    "NLS_Math|Runtime/Math/NLS_Math.vcxproj|Runtime/Math"
    "NLS_Platform|Runtime/Platform/NLS_Platform.vcxproj|Runtime/Platform"
    "NLS_Render|Runtime/Rendering/NLS_Render.vcxproj|Runtime/Rendering"
    "NLS_UI|Runtime/UI/NLS_UI.vcxproj|Runtime/UI"
    "NLS_Engine|Runtime/Engine/NLS_Engine.vcxproj|Runtime/Engine"
    "NLS_Scripting|Runtime/Scripting/NLS_Scripting.vcxproj|Runtime/Scripting")

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    set(_nls_engine_workspace_visual_studio true)
else()
    set(_nls_engine_workspace_visual_studio false)
endif()

file(TO_CMAKE_PATH "${NLS_ROOT_DIR}" _nls_engine_workspace_source_root)
file(TO_CMAKE_PATH "${CMAKE_BINARY_DIR}" _nls_engine_workspace_build_root)
if(MSVC)
    file(TO_CMAKE_PATH
        "${NLS_ROOT_DIR}/App/${TARGET_PLATFORM_NAME}_Debug_Runtime_Shared/Editor.pdb"
        _nls_engine_workspace_debug_pdb)
    file(TO_CMAKE_PATH
        "${NLS_ROOT_DIR}/App/${TARGET_PLATFORM_NAME}_Release_Runtime_Shared/Editor.pdb"
        _nls_engine_workspace_release_pdb)
else()
    file(TO_CMAKE_PATH
        "${NLS_ROOT_DIR}/App/${TARGET_PLATFORM_NAME}_Debug_Shared/Editor.pdb"
        _nls_engine_workspace_debug_pdb)
    file(TO_CMAKE_PATH
        "${NLS_ROOT_DIR}/App/${TARGET_PLATFORM_NAME}_Release_Shared/Editor.pdb"
        _nls_engine_workspace_release_pdb)
endif()
set(_nls_engine_workspace_project_json "")
list(LENGTH _nls_engine_workspace_projects _nls_engine_workspace_project_count)
set(_nls_engine_workspace_project_index 0)
foreach(_nls_project IN LISTS _nls_engine_workspace_projects)
    string(REPLACE "|" ";" _nls_project_parts "${_nls_project}")
    list(GET _nls_project_parts 0 _nls_project_name)
    list(GET _nls_project_parts 1 _nls_project_path)
    list(GET _nls_project_parts 2 _nls_project_source_root)
    math(EXPR _nls_engine_workspace_project_index "${_nls_engine_workspace_project_index} + 1")
    set(_nls_project_comma ",")
    if(_nls_engine_workspace_project_index EQUAL _nls_engine_workspace_project_count)
        set(_nls_project_comma "")
    endif()
    string(APPEND _nls_engine_workspace_project_json
        "    {\"name\": \"${_nls_project_name}\", \"path\": \"${_nls_project_path}\", \"sourceRoot\": \"${_nls_project_source_root}\", \"kind\": \"native\"}${_nls_project_comma}\n")
endforeach()
set(NLS_ENGINE_WORKSPACE_VISUAL_STUDIO "${_nls_engine_workspace_visual_studio}")
set(NLS_ENGINE_WORKSPACE_SOURCE_ROOT "${_nls_engine_workspace_source_root}")
set(NLS_ENGINE_WORKSPACE_BUILD_ROOT "${_nls_engine_workspace_build_root}")
set(NLS_ENGINE_WORKSPACE_DEBUG_PDB "${_nls_engine_workspace_debug_pdb}")
set(NLS_ENGINE_WORKSPACE_RELEASE_PDB "${_nls_engine_workspace_release_pdb}")
set(NLS_ENGINE_WORKSPACE_PROJECTS "${_nls_engine_workspace_project_json}")
configure_file(
    "${NLS_ROOT_DIR}/Tools/CMake/NullusEngineWorkspace.json.in"
    "${CMAKE_BINARY_DIR}/Nullus.EngineWorkspace.json"
    @ONLY)
