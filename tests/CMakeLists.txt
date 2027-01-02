find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Explicit zero disables CTest execution timeouts, including inherited defaults.
# QtTest retains its own framework watchdog; functional timing assertions remain.
function(fovelle_set_test_timeouts)
    get_property(registered_tests DIRECTORY PROPERTY TESTS)
    set_tests_properties(${registered_tests} PROPERTIES TIMEOUT 0)
endfunction()

add_executable(fovelle_acceleration_tests acceleration_tests.cpp)
target_link_libraries(fovelle_acceleration_tests PRIVATE fovelle_core fovelle_platform)
add_test(NAME FovelleAcceleration COMMAND fovelle_acceleration_tests)

add_executable(fovelle_histogram_tests histogram_tests.cpp histogram_tiles.mm
    $<TARGET_OBJECTS:fovelle_resources>)
target_link_libraries(fovelle_histogram_tests PRIVATE fovelle_ui Qt${QT_VERSION_MAJOR}::Test
    "-framework CoreImage" "-framework Cocoa")
target_compile_definitions(fovelle_histogram_tests PRIVATE
    FOVELLE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/data/")
set_property(TARGET fovelle_histogram_tests APPEND PROPERTY BUILD_RPATH "${FOVELLE_SPARKLE_ROOT}")
add_test(NAME FovelleHistogram COMMAND fovelle_histogram_tests)
set_tests_properties(FovelleHistogram PROPERTIES LABELS histogram
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
if(FOVELLE_BUILD_TRANSLATIONS)
    target_compile_definitions(fovelle_histogram_tests PRIVATE FOVELLE_CATALOGS="${PROJECT_BINARY_DIR}/")
    add_dependencies(fovelle_histogram_tests Fovelle_lrelease)
endif()

add_executable(fovelle_tests
    tst_qviewtests.cpp
    about_update_tests.mm
    native_titlebar_probe.mm
    native_color_fixtures.mm
    performance_display_probe.mm
    trackpad_input.mm
    $<TARGET_OBJECTS:fovelle_resources>
)
target_link_libraries(fovelle_tests PRIVATE fovelle_ui Qt${QT_VERSION_MAJOR}::Test
    Qt${QT_VERSION_MAJOR}::Svg Qt${QT_VERSION_MAJOR}::Concurrent
    "-framework Cocoa" "-framework ImageIO" "-framework CoreImage" "-framework ColorSync"
    "-framework ScreenCaptureKit" "-framework CoreMedia" "-framework CoreVideo")
set_property(TARGET fovelle_tests APPEND PROPERTY BUILD_RPATH "${FOVELLE_SPARKLE_ROOT}")

# Interactive, foreground-only tool. Never launch it in the default test suite.
add_executable(FovellePanTest MACOSX_BUNDLE EXCLUDE_FROM_ALL
    manual_pan.mm manual_pan_report.cpp performance_display_probe.mm trackpad_input.mm
    "${app_icon_macos}" $<TARGET_OBJECTS:fovelle_resources>)
set_source_files_properties("${app_icon_macos}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_link_libraries(FovellePanTest PRIVATE fovelle_ui "-framework Cocoa"
    "-framework ScreenCaptureKit" "-framework CoreMedia" "-framework CoreVideo")
target_compile_definitions(FovellePanTest PRIVATE FOVELLE_PAN_TESTING QT_NO_FOREACH)
set_target_properties(FovellePanTest PROPERTIES
    BUILD_RPATH "${FOVELLE_SPARKLE_ROOT}"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.inostarlin-passion.FovellePanTest"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_NAME "FovellePanTest")

target_compile_definitions(fovelle_tests PRIVATE
    "FOVELLE_TEST_FIXTURE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/data\""
    QT_DEPRECATED_WARNINGS
    QT_NO_FOREACH
)
if(FOVELLE_BUILD_TRANSLATIONS)
    target_compile_definitions(fovelle_tests PRIVATE
        "FOVELLE_TRANSLATIONS_DIR=\"${PROJECT_BINARY_DIR}\""
    )
    if(TARGET Fovelle_lrelease)
        add_dependencies(fovelle_tests Fovelle_lrelease)
    endif()
endif()

option(FOVELLE_REQUIRE_PORTABLE_HDR "Require real portable HDR regressions (no skips)" ON)
option(FOVELLE_EXTENDED_TESTS "Register the full historical regression matrix (long-running)" OFF)
option(FOVELLE_REGRESSION_TESTS "Register the CI regression suite" OFF)

add_test(NAME FovelleConversionDockStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/conversion_dock_contract.py)
add_test(NAME FovelleConversionDock COMMAND /usr/bin/xcrun swift
    ${CMAKE_CURRENT_SOURCE_DIR}/conversion_dock_probe.swift $<TARGET_BUNDLE_DIR:Fovelle>)
set_tests_properties(FovelleConversionDockStatic FovelleConversionDock
    PROPERTIES LABELS "conversion;dock" TIMEOUT 0)
set_tests_properties(FovelleConversionDock PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")

add_test(NAME FovelleSvgCssStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/svg_css_static.py)
add_test(NAME FovelleSvgCssDynamic COMMAND fovelle_tests
    testSvgCssTheme testSvgCssZoomTile testSvgCssFallback testSvgCssWideColor)
set_tests_properties(FovelleSvgCssStatic FovelleSvgCssDynamic PROPERTIES LABELS svg TIMEOUT 0)
set_tests_properties(FovelleSvgCssDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;FOVELLE_TEST_SUITE=ImageLoaderTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
execute_process(COMMAND ${Python3_EXECUTABLE} -c "import PIL"
    RESULT_VARIABLE FOVELLE_CONVERSION_PILLOW OUTPUT_QUIET ERROR_QUIET)
if(FOVELLE_CONVERSION_PILLOW EQUAL 0)
    add_test(NAME FovelleOutputEstimates COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/conversion_tests.py $<TARGET_FILE:Fovelle>
        ConversionTests.test_cl13_encoder_and_numeric_limits ConversionTests.test_bmp_estimate_staging_bound
        ConversionTests.test_large_streaming_estimate ConversionTests.test_cw06_measured_output_bytes
        ConversionTests.test_cw07_estimate_limit_is_nonfatal ConversionTests.test_cv06_pages)
    set_tests_properties(FovelleOutputEstimates PROPERTIES LABELS conversion RUN_SERIAL TRUE
        ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
    add_test(NAME FovelleSvgConversion COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/conversion_tests.py $<TARGET_FILE:Fovelle>
        ConversionTests.test_svg_static_contract ConversionTests.test_svg_theme_and_text
        ConversionTests.test_svgz_size_alpha_and_icc ConversionTests.test_svg_external_content_and_limits
        ConversionTests.test_svg_batch_publication)
    set_tests_properties(FovelleSvgConversion PROPERTIES LABELS svg TIMEOUT 0
        ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
    add_test(NAME FovelleAvifSequenceConversion COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/conversion_tests.py $<TARGET_FILE:Fovelle>
        ConversionTests.test_avif_sequence_conversion)
    set_tests_properties(FovelleAvifSequenceConversion PROPERTIES LABELS conversion TIMEOUT 0
        ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
endif()

function(fovelle_architecture_test component library)
    set(target fovelle_architecture_${component})
    add_executable(${target} architecture_${component}.cpp)
    target_link_libraries(${target} PRIVATE ${library} Qt${QT_VERSION_MAJOR}::Test)
    if(FOVELLE_EXTENDED_TESTS OR component STREQUAL "core")
        add_test(NAME ${target} COMMAND ${target})
        set_tests_properties(${target} PROPERTIES LABELS architecture TIMEOUT 0)
    endif()
endfunction()
fovelle_architecture_test(async fovelle_async)
fovelle_architecture_test(core fovelle_core)
fovelle_architecture_test(platform fovelle_platform)
if(FOVELLE_EXTENDED_TESTS)
    set_tests_properties(fovelle_architecture_platform PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=cocoa")
endif()
fovelle_architecture_test(viewport fovelle_viewport)
fovelle_architecture_test(thumbnail fovelle_thumbnail)
fovelle_architecture_test(conversion fovelle_conversion)
target_link_libraries(fovelle_architecture_conversion PRIVATE Qt${QT_VERSION_MAJOR}::Gui)

add_executable(fovelle_imageloader_lifecycle_tests tst_imageloader_lifecycle.cpp)
target_link_libraries(fovelle_imageloader_lifecycle_tests PRIVATE
    fovelle_core Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME FovelleImageLoaderLifecycle COMMAND fovelle_imageloader_lifecycle_tests)
set_tests_properties(FovelleImageLoaderLifecycle PROPERTIES LABELS architecture TIMEOUT 0)

add_test(NAME FovelleResponsiveUiStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/responsive_ui_static.py)
add_test(NAME FovelleResponsiveUi COMMAND fovelle_tests
    testThumbnailPreviewKeepsGuiResponsive testThumbnailPreviewResizeRetainsDemand
    testFileInfoKeepsGuiResponsive
    testConversionSourceAdmissionKeepsGuiResponsive testFrameExportKeepsGuiResponsive
    testRecentOpenKeepsGuiResponsive testRecentAuditIgnoresSupersededList -v1)
set_tests_properties(FovelleResponsiveUiStatic FovelleResponsiveUi PROPERTIES
    TIMEOUT 0 LABELS "responsiveness")
set_tests_properties(FovelleResponsiveUi PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleWindowInteractionAudit COMMAND fovelle_tests
    testMaximizeRestoreAndResize testThumbnailScrollSubmission testThumbnailContinuousScroll testThumbnailRawScroll
    testThumbnailHideAcrossWindowBoundary
    testHelpMenuContract testWebsiteHelpActionAndContextMenuContract testLanguageRestartAlertCentersOnSettings
    testThemeAppliesNativeAppearanceAndViewportBackground)
add_test(NAME FovelleIccDescription COMMAND fovelle_tests testIccDescription)
set_tests_properties(FovelleIccDescription PROPERTIES LABELS "color;regression"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleFileInfoLocalizationAudit COMMAND fovelle_tests
    testFileInfoFixedSize testFileInfoUnbrokenValue testFileInfoModifiedUsesUiLanguageFormats)
add_test(NAME FovelleOpenUrlAudit COMMAND fovelle_tests
    testOpenUrlPrefersNewestValidRequest testDownloadValidatesAbsoluteImageUrl)
set_tests_properties(FovelleWindowInteractionAudit FovelleFileInfoLocalizationAudit
    FovelleOpenUrlAudit PROPERTIES RUN_SERIAL TRUE TIMEOUT 0)
set_tests_properties(FovelleWindowInteractionAudit PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
set_tests_properties(FovelleFileInfoLocalizationAudit PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
set_tests_properties(FovelleOpenUrlAudit PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=RemediationTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovellePerformanceCatalog
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/interaction_performance.py --check-catalog)
add_test(NAME FovellePerformanceFrameStatistics
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_interaction_frames.py)
add_test(NAME FovelleRefresh120Statistics
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_refresh_120.py)
add_test(NAME FovellePerformanceVectorReuse COMMAND fovelle_tests testVectorZoomReuse)
set_tests_properties(FovellePerformanceVectorReuse PROPERTIES RUN_SERIAL TRUE LABELS "vector;performance"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=ImageLoaderTests")
add_test(NAME FovelleMovieSeek COMMAND fovelle_tests testMovieBoundedCache)
set_tests_properties(FovelleMovieSeek PROPERTIES RUN_SERIAL TRUE LABELS "animation"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=RemediationTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovellePerformanceContracts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/performance_contract.py)
add_test(NAME FovellePreloadScenarios COMMAND fovelle_imageloader_lifecycle_tests
    testPreloadJumpCancellation testPreloadAdmissionFallback testPreloadScenario -v1)
set_tests_properties(FovellePreloadScenarios PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME FovellePreloadWindow COMMAND fovelle_tests testNavigationPreloadWindow -v1)
set_tests_properties(FovellePreloadWindow PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovellePreloadVisible COMMAND fovelle_tests testAdjacentPreloadThroughput testPreloadVisibleLatency -v1)
set_tests_properties(FovellePreloadVisible PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_executable(fovelle_pan_timing_tests panframetiming.cpp)
target_include_directories(fovelle_pan_timing_tests PRIVATE ../src)
add_test(NAME FovellePanTiming COMMAND fovelle_pan_timing_tests)
add_executable(fovelle_pan_motion_tests panmotion.cpp)
target_include_directories(fovelle_pan_motion_tests PRIVATE ../src)
target_link_libraries(fovelle_pan_motion_tests PRIVATE Qt${QT_VERSION_MAJOR}::Core)
add_test(NAME FovellePanMotion COMMAND fovelle_pan_motion_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/data/pan")

add_test(NAME FovelleGestureBursts COMMAND fovelle_tests testGestureBursts
    testInteractionFrames testDualHDRInteraction testTrackpadStart testTrackpadTrajectory testTrackpadEvidence testTrackpadPan testQtPanLifecycle testCompareTrackpadPan
    testThumbnailTrackpad testThumbnailPan -v1)
set_tests_properties(FovelleGestureBursts PROPERTIES RUN_SERIAL TRUE LABELS "viewport;performance"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleNativeZoomUpdateBudget COMMAND fovelle_tests testInteractionPerformance -v1)
set_tests_properties(FovelleNativeZoomUpdateBudget PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1;FOVELLE_VERIFY_NATIVE_ZOOM_BUDGET=1")

add_executable(fovelle_scrollhelper_tests tst_scrollhelper.cpp)
target_link_libraries(fovelle_scrollhelper_tests PRIVATE fovelle_viewport Qt${QT_VERSION_MAJOR}::Test)
add_test(NAME FovelleScrollHelper COMMAND fovelle_scrollhelper_tests)
set_tests_properties(FovelleScrollHelper PROPERTIES LABELS "architecture;viewport" TIMEOUT 0)

# This is an opt-in system-level reproduction driver. Unlike the QtTest target
# above, it launches the real app and posts a fixed CoreGraphics HID drag
# trajectory through kCGHIDEventTap. The external fixture is deliberately
# configurable because it lives on the developer's mounted test volume and is
# not available on hosted CI runners. Keep it out of the default CTest gate:
# an installed fixture and Accessibility/Post Event permissions are external
# state, so a local desktop run must opt into this test explicitly.
option(FOVELLE_ENABLE_NATIVE_DRAG_REPRODUCTION
    "Register the Accessibility-dependent native drag reproduction in CTest"
    OFF)

add_executable(fovelle_native_drag_helper
    native_drag_helper.mm
)
set_target_properties(fovelle_native_drag_helper PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_link_libraries(fovelle_native_drag_helper PRIVATE
    "-framework AppKit"
    "-framework ApplicationServices"
    "-framework CoreGraphics"
)

set(FOVELLE_NATIVE_DRAG_IMAGE
    "/Volumes/CRYSTAL/仓库/Fovelle App/sdr_test/3.jpeg"
    CACHE FILEPATH "Image used by the native CoreGraphics drag reproduction")
if(FOVELLE_ENABLE_NATIVE_DRAG_REPRODUCTION)
    add_test(NAME FovelleNativeDragReproduction
        COMMAND fovelle_native_drag_helper
            --app "$<TARGET_FILE:Fovelle>"
            --image "${FOVELLE_NATIVE_DRAG_IMAGE}"
    )
    set_tests_properties(FovelleNativeDragReproduction PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 0
        LABELS "native-ui;fullscreen;requires-accessibility"
    )
endif()

add_executable(fovelle_sparkle_probe sparkle_standard_ui_probe.mm)
set_target_properties(fovelle_sparkle_probe PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "@executable_path/../Frameworks")
target_compile_options(fovelle_sparkle_probe PRIVATE -fobjc-arc)
target_link_libraries(fovelle_sparkle_probe PRIVATE "${FOVELLE_SPARKLE_FRAMEWORK}" "-framework AppKit")
# Keep the older-Qt sampled ICC backend executable on the current CI toolchain.
add_executable(fovelle_legacy_bt709_tests legacy_bt709_tests.cpp ../src/colorinformation.cpp)
target_include_directories(fovelle_legacy_bt709_tests PRIVATE ../src)
target_compile_definitions(fovelle_legacy_bt709_tests PRIVATE FOVELLE_TEST_LEGACY_BT709)
target_link_libraries(fovelle_legacy_bt709_tests PRIVATE
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui Qt${QT_VERSION_MAJOR}::Test ZLIB::ZLIB)

# Default local smoke checks. CI runs the same registrations before adding
# native update, HDR, conversion and localization coverage.
add_test(NAME FovelleConversionDimensions COMMAND fovelle_tests
    testConversionDimensionLayout testConversionCustomInteraction testConversionCustomContext
    testConversionCustomInvalidInput testConversionStableGeometry)
set_tests_properties(FovelleConversionDimensions PROPERTIES RUN_SERIAL TRUE LABELS "conversion"
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleConversionOpening COMMAND fovelle_tests
    testConversionEditorFocus testSingleConversionOpeningFrame testSingleConversionOpeningFallback)
set_tests_properties(FovelleConversionOpening PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    LABELS "conversion-opening"
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleComparisonStability COMMAND fovelle_tests
    testCompareFirstLoadKeepsReference testCompareReplacementKeepsReference
    testCompareDividerRefitsReference testCompareWheelOwnershipEnds testCompareZoomHeadersCoalesce)
set_tests_properties(FovelleComparisonStability PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    LABELS "compare;dynamic"
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleSettingsGeneralScrollbar COMMAND fovelle_tests
    testSettingsGeneralScrollbarOnOpen testSettingsGeneralScrollbarOnTabReturn
    testSettingsGeneralScrollbarWithOverflow)
set_tests_properties(FovelleSettingsGeneralScrollbar PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    LABELS "settings;dynamic"
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleSettingsFocus COMMAND fovelle_tests testSettingsBlocksMainWindowInput)
set_tests_properties(FovelleSettingsFocus PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    LABELS "settings;dynamic"
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleLocalWindows COMMAND fovelle_tests
    testStartupMenusReadyBeforeEvents testNewWindowStartsMaximized testThumbnailContent:jpeg)
set_tests_properties(FovelleLocalWindows PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleApplicationEvents COMMAND fovelle_tests)
set_tests_properties(FovelleApplicationEvents PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=ApplicationEventTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleApplicationCliStartup COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/application_startup_regression.py $<TARGET_FILE:Fovelle>)
set_tests_properties(FovelleApplicationCliStartup PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
if(CMAKE_GENERATOR STREQUAL "Ninja")
    add_test(NAME FovelleOffscreenIncrementalBuild COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/offscreen_incremental_build.py ${CMAKE_COMMAND}
        ${PROJECT_BINARY_DIR} $<TARGET_BUNDLE_DIR:Fovelle>)
    set_tests_properties(FovelleOffscreenIncrementalBuild PROPERTIES RUN_SERIAL TRUE)
endif()

add_test(NAME FovelleRawSamples COMMAND fovelle_tests testSampleRawThumbnails)
set_tests_properties(FovelleRawSamples PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleHdrHeifDecoding COMMAND fovelle_tests testColorHdrHeifFrames)
set_tests_properties(FovelleHdrHeifDecoding PROPERTIES TIMEOUT 0 LABELS "hdr"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;FOVELLE_TEST_SUITE=ImageLoaderTests")
add_test(NAME FovelleHdrHeifPlayback COMMAND fovelle_tests testHdrHeifNativePlayback)
set_tests_properties(FovelleHdrHeifPlayback PROPERTIES RUN_SERIAL TRUE TIMEOUT 0 LABELS "hdr;native-ui"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleHDRNavigation COMMAND fovelle_tests
    testHDRNavigationContinuity testHDRBrightnessPresentedClock testHDRBrightnessOnDisplay
    testHDRWindowFocusDimsWholeImage)
set_tests_properties(FovelleHDRNavigation PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleHDRInteractionStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_interaction_static.py)
add_test(NAME FovelleHDRInteractionDynamic COMMAND fovelle_tests
    testPresentationTiming testDisplayFrameRatePolicy testSlowMetalPan testHDRPanCoalescesAndParks testHDRSettledSurfacePanAndRetarget
    testHDRSurfaceWithPreloadOccupancy testHDRBrightnessWaitsForStableHeadroom
    testHDRBrightnessFollowsRisingHeadroom
    testHDRBrightnessRepeatsAfterStall
    testHDRPresentationUsesSDRAndHDRPixels -v1)
set_tests_properties(FovelleHDRInteractionStatic PROPERTIES LABELS "hdr;static")
set_tests_properties(FovelleHDRInteractionDynamic PROPERTIES RUN_SERIAL TRUE
    LABELS "hdr;native-ui"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=HDRPolicyTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleDefaultFitScrollBars
    COMMAND fovelle_tests testDefaultFitScrollBars -v1)
set_tests_properties(FovelleDefaultFitScrollBars PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "default-fit")

add_test(NAME FovelleViewportInteraction COMMAND fovelle_tests
    testViewportClearsScrollBarsWithImage testViewportFitsExtremeAspectRatios
    testViewportKeyboardScrollingAndFocus testViewportWheelActionsApplyOverScrollBars
    testMouseWheelSettings testNativeRasterHonorsSmoothScalingSetting testLargeSDRSurfaces
    testViewportZoomKeepsPanAndClearsOldPointer testViewportResizePreservesOnlyExactEdges
    testSmallImageOneToOnePolicyUsesViewportAndWindowMode
    testSmallImageOneToOneAppliedWhenOpeningAndBrowsingImages testInitialPresentationWaitsForLayout
    testScrollBarsMatchTheme
    testVectorFormatsUseDocumentSceneItem
    testTouchpadPanUsesPixelsWithoutChangingZoom testTouchpadWheelRespectsConfiguredZoomWithScrollBars
    testNativePinchZoomChangesScaleAtGesturePosition testNativePanChangesViewport
    testBoundaryNavigationKeepsZoom testSuccessfulNavigationAppliesZoomPreference
    testPanConstraintTiming)
set_tests_properties(FovelleViewportInteraction PROPERTIES RUN_SERIAL TRUE
    LABELS "viewport;dynamic"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleNavigationHintViewport COMMAND fovelle_tests
    testPreviousNavigationButtonAtFirst testNextNavigationButtonAtLast
    testNavigationButtonsClickSwitchesFiles testNavigationClickIsolation
    testNavigationBoundaryHintFeedbackAndAppearance testNavigationBoundaryHintTracksViewport -v1)
set_tests_properties(FovelleNavigationHintViewport PROPERTIES RUN_SERIAL TRUE
    LABELS "navigation;hint;viewport"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleDocumentState COMMAND fovelle_tests
    testComparisonInfoTracksPane testComparisonOpenWithTracksPane
    testRecentExitsComparison testDownloadDocumentState testImageDropAcceptance
    testDropNeverMovesSource testPageColorSettings)
set_tests_properties(FovelleDocumentState PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleFileOperationRegressions COMMAND fovelle_tests
    testClipboardImageWithoutFile testRenameRejectsDirectoryChange testTrashAcceptsReadOnlyFile
    testReloadAfterMissingFile testComparisonFileActionsFollowActivePane
    testZoomCustomDialogStartsAtCurrentLevel testZoomCustomDialogPreservesSubOnePercentFit)
set_tests_properties(FovelleFileOperationRegressions PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    RUN_SERIAL TRUE TIMEOUT 0)
add_test(NAME FovelleGoToolsRegressions COMMAND fovelle_tests
    testGoMenuNavigationAvailability testDeleteDoesNotWrap testSlideshowNeedsTarget testAnimationMenuStepping
    testAnimationThumbnailSeekResumeKeepsZoom testAnimationSpeedMenu testAnimationPauseMenuAfterFinish
    testFrameExportFormats)
set_tests_properties(FovelleGoToolsRegressions PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    RUN_SERIAL TRUE TIMEOUT 0)
add_test(NAME FovelleThumbnailCacheBudget COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/thumbnail_static.py
    ThumbnailWiring.test_preview_caches_use_separate_128_mib_limits)
set_tests_properties(FovelleThumbnailCacheBudget PROPERTIES LABELS "thumbnail;static" TIMEOUT 0)
add_test(NAME FovelleSettingsShortcuts COMMAND fovelle_tests testShortcutCategoriesConflictAndRestore)
set_tests_properties(FovelleSettingsShortcuts PROPERTIES RUN_SERIAL TRUE TIMEOUT 0 LABELS "settings"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=ShortcutSettingsTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleFrameThumbnails COMMAND fovelle_tests
    testGifPreviewIndex testFrameThumbnailLoopLayout testFrameThumbnailLoopNavigation
    testThumbnailOrdinals testFrameThumbnailLoading testFrameThumbnailsPlayback testFrameThumbnailsFormats
    testFrameThumbnailMenus testThumbnailShortcuts testThumbnailToolTipLifetime testThumbnailStripHandoff)
add_test(NAME FovelleThumbnailTitleCorrections COMMAND fovelle_tests
    testThumbnailFocusGeometry testThumbnailPreviewReuse testTitlebarOrdinalSuffix
    testPracticalTitlebarTextUsesFilenameAndSequence testDefaultTitlebarTextIsPractical
    testVerboseTitlebarTextUsesAllRequestedFields testDownloadUsesFinalImageFormat)
set_tests_properties(FovelleThumbnailTitleCorrections PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    LABELS "thumbnail;network;regression" RUN_SERIAL TRUE TIMEOUT 0)
set_tests_properties(FovelleFrameThumbnails PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    LABELS "thumbnail;animation;regression" RUN_SERIAL TRUE TIMEOUT 0)
add_test(NAME FovelleFillWindowScrollBars COMMAND fovelle_tests testFillWindowScrollBars)
set_tests_properties(FovelleFillWindowScrollBars PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    RUN_SERIAL TRUE TIMEOUT 0)

add_test(NAME FovellePreviewRegressions COMMAND fovelle_tests
    testPhotoshopResourceProxy testThumbnailProxyFallback testThumbnailPreloadWindow
    testConversionSizeMeasurementFeedback)
set_tests_properties(FovellePreviewRegressions PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleScrollBarSeparation COMMAND fovelle_tests
    testScrollBarsReachImageEdges testScrollBarViewportSeparation)
set_tests_properties(FovelleScrollBarSeparation PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleAboutPresentation COMMAND fovelle_tests
    testAboutDialogIdentity testAboutDialogLocaleLayout)
set_tests_properties(FovelleAboutPresentation PROPERTIES TIMEOUT 0
    ENVIRONMENT "FOVELLE_TEST_SUITE=ActionManagerTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

# Release acceptance is independent of the optional historical regression matrix.
option(FOVELLE_ENABLE_UPDATE_INSTALL_TESTS "Run disposable Sparkle UI/install/relaunch fixtures on a logged-in macOS desktop" OFF)
if(FOVELLE_ENABLE_UPDATE_INSTALL_TESTS OR FOVELLE_REGRESSION_TESTS)
    add_test(NAME FovelleAboutUpdate
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_about_update_test.py
            $<TARGET_FILE:fovelle_tests>)
    set_tests_properties(FovelleAboutUpdate PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE LABELS "macos;update;native-ui")
endif()
if(FOVELLE_ENABLE_UPDATE_INSTALL_TESTS)
    add_test(NAME FovelleUpdateInstall
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/update_acceptance.py
            --build-dir ${CMAKE_BINARY_DIR}
            --sparkle-root "${FOVELLE_SPARKLE_ROOT}"
            --output ${CMAKE_BINARY_DIR}/test-results/update-install)
    set_tests_properties(FovelleUpdateInstall PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE LABELS "macos;update;native-ui;installer")
endif()

if(FOVELLE_REGRESSION_TESTS OR FOVELLE_EXTENDED_TESTS)
    add_test(NAME FovelleArchitectureBoundaries COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/architecture_boundaries.py)
    set_tests_properties(FovelleArchitectureBoundaries PROPERTIES LABELS architecture TIMEOUT 0)

    add_test(NAME FovelleConversionBatchQueue COMMAND fovelle_tests
        testConversionBatchThumbnailRows testConversionBatchSourceIdentity
        testConversionBatchDirectoryCaption)
    set_tests_properties(FovelleConversionBatchQueue PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
        ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

    if(FOVELLE_REGRESSION_TESTS AND NOT FOVELLE_REQUIRE_PORTABLE_HDR)
        message(FATAL_ERROR "The regression profile requires portable HDR coverage")
    endif()
    if(FOVELLE_REQUIRE_PORTABLE_HDR)
        add_test(NAME FovellePortableHDR COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/run_portable_hdr.py $<TARGET_FILE:fovelle_tests> --output ${CMAKE_BINARY_DIR}/test-results/portable-hdr)
        set_tests_properties(FovellePortableHDR PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;raw;real-fixtures;required;native-ui")
    endif()

    if(FOVELLE_CONVERSION_PILLOW EQUAL 0)
        if(NOT FOVELLE_EXTENDED_TESTS)
            set(conversion_cases
                test_cv02_static_formats
                test_cv03_transparency
                test_cv05_exclusive_publication
                test_cv06_pages
                test_cv07_animation
                test_cv08_svg_and_raw
                test_cv09_source_version
                test_cv10_mixed_sources
                test_cv11_metadata
                test_cv12_high_depth
                test_fc02_preflight_naming_and_conflicts
                test_fc08_custom_orientation_rounding_and_limits
                test_cw03_single_play_and_loop_limit
                test_cw06_measured_output_bytes
                test_cw07_estimate_limit_is_nonfatal)
            list(APPEND conversion_cases test_worker_payload_excludes_batch_publication_state
                test_command_reads_complete_bounded_pipe)
            list(TRANSFORM conversion_cases PREPEND "ConversionTests.")
        endif()
        add_test(NAME FovelleConversion
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/conversion_tests.py
                    $<TARGET_FILE:Fovelle> ${conversion_cases})
        # The app already has its packaged RPATH, but CI deploys Qt after testing.
        set_tests_properties(FovelleConversion PROPERTIES TIMEOUT 0
            ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
    elseif(FOVELLE_REGRESSION_TESTS)
        message(FATAL_ERROR "The regression profile requires Pillow; install tests/requirements.txt")
    endif()

    if(NOT FOVELLE_EXTENDED_TESTS)
        add_test(NAME FovelleThumbnailDynamic COMMAND fovelle_tests
            testThumbnailKeyboardBounds testThumbnailScrollBounds testThumbnailLoopContinuity testThumbnailLoopDeduplication
            testThumbnailLiveReplacement testThumbnailSupersededValidation
            testThumbnailPhasedScrollDirection testThumbnailUnphasedScrollDirection
            testThumbnailPreviewStates testThumbnailUnderSpeculativeBudgetExhaustion testThumbnailLargeTiffRejected testThumbnailLargeWebp:lossy-vp8x)
        set_tests_properties(FovelleThumbnailDynamic PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
            ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
    endif()

    if(FOVELLE_BUILD_TRANSLATIONS)
        add_test(NAME FovelleUiCatalogAudit COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/ui_catalog_audit.py $<TARGET_FILE:Qt${QT_VERSION_MAJOR}::lupdate>)
        set_tests_properties(FovelleUiCatalogAudit PROPERTIES TIMEOUT 0)
    endif()
endif()

if(NOT FOVELLE_EXTENDED_TESTS)
    fovelle_set_test_timeouts()
    return()
endif()

add_test(NAME FovelleConversionOpeningStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/conversion_opening_static.py)
set_tests_properties(FovelleConversionOpeningStatic PROPERTIES TIMEOUT 0 LABELS "conversion-opening")

add_test(NAME FovelleFormatContracts COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/format_coverage.py --static)

add_test(NAME FovelleHDRNavigationStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/hdr_navigation_static.py)
set_tests_properties(FovelleHDRNavigationStatic PROPERTIES TIMEOUT 0)

add_test(NAME FovelleSettingsGeneralScrollbarStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/settings_general_scrollbar_static.py)
set_tests_properties(FovelleSettingsGeneralScrollbarStatic PROPERTIES TIMEOUT 0
    LABELS "settings;static")

add_test(NAME FovelleConversionAndComparisonFollowup COMMAND fovelle_tests
    testConversionResultDisclosureHeight testConversionSizeMeasurementFeedback
    testNativeWebpAnimation testCompareRoleInsets testCompareDividerAfterSwap
    testConversionTimelineRecovery)
set_tests_properties(FovelleConversionAndComparisonFollowup PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleScrollBarCoverage COMMAND fovelle_tests
    testZoomScrollBarsLeaveImageUncovered testRotatedVerticalScrollBarReachesTitlebar)
set_tests_properties(FovelleScrollBarCoverage PROPERTIES RUN_SERIAL TRUE
    ENVIRONMENT "FOVELLE_TEST_SUITE=GraphicsViewTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleScrollConversionStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/scroll_conversion_window_static.py)

add_test(NAME FovelleTests
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/run_qt_test_suites.py
        $<TARGET_FILE:fovelle_tests>)
set_tests_properties(FovelleTests PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1"
    # Execution duration is diagnostic only; CTest must not cap this matrix.
    TIMEOUT 0
)

add_test(NAME FovelleNativeAlertsStatic
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/native_alerts_acceptance.py)
set_tests_properties(FovelleNativeAlertsStatic PROPERTIES
    TIMEOUT 0
    LABELS "macos;native-dialog;appearance;source-contract;acceptance"
)

add_test(NAME FovelleNativeAlertsDynamic COMMAND fovelle_tests
    testNativeMessageBoxesUseCocoaAlertsAcrossAppearanceAndSeverity
    testNativeMessageBoxStandardButtonResponses testLanguageRestartAlertCentersOnSettings -v1)
set_tests_properties(FovelleNativeAlertsDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0
    LABELS "macos;native-dialog;appearance;dynamic;acceptance"
)

add_test(NAME FovelleNavigationBoundaryHintStatic
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/navigation_boundary_hint_static.py)
set_tests_properties(FovelleNavigationBoundaryHintStatic PROPERTIES
    TIMEOUT 0
    LABELS "navigation;hint;localization;source-contract;acceptance"
)

add_test(NAME FovelleHDRFocusTransitionEvidence
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/test_hdr_focus_transition_metrics.py)
set_tests_properties(FovelleHDRFocusTransitionEvidence PROPERTIES
    TIMEOUT 0
    LABELS "hdr;focus;transition;dynamic-evidence;acceptance"
)

add_test(NAME FovelleNavigationBoundaryHintDynamic COMMAND fovelle_tests
    testNavigationBoundaryHintFeedbackAndAppearance
    testViewportImageRemainsSharpAfterFocusLoss -v1)
set_tests_properties(FovelleNavigationBoundaryHintDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0
    LABELS "navigation;hint;focus;dynamic;acceptance"
)

set(FOVELLE_FULLSCREEN_AVIF_IMAGE
    "/Volumes/CRYSTAL/仓库/Fovelle App/sdr_test/1.avif"
    CACHE FILEPATH "AVIF image used by the Cocoa zoomed full-screen exit regression")
if(APPLE AND EXISTS "${FOVELLE_FULLSCREEN_AVIF_IMAGE}")
    add_test(NAME FovelleSDRFullScreenPresentation
        COMMAND fovelle_tests testProvidedRasterFullScreenTransitionKeepsImageVisible)
    set_tests_properties(FovelleSDRFullScreenPresentation PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=SDRSampleInteractionTests;FOVELLE_FULLSCREEN_SDR_IMAGE=${FOVELLE_FULLSCREEN_AVIF_IMAGE}"
        TIMEOUT 0
        RUN_SERIAL TRUE
        LABELS "native-ui;fullscreen;sdr")
endif()

add_test(NAME FovelleToggleFitStabilitySourceContract
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/toggle_fit_stability_static.py
        --repo ${CMAKE_SOURCE_DIR}
        --output ${CMAKE_BINARY_DIR}/test-results/toggle-fit-stability-static.json)
set_tests_properties(FovelleToggleFitStabilitySourceContract PROPERTIES
    TIMEOUT 0
    LABELS "zoom;toggle-fit;source-contract;acceptance"
)

add_test(NAME FovelleToggleFitStabilityAcceptance COMMAND fovelle_tests
    testToggleFitReturnHasMonotonicStableTerminalSize -v1)
set_tests_properties(FovelleToggleFitStabilityAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;toggle-fit;dynamic;acceptance"
)

add_test(NAME FovelleZoomScrollbarDurationSourceContract
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/zoom_scrollbar_duration_static.py
        --repo ${CMAKE_SOURCE_DIR}
        --output ${CMAKE_BINARY_DIR}/test-results/zoom-scrollbar-duration-static.json)
set_tests_properties(FovelleZoomScrollbarDurationSourceContract PROPERTIES
    TIMEOUT 0
    LABELS "zoom;scrollbar;duration;source-contract;acceptance"
)

add_test(NAME FovelleScrollbarZoomDurationAcceptance COMMAND fovelle_tests
    testZoomAnchorProjectionIsNearestFeasible
    testZoomTransitionCoversWheelKeyboardAndMenus
    testZoomAnchorProjectsInsideAndOutsideImage
    testWheelZoomCrossesHorizontalScrollbarWithoutPositionJump -v1)
set_tests_properties(FovelleScrollbarZoomDurationAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;scrollbar;duration;dynamic;acceptance"
)

add_test(NAME FovelleToggleFitAnchorAcceptance COMMAND fovelle_tests
    testToggleFitAnd100UsesDisplayedStateAndDirectionalAnchor
    testToggleFitAnd100FreezesViewportCenterDuringScrollbarTransition -v1)
set_tests_properties(FovelleToggleFitAnchorAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;toggle-fit;anchor;dynamic;acceptance"
)

add_test(NAME FovelleToggleFitTrajectoryAcceptance COMMAND fovelle_tests
    testToggleFitAnd100CenterTrajectoryIsLinear -v1)
set_tests_properties(FovelleToggleFitTrajectoryAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;toggle-fit;trajectory;dynamic;acceptance"
)

add_test(NAME FovelleZoomInputAcceptance COMMAND fovelle_tests
    testZoomOutClearsStaleVerticalScrollRange
    testMousePanKeepsOverflowRangeAndContinuity
    testKeyboardZoomUsesCursorAnchor
    testToggleFitAnd100UsesDisplayedStateAndDirectionalAnchor
    testToggleFitAnd100UsesDisplayedState
    testZoomTerminalStateDoesNotRewriteViewport)
set_tests_properties(FovelleZoomInputAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;dynamic;acceptance"
)

add_test(NAME FovelleZoomScrollbarVisibilityAcceptance COMMAND fovelle_tests
    testZoomOutHasNoTransientVerticalScrollBar
    testRightOutsideWheelZoomHasNoTransientHorizontalScrollBar)
set_tests_properties(FovelleZoomScrollbarVisibilityAcceptance PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;dynamic;acceptance"
)

add_test(NAME FovelleShortcutSettingsTests COMMAND fovelle_tests)
set_tests_properties(FovelleShortcutSettingsTests PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=ShortcutSettingsTests"
    TIMEOUT 0
)

add_test(NAME FovelleZoomScrollbarTrajectory COMMAND fovelle_tests
    testZoomKeepsVerticalScrollbarTrajectoryStable -v1)
set_tests_properties(FovelleZoomScrollbarTrajectory PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;scrollbar;trajectory"
)

add_test(NAME FovelleZoomScrollbarTrajectoryHiDpi COMMAND fovelle_tests
    testZoomKeepsVerticalScrollbarTrajectoryStable -v1)
set_tests_properties(FovelleZoomScrollbarTrajectoryHiDpi PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;QT_SCALE_FACTOR=2;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;scrollbar;trajectory;hidpi"
)

add_test(NAME FovelleZoomScrollbarExpensiveRefinement COMMAND fovelle_tests
    testZoomKeepsVerticalScrollbarPositionDuringExpensiveRefinement -v1)
set_tests_properties(FovelleZoomScrollbarExpensiveRefinement PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;scrollbar;refinement;dynamic;acceptance"
)

add_test(NAME FovelleZoomScrollbarVerticalTopology COMMAND fovelle_tests
    testZoomKeepsVerticalScrollbarPositionWhenVerticalRangeAppears -v1)
set_tests_properties(FovelleZoomScrollbarVerticalTopology PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests"
    TIMEOUT 0
    LABELS "zoom;scrollbar;vertical-topology;dynamic;acceptance"
)

add_test(NAME FovelleHiddenTitlebarFullScreen COMMAND fovelle_tests
    testTitlebarPresentationDuringFullScreen -v1)
set_tests_properties(FovelleHiddenTitlebarFullScreen PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0
    RUN_SERIAL TRUE
    LABELS "macos;titlebar;fullscreen;dynamic;acceptance")

add_test(NAME FovelleFullScreenMetricsGate
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_fullscreen_system_metrics.py)
set_tests_properties(FovelleFullScreenMetricsGate PROPERTIES
    TIMEOUT 0
    LABELS "fullscreen;metrics;unit")

add_test(NAME FovelleFullScreenRefinement COMMAND fovelle_tests
    testFullScreenDefersExpensiveRefinement -v1)
set_tests_properties(FovelleFullScreenRefinement PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0
    RUN_SERIAL TRUE
    LABELS "macos;fullscreen;refinement;dynamic;acceptance")

add_test(NAME FovelleNativeFullScreenRoundTrip COMMAND fovelle_tests
    testNativeFullScreenRoundTrip testExitFullscreenActionUsesEscapePath -v1)
set_tests_properties(FovelleNativeFullScreenRoundTrip PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0 RUN_SERIAL TRUE
    LABELS "macos;fullscreen;native;dynamic;acceptance")

add_test(NAME FovelleFullScreenVisualContinuity COMMAND fovelle_tests
    testFullScreenVisualContinuity -v1)
set_tests_properties(FovelleFullScreenVisualContinuity PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0 RUN_SERIAL TRUE
    LABELS "macos;fullscreen;continuity;dynamic;acceptance")

add_test(NAME FovelleHDRFullScreenVisualContinuity COMMAND fovelle_tests
    testHDRFullScreenVisualContinuity -v1)
set_tests_properties(FovelleHDRFullScreenVisualContinuity PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0 RUN_SERIAL TRUE
    LABELS "macos;fullscreen;hdr;continuity;dynamic;acceptance")

# Display capture validates a controlled native content handoff separately
# from natural-animation characterization. HDR requires the local fixture.
add_test(NAME FovelleFullScreenBottomBackgroundHandoff COMMAND fovelle_tests
    testFullScreenBottomBackgroundHandoff -v1)
set_tests_properties(FovelleFullScreenBottomBackgroundHandoff PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests"
    TIMEOUT 0 RUN_SERIAL TRUE
    LABELS "macos;fullscreen;display-capture;background-handoff;requires-desktop")

add_test(NAME FovelleUpdateStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/update_acceptance.py --static-only)
add_test(NAME FovelleUpdateConfiguration COMMAND fovelle_tests
    testUpdateConfigurationValidation testUpdateCheckFrequencyPolicy -v1)
set_tests_properties(FovelleUpdateConfiguration PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0)
add_test(NAME FovelleMenuLifecycleStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/menu_lifecycle_static.py)
add_test(NAME FovelleMenuLifecycleDynamic COMMAND fovelle_tests
    testLateMenuState testLateFullscreenMenu testLatePauseMenu -v1)
set_tests_properties(FovelleMenuLifecycleDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "menu;state;regression")


add_test(NAME FovelleHDRBrightnessStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_brightness_static.py)
set_tests_properties(FovelleHDRBrightnessStatic PROPERTIES TIMEOUT 0 LABELS "hdr;brightness;static;acceptance")
add_test(NAME FovelleHDRBrightnessDynamic COMMAND fovelle_tests
    testHDRBrightnessTimingAndBezier testHDRBrightnessLinearLightPixels
    testTransitionCurveIsBoundedAndMonotonic testDisplayHeadroomBootstrapsFromPotentialCapability
    testHDRHeadroomIsClampedToContentAndDisplay testSDRDisplayForcesUnitHeadroom)
set_tests_properties(FovelleHDRBrightnessDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=HDRPolicyTests"
    TIMEOUT 0 LABELS "hdr;brightness;dynamic;acceptance")

add_test(NAME FovelleHDRColorPixels COMMAND fovelle_tests
    testHDRBrightnessPreservesEndpointColors -v1)
set_tests_properties(FovelleHDRColorPixels PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=HDRPolicyTests"
    TIMEOUT 0 LABELS "hdr;color;dynamic;acceptance")
set(FOVELLE_HDR_COLOR_FIXTURE_DIR "/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test"
    CACHE PATH "Local HDR color regression fixtures")
if(EXISTS "${FOVELLE_HDR_COLOR_FIXTURE_DIR}/1.JPG" AND EXISTS "${FOVELLE_HDR_COLOR_FIXTURE_DIR}/2.DNG"
   AND EXISTS "${FOVELLE_HDR_COLOR_FIXTURE_DIR}/3.dng" AND EXISTS "${FOVELLE_HDR_COLOR_FIXTURE_DIR}/4.nef")
    add_test(NAME FovelleHDRColorSamples COMMAND fovelle_tests testHDRColorFidelity -v1)
    set_tests_properties(FovelleHDRColorSamples PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=HDRSampleTests;FOVELLE_HDR_JPEG_SAMPLE=${FOVELLE_HDR_COLOR_FIXTURE_DIR}/1.JPG;FOVELLE_HDR_RAW_SAMPLE=${FOVELLE_HDR_COLOR_FIXTURE_DIR}/2.DNG;FOVELLE_HDR_PLAIN_DNG_SAMPLE=${FOVELLE_HDR_COLOR_FIXTURE_DIR}/3.dng;FOVELLE_HDR_NEF_SAMPLE=${FOVELLE_HDR_COLOR_FIXTURE_DIR}/4.nef"
        TIMEOUT 0 LABELS "hdr;color;dynamic;local-fixture;acceptance")
    add_test(NAME FovelleHDRColorNative COMMAND fovelle_tests testHDRBrightnessNativeColorFidelity -v1)
    set_tests_properties(FovelleHDRColorNative PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=HDRPolicyTests;FOVELLE_HDR_JPEG_SAMPLE=${FOVELLE_HDR_COLOR_FIXTURE_DIR}/1.JPG"
        TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;color;native;local-fixture;acceptance")
endif()

add_test(NAME FovelleZoomColorStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/zoom_color_acceptance_static.py)
set_tests_properties(FovelleZoomColorStatic PROPERTIES TIMEOUT 0 LABELS "zoom;color;localization;static;acceptance")
add_test(NAME FovelleKeepZoomDynamic COMMAND fovelle_tests
    testKeepZoomAcrossNavigation testKeepCalculatedZoomAndFailedNavigation testKeepZoomWindowIsolationAndSession -v1)
set_tests_properties(FovelleKeepZoomDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "zoom;dynamic;acceptance")
add_test(NAME FovelleColorInformationDynamic COMMAND fovelle_tests
    testSourceColorMetadata testColorContainerBoundaries testColorInformationFollowsPresentation -v1)
set_tests_properties(FovelleColorInformationDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "color;dynamic;acceptance")
add_test(NAME FovelleZoomColorLocalization COMMAND fovelle_tests
    testKeepZoomPreferenceAndColorTranslations -v1)
set_tests_properties(FovelleZoomColorLocalization PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "zoom;color;localization;dynamic;acceptance")

add_test(NAME FovelleKeepZoomHiDpi COMMAND fovelle_tests
    testKeepZoomAcrossNavigation testKeepCalculatedZoomAndFailedNavigation testKeepZoomWindowIsolationAndSession -v1)
set_tests_properties(FovelleKeepZoomHiDpi PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;QT_SCALE_FACTOR=2;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "zoom;hidpi;dynamic;acceptance")

add_test(NAME FovelleKeepZoomPersistenceStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/keep_zoom_persistence_static.py)
set_tests_properties(FovelleKeepZoomPersistenceStatic PROPERTIES
    TIMEOUT 0 LABELS "zoom;settings;persistence;static;acceptance")
add_test(NAME FovelleKeepZoomPersistenceDynamic COMMAND fovelle_tests
    testKeepZoomSurvivesStartupMigration testKeepZoomPersistsAcrossProcesses -v1)
set_tests_properties(FovelleKeepZoomPersistenceDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "zoom;settings;persistence;restart;dynamic;acceptance")

add_test(NAME FovelleRemediationStatic COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remediation_contract.py)
add_test(NAME FovelleRemediationGateTests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remediation_gate_tests.py)
add_test(NAME FovelleRemediationDynamic COMMAND fovelle_tests)
set_tests_properties(FovelleRemediationDynamic PROPERTIES ENVIRONMENT "FOVELLE_TEST_SUITE=RemediationTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1" TIMEOUT 0 RUN_SERIAL TRUE)
add_test(NAME FovelleDeploymentArtifact COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/remediation_delivery.py $<TARGET_BUNDLE_DIR:Fovelle>)
set_tests_properties(FovelleDeploymentArtifact PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE LABELS "deployment;bundle;artifact;smoke")

add_test(NAME FovelleActionsRegressionContracts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/actions_regression_tests.py)
set_tests_properties(FovelleActionsRegressionContracts PROPERTIES TIMEOUT 0 LABELS "ci;regression;contracts")

add_test(NAME FovelleStaplerRetryContracts
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/stapler_retry_tests.py)
set_tests_properties(FovelleStaplerRetryContracts PROPERTIES TIMEOUT 0 LABELS "ci;release;regression")

add_test(NAME FovelleMovieResumeStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/movie_resume_static.py)
add_test(NAME FovelleMovieResumeDynamic
    COMMAND fovelle_tests testMoviePauseResume testMoviePauseQueuedRead
    testMovieResumeDelayedDispatch -v1)
set_tests_properties(FovelleMovieResumeDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=RemediationTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "movie;pause;regression")

add_test(NAME FovelleCameraModelStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/camera_model_static.py)
add_test(NAME FovelleCameraModelDynamic COMMAND fovelle_tests
    testCameraModelMetadata testCameraModelNavigation testCameraModelPresentation
    testCameraModelTranslations testFileInfoModifiedUsesUiLanguageFormats -v1)
set_tests_properties(FovelleCameraModelDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=FeatureTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "metadata;info;camera;regression")

add_test(NAME FovelleHDRInfoOutputStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_info_output_static.py)
add_test(NAME FovelleHDRInfoOutputDynamic COMMAND fovelle_tests testHDRInfoUsesNormalOutput testFileInfoColorFallback -v1)
set_tests_properties(FovelleHDRInfoOutputDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;info;color;regression")

add_test(NAME FovelleHDRInfoRestoreStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_info_restore_static.py)
add_test(NAME FovelleHDRInfoRestoreDynamic COMMAND fovelle_tests
    testHDRInfoCloseRestores testHDRInfoCloseGuards -v1)
set_tests_properties(FovelleHDRInfoRestoreDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;info;focus;regression")

add_test(NAME FovelleHDRHeadroomRestoreStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_headroom_restore_static.py)
add_test(NAME FovelleHDRHeadroomRestoreDynamic COMMAND fovelle_tests testHDRHeadroomSurfaceRestores -v1)
set_tests_properties(FovelleHDRHeadroomRestoreDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;headroom;pixels;regression")

add_test(NAME FovelleHDRSurfaceMetadataStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/hdr_surface_metadata_static.py)
add_test(NAME FovelleHDRSurfaceMetadataDynamic COMMAND fovelle_tests testHDRPersistentSurfaceMetadata -v1)
set_tests_properties(FovelleHDRSurfaceMetadataDynamic PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=ImageCoreAndMovieTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "hdr;metadata;brightness;regression")

add_test(NAME FovelleColorRenderingStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/color_rendering_static.py)
add_test(NAME FovelleColorRenderingDynamic COMMAND fovelle_tests
    testColorSvgWideGamut testColorSvgMixedPaints testColorNetpbm
    testColorNativeMultiImage testColorDdsChannelMasks testColorAstcOrientation
    testColorFloatmapHighlights testColorHeifSequencePlayback testColorPdfPrecision
    testColorBoundedProvider
    testColorAnimationClearsStaticRepresentations testColorUnspecifiedSource)
set_tests_properties(FovelleColorRenderingDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=ImageLoaderTests"
    TIMEOUT 0)

add_test(NAME FovelleLegacyBt709Backend COMMAND fovelle_legacy_bt709_tests)
set_tests_properties(FovelleLegacyBt709Backend PROPERTIES TIMEOUT 0 LABELS "color;unit;compatibility")

add_test(NAME FovelleVectorPerformanceStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/vector_performance_static.py)
add_test(NAME FovelleVectorPerformanceDynamic COMMAND fovelle_tests
    testVectorPaintTimingClockIsolation testVectorPresentationFrameBudget testVectorDisplayTargetSwitch testVectorRequestBurstAndDestruction
    testEpsPanPixelGrid testEpsPanPartialTile testEpsPanPaintBudget testEpsPanTileReuse
    testSvgPanPixelGrid testSvgPanPartialTile testSvgPanOpaqueTile)
set_tests_properties(FovelleVectorPerformanceDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=ImageLoaderTests"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "vector;performance;pixels")

add_test(NAME FovelleActionsFollowupStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/actions_followup_static.py)
set_tests_properties(FovelleActionsFollowupStatic PROPERTIES TIMEOUT 0 LABELS "ci;static;regression")

add_test(NAME FovelleLifecycleFixStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/lifecycle_fix_static.py)
add_test(NAME FovelleLifecycleFixWindow COMMAND fovelle_tests
    testStartupMenusReadyBeforeEvents testLateMenuState testLateFullscreenMenu testLatePauseMenu -v1)
set_tests_properties(FovelleLifecycleFixWindow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "lifecycle;acceptance")
add_test(NAME FovelleLifecycleFixWorker COMMAND fovelle_tests
    testOpenWithWorkerTeardownContract testOpenWithLatestRequest testOpenWithShutdownProcess -v1)
set_tests_properties(FovelleLifecycleFixWorker PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "lifecycle;acceptance")
add_test(NAME FovelleLifecycleFixDrain COMMAND fovelle_tests
    testLoaderNonblockingShutdown testShutdownProcess -v1)
set_tests_properties(FovelleLifecycleFixDrain PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=RemediationTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE LABELS "lifecycle;acceptance")

add_test(NAME FovelleImportantFixesStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/important_fixes_tests.py)
add_test(NAME FovelleImportantFixesLoader COMMAND fovelle_imageloader_lifecycle_tests
    testLoaderSupersessionCancellation testLoaderCancellationLifecycle testLoaderForegroundIsolation
    testLoaderPoolBoundAndDrain -v1)
set_tests_properties(FovelleImportantFixesLoader PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=ImageLoaderTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE)
add_test(NAME FovelleImportantFixesWindow COMMAND fovelle_tests
    testUndoDeleteRetry testUndoDeleteHistory testFrameExportFormats testFrameExportRejected
    testFrameExportWrite testFrameExportSnapshot -v1)
set_tests_properties(FovelleImportantFixesWindow PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 RUN_SERIAL TRUE)

add_test(NAME FovelleDefaultFitScrollBarsStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/default_fit_scrollbars_static.py)
set_tests_properties(FovelleDefaultFitScrollBarsStatic PROPERTIES
    TIMEOUT 0 LABELS "default-fit")

add_test(NAME FovelleDefaultFitScrollBarsRefinement
    COMMAND fovelle_tests testDefaultFitScrollBarsAfterRefinement -v1)
set_tests_properties(FovelleDefaultFitScrollBarsRefinement PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;QT_SCALE_FACTOR=1.3;FOVELLE_TEST_SUITE=GraphicsViewTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    TIMEOUT 0 LABELS "default-fit")


add_test(NAME FovelleReviewFixesStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/review_fixes_static.py)
add_test(NAME FovelleReviewFixes COMMAND fovelle_tests
    testDeleteConfirmationKeepsTarget testDeleteConfirmationRejectsReplacement testEPSOutputLimit testEPSDiagnosticLimit testEPSResourceCompatibility testClipboardFullResolution testClipboardRepresentations testDownloadedSourcesRetire testSourceLeaseAsyncLifetime testSourceLeaseConsumers -v1)
add_test(NAME FovelleEPSRendererTimeout COMMAND fovelle_tests testEPSRendererTimeout -v1)
set_tests_properties(FovelleReviewFixesStatic FovelleReviewFixes FovelleEPSRendererTimeout
    PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE)
set_tests_properties(FovelleEPSRendererTimeout PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
set_tests_properties(FovelleReviewFixes PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

set(thumbnail_static_args)
if(CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
    FetchContent_GetProperties(fovelle_libwebp SOURCE_DIR thumbnail_webp_source_dir)
    list(APPEND thumbnail_static_args
        --build-dir "${CMAKE_BINARY_DIR}"
        --webp-source "${thumbnail_webp_source_dir}")
endif()
add_test(NAME FovelleThumbnailStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/thumbnail_static.py
        ${thumbnail_static_args})
set_tests_properties(FovelleThumbnailStatic PROPERTIES TIMEOUT 0)
set(thumbnail_repair_cases
    testThumbnailLiveListing testThumbnailLiveReplacement testThumbnailOffscreenDecode
    testThumbnailClickWithBusySharedPool testThumbnailValidationRetry testThumbnailLateValidation
    testThumbnailExpandedWebp
    testThumbnailEmbeddedRaw
    testThumbnailPreviewStates testThumbnailLoopContinuity testThumbnailLoopDeduplication
    testThumbnailIncrementalDrawing)
add_test(NAME FovelleThumbnailDynamic
    COMMAND $<TARGET_FILE:fovelle_tests>
        testThumbnailCenter testThumbnailCompact testThumbnailLoop testThumbnailHover
        testThumbnailHide testThumbnailClick testThumbnailInvalidPress testThumbnailVersion
        testThumbnailKeyboard testThumbnailPreview testThumbnailContent testThumbnailSingle testThumbnailPreference
        testThumbnailKeyboardScroll testThumbnailKeyboardBounds testThumbnailKeyboardAfterWheel
        testThumbnailBackendHandoff testThumbnailSupersededValidation
        testThumbnailVersionChangesDuringRead testThumbnailPreferenceDoesNotRescan
        testThumbnailFadeReversal testThumbnailFullscreenTransition
        testThumbnailVersionedCacheReuse testThumbnailFocusRefreshesDirtyListing
        testThumbnailNativeHDR testThumbnailDragOwnership
        testThumbnailTransition testThumbnailWheelBrowse testThumbnailScrollMomentum
        testThumbnailPhasedScrollDirection testThumbnailUnphasedScrollDirection
        testThumbnailWheelOutside testThumbnailScrollBounds testThumbnailClickAfterScroll
        testThumbnailNativeBrowse testThumbnailReopenRecenters
        testThumbnailTransitionResize testThumbnailTransitionRetarget
        testThumbnailLongPng testThumbnailRawOrientation
        testThumbnailLargeTiff testThumbnailLargeTiffRejected
        testThumbnailLargeWebp testThumbnailStreamingPng testThumbnailStreamingPngRejected
        ${thumbnail_repair_cases})
set_tests_properties(FovelleThumbnailDynamic PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1"
    RUN_SERIAL TRUE TIMEOUT 0)


add_test(NAME FovelleComparisonStatic
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/comparison_static.py)
set_tests_properties(FovelleComparisonStatic PROPERTIES TIMEOUT 0 LABELS "compare;static")

add_test(NAME FovelleComparisonDynamic COMMAND fovelle_tests
    testCompareEntry testCompareLoad testCompareZoom testCompareIndependent testComparePan
    testCompareSwap testCompareReplacement testCompareExitWhileLoading testCompareLargeCandidate
    testCompareLargeReference testCompareAnimatedCandidate
    testCompareNativeLayout testCompareGestureOwnership testCompareZoomCommands testCompareRemove
    testCompareMaximizedHDRSameFile testCompareLargeEncodedFile testCompareConcurrentWindows
    testCompareInitialEqualWidths testCompareDividerCenter
    testCompareDividerDragLayer testCompareDividerCancellation
    testCompareExitRestoresTransform testCompareExitRestoresDragging testCompareExitRestoresZ)
set_tests_properties(FovelleComparisonDynamic PROPERTIES TIMEOUT 0 LABELS "compare;dynamic"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleComparison16KHDR COMMAND fovelle_tests testCompareMaximized16KHDR)
set_tests_properties(FovelleComparison16KHDR PROPERTIES RUN_SERIAL TRUE TIMEOUT 0
    LABELS "compare;dynamic"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleSettingsLayout COMMAND fovelle_tests
    testSettingsDialogUsesNativeTabContractAndImmediatePersistence
    testSettingsDialogUsesFixedWidthAndTabHeights testSettingsTabTransitionAndMouseReopen
    testLocalizedSettingsFormsUseSharedLabelColumns testSettingsSpacingUsesNativeStyle
    testSettingsDefaultViewerSwitchLayout testSettingsDefaultViewerSwitchActivation
    testSettingsEveryTabFitsEveryLanguage
    testSettingsNativeAppearance testSettingsShortcutsThemeChange testSettingsHoverDoesNotShowTooltips
    testSettingsControlsKeepBindingsAndKeyboard testSettingsPopupEscapeClearsHighlight)
set_tests_properties(FovelleSettingsLayout PROPERTIES RUN_SERIAL TRUE TIMEOUT 0 LABELS "settings"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=WindowBehaviorTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

add_test(NAME FovelleSettingsDataModel COMMAND fovelle_tests
    testSettingsGeneralGroupsAndDefaults testFileAssociationStatusFromSystem testFileAssociationSerialRequests
    testSettingsRenamedLabelsAndRemovedMouseOptions testPreferencesDefaultsAndRemovedControls)
set_tests_properties(FovelleSettingsDataModel PROPERTIES RUN_SERIAL TRUE TIMEOUT 0 LABELS "settings"
    ENVIRONMENT "QT_QPA_PLATFORM=cocoa;QT_FATAL_WARNINGS=1;FOVELLE_TEST_SUITE=FeatureTests;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")

if(FOVELLE_CONVERSION_PILLOW EQUAL 0)
    add_test(NAME FovelleFormatCoverage COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/format_coverage.py $<TARGET_FILE:Fovelle> $<TARGET_FILE:fovelle_tests>)
    set_tests_properties(FovelleFormatCoverage PROPERTIES TIMEOUT 0 RUN_SERIAL TRUE
        ENVIRONMENT "FOVELLE_TEST_QT_CORE=$<TARGET_FILE:Qt${QT_VERSION_MAJOR}::Core>")
endif()

add_test(NAME FovelleConversionLifecycle COMMAND fovelle_tests
    testConversionCancellation testConversionDestinationReplaced testConversionMenu
    testConversionPanelControls testConversionChooserFocus
    testConversionRecovery testConversionLatestAxis testConversionSharedLayout testConversionReview
    testConversionBatchSuffix testConversionFormatAndBatchOptions testConversionOpeningPlacement
    testConversionQuality testConversionOpenOutput)
set_tests_properties(FovelleConversionLifecycle PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests" TIMEOUT 0)

add_test(NAME FovelleFileInfoPresentation COMMAND fovelle_tests testFileInfoGroupedPresentation testFileInfoInspector)
set_tests_properties(FovelleFileInfoPresentation PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=FeatureTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleComparisonPresentation COMMAND fovelle_tests
    testCompareToolbarAndPaneRoles testCompareActualSizeClick testCompareActualSizeRepeat
    testCompareActualSizeLeavesFitMode)
set_tests_properties(FovelleComparisonPresentation PROPERTIES
    ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
add_test(NAME FovelleInspectorStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/window_inspector_static.py)
add_test(NAME FovelleThemeZoomPlacementStatic COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/theme_zoom_placement_static.py)
if(FOVELLE_BUILD_TRANSLATIONS)
    add_test(NAME FovelleUiCatalogRuntime COMMAND fovelle_tests testUiCatalogsAtRuntime)
    set_tests_properties(FovelleUiCatalogRuntime PROPERTIES
        ENVIRONMENT "FOVELLE_TEST_SUITE=WindowBehaviorTests;QT_QPA_PLATFORM=cocoa;FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1")
endif()

fovelle_set_test_timeouts()
