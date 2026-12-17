# Build glue for ThirdParty/meshoptimizer. The library directory itself stays
# byte-identical to upstream; only this script is Nullus-authored.
get_property(NLS_TP_DIR_VALUE GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
if(NLS_TP_DIR_VALUE)
    set(NLS_TP_LIB_DIR "${NLS_TP_DIR_VALUE}")
endif()
if(NOT NLS_TP_LIB_DIR)
    set(NLS_TP_LIB_DIR "${CMAKE_CURRENT_LIST_DIR}/../meshoptimizer")
endif()

add_library(meshoptimizer STATIC
    "${NLS_TP_LIB_DIR}/src/meshoptimizer.h"
    "${NLS_TP_LIB_DIR}/src/simplifier.cpp"
)

target_include_directories(meshoptimizer PUBLIC
    $<BUILD_INTERFACE:${NLS_TP_LIB_DIR}/src>
)
target_compile_features(meshoptimizer PUBLIC cxx_std_11)
set_target_properties(meshoptimizer PROPERTIES
    FOLDER "ThirdParty/meshoptimizer"
    POSITION_INDEPENDENT_CODE ON
)


