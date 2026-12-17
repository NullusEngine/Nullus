
nls_add_runtime_target(DEBUG_RENDER_INLINING
  NAME NLS_Engine
  SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
  LIBS
    NLS_ECS
    NLS_Core
    NLS_VFX
    NLS_Physics
    # The canvas component holds a UI document, and the document lives in the shared UI core. The core does not depend
    # on the engine -- that direction is what would make this a cycle -- so the engine naming the core is the correct
    # way round.
    NLS_UI
  )

target_link_libraries(NLS_Engine PRIVATE NLS_Miniaudio)

target_compile_definitions(NLS_Engine PUBLIC
  $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>
  $<$<BOOL:${NLS_ENABLE_GAME_UI}>:NLS_ENABLE_GAME_UI=1>
)
