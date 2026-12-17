nls_add_runtime_target(DEBUG_RENDER_INLINING
  NAME NLS_Render
  SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
  APPEND_INCLUDE_DIR
  ${NLS_ThirdParty_INCLUDE_DIR}
  LIBS
  NLS_Core
  # The CPU-side UI contracts (draw snapshot, font atlas, text shaper, texture
  # registry) live in NLS_UI now. Render consumes them; the core does not link
  # back, so the dependency runs one way.
  NLS_UI
  NLS_AnimationCompiler
  NLS_Platform
  # No ImGui. The overlay consumes NLS_UI draw snapshots, and the font atlas reads
  # whatever pixel source was installed rather than io.Fonts. The library used to
  # link ImGui for that one call; it does not any more.
  Autodesk::FbxSdk
  assimp
  spirv-cross-core
  spirv-cross-glsl
  spirv-cross-util
  )

# FrameGraph is engine code (see FrameGraph/CMakeLists.txt); it must be
# declared before NLS_Render links fg::FrameGraph.
add_subdirectory(FrameGraph)
target_link_libraries(NLS_Render PUBLIC fg::FrameGraph)

target_sources(NLS_Render PRIVATE
  Assets/MaterialAsset.cpp
  Resources/MaterialParameterSchema.cpp
  Resources/MaterialInstance.cpp
  Resources/SpirvShaderReflection.cpp)

if(TARGET AutodeskFbxSdkRuntime)
  add_dependencies(NLS_Render AutodeskFbxSdkRuntime)
endif()

get_target_property(_nls_render_sources NLS_Render SOURCES)
if(_nls_render_sources)
  set(_nls_static_mesh_build_sources
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/MeshReduction.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/HlodProxyBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/StaticMeshBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/DistanceFieldBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/DistanceFieldBuildKernel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/DistanceFieldBuildService.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/StaticMeshCookBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Assets/StaticMeshLODSettings.cpp")
  list(REMOVE_ITEM _nls_render_sources ${_nls_static_mesh_build_sources})
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]RHI[/\\\\]Backends[/\\\\]DX11[/\\\\]")
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]RHI[/\\\\]Backends[/\\\\]OpenGL[/\\\\]")
  if(NOT APPLE)
    list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]RHI[/\\\\]Backends[/\\\\]Metal[/\\\\]")
  endif()
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]RHI[/\\\\]Backends[/\\\\]DX12[/\\\\]DX12UIBridge\\.cpp$")
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]Backend[/\\\\]OpenGL[/\\\\]")
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]glad[/\\\\]")
  list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]KHR[/\\\\]")

  if(NOT WIN32)
    list(FILTER _nls_render_sources EXCLUDE REGEX "[/\\\\]RHI[/\\\\]Backends[/\\\\]DX12[/\\\\]")
  endif()

  set_property(TARGET NLS_Render PROPERTY SOURCES "${_nls_render_sources}")
endif()

# Model parsers are CPU-bound import work (Assimp scene building dominates
# Debug import time at /Od); optimize them even in Debug builds, mirroring
# the DirectXTex/Assimp library treatment in ThirdParty.
if(MSVC)
  set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Parsers/AssimpParser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Parsers/AssimpAnimation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Parsers/FbxAnimation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Parsers/FbxSdkParser.cpp"
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:RelWithDebInfo>:/O2>")
endif()

add_library(NLS_StaticMeshBuild STATIC ${_nls_static_mesh_build_sources})
target_compile_features(NLS_StaticMeshBuild PUBLIC cxx_std_20)
target_include_directories(NLS_StaticMeshBuild PUBLIC
  $<BUILD_INTERFACE:${NLS_ROOT_DIR}/Runtime>
  $<BUILD_INTERFACE:${NLS_ROOT_DIR}/Runtime/Rendering>)
target_link_libraries(NLS_StaticMeshBuild PUBLIC NLS_Render meshoptimizer)
set_target_properties(NLS_StaticMeshBuild PROPERTIES
  FOLDER "Runtime/Build"
  POSITION_INDEPENDENT_CODE ON)
include("${NLS_ROOT_DIR}/ThirdParty/cmake/embree.cmake")

if(Vulkan_FOUND)
  target_link_libraries(NLS_Render PUBLIC Vulkan::Vulkan)
  target_compile_definitions(NLS_Render PUBLIC NLS_HAS_VULKAN=1)
  # VMA is a header-only drop; its location is owned by the manifest.
  nls_third_party_dir(vma _nls_vma_dir)
  target_include_directories(NLS_Render PRIVATE "${_nls_vma_dir}/include")
else()
  target_compile_definitions(NLS_Render PUBLIC NLS_HAS_VULKAN=0)
endif()

if(WIN32)
  target_link_libraries(NLS_Render PUBLIC d3d12 dxgi dxguid d3d11)
endif()

if(APPLE)
  target_compile_definitions(NLS_Render PUBLIC NLS_HAS_METAL=1)
  target_link_libraries(NLS_Render PRIVATE spirv-cross-msl)
  target_sources(NLS_Render PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/RHI/Backends/Metal/MetalExplicitDeviceFactory.mm"
  )
  target_link_libraries(NLS_Render PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework Cocoa")
else()
  target_compile_definitions(NLS_Render PUBLIC NLS_HAS_METAL=0)
endif()

target_include_directories(
  NLS_Render
  PUBLIC
    $<BUILD_INTERFACE:${NLS_ROOT_DIR}/Runtime/Core>
    $<BUILD_INTERFACE:${NLS_ROOT_DIR}/Runtime/Engine>
  )

target_compile_definitions(NLS_Render PRIVATE NLS_RESOURCE_MANAGEMENT_EXPORT)
target_compile_definitions(NLS_Render PRIVATE
  NLS_DEVELOPMENT_ENGINE_ASSETS_ROOT="${NLS_ROOT_DIR}/App/Assets/Engine"
)
target_compile_definitions(NLS_Render PUBLIC
  NLS_HAS_ASSIMP_FBX_IMPORTER=$<OR:$<BOOL:${NLS_ENABLE_ASSIMP_FBX_IMPORTER}>,$<BOOL:${NLS_ASSIMP_BUILD_ALL_FORMATS}>>
)
target_compile_definitions(NLS_Render PUBLIC
  $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>
)
