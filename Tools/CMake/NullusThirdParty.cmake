# Unified third-party acquisition.
#
# Every dependency is described by ThirdParty/dependencies.json and obtained the
# same way: an (url, sha256) archive downloaded once into ThirdParty/.cache and
# compiled from there. Nothing is vendored in the tree, so a checkout can never
# drift from upstream bytes.
#
# Exceptions, both explicit and machine-checked by Tests/Tools/ThirdParty/test_pristine.py:
#   * upstream = "unavailable": no public archive exists; the adopted copy stays
#     in-tree and is pinned by treeHash.
#   * upstream = "engine-owned": adopted into engine source (FrameGraph).
#
# Usage from CMake:
#   nls_third_party_list(NLS_THIRD_PARTY_IDS)   # ids in dependency order
#   nls_third_party(id)                         # fetch (if needed), declare targets
#   nls_third_party_dir(id out_var)             # resolve the source/install dir only

include_guard(GLOBAL)

# Resolve the repository root from this file's own location. Using
# CMAKE_SOURCE_DIR would break for the standalone test projects that configure
# Tests/* on their own. Everything below is cached because include_guard(GLOBAL)
# makes this file body run exactly once, while nls_third_party() is called from
# several directory scopes.
get_filename_component(_nls_tp_repo_root
    "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(NLS_THIRD_PARTY_REPO_ROOT "${_nls_tp_repo_root}" CACHE INTERNAL
    "Repository root resolved from Tools/CMake/NullusThirdParty.cmake")

if(NOT NLS_THIRD_PARTY_MANIFEST)
    set(NLS_THIRD_PARTY_MANIFEST
        "${NLS_THIRD_PARTY_REPO_ROOT}/ThirdParty/dependencies.json"
        CACHE FILEPATH "Third-party dependency manifest")
endif()
option(NLS_THIRD_PARTY_AUTO_DOWNLOAD
    "Download missing third-party archives during configure" ON)

set(NLS_THIRD_PARTY_ROOT "${NLS_THIRD_PARTY_REPO_ROOT}/ThirdParty" CACHE INTERNAL
    "Third-party source root")

# Header-only dependencies keep the legacy folder name in their #include
# ("Json/json.hpp", <stb/stb_image.h>). Because their sources now live in the
# download cache under an arbitrary directory name, a facade include root is
# generated in the build tree: <include-root>/<Alias>/<header>. Consumers add
# this one directory, and the cache layout stays free of include-contract
# concerns.
set(NLS_THIRD_PARTY_INCLUDE_ROOT "${CMAKE_BINARY_DIR}/third-party/include"
    CACHE INTERNAL "Generated include facade root for third-party headers")
file(MAKE_DIRECTORY "${NLS_THIRD_PARTY_INCLUDE_ROOT}")

# Publishes headers from a resolved dependency directory under an include alias.
# Sources: a single file, or a directory whose contents are linked in.
function(nls_third_party_publish_headers alias source)
    set(_dest "${NLS_THIRD_PARTY_INCLUDE_ROOT}/${alias}")
    if(NOT EXISTS "${_dest}")
        file(MAKE_DIRECTORY "${_dest}")
    endif()
    if(IS_DIRECTORY "${source}")
        file(COPY "${source}/" DESTINATION "${_dest}")
    else()
        get_filename_component(_name "${source}" NAME)
        file(COPY_FILE "${source}" "${_dest}/${_name}" ONLY_IF_DIFFERENT)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# Manifest access
# ---------------------------------------------------------------------------

