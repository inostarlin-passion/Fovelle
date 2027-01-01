# Shared source ownership. Dependencies point from UI to the application
# services and from native adapters to the portable image contracts.
set(FOVELLE_QT Qt${QT_VERSION_MAJOR})

function(fovelle_component target)
    add_library(${target} STATIC ${ARGN})
    target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(${target} PRIVATE QT_DEPRECATED_WARNINGS QT_NO_FOREACH)
endfunction()

fovelle_component(fovelle_async
    src/asyncwork.cpp
)
target_link_libraries(fovelle_async PUBLIC ${FOVELLE_QT}::Core)

fovelle_component(fovelle_image_data
    src/histogram.cpp
    src/colorinformation.cpp
    src/imagedecoding.cpp
    src/svgcolor.cpp
)
target_link_libraries(fovelle_image_data PUBLIC ${FOVELLE_QT}::Gui PRIVATE ZLIB::ZLIB)

fovelle_component(fovelle_platform_imaging
    src/cocoahistogram.mm
    src/cocoahdr.mm
    src/cocoaimagedecoder.mm
    src/heifsequence.mm
    src/videotrack.mm
    src/axrpreview.mm
    src/rawpreview.mm
    src/cocoaimageutils.mm
    src/imageformats.cpp
    src/qvpngthumbnail.cpp
)
target_link_libraries(fovelle_platform_imaging
    PUBLIC fovelle_image_data
    PRIVATE fovelle_async fovelle_raw png_static webpdemux heif
        "-framework Cocoa"
        "-framework CoreGraphics"
        "-framework ImageIO"
        "-framework CoreImage"
        "-framework Metal" "-framework Accelerate"
        "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo"
        "-framework ColorSync"
        "-framework IOSurface"
        "-framework UniformTypeIdentifiers"
)

fovelle_component(fovelle_platform
    src/metalvector.mm
    src/cocoametalrenderer.mm
    src/panmotion.h
    src/cocoawindow.mm
    src/iconcache.cpp
)
target_link_libraries(fovelle_platform
    PUBLIC fovelle_platform_imaging ${FOVELLE_QT}::Widgets
    PRIVATE "-framework Cocoa" "-framework CoreGraphics" "-framework CoreImage"
        "-framework Metal" "-framework MetalPerformanceShaders" "-framework QuartzCore" "-framework IOSurface" "-framework CoreServices"
        "-framework UniformTypeIdentifiers"
)

fovelle_component(fovelle_core
    src/filenavigation.cpp
    src/fileoperations.cpp
    src/imagecoresettings.cpp
    src/qvfileenumerator.cpp
    src/qvimagecore.cpp
    src/qvimageloader.cpp
    src/gifpreview.cpp
    src/qvmovie.cpp
    src/windowsession.cpp
)
target_link_libraries(fovelle_core
    PUBLIC fovelle_async fovelle_image_data
    PRIVATE fovelle_platform_imaging ${FOVELLE_QT}::Svg
)

fovelle_component(fovelle_viewport
    src/axislocker.cpp
    src/logicalpixelfitter.cpp
    src/scrollhelper.cpp
    src/viewportpolicy.cpp
)
target_link_libraries(fovelle_viewport PUBLIC ${FOVELLE_QT}::Widgets)

fovelle_component(fovelle_conversion
    src/conversioncommand.cpp
    src/conversionexecution.cpp
    src/conversioninternals.cpp
    src/conversionlimits.cpp
    src/conversionplanning.cpp
    src/conversionprocess.cpp
    src/conversionprotocol.cpp
    src/imageconversioncodecs.mm
)
set_source_files_properties(src/imageconversioncodecs.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_link_libraries(fovelle_conversion PUBLIC ${FOVELLE_QT}::Core
    PRIVATE fovelle_platform_imaging ${FOVELLE_QT}::Svg ZLIB::ZLIB png_static webpdemux libwebpmux
)

fovelle_component(fovelle_thumbnail
    src/qvthumbnailstrip.cpp
)
target_link_libraries(fovelle_thumbnail PUBLIC fovelle_core ${FOVELLE_QT}::Widgets
    PRIVATE fovelle_platform
)

fovelle_component(fovelle_ui
    src/actionmanager.cpp
    src/conversiondialog.cpp
    src/histogramcontroller.cpp
    src/histogrampanel.cpp
    src/mainwindow.cpp
    src/mainwindow.ui
    src/nativeimagepresentation.cpp
    src/nativedialogs.cpp
    src/openwith.cpp
    src/qvaboutdialog.cpp
    src/qvaboutdialog.ui
    src/qvapplication.cpp
    src/cocoatrackpad.h
    src/panframetiming.h
    src/cocoatrackpad.mm
    src/qvcomparison.cpp
    src/qvgraphicsimageitem.cpp
    src/qvgraphicsview.cpp
    src/qvinfodialog.cpp
    src/qvinfodialog.ui
    src/qvmenu.cpp
    src/qvoptionsdialog.cpp
    src/qvoptionsdialog.ui
    src/qvrenamedialog.cpp
    src/qvshortcutdialog.cpp
    src/qvshortcutdialog.ui
    src/settingsmanager.cpp
    src/shortcutmanager.cpp
    src/simplefonticonengine.cpp
    src/updatechecker.cpp
    src/urldownload.cpp
)
fovelle_link_sparkle(fovelle_ui)
target_link_libraries(fovelle_ui
    PUBLIC fovelle_core fovelle_conversion fovelle_platform fovelle_thumbnail
        fovelle_viewport ${FOVELLE_QT}::Network
    PRIVATE ${FOVELLE_QT}::Concurrent ${FOVELLE_QT}::Svg
)
target_compile_definitions(fovelle_ui PUBLIC
    "VERSION=${PROJECT_VERSION}"
    "VERSION_STRING=\"${PROJECT_VERSION}\""
)
if(QV_DISABLE_ONLINE_VERSION_CHECK)
    target_compile_definitions(fovelle_ui PUBLIC QV_DISABLE_ONLINE_VERSION_CHECK)
endif()
if(DEFINED NIGHTLY)
    target_compile_definitions(fovelle_ui PUBLIC "NIGHTLY=\"${NIGHTLY}\"")
endif()

if(BUILD_TESTS)
    # Only the interactive pan test attaches an observer to the native clock.
    set_property(SOURCE src/cocoatrackpad.mm src/qvgraphicsview.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS FOVELLE_PAN_TESTING)
    # Share the same class layouts and instrumented implementations throughout
    # this test build. Release builds without test targets omit the probes.
    target_compile_definitions(fovelle_platform_imaging PUBLIC FOVELLE_HDR_SURFACE_TESTING)
    target_compile_definitions(fovelle_thumbnail PUBLIC FOVELLE_HDR_SURFACE_TESTING)
    target_compile_definitions(fovelle_core PRIVATE FOVELLE_MOVIE_TEST_METRICS)
endif()

add_library(fovelle_resources OBJECT resources/resources.qrc)
target_link_libraries(fovelle_resources PRIVATE ${FOVELLE_QT}::Core)
