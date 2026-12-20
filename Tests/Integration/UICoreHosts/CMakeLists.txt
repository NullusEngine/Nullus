# Two separate executables that exercise the same shared core from the two hosts.
#
# They are deliberately separate targets rather than one program with a flag: the claim under test
# is that the editor and the runtime each drive the core independently and still get the same
# result, and a single binary choosing a host at runtime would not demonstrate that.
#
# Neither target links ImGui. If the core ever grew an ImGui dependency, linking here would fail
# rather than the dependency going unnoticed until an editor build.

function(nls_add_ui_host_demo target_name)
    add_executable(${target_name} ${ARGN})
    target_compile_features(${target_name} PRIVATE cxx_std_20)

    target_include_directories(${target_name} PRIVATE
        ${CMAKE_SOURCE_DIR}/Runtime
        ${CMAKE_SOURCE_DIR}/Runtime/Base
        ${CMAKE_SOURCE_DIR}/Runtime/Math
        ${CMAKE_SOURCE_DIR}/Runtime/Engine
        ${CMAKE_SOURCE_DIR}/Runtime/UI
        ${CMAKE_SOURCE_DIR}/Runtime/Rendering
    )

    # The shared atlas resolves its font relative to the working directory, which for these checks is
    # the build tree rather than the install root. Hand the checks the engine font's real location so a
    # glyph-expansion assertion measures expansion instead of the absence of a font.
    target_compile_definitions(${target_name} PRIVATE
        NLS_UI_DEMO_FONT_PATH="${CMAKE_SOURCE_DIR}/App/Assets/Engine/Fonts/Ruda-Bold.ttf")

    target_link_libraries(${target_name} PRIVATE
        NLS_UI
        NLS_Engine
        NLS_Render
        NLS_Base
    )

    set_target_properties(${target_name} PROPERTIES FOLDER Tests/Integration/UICoreHosts)

    # Copy the runtime DLLs beside the executable. Without this the demos only run in a tree someone
    # has hand-populated, so a clean build would report a passing target that fails as a test -- the
    # worst kind of green.
    nls_copy_shared_runtime_to_target(${target_name})
endfunction()

