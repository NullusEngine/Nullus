nls_add_runtime_target(
  NAME NLS_Physics
  NO_REFLECTION
  SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
  LIBS NLS_Base NLS_Math
)
target_link_libraries(NLS_Physics PRIVATE NLS_PhysX NLS_Box2D)

# Reuse the repository's vendored Clipper 6.4.2 (Boost license) and earcut (ISC).
# Compile the clipping implementation here; no Assimp runtime dependency.
nls_third_party_dir(assimp _nls_assimp_dir)
target_sources(NLS_Physics PRIVATE "${_nls_assimp_dir}/contrib/clipper/clipper.cpp")
set_source_files_properties("${_nls_assimp_dir}/contrib/clipper/clipper.cpp" PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_include_directories(NLS_Physics PRIVATE "${_nls_assimp_dir}/contrib")
