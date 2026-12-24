if(NOT DEFINED CPACK_TEMPORARY_DIRECTORY
   OR NOT DEFINED CPACK_TOPLEVEL_DIRECTORY
   OR NOT DEFINED CPACK_PACKAGE_DIRECTORY
   OR NOT DEFINED CPACK_PACKAGE_FILE_NAME)
    message(FATAL_ERROR "CPack External staging variables are incomplete")
endif()

set(_archive "${CPACK_PACKAGE_DIRECTORY}/${CPACK_PACKAGE_FILE_NAME}.zip")
file(GLOB_RECURSE _staged_files "${CPACK_TEMPORARY_DIRECTORY}/*")
list(LENGTH _staged_files _staged_file_count)
message(STATUS "CPack staging root: ${CPACK_TEMPORARY_DIRECTORY} (${_staged_file_count} entries)")
file(REMOVE "${_archive}" "${_archive}.sha256")

find_program(_crystal_powershell NAMES powershell pwsh REQUIRED)
get_filename_component(_crystal_cmake_dir "${CMAKE_CURRENT_LIST_FILE}" DIRECTORY)
set(_crystal_zip_script "${_crystal_cmake_dir}/../tools/create-reproducible-zip.ps1")
execute_process(
    COMMAND
        "${_crystal_powershell}"
        -NoProfile
        -ExecutionPolicy Bypass
        -File "${_crystal_zip_script}"
        -SourceDirectory "${CPACK_TEMPORARY_DIRECTORY}"
        -OutputArchive "${_archive}"
    RESULT_VARIABLE _crystal_zip_result
)
if(NOT _crystal_zip_result EQUAL 0)
    message(FATAL_ERROR "Reproducible ZIP creation failed")
endif()

file(SHA256 "${_archive}" _archive_sha256)
file(WRITE "${_archive}.sha256"
    "${_archive_sha256}  ${CPACK_PACKAGE_FILE_NAME}.zip\n")

message(STATUS "Created reproducible package: ${_archive}")
message(STATUS "Package SHA-256: ${_archive_sha256}")
