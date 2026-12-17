cmake_minimum_required(VERSION 3.18)

project(NullusTests LANGUAGES CXX)

include(CTest)
enable_testing()
set(CMAKE_FOLDER Tests)

if(NOT TARGET gtest)
    # googletest comes from the unified third-party entry, not from a vendor
    # tree: the repository no longer carries submodules.
    include("${CMAKE_CURRENT_SOURCE_DIR}/../Tools/CMake/NullusThirdParty.cmake")
    nls_third_party("googletest")

    set_target_properties(gtest PROPERTIES FOLDER ThirdParty/googletest)
    set_target_properties(gtest_main PROPERTIES FOLDER ThirdParty/googletest)
    if(TARGET gmock)
        set_target_properties(gmock PROPERTIES FOLDER ThirdParty/googletest)
    endif()
    if(TARGET gmock_main)
        set_target_properties(gmock_main PROPERTIES FOLDER ThirdParty/googletest)
    endif()

    foreach(_gtest_target gtest gtest_main gmock gmock_main)
        if(TARGET ${_gtest_target})
            get_target_property(_gtest_compile_flags ${_gtest_target} COMPILE_FLAGS)
            if(_gtest_compile_flags)
                string(REPLACE "-utf-8" "/source-charset:utf-8 /execution-charset:utf-8" _gtest_compile_flags "${_gtest_compile_flags}")
                set_target_properties(${_gtest_target} PROPERTIES COMPILE_FLAGS "${_gtest_compile_flags}")
            endif()
        endif()
    endforeach()
endif()

# Both unit and performance suites use the same fixtures from the prepared
# Assimp dependency rather than a vendored ThirdParty/assimp checkout.
include("${CMAKE_SOURCE_DIR}/Tools/CMake/NullusThirdParty.cmake")
nls_third_party_dir("assimp" _nls_assimp_dir)
if(_nls_assimp_dir)
    set(_nls_assimp_test_models "${_nls_assimp_dir}/test/models")
else()
    set(_nls_assimp_test_models "")
endif()

