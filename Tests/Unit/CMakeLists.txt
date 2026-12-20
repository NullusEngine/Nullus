# Core-only reflection/serialization contract. Keep this executable free of
# Engine and Rendering startup so asset metadata tests do not require a GPU or
# a render-thread initialization sequence.
nls_test_sources(_sources Unit/Core/AssetName)
add_executable(NullusAssetNameTests ${_sources})
target_compile_features(NullusAssetNameTests PRIVATE cxx_std_20)
target_include_directories(NullusAssetNameTests PRIVATE
    "${CMAKE_SOURCE_DIR}/Runtime"
    "${CMAKE_SOURCE_DIR}/Runtime/Base"
    "${CMAKE_SOURCE_DIR}/Runtime/Core"
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_CURRENT_BINARY_DIR}/AssetNameGenerated")
target_compile_definitions(NullusAssetNameTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    NLS_BUILD_CONFIGURATION="$<CONFIG>"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
target_link_libraries(NullusAssetNameTests PRIVATE gtest_main NLS_Core)
nls_add_meta_generation(NullusAssetNameTests
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/AssetName"
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/AssetName/AssetNameFixture.h"
    "${CMAKE_CURRENT_BINARY_DIR}/AssetNameGenerated")
set_target_properties(NullusAssetNameTests PROPERTIES
    FOLDER Tests
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/asset-name-tests")
nls_copy_shared_runtime_to_target(NullusAssetNameTests)
add_test(NAME NullusAssetNameTests COMMAND NullusAssetNameTests)
set_tests_properties(NullusAssetNameTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "asset;reflection;serialization")

nls_test_sources(NULLUS_PROPERTY_CONTROL_TEST_FILES Unit/UI/Properties)
nls_test_sources(NULLUS_HIERARCHY_TEST_FILES Integration/Hierarchy)
nls_test_sources(NULLUS_BUILD_TEST_FILES Integration/Build)
nls_test_sources(NULLUS_GPU_TEST_FILES GPU/Rendering)
nls_test_sources(_prefab_tests Integration/Prefab)
nls_test_sources(_rdg_tests GPU/RenderGraph)
nls_test_sources(_font_gpu_tests GPU/FontAtlas)
nls_test_sources(_overlay_tests GPU/Overlay)
nls_test_sources(_packing_tests Unit/UI/FontAtlas)
nls_test_sources(_launcher_tests Unit/Launcher/Settings)
nls_test_sources(_launcher_input_tests Unit/Launcher/Input)

file(GLOB_RECURSE NULLUS_UNIT_TEST_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
get_property(_focused_sources GLOBAL PROPERTY NLS_FOCUSED_TEST_SOURCES)
list(REMOVE_ITEM NULLUS_UNIT_TEST_FILES ${_focused_sources})
# ECS registers feature-dependent sources in its own directory.
list(FILTER NULLUS_UNIT_TEST_FILES EXCLUDE REGEX "/Unit/ECS/")
if(NOT WIN32)
    list(FILTER NULLUS_UNIT_TEST_FILES EXCLUDE REGEX "/Platform/IME/")
    list(FILTER NULLUS_UNIT_TEST_FILES EXCLUDE REGEX "/DX12[^/]*[.]cpp$")
    # These exercise the real Win32 window backend and include <Windows.h> unconditionally.
    list(FILTER NULLUS_UNIT_TEST_FILES EXCLUDE REGEX "/Platform/Win32[^/]*[.]cpp$")
    list(FILTER NULLUS_UNIT_TEST_FILES EXCLUDE REGEX "/Platform/WindowRuntimeTests[.]cpp$")
endif()

set(_c_files ${NULLUS_UNIT_TEST_FILES})
list(FILTER _c_files INCLUDE REGEX "[.]c$")
if(_c_files)
    set_source_files_properties(${_c_files} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${NULLUS_UNIT_TEST_FILES})
add_executable(NullusUnitTests
    ${NULLUS_UNIT_TEST_FILES}
    "${CMAKE_SOURCE_DIR}/Tests/Support/LargeSceneOptimizationTestHelpers.cpp"
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")
nls_configure_test_target(NullusUnitTests)
nls_add_meta_generation(NullusUnitTests
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/CurveAsset"
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/CurveAsset/CurveAsset.h"
    "${CMAKE_CURRENT_BINARY_DIR}/CurveAssetGenerated")
target_link_libraries(NullusUnitTests PRIVATE
    NLS_AnimationCompiler NLS_Build NLS_Cook NLS_MaterialCompiler NLS_StaticMeshBuild)

add_executable(NullusLauncherTests ${_launcher_tests} ${_launcher_input_tests})
target_compile_features(NullusLauncherTests PRIVATE cxx_std_20)
target_link_libraries(NullusLauncherTests PRIVATE gtest_main LauncherProject)
set_target_properties(NullusLauncherTests PROPERTIES
    DISABLE_PRECOMPILE_HEADERS ON
    FOLDER Tests
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    COMPILE_PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/NullusLauncherTestsPdb"
    PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/NullusLauncherTestsPdb")
nls_copy_shared_runtime_to_target(NullusLauncherTests)
if(MSVC)
    target_compile_options(NullusLauncherTests PRIVATE "$<$<CONFIG:Debug>:/Z7>")
endif()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/tmp/launcher-tests")
add_test(NAME NullusLauncherTests COMMAND NullusLauncherTests)
set_tests_properties(NullusLauncherTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "unit;launcher"
    ENVIRONMENT "TMP=${CMAKE_BINARY_DIR}/tmp/launcher-tests;TEMP=${CMAKE_BINARY_DIR}/tmp/launcher-tests")

if(WIN32)
    add_custom_command(TARGET NullusUnitTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_RUNTIME_DLLS:NullusUnitTests>
            $<TARGET_FILE_DIR:NullusUnitTests>
        COMMAND_EXPAND_LISTS
        VERBATIM)
endif()
nls_add_sharded_test(NullusUnitTests 4)
set_tests_properties(NullusUnitTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "unit;behavior")

add_executable(NullusHierarchyTests
    ${NULLUS_HIERARCHY_TEST_FILES}
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")
nls_configure_test_target(NullusHierarchyTests NO_WHOLE_ARCHIVE)
target_link_libraries(NullusHierarchyTests PRIVATE
    NLS_Render NLS_AnimationCompiler NLS_Build NLS_Cook NLS_MaterialCompiler NLS_StaticMeshBuild)
add_test(NAME NullusHierarchyTests COMMAND NullusHierarchyTests)
set_tests_properties(NullusHierarchyTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "unit;editor;hierarchy")

add_executable(NullusPrefabAssetTests
    ${_prefab_tests}
    "${CMAKE_SOURCE_DIR}/Tests/Support/PrefabAssetTestMain.cpp")
nls_configure_test_target(NullusPrefabAssetTests NO_WHOLE_ARCHIVE NO_EDITOR_DEPENDENCY)
target_link_libraries(NullusPrefabAssetTests PRIVATE
    NLS_AnimationCompiler
    NLS_Build
    NLS_Cook
    NLS_MaterialCompiler
    NLS_StaticMeshBuild)
set_target_properties(NullusPrefabAssetTests PROPERTIES FOLDER Tests)
add_test(NAME NullusPrefabAssetTests COMMAND NullusPrefabAssetTests)
set_tests_properties(NullusPrefabAssetTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "unit;asset;prefab;serialization")

# Keep GPU fixtures out of the ordinary process so they own their device/executor
# lifecycle.
add_executable(NullusGpuTests
    ${NULLUS_GPU_TEST_FILES}
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")
nls_configure_test_target(NullusGpuTests)
target_link_libraries(NullusGpuTests PRIVATE NLS_MaterialCompiler)
set_target_properties(NullusGpuTests PROPERTIES FOLDER "Tests/GPU")
nls_add_sharded_test(NullusGpuTests 5)
set_tests_properties(NullusGpuTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS gpu ${_gpu_test_isolation})

# Per-page font-atlas binding acceptance. Focused target: it needs NLS_Render
# and a real device, but no editor code, so editor in-flight work cannot block
# it.
add_executable(NullusUiFontAtlasGpuTests
    ${_font_gpu_tests})
target_compile_features(NullusUiFontAtlasGpuTests PRIVATE cxx_std_20)
target_compile_definitions(NullusUiFontAtlasGpuTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
target_link_libraries(NullusUiFontAtlasGpuTests PRIVATE GTest::gtest_main NLS_Render NLS_UI NLS_Base)

# Full-screen overlay pixel acceptance: draws through the real overlay shader
# and reads the target back. Separate target for the same isolation reason.
add_executable(NullusUiOverlayPixelGpuTests
    ${_overlay_tests})
target_compile_features(NullusUiOverlayPixelGpuTests PRIVATE cxx_std_20)
target_compile_definitions(NullusUiOverlayPixelGpuTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
target_link_libraries(NullusUiOverlayPixelGpuTests PRIVATE
    GTest::gtest_main NLS_Render NLS_UI NLS_Core NLS_Base)
set_target_properties(NullusUiOverlayPixelGpuTests PROPERTIES
    FOLDER "Tests/GPU"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ui-overlay-pixel-gpu-tests")
nls_copy_shared_runtime_to_target(NullusUiOverlayPixelGpuTests)
add_test(NAME NullusUiOverlayPixelGpuTests COMMAND NullusUiOverlayPixelGpuTests)
set_tests_properties(NullusUiOverlayPixelGpuTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS gpu ${_gpu_test_isolation})

# Allocator fill-ratio comparison (shelf vs BestShortSideFit) on a real font
# corpus. Needs only NLS_UI, so editor in-flight work cannot block it.
add_executable(NullusUiFontAtlasPackingTests
    ${_packing_tests})
target_compile_features(NullusUiFontAtlasPackingTests PRIVATE cxx_std_20)
target_compile_definitions(NullusUiFontAtlasPackingTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
target_link_libraries(NullusUiFontAtlasPackingTests PRIVATE GTest::gtest_main NLS_UI NLS_Base)
set_target_properties(NullusUiFontAtlasPackingTests PROPERTIES
    FOLDER "Tests/GPU"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ui-font-atlas-packing-tests")
nls_copy_shared_runtime_to_target(NullusUiFontAtlasPackingTests)
add_test(NAME NullusUiFontAtlasPackingTests COMMAND NullusUiFontAtlasPackingTests)
set_tests_properties(NullusUiFontAtlasPackingTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS unit ${_gpu_test_isolation})
set_target_properties(NullusUiFontAtlasGpuTests PROPERTIES
    FOLDER "Tests/GPU"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/ui-font-atlas-gpu-tests")
nls_copy_shared_runtime_to_target(NullusUiFontAtlasGpuTests)
add_test(NAME NullusUiFontAtlasGpuTests COMMAND NullusUiFontAtlasGpuTests)
set_tests_properties(NullusUiFontAtlasGpuTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS gpu ${_gpu_test_isolation})

add_executable(NullusRdgParityTests
    ${_rdg_tests}
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")
target_compile_features(NullusRdgParityTests PRIVATE cxx_std_20)
target_compile_definitions(NullusRdgParityTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
target_link_libraries(NullusRdgParityTests PRIVATE gtest NLS_Engine)
set_target_properties(NullusRdgParityTests PROPERTIES
    FOLDER "Tests/GPU"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/rdg-parity-tests")
nls_copy_shared_runtime_to_target(NullusRdgParityTests)
add_test(NAME NullusRdgParityTests COMMAND NullusRdgParityTests)
set_tests_properties(NullusRdgParityTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "gpu;rdg" ${_gpu_test_isolation})

# Asset compilation, package and source editing tests. The source edit model
# is compiled directly so these tests run without the UI or a GPU.
add_executable(NullusBuildTests
    ${NULLUS_BUILD_TEST_FILES}
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Properties/StructuredAssetEditSession.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Materials/MaterialDocument.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Properties/SourcePropertyDocument.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Undo/EditorUndoService.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Undo/EditorUndoMutationContext.cpp"
    "${CMAKE_SOURCE_DIR}/Project/Editor/Undo/UndoBlobStore.cpp")
target_compile_features(NullusBuildTests PRIVATE cxx_std_20)
target_include_directories(NullusBuildTests PRIVATE
    "${CMAKE_SOURCE_DIR}/Runtime"
    "${CMAKE_SOURCE_DIR}/Runtime/Core"
    "${CMAKE_SOURCE_DIR}/Runtime/Engine"
    "${CMAKE_SOURCE_DIR}/Project/Editor"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
    "${CMAKE_SOURCE_DIR}")
target_compile_definitions(NullusBuildTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    NLS_BUILD_CONFIGURATION="$<CONFIG>")
target_link_libraries(NullusBuildTests PRIVATE gtest NLS_Build lmdb NLS_Animation NLS_UI NLS_VFX NLS_VFXCompiler)
nls_add_meta_generation(NullusBuildTests
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/StructuredAssets"
    "${CMAKE_SOURCE_DIR}/Tests/Fixtures/StructuredAssets/StructuredAssetFixtures.h"
    "${CMAKE_CURRENT_BINARY_DIR}/StructuredAssetGenerated")
set_target_properties(NullusBuildTests PROPERTIES
    FOLDER Tests
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/build-tests")
if(TARGET zstd)
    add_custom_command(TARGET NullusBuildTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:NLS_Build> $<TARGET_FILE_DIR:NullusBuildTests>)
endif()
nls_copy_shared_runtime_to_target(NullusBuildTests)
nls_add_sharded_test(NullusBuildTests 2)
set_tests_properties(NullusBuildTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS "build;packaging")

# This target checks the public UI boundary without Editor or Engine.
add_executable(NullusPropertyControlsTests ${NULLUS_PROPERTY_CONTROL_TEST_FILES})
target_link_libraries(NullusPropertyControlsTests PRIVATE NLS_UI GTest::gtest_main)
set_target_properties(NullusPropertyControlsTests PROPERTIES
    FOLDER "Tests/Boundaries" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
add_test(NAME NullusPropertyControlsTests COMMAND NullusPropertyControlsTests)
set_tests_properties(NullusPropertyControlsTests PROPERTIES
    LABELS "ui;properties;boundary" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

if(NLS_ENABLE_CSHARP_SCRIPTING)
    if(WIN32)
        set(_play_dotnet_command "${CMAKE_SOURCE_DIR}/Tools/RunRepositoryDotnet.cmd" "${NLS_DOTNET_EXECUTABLE}")
    else()
        set(_play_dotnet_command "${CMAKE_SOURCE_DIR}/Tools/RunRepositoryDotnet.sh" "${NLS_DOTNET_EXECUTABLE}")
    endif()
    add_custom_target(NullusPlayManagedFixture
        COMMAND ${_play_dotnet_command} build "${CMAKE_SOURCE_DIR}/Tests/Fixtures/PlayScripts/EngineFixture.csproj"
            -c $<CONFIG> -o "${CMAKE_BINARY_DIR}/play-tests-managed/$<CONFIG>"
            "-p:NullusManagedOutput=${CMAKE_BINARY_DIR}/Managed/$<CONFIG>"
            "-p:BaseIntermediateOutputPath=${CMAKE_BINARY_DIR}/play-tests-managed/engine-obj/$<CONFIG>/"
            --ignore-failed-sources
        COMMAND ${_play_dotnet_command} build "${CMAKE_SOURCE_DIR}/Tests/Fixtures/PlayScripts/PlayFixture.csproj"
            -c $<CONFIG> -o "${CMAKE_BINARY_DIR}/play-tests-managed/$<CONFIG>"
            "-p:NullusManagedOutput=${CMAKE_BINARY_DIR}/Managed/$<CONFIG>"
            "-p:NullusFixtureOutput=${CMAKE_BINARY_DIR}/play-tests-managed/$<CONFIG>"
            "-p:BaseIntermediateOutputPath=${CMAKE_BINARY_DIR}/play-tests-managed/obj/$<CONFIG>/"
            --ignore-failed-sources
        VERBATIM)
    add_dependencies(NullusPlayManagedFixture NLS_Scripting)
    set_target_properties(NullusPlayManagedFixture PROPERTIES FOLDER "Tests/Fixtures/Managed")
    add_dependencies(NullusUnitTests NullusPlayManagedFixture)
endif()
