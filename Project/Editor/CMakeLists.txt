# 收集头文件和源文件
###############################################################################
file(GLOB_RECURSE EDITOR_HEAD_FILES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.h
  ${CMAKE_CURRENT_SOURCE_DIR}/*.inl
)
file(GLOB_RECURSE EDITOR_SOURCE_FILES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/*.c
)

if(APPLE)
  file(GLOB_RECURSE EDITOR_OBJCXX_SOURCE_FILES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/*.mm
  )
  list(APPEND EDITOR_SOURCE_FILES ${EDITOR_OBJCXX_SOURCE_FILES})
endif()

list(FILTER EDITOR_HEAD_FILES EXCLUDE REGEX "/Gen/")
list(FILTER EDITOR_SOURCE_FILES EXCLUDE REGEX "/Gen/")
nls_split_project_entry_sources(EDITOR_ENTRY_SOURCE EDITOR_SOURCE_FILES ${EDITOR_SOURCE_FILES})

# 对文件进行分组
###############################################################################
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${EDITOR_HEAD_FILES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${EDITOR_SOURCE_FILES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${EDITOR_ENTRY_SOURCE})

add_library(EditorProject STATIC ${EDITOR_HEAD_FILES} ${EDITOR_SOURCE_FILES})
add_dependencies(EditorProject NullusIconAssets)
# The automation protocol uses the adopted Ed25519 implementation. Its sources
# and include path are owned by the unified third-party target (NLS_Crypto), so
# the Editor links it instead of recompiling a private copy.
set_target_properties(EditorProject PROPERTIES
  FOLDER "Project"
)

target_include_directories(
  EditorProject
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${NLS_ROOT_DIR}>
)
# InputAction.h reaches reflection code that needs InputAction.generated.h, which lives in
# Runtime/Input/Gen. EditorProject does not link NLS_Input (whose include directories are
# PRIVATE), so that generated directory has to be added here.
target_include_directories(
  EditorProject
  PRIVATE
    $<BUILD_INTERFACE:${NLS_ROOT_DIR}/Runtime/Input/Gen>
)

target_link_libraries(
  EditorProject
  PUBLIC
    NLS_Engine
    NLS_UI
    NLS_Scripting
    NLS_Plugins
    NLS_Packages
    NLS_VFXCompiler
    NLS_MaterialCompiler
    NLS_Build
  PRIVATE
    NLS_Crypto
    DirectXTex::DirectXTex
    NLS_StaticMeshBuild
)


# The shared UI core. It is linked so the editor can drive the same VisualElement tree, layout and
# snapshot the runtime drives; without it the editor could not exercise the shared path at all.
# The dependency is one-directional: the core knows nothing about the editor.
if(TARGET NLS_UI)
  target_link_libraries(EditorProject PUBLIC NLS_UI)
endif()

nls_target_precompile_headers(EditorProject "${NLS_ROOT_DIR}/Project/NullusProjectPch.h")

if(APPLE)
  target_link_libraries(EditorProject PUBLIC "-framework CoreServices" "-framework Metal" proc)
endif()

if(WIN32)
  target_link_libraries(EditorProject PUBLIC Comctl32 bcrypt ws2_32)
endif()

nls_add_meta_generation(EditorProject "${CMAKE_CURRENT_SOURCE_DIR}" "${EDITOR_HEAD_FILES}" "")

add_executable(Editor ${EDITOR_ENTRY_SOURCE})
nls_add_application_icon(Editor)
nls_copy_editor_resources_to_target(Editor)
nls_copy_script_api_to_target(Editor)
nls_copy_tracy_tools_to_target(Editor)

# 指定输出路径
###############################################################################
set_target_properties(Editor PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NLS_APP_OUTPUT_PATH}"
)

# 设置包含路径
###############################################################################
target_include_directories(
  Editor
  PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

target_link_libraries(Editor PRIVATE EditorProject)
nls_attach_source_plugins(Editor Editor)
if(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(Editor PRIVATE Threads::Threads)
endif()
nls_copy_shared_runtime_to_target(Editor)

nls_target_precompile_headers(Editor "${NLS_ROOT_DIR}/Project/NullusProjectPch.h")
