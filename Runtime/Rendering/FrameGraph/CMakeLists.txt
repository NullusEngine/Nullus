# FrameGraph (Dawid Kurek, MIT) now lives in the engine tree under
# Runtime/Rendering/FrameGraph/Vendor. It is engine code, not a third-party
# dependency: upstream for the revision Nullus started from was no longer
# reachable (no public repository), so the library was adopted rather than
# fetched. Upstream's vcpkg hook, install rules and test targets are not
# carried over; only the library sources and its MIT licence are.
#
# Keeping it inside the engine also keeps fg/ headers on the same include
# contract the renderer already used (<fg/FrameGraph.hpp>).

if(NOT TARGET FrameGraph)
    set(_nls_fg_root "${CMAKE_CURRENT_SOURCE_DIR}/Vendor")

    add_library(FrameGraph
      "${_nls_fg_root}/include/fg/TypeTraits.hpp"
      "${_nls_fg_root}/include/fg/FrameGraphResource.hpp"
      "${_nls_fg_root}/include/fg/FrameGraph.hpp"
      "${_nls_fg_root}/include/fg/FrameGraph.inl"
      "${_nls_fg_root}/include/fg/GraphNode.hpp"
      "${_nls_fg_root}/include/fg/PassNode.hpp"
      "${_nls_fg_root}/include/fg/PassEntry.hpp"
      "${_nls_fg_root}/include/fg/ResourceNode.hpp"
      "${_nls_fg_root}/include/fg/ResourceEntry.hpp"
      "${_nls_fg_root}/include/fg/ResourceEntry.inl"
      "${_nls_fg_root}/include/fg/Blackboard.hpp"
      "${_nls_fg_root}/include/fg/Blackboard.inl"
      "${_nls_fg_root}/include/fg/GraphvizWriter.hpp"
      "${_nls_fg_root}/include/fg/Fwd.hpp"
      "${_nls_fg_root}/src/FrameGraph.cpp"
      "${_nls_fg_root}/src/PassNode.cpp"
      "${_nls_fg_root}/src/GraphvizWriter.cpp")

    if(MSVC)
        target_compile_options(FrameGraph PUBLIC /Zc:__cplusplus)
    endif()

    target_include_directories(FrameGraph PUBLIC "${_nls_fg_root}/include")
    add_library(fg::FrameGraph ALIAS FrameGraph)

    if(NLS_USE_SHARED_LIBRARY)
        set_target_properties(FrameGraph PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    set_target_properties(FrameGraph PROPERTIES FOLDER Rendering)
endif()
