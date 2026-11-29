# FetchContent can run the patch step again on an already populated source tree.
execute_process(
    COMMAND /usr/bin/patch -p1 -f -F 0 -R -C -i "${WEBP_PATCH_FILE}"
    RESULT_VARIABLE already_applied
    OUTPUT_QUIET ERROR_QUIET)
if(NOT already_applied EQUAL 0)
    execute_process(
        COMMAND /usr/bin/patch -p1 -f -F 0 -i "${WEBP_PATCH_FILE}"
        RESULT_VARIABLE patch_result)
    if(NOT patch_result EQUAL 0)
        message(FATAL_ERROR "Could not apply the libwebp Universal build patch (${patch_result})")
    endif()
endif()
