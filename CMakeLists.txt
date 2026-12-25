cmake_minimum_required(VERSION 3.16)

# Configure the compiler and every target for our single supported macOS ABI.
set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Fovelle target architecture")

function(fovelle_check_target)
    if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" OR
       (DEFINED CMAKE_SYSTEM_NAME AND NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin"))
        message(FATAL_ERROR "Fovelle supports macOS only.")
    endif()
    if(NOT "${CMAKE_OSX_ARCHITECTURES}" STREQUAL "arm64" OR
       (DEFINED ENV{CMAKE_OSX_ARCHITECTURES} AND NOT "$ENV{CMAKE_OSX_ARCHITECTURES}" STREQUAL "arm64"))
        message(FATAL_ERROR "Fovelle requires CMAKE_OSX_ARCHITECTURES=arm64. Use a fresh build directory.")
    endif()
    if(NOT "${CMAKE_OSX_DEPLOYMENT_TARGET}" STREQUAL "15.0")
        message(FATAL_ERROR "Fovelle requires CMAKE_OSX_DEPLOYMENT_TARGET=15.0.")
    endif()
endfunction()
fovelle_check_target()

set(FOVELLE_VERSION_FILE "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
if(NOT EXISTS "${FOVELLE_VERSION_FILE}")
    message(FATAL_ERROR "Missing project version file: ${FOVELLE_VERSION_FILE}")
endif()
file(READ "${FOVELLE_VERSION_FILE}" FOVELLE_VERSION)
string(STRIP "${FOVELLE_VERSION}" FOVELLE_VERSION)
if(NOT FOVELLE_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR
        "VERSION must contain exactly MAJOR.MINOR.PATCH without a v prefix: ${FOVELLE_VERSION}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${FOVELLE_VERSION_FILE}")

project(Fovelle VERSION ${FOVELLE_VERSION} LANGUAGES CXX OBJCXX)
# A toolchain file may change the target during language initialization.
fovelle_check_target()

# Ninja and Makefiles are single-configuration generators. A build without an
# explicit configuration must still produce a shippable, optimized app; an
# explicit -DCMAKE_BUILD_TYPE=Debug/RelWithDebInfo remains authoritative.
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING
        "Build type for single-configuration generators" FORCE)
endif()

option(BUILD_TESTS "Build the deterministic Qt test suite" OFF)
option(FOVELLE_BUILD_TRANSLATIONS "Build and embed Qt translation catalogs" ON)
option(QV_DISABLE_ONLINE_VERSION_CHECK "Disable automatic version checks" OFF)
option(FOVELLE_BUNDLE_GHOSTSCRIPT "Bundle the pinned AGPL Ghostscript runtime" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 QUIET COMPONENTS Core Gui Network Widgets Svg Concurrent)
if(Qt6_FOUND)
    set(QT_VERSION_MAJOR 6)
else()
    find_package(Qt5 REQUIRED COMPONENTS Core Gui Network Widgets Svg Concurrent)
    set(QT_VERSION_MAJOR 5)
endif()

find_package(ZLIB REQUIRED)

include(cmake/Sparkle.cmake)
include(cmake/ThumbnailCodecs.cmake)
include(cmake/RawCodec.cmake)
include(cmake/HeifSequenceCodecs.cmake)

include(cmake/Components.cmake)

add_executable(${PROJECT_NAME} MACOSX_BUNDLE
    src/main.cpp
    $<TARGET_OBJECTS:fovelle_resources>
)
target_link_libraries(${PROJECT_NAME} PRIVATE fovelle_ui)
target_compile_definitions(${PROJECT_NAME} PRIVATE QT_DEPRECATED_WARNINGS QT_NO_FOREACH)
fovelle_embed_sparkle(${PROJECT_NAME})
set_target_properties(${PROJECT_NAME} PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "@executable_path/../Frameworks")

# macdeployqt skips offscreen when selecting plugins, so include it before deployment.
set(offscreen_platform Qt${QT_VERSION_MAJOR}::QOffscreenIntegrationPlugin)
if(NOT TARGET ${offscreen_platform})
    message(FATAL_ERROR "The selected Qt must provide the offscreen platform plugin for conversion")
endif()
set(platform_plugins "$<TARGET_BUNDLE_DIR:${PROJECT_NAME}>/Contents/PlugIns/platforms")
set(bundle_output "${CMAKE_CURRENT_BINARY_DIR}")
if(CMAKE_CONFIGURATION_TYPES)
    string(APPEND bundle_output "/$<CONFIG>")
endif()
set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:${offscreen_platform}>")
add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    BYPRODUCTS "${bundle_output}/Fovelle.app/Contents/PlugIns/platforms/libqoffscreen.dylib"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${platform_plugins}"
    COMMAND /usr/bin/ditto --arch arm64 "$<TARGET_FILE:${offscreen_platform}>" "${platform_plugins}/libqoffscreen.dylib"
    VERBATIM)

