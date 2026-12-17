# Build glue for ThirdParty/miniaudio. The library directory itself stays
# byte-identical to upstream; only this script is Nullus-authored.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../miniaudio")
endif()

add_library(NLS_Miniaudio STATIC "${CMAKE_CURRENT_LIST_DIR}/miniaudio_impl.c")
target_include_directories(NLS_Miniaudio PUBLIC "${NLS_TP_LIB_DIR}")
set_target_properties(NLS_Miniaudio PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER ThirdParty)
if(WIN32)
    target_link_libraries(NLS_Miniaudio PUBLIC winmm ole32)
elseif(APPLE)
    target_link_libraries(NLS_Miniaudio PUBLIC "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation")
else()
    target_link_libraries(NLS_Miniaudio PUBLIC ${CMAKE_DL_LIBS} pthread m)
endif()



