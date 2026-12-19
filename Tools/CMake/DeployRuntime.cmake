cmake_minimum_required(VERSION 3.20)

foreach(required IN ITEMS STAGE_DIR DEST_DIR EXPECTED_MANIFEST)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
if(NOT IS_DIRECTORY "${STAGE_DIR}")
    message(FATAL_ERROR "Runtime stage directory does not exist: ${STAGE_DIR}")
endif()
if(NOT EXISTS "${EXPECTED_MANIFEST}")
    message(FATAL_ERROR "Expected runtime manifest does not exist: ${EXPECTED_MANIFEST}")
endif()

file(MAKE_DIRECTORY "${DEST_DIR}")
file(LOCK "${DEST_DIR}/.nullus-runtime-deploy.lock" GUARD PROCESS TIMEOUT 120)

if(NOT DEFINED CONFIG OR CONFIG STREQUAL "")
    set(manifest_config "NoConfig")
else()
    string(REGEX REPLACE "[^A-Za-z0-9_.-]" "_" manifest_config "${CONFIG}")
endif()
if(DEFINED CONSUMER AND NOT CONSUMER STREQUAL "")
    string(REGEX REPLACE "[^A-Za-z0-9_.-]" "_" manifest_consumer "${CONSUMER}")
    set(MANIFEST "${DEST_DIR}/.nullus-runtime-${manifest_consumer}-${manifest_config}.manifest")
else()
    set(MANIFEST "${DEST_DIR}/.nullus-runtime-${manifest_config}.manifest")
endif()

set(previous_files)
if(EXISTS "${MANIFEST}")
    file(STRINGS "${MANIFEST}" previous_files)
endif()

file(STRINGS "${EXPECTED_MANIFEST}" expected_entries)
set(staged_files)
foreach(relative_path IN LISTS expected_entries)
    string(REPLACE "\\" "/" normalized_relative_path "${relative_path}")
    if(normalized_relative_path STREQUAL "" OR
       IS_ABSOLUTE "${normalized_relative_path}" OR
       normalized_relative_path MATCHES "(^|/)\\.\\.(/|$)")
        message(FATAL_ERROR "Invalid expected runtime manifest entry: ${relative_path}")
    endif()
    if(NOT EXISTS "${STAGE_DIR}/${normalized_relative_path}" OR
       IS_DIRECTORY "${STAGE_DIR}/${normalized_relative_path}")
        message(FATAL_ERROR "Expected runtime file is missing from staging: ${normalized_relative_path}")
    endif()
    list(APPEND staged_files "${normalized_relative_path}")
endforeach()
list(REMOVE_DUPLICATES staged_files)
list(SORT staged_files)

set(other_consumer_files)
file(GLOB other_manifests "${DEST_DIR}/.nullus-runtime-*-${manifest_config}.manifest")
foreach(other_manifest IN LISTS other_manifests)
    if(NOT other_manifest STREQUAL MANIFEST)
        file(STRINGS "${other_manifest}" other_files)
        list(APPEND other_consumer_files ${other_files})
    endif()
endforeach()
foreach(relative_path IN LISTS previous_files)
    string(REPLACE "\\" "/" normalized_relative_path "${relative_path}")
    if(relative_path STREQUAL "" OR
       IS_ABSOLUTE "${relative_path}" OR
       normalized_relative_path MATCHES "(^|/)\\.\\.(/|$)")
        message(FATAL_ERROR "Invalid runtime deployment manifest entry: ${relative_path}")
    endif()
    if(NOT relative_path IN_LIST staged_files AND NOT relative_path IN_LIST other_consumer_files AND
       (NOT DEFINED PRESERVE_FILE OR
        NOT relative_path STREQUAL "${PRESERVE_FILE}"))
        file(REMOVE "${DEST_DIR}/${relative_path}")
    endif()
endforeach()

# Group by destination directory and copy each group with one file(COPY). CMake skips a
# file whose destination carries the source timestamp, so the second and later consumers
# of a shared output directory copy nothing; one process per file made every consumer
# re-read the whole runtime and pushed the last of them past the lock timeout.
set(copy_keys)
foreach(relative_path IN LISTS staged_files)
    get_filename_component(relative_directory "${relative_path}" DIRECTORY)
    if(relative_directory STREQUAL "")
        # A bare file name needs its own key: CMake lists drop empty elements, which would
        # silently skip every runtime file that sits directly in the destination directory.
        set(directory_key "root")
        set(copy_directory_root "")
    else()
        string(REPLACE "/" "_" directory_key "${relative_directory}")
        set(copy_directory_${directory_key} "${relative_directory}")
    endif()
    list(APPEND copy_sources_${directory_key} "${STAGE_DIR}/${relative_path}")
    list(APPEND copy_keys "${directory_key}")
endforeach()
list(REMOVE_DUPLICATES copy_keys)
foreach(directory_key IN LISTS copy_keys)
    set(copy_destination "${DEST_DIR}")
    if(NOT copy_directory_${directory_key} STREQUAL "")
        set(copy_destination "${DEST_DIR}/${copy_directory_${directory_key}}")
    endif()
    file(MAKE_DIRECTORY "${copy_destination}")
    file(COPY ${copy_sources_${directory_key}} DESTINATION "${copy_destination}")
endforeach()

set(manifest_contents "")
foreach(relative_path IN LISTS staged_files)
    string(APPEND manifest_contents "${relative_path}\n")
endforeach()
file(WRITE "${MANIFEST}.tmp" "${manifest_contents}")
file(RENAME "${MANIFEST}.tmp" "${MANIFEST}")
