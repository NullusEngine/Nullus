# monocypher: two translation units plus headers, unmodified upstream sources.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../monocypher")
endif()

if(NOT TARGET NLS_Crypto)
    add_library(NLS_Crypto STATIC
        "${NLS_TP_LIB_DIR}/monocypher.c"
        "${NLS_TP_LIB_DIR}/optional/monocypher-ed25519.c")
    target_include_directories(NLS_Crypto PUBLIC "${NLS_TP_LIB_DIR}" "${NLS_TP_LIB_DIR}/optional")
    set_target_properties(NLS_Crypto PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        FOLDER ThirdParty/monocypher)
endif()
