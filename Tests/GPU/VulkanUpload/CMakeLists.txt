cmake_minimum_required(VERSION 3.20)
project(NullusVulkanUploadTests LANGUAGES CXX)
enable_testing()

# Use an existing, internally consistent engine installation. This target never
# builds/deploys the Editor or writes to a project's Assets/Library directories.
set(NULLUS_VULKAN_INSTALL_DIR "" CACHE PATH "Directory containing the built NLS_Render shared library")
if(NOT IS_DIRECTORY "${NULLUS_VULKAN_INSTALL_DIR}")
    message(FATAL_ERROR "Set NULLUS_VULKAN_INSTALL_DIR to an existing engine installation")
endif()
find_package(Vulkan REQUIRED)
find_library(NULLUS_RENDER_LIBRARY NAMES NLS_Render PATHS "${NULLUS_VULKAN_INSTALL_DIR}" NO_DEFAULT_PATH REQUIRED)
get_filename_component(NULLUS_SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(NullusVulkanUploadTests UploadIntegration.cpp)
target_compile_features(NullusVulkanUploadTests PRIVATE cxx_std_20)
target_compile_definitions(NullusVulkanUploadTests PRIVATE NLS_HAS_VULKAN=1 NLS_SHARED_LIB)
target_include_directories(NullusVulkanUploadTests PRIVATE
    "${NULLUS_SOURCE_ROOT}/Runtime" "${NULLUS_SOURCE_ROOT}/Runtime/Rendering"
    "${NULLUS_SOURCE_ROOT}/Runtime/Base")
target_link_libraries(NullusVulkanUploadTests PRIVATE "${NULLUS_RENDER_LIBRARY}" Vulkan::Vulkan)
set_target_properties(NullusVulkanUploadTests PROPERTIES BUILD_RPATH "${NULLUS_VULKAN_INSTALL_DIR}")
set(NULLUS_DXC_EXECUTABLE "" CACHE FILEPATH "Optional DXC for the real UI shader/pixel regression")
if(NULLUS_DXC_EXECUTABLE)
    set(OVERLAY_SHADER "${NULLUS_SOURCE_ROOT}/App/Assets/Engine/Shaders/RHIUiOverlay.hlsl")
    foreach(STAGE IN ITEMS vs ps)
        if(STAGE STREQUAL "vs")
            set(ENTRY VSMain)
        else()
            set(ENTRY PSMain)
        endif()
        add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/overlay.${STAGE}.spv"
            COMMAND "${NULLUS_DXC_EXECUTABLE}" -spirv -D NLS_SPIRV=1 -fspv-target-env=vulkan1.1
                -T "${STAGE}_6_0" -E "${ENTRY}" -Fo "${CMAKE_CURRENT_BINARY_DIR}/overlay.${STAGE}.spv" "${OVERLAY_SHADER}"
            DEPENDS "${OVERLAY_SHADER}" VERBATIM)
    endforeach()
    add_custom_target(NullusOverlaySpirv DEPENDS
        "${CMAKE_CURRENT_BINARY_DIR}/overlay.vs.spv" "${CMAKE_CURRENT_BINARY_DIR}/overlay.ps.spv")
    add_dependencies(NullusVulkanUploadTests NullusOverlaySpirv)
    target_compile_definitions(NullusVulkanUploadTests PRIVATE
        NULLUS_UI_VERTEX_SPIRV="${CMAKE_CURRENT_BINARY_DIR}/overlay.vs.spv"
        NULLUS_UI_PIXEL_SPIRV="${CMAKE_CURRENT_BINARY_DIR}/overlay.ps.spv")
endif()
add_test(NAME VulkanUploadIntegration COMMAND NullusVulkanUploadTests)
set_tests_properties(VulkanUploadIntegration PROPERTIES TIMEOUT 30)

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    # googletest ships in the download cache now; resolve its directory through
    # the unified entry instead of assuming a vendor tree path.
    include("${NULLUS_SOURCE_ROOT}/Tools/CMake/NullusThirdParty.cmake")
    nls_third_party_dir("googletest" _nls_gtest_dir)
    set(GTEST_SOURCE "${_nls_gtest_dir}/googletest")
    add_executable(NullusUploadContextUnitTests
        "${NULLUS_SOURCE_ROOT}/Tests/Unit/Rendering/RHI/UploadContextTests.cpp"
        "${GTEST_SOURCE}/src/gtest-all.cc" "${GTEST_SOURCE}/src/gtest_main.cc")
    target_compile_features(NullusUploadContextUnitTests PRIVATE cxx_std_20)
    target_include_directories(NullusUploadContextUnitTests PRIVATE
        "${NULLUS_SOURCE_ROOT}/Runtime" "${NULLUS_SOURCE_ROOT}/Runtime/Rendering"
        "${NULLUS_SOURCE_ROOT}/Runtime/Base" "${GTEST_SOURCE}" "${GTEST_SOURCE}/include")
    target_link_libraries(NullusUploadContextUnitTests PRIVATE "${NULLUS_RENDER_LIBRARY}" Threads::Threads)
    set_target_properties(NullusUploadContextUnitTests PROPERTIES BUILD_RPATH "${NULLUS_VULKAN_INSTALL_DIR}")
    add_test(NAME UploadContextUnit COMMAND NullusUploadContextUnitTests)
    set_tests_properties(UploadContextUnit PROPERTIES TIMEOUT 30)
endif()
