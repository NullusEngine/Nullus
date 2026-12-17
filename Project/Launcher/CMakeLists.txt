# Collect headers and source files
###############################################################################
file(GLOB_RECURSE LAUNCHER_HEAD_FILES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.h
  ${CMAKE_CURRENT_SOURCE_DIR}/*.inl
)
file(GLOB_RECURSE LAUNCHER_SOURCE_FILES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/*.c
)
list(FILTER LAUNCHER_HEAD_FILES EXCLUDE REGEX "/Gen/")
list(FILTER LAUNCHER_SOURCE_FILES EXCLUDE REGEX "/Gen/")
nls_split_project_entry_sources(LAUNCHER_ENTRY_SOURCE LAUNCHER_SOURCE_FILES ${LAUNCHER_SOURCE_FILES})

# Group files in IDEs
###############################################################################
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${LAUNCHER_HEAD_FILES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${LAUNCHER_SOURCE_FILES})
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${LAUNCHER_ENTRY_SOURCE})

add_library(LauncherProject STATIC ${LAUNCHER_SOURCE_FILES} ${LAUNCHER_HEAD_FILES})
add_dependencies(LauncherProject NullusIconAssets)
set_target_properties(LauncherProject PROPERTIES
  FOLDER "Project"
)

target_include_directories(
  LauncherProject
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

target_link_libraries(
  LauncherProject
  PUBLIC
    NLS_Engine
    NLS_UI
    NLS_Scripting
)
nls_target_precompile_headers(LauncherProject "${NLS_ROOT_DIR}/Project/NullusProjectPch.h")
if(MSVC)
  # Keep Debug compile symbols in object files instead of sharing a compiler PDB.
  target_compile_options(LauncherProject PRIVATE "$<$<CONFIG:Debug>:/Z7>")
endif()

add_executable(Launcher ${LAUNCHER_ENTRY_SOURCE})
nls_add_application_icon(Launcher "${NLS_LAUNCHER_APPLICATION_ICON_SOURCE}")
nls_copy_editor_resources_to_target(Launcher)
add_custom_command(TARGET Launcher POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${NLS_ROOT_DIR}/Templates" "$<TARGET_FILE_DIR:Launcher>/Assets/Templates"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:Launcher>/Assets/Launcher"
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Launcher>/Assets/Launcher"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Assets" "$<TARGET_FILE_DIR:Launcher>/Assets/Launcher"
  VERBATIM COMMENT "Copying Nullus project and Launcher UI assets")

# Configure output path
###############################################################################
set_target_properties(Launcher PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${NLS_APP_OUTPUT_PATH}"
)

target_include_directories(
  Launcher
  PRIVATE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)

target_link_libraries(
  Launcher
  PRIVATE
    LauncherProject
)
nls_copy_shared_runtime_to_target(Launcher)

nls_target_precompile_headers(Launcher "${NLS_ROOT_DIR}/Project/NullusProjectPch.h")
