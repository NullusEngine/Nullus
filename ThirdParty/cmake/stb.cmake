# stb: single-header set. Consumers include <stb/stb_image.h>, so the fetched
# sources get a stb/ facade folder at the include root.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../stb")
endif()

if(NOT TARGET NLS_Stb)
    set(_nls_src_root "${NLS_TP_LIB_DIR}")
    add_library(NLS_Stb INTERFACE)
    target_include_directories(NLS_Stb INTERFACE "${_nls_src_root}")
    set_target_properties(NLS_Stb PROPERTIES FOLDER ThirdParty/stb)
endif()
