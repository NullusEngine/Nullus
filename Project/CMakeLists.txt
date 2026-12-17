function(nls_split_project_entry_sources OUT_ENTRY_SOURCE OUT_LIBRARY_SOURCES)
    set(_entry_sources)
    set(_library_sources)

    foreach(_source IN LISTS ARGN)
        set(_is_entry_source FALSE)
        if(_source MATCHES "\\.(c|cc|cpp|cxx)$")
            file(STRINGS "${_source}" _main_matches
                REGEX "^[ \t]*(int|auto)[ \t]+([A-Za-z_][A-Za-z0-9_]*[ \t]+)*(main|wWinMain|WinMain)[ \t]*\\("
                LIMIT_COUNT 1
            )
            if(_main_matches)
                set(_is_entry_source TRUE)
            endif()
        endif()

        if(_is_entry_source)
            list(APPEND _entry_sources "${_source}")
        else()
            list(APPEND _library_sources "${_source}")
        endif()
    endforeach()

    list(LENGTH _entry_sources _entry_source_count)
    if(NOT _entry_source_count EQUAL 1)
        message(FATAL_ERROR "Expected exactly one executable entry source, found ${_entry_source_count}.")
    endif()

    # Source globs track additions and removals. Moving main between existing
    # files also changes the current entry, so only that file needs watching.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_entry_sources}")
    set(${OUT_ENTRY_SOURCE} ${_entry_sources} PARENT_SCOPE)
    set(${OUT_LIBRARY_SOURCES} ${_library_sources} PARENT_SCOPE)
endfunction()

# The Editor and Launcher consume the same manifest-generated icon assets. Define
# this before either target so each project can depend on the generated files.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(_nls_icon_manifest "${NLS_ROOT_DIR}/Tools/Icons/icons.manifest.json")
set(_nls_icon_baker "${NLS_ROOT_DIR}/Tools/Icons/iconbaker.py")
set(_nls_icon_source_root "${NLS_ROOT_DIR}/Tools/Icons/Source")
set(_nls_icon_asset_root "${NLS_ROOT_DIR}/App/Assets/Editor/Icons")
set(_nls_editor_icon_generated_root "${NLS_ROOT_DIR}/Project/Editor/Icons/Generated")
set(_nls_launcher_icon_generated_root "${NLS_ROOT_DIR}/Project/Launcher/Gen")
file(SHA256 "${_nls_icon_manifest}" _manifest_hash)
file(SHA256 "${_nls_icon_baker}" _baker_hash)
set(_atlas_inputs "${_manifest_hash}:${_baker_hash}:${Python3_EXECUTABLE}:${Python3_VERSION}")
if(NOT NLS_ICON_ATLAS_INPUTS STREQUAL _atlas_inputs OR NOT DEFINED NLS_ICON_ATLAS_PAGE_COUNT)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${_nls_icon_baker}" --atlas-page-count
        WORKING_DIRECTORY "${NLS_ROOT_DIR}"
        RESULT_VARIABLE _nls_icon_atlas_query_result
        OUTPUT_VARIABLE _nls_icon_atlas_page_count
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _nls_icon_atlas_query_result STREQUAL "0" OR NOT _nls_icon_atlas_page_count MATCHES "^[0-9]+$")
        message(FATAL_ERROR "Failed to query IconBaker atlas outputs")
    endif()
    set(NLS_ICON_ATLAS_PAGE_COUNT "${_nls_icon_atlas_page_count}" CACHE INTERNAL "Icon atlas output count")
    set(NLS_ICON_ATLAS_INPUTS "${_atlas_inputs}" CACHE INTERNAL "Inputs to the atlas layout query")
endif()
file(GLOB_RECURSE _nls_icon_sources CONFIGURE_DEPENDS
    "${_nls_icon_source_root}/*.svg")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_nls_icon_manifest}" "${_nls_icon_baker}")

file(READ "${_nls_icon_manifest}" _nls_icon_manifest_json)
string(JSON _nls_icon_count LENGTH "${_nls_icon_manifest_json}" icons)
set(_nls_icon_outputs
    "${_nls_editor_icon_generated_root}/IconAtlas.generated.cpp"
    "${_nls_editor_icon_generated_root}/IconAtlas.generated.h"
    "${_nls_editor_icon_generated_root}/IconCatalog.generated.cpp"
    "${_nls_editor_icon_generated_root}/IconCatalogGenerated.h"
    "${_nls_editor_icon_generated_root}/IconIds.generated.h"
    "${_nls_editor_icon_generated_root}/IconResources.generated.cpp"
    "${_nls_launcher_icon_generated_root}/LauncherIconIds.generated.h")
