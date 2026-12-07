include(FetchContent)

FetchContent_Declare(fovelle_aom
    URL https://storage.googleapis.com/aom-releases/libaom-3.15.3.tar.gz
    URL_HASH SHA256=12c01dc731ed7b5a999e28120b45bf58a002ba3435a4ba2cfbc1e084a27c9c04
    TLS_VERIFY ON
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_LIST_DIR}/PatchLibaom.cmake")
FetchContent_Declare(fovelle_de265
    URL https://codeload.github.com/strukturag/libde265/tar.gz/refs/tags/v1.1.3
    URL_HASH SHA256=189baa08fd6d2dd34db099de411bd6b2e6bd5eb88e81236a3d0fa3826b9715c4
    TLS_VERIFY ON
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_LIST_DIR}/PatchLibde265.cmake")
FetchContent_Declare(fovelle_heif
    URL https://codeload.github.com/strukturag/libheif/tar.gz/refs/tags/v1.23.7
    URL_HASH SHA256=90e389caad285ca4946461d56d1c115e56bcbb5141d9038050282af91064fbc7
    TLS_VERIFY ON
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
        -P "${CMAKE_CURRENT_LIST_DIR}/PatchLibheif.cmake")

function(fovelle_build_heif_sequence_codecs)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_AUTOUIC OFF)
    # The fetched codecs are built and tested as dependencies. clang-tidy's
    # warnings-as-errors policy applies to Fovelle's sources.
    set(CMAKE_CXX_CLANG_TIDY "")
    set(ENABLE_TOOLS OFF CACHE BOOL "" FORCE)
    set(ENABLE_DOCS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTS OFF CACHE BOOL "" FORCE)
    set(ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(CONFIG_AV1_ENCODER 0 CACHE STRING "" FORCE)
    if(CMAKE_OSX_ARCHITECTURES MATCHES ";")
        # A single AOM configure cannot emit different assembly for two slices.
        set(AOM_TARGET_CPU generic CACHE STRING "" FORCE)
        set(ENABLE_SIMD OFF)
    endif()
    FetchContent_MakeAvailable(fovelle_aom)

    set(ENABLE_DECODER OFF) # libde265's command-line executable
    set(ENABLE_SDL OFF)
    FetchContent_MakeAvailable(fovelle_de265)
    # Use the in-tree static targets even when Homebrew provides these codecs.
    set(CMAKE_DISABLE_FIND_PACKAGE_LIBDE265 TRUE)
    set(LIBDE265_FOUND TRUE)
    set(LIBDE265_INCLUDE_DIRS "${fovelle_de265_SOURCE_DIR}")
    set(LIBDE265_LIBRARIES de265)
    set(CMAKE_DISABLE_FIND_PACKAGE_AOM TRUE)
    set(AOM_FOUND TRUE)
    set(AOM_DECODER_FOUND TRUE)
    set(AOM_INCLUDE_DIRS "${fovelle_aom_SOURCE_DIR}")
    set(AOM_LIBRARIES aom)
    set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
    set(CMAKE_DISABLE_FIND_PACKAGE_Brotli TRUE)
    set(ENABLE_PLUGIN_LOADING OFF)
    set(WITH_X265 OFF)
    set(WITH_X264 OFF)
    set(WITH_OpenH264_DECODER OFF)
    set(WITH_AOM_ENCODER OFF)
    set(WITH_LIBSHARPYUV OFF)
    set(WITH_EXAMPLES OFF)
    set(WITH_GDK_PIXBUF OFF)
    set(BUILD_DOCUMENTATION OFF)
    FetchContent_MakeAvailable(fovelle_heif)
    target_include_directories(heif PRIVATE "${fovelle_de265_BINARY_DIR}")
    # The source archive keeps the API headers under libheif/api and
    # generates libheif/heif_version.h in the build tree.
    target_include_directories(heif BEFORE INTERFACE
        "$<BUILD_INTERFACE:${fovelle_heif_SOURCE_DIR}/libheif/api>"
        "$<BUILD_INTERFACE:${fovelle_heif_BINARY_DIR}>")

    set(FOVELLE_HEIF_NOTICES "${fovelle_heif_SOURCE_DIR}/COPYING" PARENT_SCOPE)
    set(FOVELLE_DE265_NOTICES "${fovelle_de265_SOURCE_DIR}/COPYING" PARENT_SCOPE)
    set(FOVELLE_AOM_NOTICES "${fovelle_aom_SOURCE_DIR}/LICENSE"
        "${fovelle_aom_SOURCE_DIR}/PATENTS" PARENT_SCOPE)

    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/FovelleHeifCodecs-$<CONFIG>.pri" CONTENT
        "INCLUDEPATH += \"${fovelle_heif_SOURCE_DIR}/libheif/api\" \"${fovelle_heif_BINARY_DIR}\"
LIBS += \"$<TARGET_FILE:heif>\" \"$<TARGET_FILE:de265>\" \"$<TARGET_FILE:aom>\" -lz
heif_license.files = \"${fovelle_heif_SOURCE_DIR}/COPYING\"
heif_license.path = Contents/Resources/licenses/libheif
de265_license.files = \"${fovelle_de265_SOURCE_DIR}/COPYING\"
de265_license.path = Contents/Resources/licenses/libde265
aom_license.files = \"${fovelle_aom_SOURCE_DIR}/LICENSE\" \"${fovelle_aom_SOURCE_DIR}/PATENTS\"
aom_license.path = Contents/Resources/licenses/aom
QMAKE_BUNDLE_DATA += heif_license de265_license aom_license
")
endfunction()

fovelle_build_heif_sequence_codecs()