# IMGUI core parity tests. These link NLS_UI and exercise the Event/GUIState/GUIClip/GUIStyle surface
# contract without a window, so a later GUIView host can depend on it without owning these tests.
nls_test_sources(_sources Unit/UI/Core)
add_executable(NullusIMGUICoreTests ${_sources} "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")
target_compile_features(NullusIMGUICoreTests PRIVATE cxx_std_20)
target_include_directories(NullusIMGUICoreTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime
    ${CMAKE_SOURCE_DIR}/Runtime/Base
    ${CMAKE_SOURCE_DIR}/Runtime/Math
    ${CMAKE_SOURCE_DIR}/Runtime/Engine
    ${CMAKE_SOURCE_DIR}/Runtime/UI
    ${CMAKE_SOURCE_DIR}/Runtime/Rendering
)
# The atlas suites resolve the engine font from the repository root and write
# their temporary baked artifacts under the build tree.
target_compile_definitions(NullusIMGUICoreTests PRIVATE
    NLS_ROOT_DIR="${CMAKE_SOURCE_DIR}"
    NLS_BUILD_DIR="${CMAKE_BINARY_DIR}"
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>)
# Shares NullusTestMain with the other suites: it stops the worker threads before main returns, so
# static destruction does not run while a pool thread can still lock a destroyed mutex.
target_link_libraries(NullusIMGUICoreTests PRIVATE NLS_UI NLS_Engine NLS_Render GTest::gtest)
set_target_properties(NullusIMGUICoreTests PROPERTIES FOLDER Tests/Integration/UICoreHosts RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
nls_copy_shared_runtime_to_target(NullusIMGUICoreTests)
add_test(NAME NullusIMGUICoreTests COMMAND NullusIMGUICoreTests)
set_tests_properties(NullusIMGUICoreTests PROPERTIES LABELS "ui;imgui;core" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

nls_add_ui_host_demo(NullusUICoreRuntimeHostDemo RuntimeHostDemo.cpp)
nls_add_ui_host_demo(NullusUICoreEditorHostDemo EditorHostDemo.cpp)

if(WIN32)
    nls_test_sources(_sources Unit/Platform/IME)
    add_executable(NullusImePositionTests ${_sources})
    target_compile_features(NullusImePositionTests PRIVATE cxx_std_20)
    target_include_directories(NullusImePositionTests PRIVATE ${CMAKE_SOURCE_DIR}/Runtime)
    target_link_libraries(NullusImePositionTests PRIVATE NLS_UI NLS_Platform NLS_Input GTest::gtest_main imm32 user32)
    set_target_properties(NullusImePositionTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
    nls_copy_shared_runtime_to_target(NullusImePositionTests)
    add_test(NAME NullusImePositionTests COMMAND NullusImePositionTests)
    set_tests_properties(NullusImePositionTests PROPERTIES LABELS "ui;input;ime;win32")
endif()

# The editor-side panel host, checked without a window.
#
# This one does link EditorProject, unlike the two above: CorePanelHost lives there, and it is the layer that
# connected keyboard routing to the panels while silently failing to deliver it. The two host demos drive the
# core directly and never went through this layer, so neither would have caught it.
add_executable(NullusUICorePanelHostDemo
    CorePanelHostDemo.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/UI/CorePanelHost.cpp)
target_compile_features(NullusUICorePanelHostDemo PRIVATE cxx_std_20)
target_include_directories(NullusUICorePanelHostDemo PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime
    ${CMAKE_SOURCE_DIR}/Runtime/Base
    ${CMAKE_SOURCE_DIR}/Runtime/Math
    ${CMAKE_SOURCE_DIR}/Runtime/Engine
    ${CMAKE_SOURCE_DIR}/Runtime/UI
    ${CMAKE_SOURCE_DIR}/Runtime/Rendering
    ${CMAKE_SOURCE_DIR}/Project/Editor
    ${CMAKE_SOURCE_DIR}/Runtime/Core/Gen
)
target_compile_definitions(NullusUICorePanelHostDemo PRIVATE
    NLS_UI_DEMO_FONT_PATH="${CMAKE_SOURCE_DIR}/App/Assets/Engine/Fonts/Ruda-Bold.ttf")
target_link_libraries(NullusUICorePanelHostDemo PRIVATE
    NLS_UI
    NLS_Base
)
set_target_properties(NullusUICorePanelHostDemo PROPERTIES FOLDER Tests/Integration/UICoreHosts)
nls_copy_shared_runtime_to_target(NullusUICorePanelHostDemo)
add_test(NAME NullusUICorePanelHostDemo COMMAND NullusUICorePanelHostDemo)

# Exercise editor registration, icon resolution and cross-frame input on the production canvas.
add_executable(NullusEditorIconBrowserTests
    EditorUiFrameCacheTests.cpp
    IconBrowserPanelTests.cpp
    PanelHostTests.cpp
    HierarchyTreeStateTests.cpp)
add_dependencies(NullusEditorIconBrowserTests NullusIconAssets)
target_compile_features(NullusEditorIconBrowserTests PRIVATE cxx_std_20)
target_include_directories(NullusEditorIconBrowserTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime ${CMAKE_SOURCE_DIR}/Project/Editor/Gen)
target_link_libraries(NullusEditorIconBrowserTests PRIVATE
    gtest_main EditorProject NLS_UI NLS_Input NLS_Platform NLS_Render)
set_target_properties(NullusEditorIconBrowserTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
nls_copy_shared_runtime_to_target(NullusEditorIconBrowserTests)
add_test(NAME NullusEditorIconBrowserTests COMMAND NullusEditorIconBrowserTests)

# The panel-host suite owns PanelsManager and EditorViewHost, the layer that maps the dock tree onto
# the panels. It is a target of its own so a host regression is reported by a buildable suite: the
# icon-browser target above also compiles in-flight console/icon modules, and a change there must not
# take the host checks down with it.
add_executable(NullusEditorViewHostTests
    EditorViewHostLayoutTests.cpp
    PanelDockingTests.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/Settings/EditorPrefs.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/UI/PanelDocking.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/Core/EditorStyle.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/Core/PanelsManager.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/UI/EditorViewHost.cpp)
add_dependencies(NullusEditorViewHostTests NullusIconAssets)
target_compile_features(NullusEditorViewHostTests PRIVATE cxx_std_20)
target_include_directories(NullusEditorViewHostTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime ${CMAKE_SOURCE_DIR}/Project/Editor)
target_link_libraries(NullusEditorViewHostTests PRIVATE gtest_main NLS_Base NLS_UI NLS_Input NLS_Platform NLS_Render NLS_Core)
set_target_properties(NullusEditorViewHostTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
nls_copy_shared_runtime_to_target(NullusEditorViewHostTests)
add_test(NAME NullusEditorViewHostTests COMMAND NullusEditorViewHostTests)
set_tests_properties(NullusEditorViewHostTests PROPERTIES LABELS "ui;editor;layout")

# The global asset drag is header-coupled to the editor payload, whose includes reach engine
# generated headers. A focused target links NLS_Engine for those include directories instead of
# pulling the whole editor unit-test binary.
add_executable(NullusEditorDragAndDropTests
    EditorDragAndDropTests.cpp
    ${CMAKE_SOURCE_DIR}/Project/Editor/UI/EditorDragAndDrop.cpp)
target_compile_features(NullusEditorDragAndDropTests PRIVATE cxx_std_20)
target_include_directories(NullusEditorDragAndDropTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime ${CMAKE_SOURCE_DIR}/Project/Editor
    ${CMAKE_SOURCE_DIR}/Project/Editor/Gen)
target_link_libraries(NullusEditorDragAndDropTests PRIVATE
    gtest_main NLS_Base NLS_UI NLS_Input NLS_Platform NLS_Render NLS_Engine)
set_target_properties(NullusEditorDragAndDropTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
nls_copy_shared_runtime_to_target(NullusEditorDragAndDropTests)
add_test(NAME NullusEditorDragAndDropTests COMMAND NullusEditorDragAndDropTests)
set_tests_properties(NullusEditorDragAndDropTests PROPERTIES LABELS "ui;editor;drag")

# Both demos are checks, not samples: they exit non-zero when the shared core stops producing the
# geometry they expect, so they can run unattended.
add_test(NAME NullusUICoreRuntimeHostDemo COMMAND NullusUICoreRuntimeHostDemo)
add_test(NAME NullusUICoreEditorHostDemo COMMAND NullusUICoreEditorHostDemo)

# Compile the production numeric semantics directly: this check needs no editor,
# engine DLLs, graphics device or ImGui context.
add_executable(NullusUICoreNumericFieldTests
    NumericFieldTests.cpp
    ${CMAKE_SOURCE_DIR}/Runtime/UI/Controls/NumericExpression.cpp
    ${CMAKE_SOURCE_DIR}/Runtime/UI/Controls/NumericField.cpp)
target_compile_features(NullusUICoreNumericFieldTests PRIVATE cxx_std_20)
target_compile_definitions(NullusUICoreNumericFieldTests PRIVATE NLS_UI_EXPORT)
target_include_directories(NullusUICoreNumericFieldTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime
    ${CMAKE_SOURCE_DIR}/Runtime/Base)
target_link_libraries(NullusUICoreNumericFieldTests PRIVATE gtest_main)
set_target_properties(NullusUICoreNumericFieldTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
add_test(NAME NullusUICoreNumericFieldTests COMMAND NullusUICoreNumericFieldTests)

# Keep the control and Yoga checks on the same CPU-only UI implementation as the runtime.
nls_test_sources(_sources Unit/UI/Controls)
add_executable(NullusUIControlTests ${_sources})
target_compile_features(NullusUIControlTests PRIVATE cxx_std_20)
target_include_directories(NullusUIControlTests PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime
    ${CMAKE_SOURCE_DIR}/Runtime/Base
    ${CMAKE_SOURCE_DIR}/Runtime/Math
    ${CMAKE_SOURCE_DIR}/Runtime/UI
    ${CMAKE_SOURCE_DIR}/Runtime/Core
    ${NLS_ThirdParty_INCLUDE_DIR})
target_link_libraries(NullusUIControlTests PRIVATE gtest_main NLS_UI NLS_Math NLS_Base NLS_Core)
set_target_properties(NullusUIControlTests PROPERTIES FOLDER Tests/Integration/UICoreHosts)
nls_copy_shared_runtime_to_target(NullusUIControlTests)
add_test(NAME NullusUIControlTests COMMAND NullusUIControlTests)

# Numeric semantics are covered by NullusUICoreNumericFieldTests against the retained NumericField, and the
# editor-side property fields by NullusEditorIconBrowserTests. The ImGui control host this block compiled is gone.

# T1 Router Parity Spike.
#
# Drives both routers (NLS::UI::Core and NLS::Engine::UI::UIInputRouter) through the same
# capabilities and reports, per capability, whether their answers agree. It links the engine and
# core DLLs but no ImGui: the decision it feeds (merge vs coexist) must not depend on the legacy
# layer. Deliberately separate from the aggregate unit-test target so the spike's conclusions stay
# readable and its dependencies stay narrow.
add_executable(NullusUIRouterParitySpike
    UIRouterParitySpike.cpp
    ${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp)
target_compile_features(NullusUIRouterParitySpike PRIVATE cxx_std_20)
target_include_directories(NullusUIRouterParitySpike PRIVATE
    ${CMAKE_SOURCE_DIR}/Runtime
    ${CMAKE_SOURCE_DIR}/Runtime/Base
    ${CMAKE_SOURCE_DIR}/Runtime/Math
    ${CMAKE_SOURCE_DIR}/Runtime/Engine
    ${CMAKE_SOURCE_DIR}/Runtime/UI
    ${CMAKE_SOURCE_DIR}/Runtime/Rendering
)
target_link_libraries(NullusUIRouterParitySpike PRIVATE
    NLS_UI
    NLS_Engine
    NLS_Render
    NLS_Base
    gtest_main)
nls_configure_test_target(NullusUIRouterParitySpike NO_WHOLE_ARCHIVE)
add_test(NAME NullusUIRouterParitySpike COMMAND NullusUIRouterParitySpike)
set_tests_properties(NullusUIRouterParitySpike PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" LABELS "ui;router;spike;parity")
