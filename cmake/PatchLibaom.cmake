# libaom appends its compiler probes to the shared configuration flag cache.
# Keep those entries private and apply them only in its own build directory.
set(compiler_tests "${SOURCE_DIR}/cmake/compiler_tests.cmake")
file(READ "${compiler_tests}" code)
if(NOT code MATCHES "AOM_PRIVATE_C_FLAGS_")
    foreach(flags IN ITEMS C_FLAGS CXX_FLAGS EXE_LINKER_FLAGS)
        set(original "CMAKE_${flags}_")
        if(NOT code MATCHES "${original}")
            message(FATAL_ERROR "Could not isolate libaom's ${flags} cache entries")
        endif()
        string(REPLACE "${original}" "AOM_PRIVATE_${flags}_" code "${code}")
    endforeach()
    file(WRITE "${compiler_tests}" "${code}")
endif()

set(project_file "${SOURCE_DIR}/CMakeLists.txt")
file(READ "${project_file}" code)
if(NOT code MATCHES "aom_private_flag")
    file(APPEND "${project_file}" [=[

foreach(aom_private_flag IN LISTS AOM_C_CONFIGS AOM_CXX_CONFIGS AOM_EXE_LINKER_CONFIGS)
  string(REPLACE "AOM_PRIVATE_" "CMAKE_" aom_local_flag "${aom_private_flag}")
  set(${aom_local_flag} "${${aom_local_flag}} ${${aom_private_flag}}")
endforeach()
]=])
endif()
