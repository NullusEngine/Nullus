# googletest: the test framework used by NullusUnitTests. Previously taken from
# assimp's contrib submodule; now fetched on its own so tests do not depend on
# a vendor tree that the repository no longer carries.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../googletest")
endif()

if(NOT TARGET gtest)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    set(BUILD_GMOCK ON CACHE BOOL "" FORCE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    add_subdirectory("${NLS_TP_LIB_DIR}" "${CMAKE_BINARY_DIR}/third-party/googletest"
        EXCLUDE_FROM_ALL)

    foreach(_nls_gtest_target gtest gtest_main gmock gmock_main)
        if(TARGET ${_nls_gtest_target})
            set_target_properties(${_nls_gtest_target} PROPERTIES
                FOLDER ThirdParty/googletest)
        endif()
    endforeach()
endif()