set(_nls_launcher_application_icon_source "")
if(NLS_ICON_ATLAS_PAGE_COUNT GREATER 0)
    math(EXPR _nls_icon_atlas_last "${NLS_ICON_ATLAS_PAGE_COUNT} - 1")
    foreach(_nls_icon_atlas_index RANGE 0 ${_nls_icon_atlas_last})
        list(APPEND _nls_icon_outputs
            "${_nls_icon_asset_root}/editor-icons-atlas-${_nls_icon_atlas_index}.png")
    endforeach()
endif()
if(_nls_icon_count GREATER 0)
    math(EXPR _nls_icon_last "${_nls_icon_count} - 1")
    foreach(_nls_icon_index RANGE 0 ${_nls_icon_last})
        string(JSON _nls_icon GET "${_nls_icon_manifest_json}" icons ${_nls_icon_index})
        string(JSON _nls_icon_kind GET "${_nls_icon}" kind)
        if(_nls_icon_kind STREQUAL "monochrome" OR _nls_icon_kind STREQUAL "color")
            string(JSON _nls_icon_module GET "${_nls_icon}" module)
            string(JSON _nls_icon_id GET "${_nls_icon}" id)
            string(JSON _nls_icon_source GET "${_nls_icon}" source)
            get_filename_component(_nls_icon_source_path
                "${_nls_icon_source_root}/${_nls_icon_source}" ABSOLUTE)
            list(APPEND _nls_icon_sources "${_nls_icon_source_path}")
            if(_nls_icon_id STREQUAL "launcher.icon.brand.mark")
                set(_nls_launcher_application_icon_source "${_nls_icon_source_path}")
            endif()
            string(JSON _nls_icon_size_count LENGTH "${_nls_icon}" sizes)
            if(_nls_icon_module STREQUAL "editor")
                string(REGEX REPLACE "^editor[.]icon[.]" "" _nls_icon_file_stem "${_nls_icon_id}")
            elseif(_nls_icon_module STREQUAL "launcher")
                string(REGEX REPLACE "^launcher[.]icon[.]" "launcher-" _nls_icon_file_stem "${_nls_icon_id}")
            else()
                message(FATAL_ERROR "Unknown icon module '${_nls_icon_module}' for ${_nls_icon_id}")
            endif()
            string(REPLACE "." "-" _nls_icon_file_stem "${_nls_icon_file_stem}")
            math(EXPR _nls_icon_size_last "${_nls_icon_size_count} - 1")
            foreach(_nls_icon_size_index RANGE 0 ${_nls_icon_size_last})
                string(JSON _nls_icon_size GET "${_nls_icon}" sizes ${_nls_icon_size_index})
                list(APPEND _nls_icon_outputs
                    "${_nls_icon_asset_root}/${_nls_icon_file_stem}@${_nls_icon_size}.png")
            endforeach()
        endif()
    endforeach()
endif()
if(NOT _nls_launcher_application_icon_source OR NOT EXISTS "${_nls_launcher_application_icon_source}")
    message(FATAL_ERROR "Launcher application icon source is missing from the icon manifest")
endif()
set(NLS_LAUNCHER_APPLICATION_ICON_SOURCE "${_nls_launcher_application_icon_source}")
list(REMOVE_DUPLICATES _nls_icon_outputs)
set(_nls_icon_stamp "${CMAKE_CURRENT_BINARY_DIR}/nullus-icon-assets.stamp")
add_custom_command(
    OUTPUT "${_nls_icon_stamp}"
    BYPRODUCTS ${_nls_icon_outputs}
    COMMAND "${Python3_EXECUTABLE}" "${_nls_icon_baker}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${_nls_icon_stamp}"
    DEPENDS "${_nls_icon_baker}" "${_nls_icon_manifest}" ${_nls_icon_sources}
    WORKING_DIRECTORY "${NLS_ROOT_DIR}"
    COMMENT "Generating Editor and Launcher icon assets"
    VERBATIM)
add_custom_target(NullusIconAssets DEPENDS "${_nls_icon_stamp}")

add_subdirectory("Launcher")
set_target_properties(Launcher PROPERTIES FOLDER "Project")
add_subdirectory("Game")
set_target_properties(Game PROPERTIES FOLDER "Project")
add_subdirectory("Editor")
set_target_properties(Editor PROPERTIES FOLDER "Project")