function(nls_configure_test_target target_name)
    target_compile_features(${target_name} PRIVATE cxx_std_20)

    target_include_directories(${target_name} PRIVATE
        ${CMAKE_SOURCE_DIR}/Runtime
        ${CMAKE_SOURCE_DIR}/Runtime/Base
        ${CMAKE_SOURCE_DIR}/Runtime/Base/Reflection
        ${CMAKE_SOURCE_DIR}/Runtime/Core
        ${CMAKE_SOURCE_DIR}/Runtime/Engine
        ${CMAKE_SOURCE_DIR}/Runtime/Math
        ${CMAKE_SOURCE_DIR}/Runtime/Rendering
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/Project/Editor/Gen
        ${CMAKE_SOURCE_DIR}/Project/Editor
        ${CMAKE_SOURCE_DIR}/Project/Launcher
        ${CMAKE_SOURCE_DIR}/Project/Game
    )

    target_compile_definitions(${target_name} PRIVATE
        NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
        NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
        NLS_BUILD_CONFIGURATION="$<CONFIG>"
        NLS_ASSIMP_TEST_MODELS="${_nls_assimp_test_models}"
        $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>
        $<$<BOOL:${NLS_ENABLE_TIMELINE_PROFILER}>:NLS_ENABLE_TIMELINE_PROFILER=1>
        WITH_PROFILING=$<AND:$<BOOL:${WIN32}>,$<BOOL:${NLS_ENABLE_TIMELINE_PROFILER}>>
    )

    target_link_libraries(${target_name} PRIVATE
        gtest
        NLS_Base
        NLS_Core
        NLS_Math
        NLS_Render
        NLS_UI
        NLS_Engine
        NLS_Platform
        NLS_Scripting
        NLS_VFX
        NLS_VFXCompiler
        NLS_Physics
        GameProject
        LauncherProject
        DirectXTex::DirectXTex
    )

    # Unit tests exercise automatic ComponentEditor descriptor discovery too.
    # EditorProject is static, so retain descriptor-only implementation units.
    # Focused suites can opt out (NO_WHOLE_ARCHIVE) to avoid linking unrelated
    # editor panels whose feature modules are still under construction.
    if(NOT "NO_WHOLE_ARCHIVE" IN_LIST ARGN)
        if(MSVC)
            target_link_libraries(${target_name} PRIVATE EditorProject)
            target_link_options(${target_name} PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:EditorProject>")
        elseif(APPLE)
            target_link_libraries(${target_name} PRIVATE "-Wl,-force_load,$<TARGET_FILE:EditorProject>" EditorProject)
        else()
            target_link_libraries(${target_name} PRIVATE "-Wl,--whole-archive" EditorProject "-Wl,--no-whole-archive")
        endif()
    else()
        target_link_libraries(${target_name} PRIVATE EditorProject)
    endif()

    nls_target_precompile_headers(${target_name} "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestsPch.h")

    if(APPLE)
        target_link_libraries(${target_name} PRIVATE "-framework CoreServices")
    endif()

    if(WIN32)
        target_link_libraries(${target_name} PRIVATE Comctl32)
    endif()

    if(TARGET EditorProject AND NOT "NO_EDITOR_DEPENDENCY" IN_LIST ARGN)
        # EditorProject owns its generated source custom commands. Depend on
        # the real target rather than a generated-only wrapper project.
        add_dependencies(${target_name} EditorProject)
    endif()

    set_target_properties(${target_name} PROPERTIES
        FOLDER Tests
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    nls_copy_shared_runtime_to_target(${target_name})
    nls_copy_editor_resources_to_target(${target_name})
endfunction()

# Each focused target claims its directory before the aggregate collects the remaining sources.
function(nls_test_sources output directory)
    file(GLOB_RECURSE _files CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/Tests/${directory}/*.cpp"
        "${CMAKE_SOURCE_DIR}/Tests/${directory}/*.c")
    if(NOT WIN32)
        list(FILTER _files EXCLUDE REGEX "/DX12[^/]*[.]cpp$")
    endif()
    get_property(_claimed GLOBAL PROPERTY NLS_FOCUSED_TEST_SOURCES)
    foreach(_file IN LISTS _files)
        if(_file IN_LIST _claimed)
            message(FATAL_ERROR "Multiple test directories claim ${_file}")
        endif()
    endforeach()
    set_property(GLOBAL APPEND PROPERTY NLS_FOCUSED_TEST_SOURCES ${_files})
    set(${output} "${_files}" PARENT_SCOPE)
endfunction()

function(nls_add_sharded_test target max_workers)
    if(WIN32 AND Python3_Interpreter_FOUND)
        add_test(NAME ${target}
            COMMAND "${Python3_EXECUTABLE}" -u "${CMAKE_SOURCE_DIR}/Tests/Support/run_unit_tests.py"
                "$<TARGET_FILE:${target}>" "${CMAKE_BINARY_DIR}" "${max_workers}")
    else()
        add_test(NAME ${target} COMMAND ${target})
    endif()
endfunction()

if(NLS_BUILD_TESTS)
    add_test(
        NAME DeployRuntimeTests
        COMMAND ${CMAKE_COMMAND}
            "-DNLS_ROOT_DIR=${CMAKE_SOURCE_DIR}"
            -P "${CMAKE_SOURCE_DIR}/Tests/Tools/CMake/DeployRuntimeTests.cmake")
    # Third-party hygiene: unmodified upstream sources, and a generated
    # attribution bundle that matches the manifest. Both are licence and
    # reproducibility gates, not optional checks.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME ThirdPartyPristineCheck
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Tools/ThirdParty/test_pristine.py"
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
        set_tests_properties(ThirdPartyPristineCheck PROPERTIES
            LABELS "third-party;licence;compliance")
    endif()
    # Serialize device suites with each other while unrelated CPU tests can still run.
    if(WIN32 AND Python3_Interpreter_FOUND)
        set(_gpu_test_isolation RESOURCE_LOCK nullus_gpu)
    else()
        set(_gpu_test_isolation RUN_SERIAL TRUE)
    endif()
    add_subdirectory(Integration/UICoreHosts)
    add_subdirectory(Integration/Physics)
    add_subdirectory(Unit)
    add_subdirectory(Unit/ECS)
    add_subdirectory(Integration/Plugins)

    # The CTest entries for executables use their target names. Script tests need no binary of their own.
    add_custom_target(NullusRegressionTests)
    get_property(_test_directories DIRECTORY PROPERTY SUBDIRECTORIES)
    foreach(_directory IN LISTS _test_directories)
        get_property(_tests DIRECTORY "${_directory}" PROPERTY TESTS)
        foreach(_test IN LISTS _tests)
            if(TARGET "${_test}")
                add_dependencies(NullusRegressionTests "${_test}")
            endif()
        endforeach()
    endforeach()
endif()

if(NLS_BUILD_PERFORMANCE_TESTS)
    add_subdirectory(Performance)
    add_subdirectory(Performance/Input)
endif()
