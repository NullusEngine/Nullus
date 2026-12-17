# assimp: built from upstream sources; Nullus only pins importer/exporter subsets.
#
# The importer subset is a first-class build option: FBX is how the engine reads
# character and animation assets, so leaving it unset silently produced an
# assimp that could not open any FBX file.
option(NLS_ENABLE_ASSIMP_FBX_IMPORTER
    "Build assimp's FBX importer (required by the FBX asset pipeline)" ON)
option(NLS_ASSIMP_BUILD_ALL_FORMATS
    "Build every assimp importer and exporter instead of the pinned subset" OFF)

get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../assimp")
endif()
if(NOT TARGET assimp)
    if(MSVC)
        set(_nls_saved_cmake_cxx_flags_debug "${CMAKE_CXX_FLAGS_DEBUG}")
        string(REGEX REPLACE "(^| )/RTC[0-9A-Za-z+-]*" " " CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
    endif()
    set(ASSIMP_BUILD_TESTS OFF)
    set(ASSIMP_INSTALL OFF)
    set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "" FORCE)
    if(NLS_ASSIMP_BUILD_ALL_FORMATS)
        set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT ON CACHE BOOL "default value of all ASSIMP_BUILD_XXX_IMPORTER values" FORCE)
        set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT ON CACHE BOOL "default value of all ASSIMP_BUILD_XXX_EXPORTER values" FORCE)
        set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "Enable FBX file import through Assimp" FORCE)
        set(ASSIMP_NO_EXPORT OFF CACHE BOOL "Disable Assimp's export functionality." FORCE)
    else()
        set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "default value of all ASSIMP_BUILD_XXX_IMPORTER values" FORCE)
        set(ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT OFF CACHE BOOL "default value of all ASSIMP_BUILD_XXX_EXPORTER values" FORCE)
        set(ASSIMP_BUILD_FBX_IMPORTER ${NLS_ENABLE_ASSIMP_FBX_IMPORTER} CACHE BOOL "Enable FBX file import through Assimp" FORCE)
        set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "Enable glTF file import" FORCE)
        set(ASSIMP_BUILD_OBJ_IMPORTER ON CACHE BOOL "Enable OBJ file import" FORCE)
        set(ASSIMP_NO_EXPORT ON CACHE BOOL "Disable Assimp's export functionality." FORCE)
    endif()
    set(BUILD_SHARED_LIBS  ${NLS_USE_SHARED_LIBRARY})
    add_subdirectory("${NLS_TP_LIB_DIR}" "${CMAKE_BINARY_DIR}/third-party/assimp" EXCLUDE_FROM_ALL)
    if(MSVC)
        set(CMAKE_CXX_FLAGS_DEBUG "${_nls_saved_cmake_cxx_flags_debug}")
    endif()
    if(APPLE)
        set_source_files_properties(
            ${CMAKE_CURRENT_SOURCE_DIR}/assimp/contrib/zip/src/zip.c
            PROPERTIES COMPILE_OPTIONS "-Wno-shorten-64-to-32"
        )
        # assimp's bundled zlib assumes legacy Mac fdopen behavior and may
        # redefine fdopen to NULL on modern Apple toolchains. Keep the symbol
        # defined as itself so the fallback macro path stays disabled.
        if(TARGET zlibstatic)
            target_compile_definitions(zlibstatic PRIVATE "fdopen=fdopen")
        endif()
        if(TARGET assimp)
            target_compile_definitions(assimp PRIVATE "fdopen=fdopen")
        endif()
    endif()
    set_target_properties(assimp PROPERTIES FOLDER ${third_party_folder}/assimp)
    nls_configure_shared_runtime_output(assimp)
    if(MSVC)
        target_compile_options(assimp PRIVATE
            "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:CXX>>:/O2>"
            "$<$<COMPILE_LANGUAGE:CXX>:/EHsc>"
        )
    endif()
    if(TARGET UpdateAssimpLibsDebugSymbolsAndDLLs)
    set_target_properties(UpdateAssimpLibsDebugSymbolsAndDLLs PROPERTIES FOLDER ${third_party_folder}/assimp)
    endif()
    if(TARGET zlibstatic)
    set_target_properties(zlibstatic PROPERTIES FOLDER ${third_party_folder}/assimp)
    endif()
endif()
