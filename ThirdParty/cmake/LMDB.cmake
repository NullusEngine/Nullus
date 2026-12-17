# Build glue for ThirdParty/LMDB. The library directory itself stays
# byte-identical to upstream; only this script is Nullus-authored.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../LMDB")
endif()

add_library(lmdb STATIC
    "${NLS_TP_LIB_DIR}/mdb.c"
    "${NLS_TP_LIB_DIR}/midl.c"
    "${NLS_TP_LIB_DIR}/lmdb.h"
    "${NLS_TP_LIB_DIR}/midl.h"
)

target_include_directories(lmdb PUBLIC "${NLS_TP_LIB_DIR}")

if(MSVC)
    target_compile_definitions(lmdb PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(lmdb PRIVATE /wd4172 /wd4333)
endif()

set_target_properties(lmdb PROPERTIES
    FOLDER ThirdParty/LMDB
    POSITION_INDEPENDENT_CODE ON
)


