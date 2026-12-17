# Build glue for ThirdParty/Lua. The library directory itself stays
# byte-identical to upstream; only this script is Nullus-authored.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../Lua")
endif()

set(NLS_LUA_SOURCES
    ${NLS_TP_LIB_DIR}/lapi.c
    ${NLS_TP_LIB_DIR}/lauxlib.c
    ${NLS_TP_LIB_DIR}/lbaselib.c
    ${NLS_TP_LIB_DIR}/lcode.c
    ${NLS_TP_LIB_DIR}/lcorolib.c
    ${NLS_TP_LIB_DIR}/lctype.c
    ${NLS_TP_LIB_DIR}/ldblib.c
    ${NLS_TP_LIB_DIR}/ldebug.c
    ${NLS_TP_LIB_DIR}/ldo.c
    ${NLS_TP_LIB_DIR}/ldump.c
    ${NLS_TP_LIB_DIR}/lfunc.c
    ${NLS_TP_LIB_DIR}/lgc.c
    ${NLS_TP_LIB_DIR}/linit.c
    ${NLS_TP_LIB_DIR}/llex.c
    ${NLS_TP_LIB_DIR}/lmem.c
    ${NLS_TP_LIB_DIR}/loadlib.c
    ${NLS_TP_LIB_DIR}/lobject.c
    ${NLS_TP_LIB_DIR}/lopcodes.c
    ${NLS_TP_LIB_DIR}/lparser.c
    ${NLS_TP_LIB_DIR}/lstate.c
    ${NLS_TP_LIB_DIR}/lstring.c
    ${NLS_TP_LIB_DIR}/lstrlib.c
    ${NLS_TP_LIB_DIR}/ltable.c
    ${NLS_TP_LIB_DIR}/ltablib.c
    ${NLS_TP_LIB_DIR}/ltm.c
    ${NLS_TP_LIB_DIR}/lundump.c
    ${NLS_TP_LIB_DIR}/lvm.c
    ${NLS_TP_LIB_DIR}/lzio.c
    ${NLS_TP_LIB_DIR}/lmathlib.c
    ${NLS_TP_LIB_DIR}/liolib.c
    ${NLS_TP_LIB_DIR}/loslib.c
    ${NLS_TP_LIB_DIR}/lutf8lib.c
)

add_library(NLS_Lua STATIC ${NLS_LUA_SOURCES})
target_include_directories(NLS_Lua PUBLIC ${NLS_TP_LIB_DIR})
target_compile_definitions(NLS_Lua PRIVATE LUA_USE_C89=1)
if(NLS_USE_SHARED_LIBRARY)
    set_target_properties(NLS_Lua PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
set_target_properties(NLS_Lua PROPERTIES FOLDER ${third_party_folder}/Lua)


