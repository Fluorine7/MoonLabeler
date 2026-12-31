# SPDX-License-Identifier: GPL-3.0-or-later
# Only promote a completed, verified transfer. A failed extraction is retried.
function(moon_download output url digest)
    if(EXISTS "${output}")
        file(SHA256 "${output}" actual)
        if(NOT actual STREQUAL digest)
            message(FATAL_ERROR "Unexpected contents in ${output}. Move the file aside and retry.")
        endif()
    else()
        message(STATUS "Fetching ${url}")
        file(DOWNLOAD "${url}" "${output}.partial" TLS_VERIFY ON TIMEOUT 450
             EXPECTED_HASH "SHA256=${digest}")
        file(RENAME "${output}.partial" "${output}")
    endif()
endfunction()

function(moon_extract name url digest directory)
    if(EXISTS "${deps}/${directory}/.ready")
        return()
    endif()
    moon_download("${deps}/${name}" "${url}" "${digest}")
    file(ARCHIVE_EXTRACT INPUT "${deps}/${name}" DESTINATION "${deps}")
    file(TOUCH "${deps}/${directory}/.ready")
endfunction()
