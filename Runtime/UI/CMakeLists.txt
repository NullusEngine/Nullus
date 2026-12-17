# The UI framework. One target: NLS_UI.
#
# The tree is organised by responsibility, not by a layer that owns everything. There is no "Core"
# directory: every one of these is a peer, and a control does not live inside the layout system or the
# input router. The names below are the vocabulary the rest of the engine uses:
#
#   Document   the element tree, identity, disabled scope, documents, data binding
#   Layout     layout parameters, VisualPanel, scroll regions
#   Controls   buttons, text fields, numeric fields, list/table/tree views, menu trees, panels
#   Input      pointer, keyboard and gamepad routing; focus
#   Text       shaping, measurement, localisation
#   Overlay    the overlay stack and popups
#   DragDrop   drag sessions
#   Contracts  draw snapshot, font atlas, texture registry -- the host-facing boundary
#   Styling    style enums
#
# NLS_UI depends on NLS_Core only. The CPU-side contracts live in Contracts/, so the framework carries
# no renderer dependency; Render links the UI, not the other way round -- see
# Runtime/Rendering/CMakeLists.txt.

set(NLS_UI_SUBTREES
    Accessibility
    Animation
    Binding
    Controls
    Core
    Dev
    Documents
    DragDrop
    Events
    IMGUI
    Layout
    Overlay
    Panels
    Rendering
    Styling
    Text
)

# Settings and the export macro sit at the root rather than in a subtree: they are a plain enum and a
# preprocessor header, and belong to no layer in particular.
list(APPEND NLS_UI_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/AssemblyUI.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/AssemblyUI.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Settings/Alignment.h")
list(APPEND NLS_UI_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/UIDef.h")

foreach(_dir IN LISTS NLS_UI_SUBTREES)
    file(GLOB_RECURSE _files CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.hpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.inl"
        "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/${_dir}/*.c")
    list(APPEND NLS_UI_SOURCES ${_files})
endforeach()

list(LENGTH NLS_UI_SOURCES _core_count)
message(STATUS "Runtime/UI sources: NLS_UI=${_core_count}")

# Yoga's include directory has to be named here rather than inherited from the link: nls_add_runtime_target
# passes LIBS to the linker but does not forward a dependency's INTERFACE_INCLUDE_DIRECTORIES, so linking
# NLS_Yoga alone would leave <yoga/Yoga.h> unresolved at compile time.
nls_third_party_dir("yoga" _nls_yoga_root)

nls_add_runtime_target(
    NAME NLS_UI
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    GEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/Gen
    APPEND_INCLUDE_DIR
        ${NLS_ThirdParty_INCLUDE_DIR}
        ${_nls_yoga_root}
    LIBS
        NLS_Core
        # NLS_Math is a pure math library -- no renderer, no ImGui, no platform -- and the UI uses its
        # Vector2/Rect/Color rather than keeping private copies of them. The copies (UIVector2, UIRect,
        # UIColor) existed because this target did not link Math, not because the engine's types were
        # unsuitable; UINodeGuid already aliases NLS::Guid for exactly that reason.
        NLS_Math
        # Yoga is the layout engine, as the target architecture specifies: Layout/YogaLayoutEngine drives
        # it and nothing else in the framework does its own arithmetic. Yoga is a C++ library with no
        # renderer, platform or ImGui dependency, so the constraint that NLS_UI links none of those holds.
        NLS_Yoga
        # No NLS_Render here on purpose. See the header comment.
    SOURCES
        ${NLS_UI_SOURCES}
)

# The linker needs the directory NLS_Yoga.lib lives in. A static third-party project does not carry a
# usable PUBLIC interface for that, so the directory is named explicitly rather than left to a consumer's
# default search path.
#
# PUBLIC rather than PRIVATE: Yoga is a static library reached through NLS_UI, so every consumer that links
# the UI -- the renderer, the engine, the editor, the game, the launcher -- still has to resolve its symbols
# at link time. Marking it PRIVATE left each of them failing separately.
target_link_directories(NLS_UI PUBLIC "${CMAKE_BINARY_DIR}/ThirdParty/$<CONFIG>")
