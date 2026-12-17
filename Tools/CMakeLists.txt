add_subdirectory(MetaParser)
add_subdirectory(ReflectionTest)

add_executable(NullusVfxCompile VFX/VfxCompile.cpp)
add_executable(NullusMaterialCompile Material/MaterialCompile.cpp)
target_link_libraries(NullusMaterialCompile PRIVATE NLS_MaterialCompiler)
target_compile_features(NullusMaterialCompile PRIVATE cxx_std_20)
set_target_properties(NullusMaterialCompile PROPERTIES FOLDER "Tools/Material"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nls_copy_shared_runtime_to_target(NullusMaterialCompile)
target_link_libraries(NullusVfxCompile PRIVATE NLS_VFXCompiler)
target_compile_features(NullusVfxCompile PRIVATE cxx_std_20)
set_target_properties(NullusVfxCompile PROPERTIES FOLDER "Tools/VFX"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nls_copy_shared_runtime_to_target(NullusVfxCompile)

add_executable(NullusDebugBroker Debug/NullusDebugBroker.cpp)
# Json (and the other header-only dependencies) live in the generated facade
# include root, so consume that root instead of assuming ThirdParty/Json exists.
target_include_directories(NullusDebugBroker PRIVATE
    "${NLS_ThirdParty_INCLUDE_DIR}"
)
set_target_properties(NullusDebugBroker PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${NLS_APP_OUTPUT_PATH}"
)
set_target_properties(NullusDebugBroker PROPERTIES FOLDER "Tools/Debug")

# Parity plan stage 1: a read-only reporter for the display and mode queries. It exists because the
# acceptance item is "a command-line tool prints every display and resolution, comparable against
# Windows display settings", and there was no such tool.
add_executable(NullusDisplayInfo Verify/NullusDisplayInfo.cpp)
target_link_libraries(NullusDisplayInfo PRIVATE NLS_Platform)
target_compile_features(NullusDisplayInfo PRIVATE cxx_std_20)
set_target_properties(NullusDisplayInfo PROPERTIES FOLDER "Tools/Verify"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nls_copy_shared_runtime_to_target(NullusDisplayInfo)
