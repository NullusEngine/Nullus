file(GLOB_RECURSE NULLUS_PERFORMANCE_TEST_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/Engine/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Engine/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/Engine/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Engine/*.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Engine/*.inl"
)

# Exclude DX12 tests on non-Windows platforms
if(NOT WIN32)
    list(FILTER NULLUS_PERFORMANCE_TEST_FILES EXCLUDE REGEX "[/\\\\]DX12.*\\.cpp$")
endif()

set(NULLUS_PERFORMANCE_TEST_C_FILES ${NULLUS_PERFORMANCE_TEST_FILES})
list(FILTER NULLUS_PERFORMANCE_TEST_C_FILES INCLUDE REGEX "\\.c$")
if(NULLUS_PERFORMANCE_TEST_C_FILES)
    set_source_files_properties(${NULLUS_PERFORMANCE_TEST_C_FILES} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
endif()

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${NULLUS_PERFORMANCE_TEST_FILES})
source_group("Test Infrastructure" FILES "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp")

add_executable(NullusPerformanceTests
    ${NULLUS_PERFORMANCE_TEST_FILES}
    "${CMAKE_SOURCE_DIR}/Tests/Support/NullusTestMain.cpp"
)

nls_configure_test_target(NullusPerformanceTests)

add_test(NAME NullusPerformanceTests COMMAND NullusPerformanceTests)
set_tests_properties(NullusPerformanceTests PROPERTIES
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    LABELS performance
)

# Built only when NLS_BUILD_PERFORMANCE_TESTS is enabled.
add_executable(NullusPhysicsBenchmark "${CMAKE_SOURCE_DIR}/Tests/Performance/Physics/PhysicsBenchmark.cpp")
target_compile_features(NullusPhysicsBenchmark PRIVATE cxx_std_20)
target_include_directories(NullusPhysicsBenchmark PRIVATE "${CMAKE_SOURCE_DIR}/Runtime")
target_link_libraries(NullusPhysicsBenchmark PRIVATE NLS_Physics)
target_compile_definitions(NullusPhysicsBenchmark PRIVATE NLS_PHYSICS_BENCH_CONFIG="$<CONFIG>")
if(WIN32)
    target_link_libraries(NullusPhysicsBenchmark PRIVATE Psapi)
endif()
set_target_properties(NullusPhysicsBenchmark PROPERTIES FOLDER "Tests/Performance" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/runtime")
