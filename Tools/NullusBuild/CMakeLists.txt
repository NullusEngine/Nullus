add_executable(NullusBuild
    Main.cpp PluginCodeHost.cpp)

target_compile_features(NullusBuild PRIVATE cxx_std_20)
target_include_directories(NullusBuild PRIVATE
    "${CMAKE_SOURCE_DIR}/Runtime"
    "${CMAKE_SOURCE_DIR}/Runtime/Core"
    "${CMAKE_SOURCE_DIR}/Runtime/Engine"
    "${CMAKE_SOURCE_DIR}/ThirdParty"
)
target_link_libraries(NullusBuild PRIVATE NLS_Build NLS_Plugins NLS_Scripting)
if(MSVC)
    # Script backends are only touched by --load-plugin-code. Delay-loading
    # keeps bake, inspect, pack and capabilities independent of CLR/Lua startup
    # and prevents the tool process from entering script initialization before
    # argument dispatch.
    target_link_options(NullusBuild PRIVATE "/DELAYLOAD:NLS_Scriptingd.dll")
    target_link_libraries(NullusBuild PRIVATE delayimp)
endif()
nls_attach_source_plugins(NullusBuild NullusBuild)
nls_copy_script_api_to_target(NullusBuild)
if(NLS_ENABLE_CSHARP_SCRIPTING)
    get_filename_component(_tool_dotnet_root "${NLS_DOTNET_EXECUTABLE}" DIRECTORY)
    target_compile_definitions(NullusBuild PRIVATE NLS_TOOL_DOTNET_ROOT="${_tool_dotnet_root}")
    add_custom_command(TARGET NullusBuild POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_BINARY_DIR}/Managed/$<CONFIG>" "$<TARGET_FILE_DIR:NullusBuild>/Managed"
        VERBATIM)
endif()
set_target_properties(NullusBuild PROPERTIES
    FOLDER "Tools/Build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
nls_copy_shared_runtime_to_target(NullusBuild)

install(TARGETS NullusBuild RUNTIME DESTINATION .)
