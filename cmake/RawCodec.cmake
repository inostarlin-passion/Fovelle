include(FetchContent)

FetchContent_Declare(fovelle_libraw
    URL https://codeload.github.com/LibRaw/LibRaw/tar.gz/refs/tags/0.22.3
    URL_HASH SHA256=7edf96c5b70cff88980a02ab0fc8af125cb6a4a377985573c654439d9d02355c
    TLS_VERIFY ON)
FetchContent_MakeAvailable(fovelle_libraw)

# LibRaw ships these split library sources without a native CMake project.
# Build them for the same architectures as the app, without optional codecs.
file(GLOB_RECURSE libraw_sources CONFIGURE_DEPENDS "${fovelle_libraw_SOURCE_DIR}/src/*.cpp")
# The *_ph translation units are the alternative, aggregated source layout.
list(FILTER libraw_sources EXCLUDE REGEX "/[^/]+_ph\\.cpp$")
add_library(fovelle_raw STATIC ${libraw_sources})
set_target_properties(fovelle_raw PROPERTIES
    AUTOMOC OFF AUTORCC OFF AUTOUIC OFF CXX_CLANG_TIDY "")
target_include_directories(fovelle_raw SYSTEM PUBLIC "${fovelle_libraw_SOURCE_DIR}")
target_compile_definitions(fovelle_raw PUBLIC LIBRAW_NODLL)
set(FOVELLE_LIBRAW_NOTICES "${fovelle_libraw_SOURCE_DIR}/COPYRIGHT"
    "${fovelle_libraw_SOURCE_DIR}/LICENSE.LGPL")