function(_nls_third_party_read_manifest)
    if(NOT EXISTS "${NLS_THIRD_PARTY_MANIFEST}")
        message(FATAL_ERROR
            "Third-party manifest not found: ${NLS_THIRD_PARTY_MANIFEST}")
    endif()
    # Always re-read: a cached copy would silently ignore manifest edits between
    # configures, which is exactly how a stale dependency list slips through.
    file(READ "${NLS_THIRD_PARTY_MANIFEST}" _nls_manifest_text)
    string(JSON _nls_version ERROR_VARIABLE _nls_version_error
        GET "${_nls_manifest_text}" schemaVersion)
    if(_nls_version_error)
        message(FATAL_ERROR
            "Third-party manifest is not valid JSON: ${_nls_version_error}")
    endif()
    if(NOT _nls_version EQUAL 3)
        message(FATAL_ERROR
            "Third-party manifest schemaVersion is ${_nls_version}, expected 3.")
    endif()
    set(NLS_TP_MANIFEST_TEXT "${_nls_manifest_text}" PARENT_SCOPE)
    set_property(GLOBAL PROPERTY NLS_TP_MANIFEST "${_nls_manifest_text}")
endfunction()

# Reads one field from a dependency entry. Empty result when absent.
function(_nls_third_party_entry id out)
    _nls_third_party_read_manifest()
    get_property(_manifest GLOBAL PROPERTY NLS_TP_MANIFEST)
    # CMake reports a successful lookup with the sentinel NOTFOUND in
    # ERROR_VARIABLE; only treat the value itself as authoritative.
    string(JSON _found ERROR_VARIABLE _error GET "${_manifest}" dependencies "${id}")
    if(_found MATCHES "-NOTFOUND$" OR _found STREQUAL "")
        set(${out} "" PARENT_SCOPE)
        return()
    endif()
    set(${out} "${_found}" PARENT_SCOPE)
endfunction()

