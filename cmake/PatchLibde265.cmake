# libaom already uses the unqualified source-tarball target name.
set(source "${SOURCE_DIR}/CMakeLists.txt")
file(READ "${source}" code)
string(FIND "${code}" "add_custom_target(dist" offset)
if(NOT offset EQUAL -1)
    string(REPLACE "add_custom_target(dist" "add_custom_target(de265-dist" code "${code}")
    file(WRITE "${source}" "${code}")
endif()

# Keep CICP values defined after the original VUI parser was written,
# including Display P3 primaries and the HLG transfer function.
set(source "${SOURCE_DIR}/libde265/vui.cc")
file(READ "${source}" code)
string(FIND "${code}" "transfer_characteristics > 18" fixed)
if(fixed EQUAL -1)
    if(NOT code MATCHES "colour_primaries >= 11" OR NOT code MATCHES "transfer_characteristics >= 18")
        message(FATAL_ERROR "Could not apply the libde265 VUI color fix")
    endif()
    string(REPLACE "colour_primaries >= 11" "(colour_primaries > 12 && colour_primaries != 22)" code "${code}")
    string(REPLACE "transfer_characteristics >= 18" "transfer_characteristics > 18" code "${code}")
    file(WRITE "${source}" "${code}")
endif()
