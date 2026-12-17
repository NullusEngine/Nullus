if(NOT COMMAND nullus_add_binary_plugin)
    include("${CMAKE_CURRENT_LIST_DIR}/../../../Runtime/Plugins/SDK/NullusPluginSDK.cmake")
endif()
nullus_add_binary_plugin(NullusAssetTools AssetTools.cpp)
# nlohmann JSON is a header-only third-party dependency, with no engine state.
target_include_directories(NullusAssetTools PRIVATE
  "${CMAKE_CURRENT_LIST_DIR}/../../../ThirdParty"
  "${NLS_THIRD_PARTY_INCLUDE_ROOT}")
target_compile_features(NullusAssetTools PRIVATE cxx_std_20)
set(_package "${CMAKE_BINARY_DIR}/plugin-examples/AssetTools/$<CONFIG>")
add_custom_target(NullusAssetToolsPackage
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_package}/Binaries"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:NullusAssetTools>" "${_package}/Binaries/$<TARGET_FILE_NAME:NullusAssetTools>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_LIST_DIR}/plugin.json" "${_package}/plugin.json"
    DEPENDS NullusAssetTools VERBATIM)
set_target_properties(NullusAssetTools NullusAssetToolsPackage PROPERTIES FOLDER "Plugins/Examples")