function(nls_third_party_list out_var)
    _nls_third_party_read_manifest()
    get_property(_manifest GLOBAL PROPERTY NLS_TP_MANIFEST)
    string(JSON _count LENGTH "${_manifest}" order)
    math(EXPR _last "${_count} - 1")
    set(_ids "")
    foreach(_index RANGE 0 ${_last})
        string(JSON _id GET "${_manifest}" order ${_index})
        list(APPEND _ids "${_id}")
    endforeach()
    set(${out_var} "${_ids}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# Download cache
# ---------------------------------------------------------------------------

function(_nls_third_party_cache_dir id out)
    _nls_third_party_entry("${id}" _entry)
    string(JSON _version ERROR_VARIABLE _error GET "${_entry}" version)
    if(_version MATCHES "-NOTFOUND$" OR _version STREQUAL "")
        set(_version "unknown")
    endif()
    set(_dir "${NLS_THIRD_PARTY_ROOT}/.cache/${id}/${_version}")
    set(${out} "${_dir}" PARENT_SCOPE)
endfunction()

# Downloads and unpacks one dependency's archive into the cache. Idempotent:
# re-running configure with a populated cache performs no network access.
#
# Two source shapes are supported, both keyed by (url, sha256):
#   "archive"   one archive for every host
#   "platforms" a per-host archive, used by toolchains that ship host-specific
#               binaries (the HLSL compiler ships a zip for Windows and a
#               tarball for Linux)
#
# upstream="installer" is deliberately not handled here: those SDKs need a
# vendor installer and post-install validation, which Tools/SetupDependencies
# performs. This function returns early for them so the build never attempts to
# extract an .exe.
function(_nls_third_party_fetch id out_dir)
    _nls_third_party_entry("${id}" _entry)
    string(JSON _upstream ERROR_VARIABLE _e GET "${_entry}" upstream)
    if(NOT _upstream STREQUAL "available")
        set(${out_dir} "" PARENT_SCOPE)
        return()
    endif()

    # Resolve the source descriptor: a flat "archive" or a "platforms" map.
    # CMake reports a missing member through ERROR_VARIABLE, and the value it
    # returns is "<path>-NOTFOUND"; the value is the reliable signal.
    string(JSON _has_platforms ERROR_VARIABLE _pe GET "${_entry}" platforms)
    if(_has_platforms MATCHES "-NOTFOUND$")
        string(JSON _source ERROR_VARIABLE _ae GET "${_entry}" archive)
    else()
        if(WIN32)
            set(_platform_key "windows")
        elseif(APPLE)
            set(_platform_key "macos")
        else()
            set(_platform_key "linux")
        endif()
        string(JSON _platform_entry ERROR_VARIABLE _pe2 GET "${_entry}" platforms "${_platform_key}")
        if(_platform_entry MATCHES "-NOTFOUND$")
            # No package for this host: the dependency is simply unavailable here.
            set(${out_dir} "" PARENT_SCOPE)
            return()
        endif()
        set(_source "${_platform_entry}")
    endif()

    string(JSON _url ERROR_VARIABLE _e GET "${_source}" url)
    string(JSON _file GET "${_source}" fileName)
    # stripPrefix is optional: a raw single-file dependency has no wrapping
    # directory to strip.
    string(JSON _strip ERROR_VARIABLE _strip_error GET "${_source}" stripPrefix)
    if(_strip MATCHES "-NOTFOUND$" OR _strip STREQUAL "")
        set(_strip "")
    endif()
    string(JSON _sha ERROR_VARIABLE _se GET "${_source}" sha256)

    _nls_third_party_cache_dir("${id}" _cache)
    set(_marker "${_cache}/.nls-stamp")
    if(EXISTS "${_marker}")
        # A stamp alone means "some download happened", not "this download
        # matches the manifest". Read it back and compare the pinned url and
        # digest: otherwise bumping a version or digest in dependencies.json
        # silently keeps compiling the previous payload.
        file(READ "${_marker}" _stamp_text)
        string(REGEX MATCH "url=([^\n\r]*)" _stamp_url_match "${_stamp_text}")
        set(_stamp_url "${CMAKE_MATCH_1}")
        string(REGEX MATCH "sha256=([^\n\r]*)" _stamp_sha_match "${_stamp_text}")
        set(_stamp_sha "${CMAKE_MATCH_1}")
        # Digests are case-insensitive hex: setup_dependencies.py records them
        # upper-case (its own validator normalises that way) while the manifest
        # stores lower-case, so a plain STREQUAL would never match.
        string(TOLOWER "${_stamp_sha}" _stamp_sha_lower)
        string(TOLOWER "${_sha}" _sha_lower)
        if(_stamp_url STREQUAL _url AND _stamp_sha_lower STREQUAL _sha_lower)
            set(${out_dir} "${_cache}" PARENT_SCOPE)
            return()
        endif()
        message(STATUS
            "Third-party '${id}': cached payload no longer matches the manifest "
            "(stamp ${_stamp_sha} != pinned ${_sha}).")
        # Only discard a stale payload when a refetch is actually permitted:
        # removing it under NLS_THIRD_PARTY_AUTO_DOWNLOAD=OFF would destroy the
        # user's cache and leave nothing to report against.
        if(NOT NLS_THIRD_PARTY_AUTO_DOWNLOAD)
            message(FATAL_ERROR
                "Third-party '${id}' is cached but stale: the recorded url/digest "
                "no longer match ThirdParty/dependencies.json, and "
                "NLS_THIRD_PARTY_AUTO_DOWNLOAD is OFF.\n"
                "Refetch it with:\n"
                "  python Tools/SetupDependencies/setup_dependencies.py --dependency ${id} --force")
        endif()
        file(REMOVE_RECURSE "${_cache}")
        message(STATUS "Third-party '${id}': refetching.")
    endif()

    if(NOT NLS_THIRD_PARTY_AUTO_DOWNLOAD)
        message(FATAL_ERROR
            "Third-party archive for '${id}' is not cached at ${_cache} and "
            "NLS_THIRD_PARTY_AUTO_DOWNLOAD is OFF.\n"
            "Either configure with -DNLS_THIRD_PARTY_AUTO_DOWNLOAD=ON, or place the "
            "archive and its .nls-stamp in that directory yourself. "
            "See ThirdParty/dependencies.json for the pinned url and sha256.")
    endif()

    # Optional: the payload may nest under a subdirectory of the source root.
    string(JSON _subdir ERROR_VARIABLE _sub_error GET "${_source}" subdir)
    if(_subdir MATCHES "-NOTFOUND$" OR _subdir STREQUAL "")
        set(_subdir "")
    endif()

    # One downloader for every dependency: SetupDependencies owns fetching,
    # unpacking and the stamp, so CMake never duplicates that logic.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    message(STATUS "Fetching third-party '${id}' from ${_url}")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
            "${NLS_THIRD_PARTY_ROOT}/../Tools/SetupDependencies/setup_dependencies.py"
            --dependency "${id}"
            --repo-root "${NLS_THIRD_PARTY_REPO_ROOT}"
            --non-interactive
        RESULT_VARIABLE _fetch_result
        OUTPUT_VARIABLE _fetch_output
        ERROR_VARIABLE _fetch_error)
    if(NOT _fetch_result EQUAL 0)
        file(REMOVE_RECURSE "${_cache}")
        message(FATAL_ERROR
            "Failed to fetch third-party '${id}' (exit ${_fetch_result}).\n"
            "${_fetch_output}${_fetch_error}")
    endif()

    if(NOT EXISTS "${_cache}/src")
        message(FATAL_ERROR
            "Third-party '${id}' was fetched but ${_cache}/src is missing.")
    endif()

    set(${out_dir} "${_cache}" PARENT_SCOPE)
