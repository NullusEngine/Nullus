nls_add_runtime_target(
    NAME NLS_ModelImport
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
    NO_REFLECTION
    APPEND_INCLUDE_DIR
        ${NLS_ThirdParty_INCLUDE_DIR}
        ${NLS_ROOT_DIR}/Runtime/Core
        ${NLS_ROOT_DIR}/Runtime/Rendering
    LIBS
        NLS_ModelData
        NLS_Core
        NLS_Platform
        NLS_AnimationCompiler
        Autodesk::FbxSdk
        assimp
)
if(TARGET AutodeskFbxSdkRuntime)
    add_dependencies(NLS_ModelImport AutodeskFbxSdkRuntime)
endif()
target_compile_definitions(NLS_ModelImport PUBLIC
    NLS_HAS_ASSIMP_FBX_IMPORTER=$<OR:$<BOOL:${NLS_ENABLE_ASSIMP_FBX_IMPORTER}>,$<BOOL:${NLS_ASSIMP_BUILD_ALL_FORMATS}>>
    $<$<BOOL:${NLS_ENABLE_TEST_HOOKS}>:NLS_ENABLE_TEST_HOOKS=1>
)

if(MSVC)
    target_compile_options(NLS_ModelImport PRIVATE "$<$<CONFIG:RelWithDebInfo>:/O2>")
endif()
