# nanosvg: header-only; consumers include <nanosvg.h>/<nanosvgrast.h>.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../nanosvg")
endif()

if(NOT TARGET NLS_NanoSvg)
    add_library(NLS_NanoSvg INTERFACE)
    target_include_directories(NLS_NanoSvg INTERFACE "${NLS_TP_LIB_DIR}")
    set_target_properties(NLS_NanoSvg PROPERTIES FOLDER ThirdParty/nanosvg)
endif()