endfunction()

# Resolves the directory a dependency's sources live in.
#
# An optional headerAlias in the manifest publishes that directory (or a
# headerFile beneath it) under <include-root>/<alias>, so consumer #includes
# such as "Json/json.hpp" keep working regardless of the cache layout.
function(nls_third_party_dir id out_var)
    _nls_third_party_entry("${id}" _entry)
    if(_entry STREQUAL "")
        message(FATAL_ERROR
            "Unknown third-party dependency '${id}'. Known: see ThirdParty/dependencies.json.")
    endif()
    string(JSON _upstream ERROR_VARIABLE _e GET "${_entry}" upstream)

    if(_upstream STREQUAL "engine-owned")
        string(JSON _path ERROR_VARIABLE _pe GET "${_entry}" path)
        if(_path MATCHES "-NOTFOUND$" OR _path STREQUAL "")
            message(FATAL_ERROR "Engine-owned dependency '${id}' declares no 'path'.")
        endif()
        set(${out_var} "${CMAKE_SOURCE_DIR}/${_path}" PARENT_SCOPE)
        return()
    endif()

    if(_upstream STREQUAL "unavailable")
        set(${out_var} "${NLS_THIRD_PARTY_ROOT}/${id}" PARENT_SCOPE)
        return()
    endif()

    if(_upstream STREQUAL "installer")
        # Installed by SetupDependencies into the repository, so there is no
        # cache entry to fetch: resolve the declared install root instead.
        string(JSON _install_root ERROR_VARIABLE _ire GET "${_entry}" installRoot)
        if(_install_root MATCHES "-NOTFOUND$" OR _install_root STREQUAL "")
            message(FATAL_ERROR
                "Installer dependency '${id}' declares no 'installRoot'.")
        endif()
        set(${out_var} "${CMAKE_SOURCE_DIR}/${_install_root}" PARENT_SCOPE)
        return()
    endif()

    _nls_third_party_fetch("${id}" _cache)
    set(_dir "${_cache}/src")

    string(JSON _alias ERROR_VARIABLE _ae GET "${_entry}" headerAlias)
    if(NOT _alias MATCHES "-NOTFOUND$" AND NOT _alias STREQUAL "")
        # headerFile may be a single path or a JSON array of paths. Without it,
        # the whole resolved directory is published under the alias.
        string(JSON _header ERROR_VARIABLE _he GET "${_entry}" headerFile)
        if(_header MATCHES "-NOTFOUND$" OR _header STREQUAL "")
            nls_third_party_publish_headers("${_alias}" "${_dir}")
        elseif(_header MATCHES "^\\[")
            string(JSON _header_count LENGTH "${_entry}" headerFile)
            math(EXPR _header_last "${_header_count} - 1")
            foreach(_index RANGE 0 ${_header_last})
                string(JSON _header_item GET "${_entry}" headerFile ${_index})
                nls_third_party_publish_headers("${_alias}" "${_dir}/${_header_item}")
            endforeach()
        else()
            nls_third_party_publish_headers("${_alias}" "${_dir}/${_header}")
        endif()
    endif()

    set(${out_var} "${_dir}" PARENT_SCOPE)
