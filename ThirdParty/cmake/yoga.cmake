# Yoga 3.2.1 (facebook/yoga tag v3.2.1), obtained through the unified third-party
# entry: the archive is downloaded once into ThirdParty/.cache and compiled from
# there, so a checkout can never drift from upstream bytes.
#
# The upstream CMakeLists is not used: it enables /W4 + /WX (and -Wall + -Werror)
# plus LTO, both of which would fail or destabilise the host build for third-party
# code we do not modify. Building only the library subtree keeps the public
# include layout (<yoga/Yoga.h>) intact so the sources compile unchanged, while
# the upstream tests, benchmarks, node/gradle packaging and fuzz targets stay out.

set(NLS_YOGA_VERSION "3.2.1")

function(nls_add_yoga)
    if(TARGET NLS_Yoga)
        return()
    endif()

    # Prefer the directory the unified entry resolved for this dependency, exactly as
    # glfw/assimp/box2d do. Without this the build would silently fall back to a
    # tree-internal path that no longer exists once the library moved to the cache.
    get_property(_nls_tp_dir GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR)
    if(_nls_tp_dir)
        set(_yoga_root "${_nls_tp_dir}")
    elseif(DEFINED NLS_TP_LIB_DIR)
        set(_yoga_root "${NLS_TP_LIB_DIR}")
    else()
        set(_yoga_root "${CMAKE_CURRENT_LIST_DIR}/../yoga")
    endif()

    if(NOT EXISTS "${_yoga_root}/yoga/Yoga.h")
        message(FATAL_ERROR
            "Yoga ${NLS_YOGA_VERSION} sources not found at ${_yoga_root}.\n"
            "The library is obtained through the unified third-party entry; run "
            "SetupDependencies or allow NLS_THIRD_PARTY_AUTO_DOWNLOAD to populate "
            "ThirdParty/.cache/yoga.")
    endif()

    file(GLOB_RECURSE _yoga_sources CONFIGURE_DEPENDS "${_yoga_root}/yoga/*.cpp")
    if(NOT _yoga_sources)
        message(FATAL_ERROR "Yoga sources missing under ${_yoga_root}/yoga")
    endif()

    add_library(NLS_Yoga STATIC ${_yoga_sources})
    target_include_directories(NLS_Yoga
        PUBLIC
            $<BUILD_INTERFACE:${_yoga_root}>
        PRIVATE
            ${_yoga_root})
    target_compile_features(NLS_Yoga PRIVATE cxx_std_20)
    set_target_properties(NLS_Yoga PROPERTIES
        FOLDER "ThirdParty/Yoga"
        POSITION_INDEPENDENT_CODE ON
        DEBUG_POSTFIX "")

    # Yoga is compiled as C++ (it has no C TU) and must not inherit the engine's
    # warning-as-error policy for third-party code. RTTI stays on because Yoga
    # throws std::logic_error from its fatal assertions and the host uses
    # exceptions; disabling it would turn every invalid tree edit into
    # std::terminate instead of a diagnosable failure.
    if(MSVC)
        # Only warnings and exception handling here: the root CMakeLists already
        # adds /source-charset:utf-8, and combining it with /utf-8 is D8016.
        target_compile_options(NLS_Yoga PRIVATE /W1 /EHsc)
    else()
        target_compile_options(NLS_Yoga PRIVATE -w -fexceptions)
    endif()
endfunction()

nls_add_yoga()