set(MACOSX_BUNDLE_ICON_FILE "qView.icns")
set(app_icon_macos "${CMAKE_CURRENT_SOURCE_DIR}/dist/mac/${MACOSX_BUNDLE_ICON_FILE}")
set_source_files_properties(${app_icon_macos} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
set_source_files_properties("${FOVELLE_LIBPNG_LICENSE}" PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/libpng")
set_source_files_properties(${FOVELLE_LIBWEBP_NOTICES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/libwebp")
set_source_files_properties(${FOVELLE_LIBRAW_NOTICES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/libraw")
set_source_files_properties(${FOVELLE_HEIF_NOTICES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/libheif")
set_source_files_properties(${FOVELLE_DE265_NOTICES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/libde265")
set_source_files_properties(${FOVELLE_AOM_NOTICES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources/licenses/aom")
target_sources(${PROJECT_NAME} PRIVATE
    ${app_icon_macos} "${FOVELLE_LIBPNG_LICENSE}" ${FOVELLE_LIBWEBP_NOTICES} ${FOVELLE_LIBRAW_NOTICES}
    ${FOVELLE_HEIF_NOTICES} ${FOVELLE_DE265_NOTICES} ${FOVELLE_AOM_NOTICES})

set(MACOSX_ICON_FILENAME ${MACOSX_BUNDLE_ICON_FILE})
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/dist/mac/Info.plist.in"
    "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
    @ONLY
)
set_target_properties(${PROJECT_NAME} PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.inostarlin-passion.Fovelle"
    MACOSX_BUNDLE_BUNDLE_NAME "Fovelle"
    MACOSX_BUNDLE_COPYRIGHT "Copyright © 2018–2025 jurplel and qView contributors; Fovelle modifications © 2026 Fovelle contributors"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
)
include(cmake/AXRQuickLook.cmake)

if(FOVELLE_BUNDLE_GHOSTSCRIPT)
    # Make changes to the staging policy or license notice invalidate the
    # bundle link step, so the POST_BUILD copy cannot silently become stale.
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/dist/scripts/prepare-ghostscript.sh"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ghostscript/NOTICE.md")
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E env
            "FOVELLE_GHOSTSCRIPT=$ENV{FOVELLE_GHOSTSCRIPT}"
            bash "${CMAKE_CURRENT_SOURCE_DIR}/dist/scripts/prepare-ghostscript.sh"
            --output "$<TARGET_BUNDLE_DIR:${PROJECT_NAME}>/Contents/Resources/ghostscript"
        VERBATIM
        COMMENT "Staging the AGPL Ghostscript runtime for EPS support"
    )
endif()

if(FOVELLE_BUILD_TRANSLATIONS)
    # A multilingual build without LinguistTools silently produces an
    # English-only bundle, while the settings dialog enumerates only embedded
    # .qm resources. Treat catalogs as a required release input instead.
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS LinguistTools)
    # Keep the extraction template out of the shipped languages. Work on a copy
    # so a review can preserve the additional keys checked by ui_catalog_audit.py.
    # Explicit paths include Objective-C++ messages missed by directory scans.
    file(GLOB translation_inputs CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/src/*.h"
        "${PROJECT_SOURCE_DIR}/src/*.mm" "${PROJECT_SOURCE_DIR}/src/*.ui")
    add_custom_target(fovelle_translation_template
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/i18n/template.ts"
            "${CMAKE_CURRENT_BINARY_DIR}/template.ts"
        COMMAND Qt${QT_VERSION_MAJOR}::lupdate ${translation_inputs}
            -locations none -ts "${CMAKE_CURRENT_BINARY_DIR}/template.ts"
        VERBATIM)

    # SettingsManager loads Qt's own translations separately from the app.
    # Query only the selected Qt installation. Some distributions omit catalogs.
    set(FOVELLE_QT_TRANSLATIONS_DIR "" CACHE PATH "Override Qt's translation directory")
    set(qt_catalog_dir "${FOVELLE_QT_TRANSLATIONS_DIR}")
    if(NOT qt_catalog_dir AND TARGET Qt${QT_VERSION_MAJOR}::qmake)
        get_target_property(qt_query_tool Qt${QT_VERSION_MAJOR}::qmake LOCATION)
        execute_process(COMMAND "${qt_query_tool}" -query QT_INSTALL_TRANSLATIONS
            OUTPUT_VARIABLE qt_catalog_dir OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE query_result)
        if(NOT query_result STREQUAL "0")
            set(qt_catalog_dir "")
        endif()
    endif()
    set(qtbase_entries "")
    foreach(locale IN ITEMS de es fr ja ko ru zh_CN)
        set(name "qtbase_${locale}.qm")
        if(qt_catalog_dir AND EXISTS "${qt_catalog_dir}/${name}")
            string(REPLACE "&" "&amp;" path "${qt_catalog_dir}/${name}")
            string(REPLACE "<" "&lt;" path "${path}")
            string(REPLACE ">" "&gt;" path "${path}")
            string(APPEND qtbase_entries "    <file alias=\"${name}\">${path}</file>\n")
        endif()
    endforeach()
    if(qtbase_entries)
        set(qtbase_qrc "${CMAKE_CURRENT_BINARY_DIR}/Fovelle_qtbase.qrc")
        file(WRITE "${qtbase_qrc}"
            "<RCC>\n  <qresource prefix=\"/qt-translations\">\n${qtbase_entries}  </qresource>\n</RCC>\n")
        target_sources(${PROJECT_NAME} PRIVATE "${qtbase_qrc}")
    else()
        message(WARNING "No Qt base catalogs found. Set FOVELLE_QT_TRANSLATIONS_DIR to provide them.")
    endif()

    set(FOVELLE_TRANSLATIONS
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/qview_es.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/qview_ja.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/qview_zh_Hans.ts"
        "${CMAKE_CURRENT_SOURCE_DIR}/i18n/qview_zh_Hant.ts"
    )
    if(QT_VERSION_MAJOR EQUAL 6)
        qt_add_translations(${PROJECT_NAME}
            TS_FILES ${FOVELLE_TRANSLATIONS}
            RESOURCE_PREFIX /i18n
        )
    else()
        qt5_add_translation(FOVELLE_QM_FILES ${FOVELLE_TRANSLATIONS})

        # qt5_add_translation only generates .qm files; unlike the Qt 6
        # target-based helper, it does not embed them. Generate an equivalent
        # /i18n resource so the runtime lookup is identical on both versions.
        set(FOVELLE_TRANSLATION_QRC "${CMAKE_CURRENT_BINARY_DIR}/Fovelle_translations.qrc")
        set(FOVELLE_TRANSLATION_QRC_CONTENT "<RCC>\n  <qresource prefix=\"/i18n\">\n")
        foreach(FOVELLE_QM_FILE IN LISTS FOVELLE_QM_FILES)
            get_filename_component(FOVELLE_QM_NAME "${FOVELLE_QM_FILE}" NAME)
            string(APPEND FOVELLE_TRANSLATION_QRC_CONTENT
                "    <file>${FOVELLE_QM_NAME}</file>\n"
            )
        endforeach()
        string(APPEND FOVELLE_TRANSLATION_QRC_CONTENT "  </qresource>\n</RCC>\n")
        file(WRITE "${FOVELLE_TRANSLATION_QRC}" "${FOVELLE_TRANSLATION_QRC_CONTENT}")

        qt5_add_resources(FOVELLE_TRANSLATION_RESOURCE_SOURCES "${FOVELLE_TRANSLATION_QRC}")
        target_sources(${PROJECT_NAME} PRIVATE ${FOVELLE_TRANSLATION_RESOURCE_SOURCES})
    endif()
endif()

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME} BUNDLE DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/Fovelle)

if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
