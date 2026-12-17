# json (nlohmann): single-header dependency.
#
# Consumers include "Json/json.hpp" (relative to the third-party include root),
# so the legacy folder name is part of the public contract. The fetched archive
# keeps the header at single_include/nlohmann/json.hpp; a facade folder named
# Json/ is created next to it during configure rather than hand-copying headers
# into the tree.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../Json")
endif()

if(NOT TARGET NLS_Json)
    set(_nls_json_header "${NLS_TP_LIB_DIR}/single_include/nlohmann/json.hpp")
    if(NOT EXISTS "${_nls_json_header}")
        set(_nls_json_header "${NLS_TP_LIB_DIR}/json.hpp")
    endif()
    if(NOT EXISTS "${_nls_json_header}")
        message(FATAL_ERROR "json.hpp not found under ${NLS_TP_LIB_DIR}")
    endif()

    # Facade: <include-root>/Json/json.hpp -> fetched header.
    get_filename_component(_nls_src_root "${NLS_TP_LIB_DIR}/.." ABSOLUTE)
    set(_nls_facade "${_nls_src_root}/Json")
    if(NOT EXISTS "${_nls_facade}/json.hpp")
        file(MAKE_DIRECTORY "${_nls_facade}")
        file(COPY_FILE "${_nls_json_header}" "${_nls_facade}/json.hpp")
    endif()

    add_library(NLS_Json INTERFACE)
    target_include_directories(NLS_Json INTERFACE "${_nls_src_root}")
    set_target_properties(NLS_Json PROPERTIES FOLDER ThirdParty/Json)
endif()
