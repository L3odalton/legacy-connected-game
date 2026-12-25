# cmake -DREPO=<checkout> -DOUT=<header> -P commit_header.cmake
# Writes the commit that is built, for shared/app/build_kind.cpp: "93be8cdd", with a "+" when files
# of the repository are changed. The header is only written anew when that changes.
execute_process(COMMAND git -C "${REPO}" rev-parse --short=8 HEAD
    OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE failed)
if(failed)
    set(commit "unknown")
else()
    # Not "status": that also names files with other line endings only.
    execute_process(COMMAND git -C "${REPO}" diff --quiet HEAD RESULT_VARIABLE changed OUTPUT_QUIET ERROR_QUIET)
    if(changed)
        string(APPEND commit "+")
    endif()
endif()
file(CONFIGURE OUTPUT "${OUT}" CONTENT "#define NHL_BUILD_COMMIT \"${commit}\"\n")