endfunction()

# Builds one dependency from its build script. The script receives
# NLS_TP_LIB_DIR pointing at the resolved source directory.
function(nls_third_party id)
    # Guard on the actual target side-effect, not on a remembered flag: the
    # same dependency may be requested from several directory scopes, and a
    # flag set in one scope is invisible to the others.
    if(NLS_TP_DECLARED_${id} AND TARGET ${id})
        return()
    endif()

    _nls_third_party_entry("${id}" _entry)
    if(_entry STREQUAL "")
        message(FATAL_ERROR
            "Unknown third-party dependency '${id}'. Known: see ThirdParty/dependencies.json.")
    endif()

    nls_third_party_dir("${id}" _lib_dir)
    # Scope-safe handoff: include() executes the script inside this function, so
    # neither a PARENT_SCOPE variable nor a directory property is reliably
    # visible. A global property with the current id is readable everywhere.
    set_property(GLOBAL PROPERTY NLS_TP_CURRENT_ID "${id}")
    set_property(GLOBAL PROPERTY NLS_TP_CURRENT_LIB_DIR "${_lib_dir}")
    # Glue scripts that need more than the directory (the prebuilt SDK reads its
    # manifest validation block) get the whole entry through this global.
    set_property(GLOBAL PROPERTY NLS_TP_CURRENT_ENTRY "${_entry}")

    string(JSON _script ERROR_VARIABLE _se GET "${_entry}" build script)
    if(_script MATCHES "-NOTFOUND$" OR _script STREQUAL "")
        # No build script: the dependency is a header/source drop consumed
        # directly by its users. Only resolve the directory.
        message(STATUS "Third-party '${id}': ${_lib_dir} (no build script)")
        set(NLS_TP_DECLARED_${id} ON PARENT_SCOPE)
        return()
    endif()

    include("${NLS_THIRD_PARTY_ROOT}/${_script}")

    # build.targets is a contract, not decoration: if the glue script stops
    # producing a declared target, consumers fail later with a confusing
    # "target not found" error instead of here.
    #
    # CMake sets ERROR_VARIABLE to the sentinel "NOTFOUND" on success, so it is
    # the *value* that signals absence: a real failure reads "member ... not
    # found". Testing the error variable for "NOTFOUND" would treat success as
    # a failure and silently skip this check.
    string(JSON _target_count ERROR_VARIABLE _te LENGTH "${_entry}" build targets)
    # An entry can declare itself optional: its glue is then allowed to publish
    # nothing (for example when the SDK it describes is not installed and the
    # host copy is used instead). Required entries must produce their targets.
    string(JSON _optional ERROR_VARIABLE _oe GET "${_entry}" optional)
    set(_nls_tp_optional OFF)
    # string(JSON) renders a JSON true as the boolean ON, not the literal "true".
    if(NOT _optional MATCHES "not found" AND (_optional STREQUAL "ON" OR _optional STREQUAL "true"
       OR _optional STREQUAL "1"))
        set(_nls_tp_optional ON)
    endif()
    if(NOT _te MATCHES "not found" AND _target_count GREATER 0)
        math(EXPR _target_last "${_target_count} - 1")
        foreach(_index RANGE 0 ${_target_last})
            string(JSON _target_name GET "${_entry}" build targets ${_index})
            if(NOT TARGET ${_target_name})
                if(_nls_tp_optional)
                    message(STATUS
                        "Third-party '${id}' is optional and did not provide "
                        "'${_target_name}'; continuing without it.")
                else()
                    message(FATAL_ERROR
                        "Third-party '${id}' declares build target '${_target_name}', "
                        "but ${_script} did not create it.")
                endif()
            endif()
        endforeach()
    endif()

    set(NLS_TP_DECLARED_${id} ON PARENT_SCOPE)
endfunction()
