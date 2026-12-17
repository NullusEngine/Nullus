function(nls_add_package_zip root)
    if(TARGET NullusPackageZip)
        return()
    endif()
    # assimp now comes from the download cache, so its contrib sources (zlib,
    # unzip) are resolved through the unified entry instead of a fixed path.
    include("${root}/Tools/CMake/NullusThirdParty.cmake")
    nls_third_party_dir(assimp _nls_assimp_dir)
    if(NOT TARGET zlibstatic)
        add_subdirectory("${_nls_assimp_dir}/contrib/zlib" "${CMAKE_BINARY_DIR}/package-zlib" EXCLUDE_FROM_ALL)
    endif()
    # This archive is linked into the shared package module as well as tools.
    set_target_properties(zlibstatic PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(NullusPackageZip STATIC
        "${_nls_assimp_dir}/contrib/unzip/unzip.c"
        "${_nls_assimp_dir}/contrib/unzip/ioapi.c")
    target_include_directories(NullusPackageZip PUBLIC
        "${_nls_assimp_dir}/contrib/unzip"
        "${_nls_assimp_dir}/contrib/zlib"
        "$<TARGET_PROPERTY:zlibstatic,BINARY_DIR>")
    target_compile_definitions(NullusPackageZip PRIVATE NOUNCRYPT)
    target_link_libraries(NullusPackageZip PUBLIC zlibstatic)
    set_target_properties(NullusPackageZip PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER "ThirdParty")
endfunction()
