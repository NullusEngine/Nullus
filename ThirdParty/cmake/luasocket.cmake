# luasocket: compiled from upstream sources for the LuaPanda debug adapter only.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../LuaSocket")
endif()

if(NLS_ENABLE_LUA_SCRIPTING AND TARGET NLS_Lua AND NOT TARGET NLS_LuaSocket)
    set(NLS_LUASOCKET_SOURCES
        "${NLS_TP_LIB_DIR}/src/luasocket.c"
        "${NLS_TP_LIB_DIR}/src/timeout.c"
        "${NLS_TP_LIB_DIR}/src/buffer.c"
        "${NLS_TP_LIB_DIR}/src/io.c"
        "${NLS_TP_LIB_DIR}/src/auxiliar.c"
        "${NLS_TP_LIB_DIR}/src/compat.c"
        "${NLS_TP_LIB_DIR}/src/options.c"
        "${NLS_TP_LIB_DIR}/src/inet.c"
        "${NLS_TP_LIB_DIR}/src/except.c"
        "${NLS_TP_LIB_DIR}/src/select.c"
        "${NLS_TP_LIB_DIR}/src/tcp.c"
        "${NLS_TP_LIB_DIR}/src/udp.c")
    if(WIN32)
        list(APPEND NLS_LUASOCKET_SOURCES "${NLS_TP_LIB_DIR}/src/wsocket.c")
    else()
        list(APPEND NLS_LUASOCKET_SOURCES "${NLS_TP_LIB_DIR}/src/usocket.c")
    endif()
    add_library(NLS_LuaSocket STATIC ${NLS_LUASOCKET_SOURCES})
    target_include_directories(NLS_LuaSocket PUBLIC
        "${NLS_TP_LIB_DIR}/src"
        "${NLS_TP_LIB_DIR}/../Lua/src")
    target_compile_definitions(NLS_LuaSocket PRIVATE LUASOCKET_API=)
    target_link_libraries(NLS_LuaSocket PUBLIC NLS_Lua)
    if(WIN32)
        target_link_libraries(NLS_LuaSocket PUBLIC ws2_32)
    else()
        target_link_libraries(NLS_LuaSocket PUBLIC ${CMAKE_DL_LIBS})
    endif()
    if(NLS_USE_SHARED_LIBRARY)
        set_target_properties(NLS_LuaSocket PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    set_target_properties(NLS_LuaSocket PROPERTIES FOLDER ThirdParty/LuaSocket)
endif()
