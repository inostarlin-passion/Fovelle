#include "decodetestgate.h"
#include "qvcocoafunctions.h"
#include "testimage.h"
#include "nativeimagepresentation.h"
#include "qvthumbnailstrip.h"
#include <QtTest>
#include "conversiondialog.h"
#include "imageconversion.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <numeric>
#include <optional>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include <QFileInfo>
#include <QDateTime>
#include <QDebug>
#include <QTimeZone>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileOpenEvent>
#include <QMimeData>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QFileDialog>
#include <QInputDialog>
#include <QContextMenuEvent>
#include <QLineF>
#include <QFile>
#include <QPainter>
#include <QPaintEvent>
#include <QHelpEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPropertyAnimation>
#include <QCursor>
#include <QSlider>
#include <QStyleOptionSlider>
#include <QStyleOptionSpinBox>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QVBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QDesktopServices>
#include <QRadioButton>
#include <QPalette>
#include <QSignalSpy>
#include <QLoggingCategory>
#include <QSettings>
#include <QStyle>
#include <QStyleOptionGraphicsItem>
#include <QStyleHints>
#include <QTimer>
#include <QSvgRenderer>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QToolTip>
#include <QUrl>
#include <QWheelEvent>
#include <QScrollBar>
#include <QScrollArea>
#include <QScreen>
#include <QSet>
#include <QTabBar>
#include <QTableWidget>
#include <QHeaderView>
#include <QProgressBar>
#include <QProxyStyle>
#include <QBuffer>
#include <QToolButton>
#include <QTreeWidget>
#include <QKeySequenceEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QClipboard>
#include <QUuid>
#include <QTextStream>
#include <QMenu>
#include <QStackedWidget>
#include <QTranslator>
#include <QDataStream>
#include <QScopeGuard>

#include "mainwindow.h"
#include "actionmanager.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "qvgraphicsimageitem.h"
#include "qvgraphicsview.h"
#include "qvimagecore.h"
#include "qvimageloader.h"
#include "qvmovie.h"
#include "qvoptionsdialog.h"
#include "qvsettingswidgets.h"
#include "qvshortcutdialog.h"
#include "scrollhelper.h"
#include "settingsmanager.h"
#include "qvinfodialog.h"
#include "colorinformation.h"
#include <QtEndian>
#include <zlib.h>
#include "qvaboutdialog.h"
#include "nativedialogs.h"

#include "native_titlebar_probe.h"
#include "presentationtiming.h"
#include "scoped_hdr_test_display.h"
#include "trackpad_input.h"

namespace {
// Prefer confirmed presentation samples whenever the display supplies them.
// A callback-only display can test the HDR sequence, but cannot establish FPS.
QVCocoaFunctions::HDRTransitionSamples
observedTransition(const QVCocoaFunctions::HDRRendererDiagnostics &state)
{
    return state.presentedFrameCount ? state.presentedTransition : state.untimedTransition;
}

bool drawableAdvanced(const QVCocoaFunctions::HDRRendererDiagnostics &before,
                      const QVCocoaFunctions::HDRRendererDiagnostics &after)
{
    if (before.presentedFrameCount || after.presentedFrameCount)
        return after.presentedFrameCount > before.presentedFrameCount;
    return after.zeroPresentedTimeCount > before.zeroPresentedTimeCount
            && after.submittedFrameCount > before.submittedFrameCount
            && after.lastCallbackTimestamp > before.lastCallbackTimestamp;
}

QStringList *capturedNativeDialogMessages = nullptr;
QtMessageHandler previousNativeDialogHandler = nullptr;

void captureNativeDialogMessages(QtMsgType type, const QMessageLogContext &context,
                                 const QString &message)
{
    if (capturedNativeDialogMessages && context.category
        && QByteArray(context.category) == QByteArrayLiteral("qt.qpa.dialogs"))
        capturedNativeDialogMessages->append(message);
    else if (previousNativeDialogHandler)
        previousNativeDialogHandler(type, context, message);
}

class ScopedNativeDialogLogCapture
{
public:
    explicit ScopedNativeDialogLogCapture(QStringList *messages)
        : previousRules(qgetenv("QT_LOGGING_RULES")),
          previousHandler(qInstallMessageHandler(captureNativeDialogMessages))
    {
        capturedNativeDialogMessages = messages;
        previousNativeDialogHandler = previousHandler;
        QLoggingCategory::setFilterRules(QStringLiteral("qt.qpa.dialogs.debug=true"));
    }

    ~ScopedNativeDialogLogCapture()
    {
        capturedNativeDialogMessages = nullptr;
        QLoggingCategory::setFilterRules(QString::fromLocal8Bit(previousRules));
        qInstallMessageHandler(previousHandler);
        previousNativeDialogHandler = nullptr;
    }

private:
    QByteArray previousRules;
    QtMessageHandler previousHandler;
};
} // namespace

class ImageLoaderTests : public QObject
{
    Q_OBJECT

private slots:
    void testCacheDetectsSameMetadataReplacement_data();
    void testCacheDetectsSameMetadataReplacement();
    void testCacheRetriesReplacementDuringRead();
    void testImageLoaderLoadsWebpWithImageIOFallback();
    void testImageLoaderLoadsAvifWithImageIOFallback();
    void testImageLoaderAppliesWebpOrientation();
    void testImageLoaderAppliesAvifOrientation();
    void testImageLoaderLoadsTiffWithImageIO();
    void testEPSFormatIsAdvertised();
    void testEPSPostScriptRender();
    void testImageLoaderLoadsEPS();
    void testEPSInitialFrameMatchesStableRender();
    void testEPSRenderCacheCutsConversionLatency();
    void testImageLoaderLoadsSVGAsVectorDocument();
    void testEPSRenderSurvivesStaticMovieProbe();
    void testMalformedEPSFailsSafely();
    void testEPSMissingRendererFailsActionably();
    void testVectorInteractionPreservesTerminalDensity();
    void testImageIOUsesContentTypeInsteadOfFilenameExtension();
    void testImageLoaderPreservesSourceResolutionForZoom();
    void testVectorDisplayTargetSwitch_data();
    void testVectorDisplayTargetSwitch();
    void testVectorRequestBurstAndDestruction();
    void testEpsPanPixelGrid_data();
    void testEpsPanPixelGrid();
    void testEpsPanPartialTile();
    void testEpsPanTileReuse();
    void testEpsPanPaintBudget();
    void testSvgPanPixelGrid_data();
    void testSvgPanPixelGrid();
    void testSvgPanPartialTile();
    void testSvgPanOpaqueTile_data();
    void testSvgPanOpaqueTile();
    void testVectorPaintTimingClockIsolation();
    void testVectorZoomReuse();
    void testVectorPresentationFrameBudget_data();
    void testVectorPresentationFrameBudget();
    void testColorSvgWideGamut_data();
    void testColorSvgWideGamut();
    void testColorSvgMixedPaints();
    void testSvgCssTheme_data();
    void testSvgCssTheme();
    void testSvgCssZoomTile();
    void testSvgCssFallback_data();
    void testSvgCssFallback();
    void testSvgCssWideColor();
    void testSvgCssOriginal();
    void testColorNetpbm_data();
    void testColorNetpbm();
    void testColorNativeMultiImage();
    void testColorDdsChannelMasks();
    void testColorAstcOrientation();
    void testColorFloatmapHighlights();
    void testColorHeifSequencePlayback();
    void testColorHdrHeifFrames_data();
    void testColorHdrHeifFrames();
    void testColorPdfPrecision();
    void testColorBoundedProvider();
    void testColorAnimationClearsStaticRepresentations();
    void testColorUnspecifiedSource();
};

class ActionManagerTests : public QObject
{
    Q_OBJECT

private slots:
    void testClonedActionsUntracked();
    void testApplicationIdentity();
    void testAboutDialogIdentity_data();
    void testAboutDialogIdentity();
    void testAboutDialogLocaleLayout();
    void testWindowTitleIdentity();
    void testLastWindowClosedPolicy();
    void testReturnKeyEntersFullscreen();
    void testKeypadEnterEntersFullscreen();
    void testEnterDoesNotExitFullscreen();
    void testEscapeExitsFullscreen();
    void testEscapeRestoresLoadedImageWithoutGeometryJump();
    void testEscapeClosesWindow();
};

class FeatureTests : public QObject
{
    Q_OBJECT

private slots:
    void testKeepZoomSurvivesStartupMigration_data();
    void testKeepZoomSurvivesStartupMigration();
    void testKeepZoomPersistsAcrossProcesses_data();
    void testKeepZoomPersistsAcrossProcesses();
    void testKeepZoomPreferenceAndColorTranslations();
    void testApplicationVersionIsCurrent();
    void testWindowIconIsCleared();
    void testTitlebarDocumentProxyIsClearedForLoadedFile();
    void testTitlebarIconClearingIsIdempotent();
    void testViewMenuRemovesLegacyActions();
    void testSettingsFormatsIncludeNativeImageFormats();
    void testSettingsFormatsPaneIsRemoved();
    void testSettingsGeneralLanguageAndRemovedOptions();
    void testPreloadingIgnoresDisabledUserSetting();
    void testPreloadingIgnoresExtendedUserSetting();
    void testSettingsMouseCursorPanelIsRemoved();
    void testSettingsLanguageCatalogIsFixed();
    void testSettingsLanguageDefaultsToSystem();
    void testSystemLanguageMappingFallsBackToEnglish();
    void testCameraModelMetadata_data();
    void testCameraModelMetadata();
    void testCameraModelNavigation();
    void testCameraModelPresentation();
    void testCameraModelTranslations();
    void testFileInfoGroupedPresentation();
    void testFileInfoInspector();
    void testFileInfoFixedSize();
    void testFileInfoUnbrokenValue();
    void testFileInfoModifiedUsesUiLanguageFormats();
    void testAutoUpdateCheckLabelIsRenamed();
    void testSettingsRenamedLabelsAndRemovedMouseOptions();
    void testRemovedMouseSettingsMigrateToFixedDefaults();
    void testFileAssociationStatusFromSystem();
    void testFileAssociationSerialRequests();
    void testPreferencesDefaultsAndRemovedControls();
    void testSettingsGeneralGroupsAndDefaults();
    void testSettingsCooldownOptionIsRemovedAndDefaultEnabled();
    void testUpdateCheckFrequencyPolicy();
    void testUpdateConfigurationValidation();
    void testSmallImageOneToOneSettingIsExposedInImageOptions();
    void testOpenWithLatestRequest();
    void testOpenWithShutdownProcess();
    void testOpenWithWorkerTeardownContract_data();
    void testOpenWithWorkerTeardownContract();
};

class HDRPolicyTests : public QObject
{
    Q_OBJECT

private slots:
    void testTransitionCurveIsBoundedAndMonotonic();
    void testHDRBrightnessTimingAndBezier();
    void testHDRBrightnessPreservesEndpointColors_data();
    void testHDRBrightnessPreservesEndpointColors();
    void testHDRBrightnessLinearLightPixels();
    void testHDRBrightnessNativePresentation();
    void testPresentationTiming()
    {
        PresentationTiming timing;
        QVERIFY(timing.record(1.0, 1.01));
        QVERIFY(!timing.record(0.0, 1.02));
        QCOMPARE(timing.zeroPresentedTimeCount.load(), 1ULL);
        QCOMPARE(timing.lastCallbackTimestamp.load(), 1.02);
        QCOMPARE(timing.lastReportedPresentedTime.load(), 0.);
        QCOMPARE(timing.lastPresentedTime.load(), 1.);
        QCOMPARE(timing.presentedFrameCount.load(), 1ULL);
        QVERIFY(timing.record(1.025, 1.03));
        QCOMPARE(timing.presentedFrameCount.load(), 2ULL);
        QCOMPARE(timing.lastPresentedIntervalMilliseconds.load(), 25.);

        // A dropped drawable on a timed display must never satisfy the
        // progress check or contribute to its measured transition.
        QVCocoaFunctions::HDRRendererDiagnostics before;
        before.presentedFrameCount = 1;
        auto after = before;
        ++after.submittedFrameCount;
        ++after.zeroPresentedTimeCount;
        after.lastCallbackTimestamp = 1.04;
        after.untimedTransition.intermediateBrightness = 1;
        QVERIFY(!drawableAdvanced(before, after));
        QCOMPARE(observedTransition(after).intermediateBrightness, 0ULL);
    }
    void testSlowMetalPan();
    void testHDRPanCoalescesAndParks_data();
    void testHDRPanCoalescesAndParks();
    void testHDRSettledSurfacePanAndRetarget_data();
    void testHDRSettledSurfacePanAndRetarget();
    void testHDRSettledSurfaceMatchesMetalPixels();
    void testHDRSurfaceWithPreloadOccupancy_data();
    void testHDRSurfaceWithPreloadOccupancy();
    void testHDRBrightnessWaitsForStableHeadroom();
    void testHDRBrightnessFollowsRisingHeadroom_data();
    void testHDRBrightnessFollowsRisingHeadroom();
    void testHDRBrightnessRepeatsAfterStall_data();
    void testHDRBrightnessRepeatsAfterStall();
    void testHDRPresentationUsesSDRAndHDRPixels();
    void testHDRBrightnessNativeColorFidelity();
    void testFinalFrameRevealRejectsPartialHeadroom();
    void testHDRHeadroomIsClampedToContentAndDisplay();
    void testSDRDisplayForcesUnitHeadroom();
    void testDisplayHeadroomBootstrapsFromPotentialCapability();
    void testFinalFrameRevealRequiresMatchedGeometry();
    void testHDRViewportGeometryEquivalenceUsesCompleteContract();
    void testPersistentHDRLayerUsesStableQtViewportCoordinates();
    void testSDRTilePlacementConvertsTopRowsToCoreImageCoordinates();
    void testDisplayFrameRatePolicy();
    void testRawContentHeadroomUsesMeasuredPeakWhenUnknown();
    void testPreparedHDRPresentationCanBeReusedAcrossGeometry();
    void testViewportBackgroundColorsMatchTheme();
    void testRendererUsesFloatEDRColorManagedSurface();
    void testSDRImageStaysOnSDRPath();
    void testRequiredHDRFormatsAreAdvertised();
};

class HDRSampleTests : public QObject
{
    Q_OBJECT

private slots:
    void testHDRColorFidelity_data();
    void testHDRColorFidelity();
    void testGainMapJPEGCreatesNativeHDRGraph();
    void testGainMapJPEGHDRContainsAboveSDRValues();
    void testDNGCreatesProcessedGainMapHDRGraph();
    void testDNGProcessedGainMapContainsAboveSDRValues();
    void testDNGGainMapHeadroomMatchesMetadataContract();
    void testDNGProcessedGraphRepeatedFloatProbeIsStable();
    void testPlainDNGCreatesNativeRawEDRGraph();
    void testNEFCreatesNativeRawEDRGraph();
    void testNEFRawRepeatedFloatProbeIsStable();
    void testNEFProxyOrientationMatchesNativeGraph();
};

class SDRSampleInteractionTests : public QObject
{
    Q_OBJECT

private slots:
    void testProvidedRasterFullScreenTransitionKeepsImageVisible();
    void testProvidedSamplesUseMacOSPanPresentationPolicy();
    void testProvidedRasterStaysAuthoritativeDuringInteraction();
    void testProvidedRaster120HzInteractionProbe();
    void testProvidedSamplesPerformanceProbe();
    void testLargeNeighborPreloadShutdownProbe();
    void testLargeRasterWindowCaptureHasNoBlackTileBlock();
};

class GraphicsViewTests : public QObject
{
    Q_OBJECT

private slots:
    void testKeepZoomAcrossNavigation_data();
    void testKeepZoomAcrossNavigation();
    void testBoundaryNavigationKeepsZoom_data();
    void testBoundaryNavigationKeepsZoom();
    void testSuccessfulNavigationAppliesZoomPreference_data();
    void testSuccessfulNavigationAppliesZoomPreference();
    void testKeepCalculatedZoomAndFailedNavigation();
    void testKeepZoomWindowIsolationAndSession();
    void testMouseWheelUsesOneDiscreteStep();
    void testTouchpadWheelCanUseFractionalSteps();
    void testZoomAnchorProjectionIsNearestFeasible();
    void testWheelZoomCrossesHorizontalScrollbarWithoutPositionJump();
    void testZoomTransitionCoversWheelKeyboardAndMenus();
    void testZoomAnchorProjectsInsideAndOutsideImage();
    void testZoomOutClearsStaleVerticalScrollRange();
    void testMousePanKeepsOverflowRangeAndContinuity();
    void testKeyboardZoomUsesCursorAnchor();
    void testToggleFitAnd100UsesDisplayedStateAndDirectionalAnchor();
    void testToggleFitAnd100FreezesViewportCenterDuringScrollbarTransition();
    void testToggleFitAnd100CenterTrajectoryIsLinear();
    void testToggleFitAnd100UsesDisplayedState();
    void testToggleFitReturnHasMonotonicStableTerminalSize_data();
    void testToggleFitReturnHasMonotonicStableTerminalSize();
    void testZoomTerminalStateDoesNotRewriteViewport();
    void testZoomOutHasNoTransientVerticalScrollBar();
    void testRightOutsideWheelZoomHasNoTransientHorizontalScrollBar();
    void testZoomKeepsVerticalScrollbarTrajectoryStable_data();
    void testZoomKeepsVerticalScrollbarTrajectoryStable();
    void testZoomKeepsVerticalScrollbarPositionWhenVerticalRangeAppears();
    void testZoomKeepsVerticalScrollbarPositionDuringExpensiveRefinement();
    void testImageIsCenteredAfterOpeningWithScrollBars();
    void testTouchpadWheelRespectsConfiguredZoomWithScrollBars();
    void testOpeningZoomToFitDoesNotGainScrollBarsAfterExpensiveScaling();
    void testRotatedZoomToFitUsesUnobscuredViewport();
    void testZoomAcrossScrollbarThresholdKeepsViewportCenterStable();
    void testTouchpadPanUsesPixelsWithoutChangingZoom();
    void testFitZoomSurvivesInverseWheelStepsAndFullscreenResize();
    void testFullscreenExitPreservesVerticalPan();
    void testFullscreenAfterOverflowRemovesTitlebarScenePadding();
    void testManualZoomRemainsManualAcrossResize();
    void testSmallImageOneToOnePolicyUsesViewportAndWindowMode();
    void testSmallImageOneToOneAppliedWhenOpeningAndBrowsingImages();
    void testInitialPresentationWaitsForLayout();
    void testNativePinchZoomChangesScaleAtGesturePosition();
    void testNativePanChangesViewport();
    void testPanConstraintTiming();
    void testDefaultFitScrollBars_data();
    void testDefaultFitScrollBars();
    void testDefaultFitScrollBarsAfterRefinement();
    void testFillWindowScrollBars_data();
    void testFillWindowScrollBars();
    void testScrollBarsFollowImageOverflowAxes();
    void testScrollBarsReachImageEdges();
    void testScrollBarViewportSeparation();
    void testZoomScrollBarsLeaveImageUncovered_data();
    void testZoomScrollBarsLeaveImageUncovered();
    void testRotatedVerticalScrollBarReachesTitlebar_data();
    void testRotatedVerticalScrollBarReachesTitlebar();
    void testScrollBarGeometryMatchesViewMetricAndDoesNotRebound();
    void testScrollBarHandleTrackEndpoints();
    void testZoomAtBottomRightKeepsAnchorAcrossHorizontalScrollbar();
    void testManualScrollCancelsPendingZoomAnchor();
    void testVerticalScrollBarAvoidsTitlebarOverlap();
    void testScrollBarsMatchTheme();
    void testViewportClearsScrollBarsWithImage();
    void testViewportFitsExtremeAspectRatios_data();
    void testViewportFitsExtremeAspectRatios();
    void testViewportKeyboardScrollingAndFocus();
    void testViewportWheelActionsApplyOverScrollBars();
    void testMouseWheelSettings_data();
    void testMouseWheelSettings();
    void testNativeRasterHonorsSmoothScalingSetting();
    void testLargeSDRSurfaces();
    void testViewportZoomKeepsPanAndClearsOldPointer();
    void testViewportResizePreservesOnlyExactEdges();
    void testNativeGestureResponsePerformance();
    void testRasterPanUsesCompleteRepaintOnMacOS();
    void testZoomIsBoundedAt6400Percent();
    void testVectorPanRepaintsOnlyExposedStrip();
    void testVectorDragFrameBudgetForEPSAndSVG();
    void testVectorPaintClearsStalePixelsBeforeTileReady();
    void testVectorFormatsUseDocumentSceneItem();
    void testVectorInteractionPaintCpuBudgetFor120Hz();
};

class ApplicationEventTests : public QObject
{
    Q_OBJECT

private slots:
    void testFileOpenEventIsDeferredAndLoadsImage();
    void testFileOpenEventWithoutPathIsIgnored();
    void testFileOpenEventsRespectWindowReuse_data();
    void testFileOpenEventsRespectWindowReuse();
    void testSettingsRefreshKeepsQuitPolicy();
};

class ImageCoreAndMovieTests : public QObject
{
    Q_OBJECT

private slots:
    void testSourceColorMetadata();
    void testIccDescription();
    void testColorContainerBoundaries();
    void testFileInfoColorFallback();
    void testHDRPersistentSurfaceMetadata_data();
    void testHDRPersistentSurfaceMetadata();
    void testHDRHeadroomSurfaceRestores_data();
    void testHDRHeadroomSurfaceRestores();
    void testHDRInfoCloseRestores_data();
    void testHDRInfoCloseRestores();
    void testHDRInfoCloseGuards_data();
    void testHDRInfoCloseGuards();
    void testHDRInfoUsesNormalOutput_data();
    void testHDRInfoUsesNormalOutput();
    void testColorInformationFollowsPresentation();
    void testColorSpaceConversion();
    void testMovieSpeedAndSingleFrameRead();
    void testAnimatedPngPlaysBeyondFirstFrame();
};

class WindowBehaviorTests : public QObject
{
    Q_OBJECT

private slots:
    void testConversionCancellation();
    void testConversionDestinationReplaced();
    void testConversionMenu();
    void testConversionPanelControls();
    void testConversionChooserFocus();
    void testConversionRecovery();
    void testConversionCustomInteraction();
    void testConversionLatestAxis();
    void testConversionSharedLayout();
    void testConversionDimensionLayout_data();
    void testConversionDimensionLayout();
    void testConversionStableGeometry();
    void testConversionResultDisclosureHeight();
    void testConversionSizeMeasurementFeedback();
    void testConversionTimelineRecovery();
    void testNativeWebpAnimation();
    void testConversionOpeningPlacement();
    void testConversionEditorFocus();
    void testHDRNavigationContinuity_data();
    void testHDRNavigationContinuity();
    void testHDRBrightnessOnDisplay_data();
    void testHDRBrightnessOnDisplay();
    void testHDRBrightnessPresentedClock();
    void testHDRWindowFocusDimsWholeImage();
    void testSingleConversionOpeningFrame();
    void testSingleConversionOpeningFallback();
    void testConversionFormatAndBatchOptions();
    void testUiCatalogsAtRuntime();
    void testConversionBatchSuffix();
    void testConversionBatchThumbnailRows_data();
    void testConversionBatchThumbnailRows();
    void testConversionBatchSourceIdentity();
    void testConversionBatchDirectoryCaption();
    void testConversionWindowScreenshots();
    void testConversionReview();
    void testConversionCustomContext();
    void testConversionCustomInvalidInput();
    void testConversionQuality();
    void testConversionOpenOutput();
    void testCompareEntry();
    void testCompareToolbarAndPaneRoles();
    void testCompareCommandSpacing();
    void testCompareFileSpacing();
    void testCompareRoleInsets();
    void testCompareDividerAfterSwap();
    void testCompareFirstLoadKeepsReference_data();
    void testCompareFirstLoadKeepsReference();
    void testCompareReplacementKeepsReference();
    void testCompareDividerRefitsReference();
    void testCompareActualSizeClick();
    void testCompareActualSizeRepeat_data();
    void testCompareActualSizeRepeat();
    void testCompareActualSizeLeavesFitMode();
    void testCompareLoad();
    void testCompareZoom();
    void testCompareIndependent();
    void testComparePan();
    void testCompareSwap();
    void testCompareReplacement();
    void testCompareExitWhileLoading();
    void testCompareLargeCandidate();
    void testCompareLargeReference();
    void testCompareAnimatedCandidate();
    void testCompareAnimatedReference();
    void testTrackpadEvidence();
    void testInteractionCadence();
    void testHeldFrameKey();
    void testFramePreviewLatency();
    void testFramePreviewReverse();
    void testQtPanLifecycle();
    void testTrackpadPan_data();
    void testTrackpadPan();
    void testCompareTrackpadPan();
    void testTrackpadStart_data();
    void testTrackpadStart();
    void testTrackpadTrajectory_data();
    void testTrackpadTrajectory();
    void testDualHDRInteraction_data();
    void testDualHDRInteraction();
    void testInteractionFrames_data();
    void testInteractionFrames();
    void testGestureBursts_data();
    void testGestureBursts();
    void testInteractionPerformance();
    void testNavigationPreloadWindow();
    void testThumbnailPreloadWindow();
    void testAdjacentPreloadThroughput();
    void testPreloadVisibleLatency();
    void testCompareFormatCoverage_data();
    void testLargeNefxLoadsAsNativeTiles();
    void testCompareFormatCoverage();
    void testHdrHeifNativePlayback();
    void testCompareNativeLayout();
    void testCompareGestureOwnership();
    void testCompareWheelOwnershipEnds();
    void testCompareZoomHeadersCoalesce();
    void testCompareZoomCommands();
    void testCompareRemove();
    void testCompareMaximized16KHDR();
    void testCompareMaximizedHDRSameFile();
    void testCompareLargeEncodedFile();
    void testCompareConcurrentWindows();
    void testCompareInitialEqualWidths_data();
    void testCompareInitialEqualWidths();
    void testCompareDividerCenter();
    void testCompareDividerDragLayer();
    void testCompareDividerCancellation();
    void testCompareExitRestoresTransform_data();
    void testCompareExitRestoresTransform();
    void testCompareExitRestoresDragging();
    void testCompareExitRestoresZ();
    void testThumbnailTransition();
    void testThumbnailTrackpad_data();
    void testThumbnailTrackpad();
    void testThumbnailWheelBrowse();
    void testThumbnailScrollMomentum();
    void testThumbnailPhasedScrollDirection_data();
    void testThumbnailPhasedScrollDirection();
    void testThumbnailUnphasedScrollDirection();
    void testThumbnailWheelOutside();
    void testThumbnailScrollBounds();
    void testThumbnailClickAfterScroll();
    void testThumbnailNativeBrowse();
    void testThumbnailReopenRecenters();
    void testThumbnailTransitionResize();
    void testThumbnailScrollSubmission_data();
    void testThumbnailScrollSubmission();
    void testThumbnailTransitionRetarget();
    void testThumbnailCenter();
    void testThumbnailCompact();
    void testThumbnailLoop();
    void testThumbnailHover();
    void testThumbnailOrdinals();
    void testThumbnailContinuousScroll();
    void testThumbnailFocusGeometry_data();
    void testThumbnailFocusGeometry();
    void testThumbnailPreviewReuse_data();
    void testThumbnailPreviewReuse();
    void testGifPreviewIndex();
    void testFrameThumbnailLoopLayout();
    void testFrameThumbnailLoopNavigation();
    void testFrameThumbnailLoading_data();
    void testFrameThumbnailLoading();
    void testTitlebarOrdinalSuffix();
    void testFrameThumbnailsPlayback_data();
    void testFrameThumbnailsPlayback();
    void testFrameThumbnailsFormats_data();
    void testFrameThumbnailsFormats();
    void testFrameThumbnailMenus();
    void testThumbnailShortcuts();
    void testThumbnailToolTipLifetime();
    void testThumbnailStripHandoff_data();
    void testThumbnailStripHandoff();
    void testThumbnailHide();
    void testThumbnailHideAcrossWindowBoundary_data();
    void testThumbnailHideAcrossWindowBoundary();
    void testThumbnailClick();
    void testThumbnailInvalidPress();
    void testThumbnailVersion();
    void testThumbnailKeyboard();
    void testThumbnailKeyboardScroll_data();
    void testThumbnailKeyboardScroll();
    void testThumbnailKeyboardBounds_data();
    void testThumbnailKeyboardBounds();
    void testThumbnailKeyboardAfterWheel();
    void testThumbnailPreview();
    void testThumbnailContent_data();
    void testThumbnailContent();
    void testThumbnailLongPng();
    void testThumbnailLargeTiff_data();
    void testThumbnailLargeTiff();
    void testPhotoshopResourceProxy();
    void testThumbnailLargeTiffRejected_data();
    void testThumbnailLargeTiffRejected();
    void testThumbnailGalleryLargePng_data();
    void testThumbnailGalleryLargePng();
    void testThumbnailLargeWebp_data();
    void testThumbnailLargeWebp();
    void testThumbnailStreamingPng_data();
    void testThumbnailStreamingPng();
    void testThumbnailStreamingPngRejected_data();
    void testThumbnailStreamingPngRejected();
    void testThumbnailCorpus_data();
    void testThumbnailCorpus();
    void testThumbnailOpenReportedFiles_data();
    void testThumbnailOpenReportedFiles();
    void testThumbnailRawOrientation_data();
    void testThumbnailRawOrientation();
    void testSampleRawThumbnails_data();
    void testSampleRawThumbnails();
    void testThumbnailReportedSample_data();
    void testThumbnailReportedSample();
    void testThumbnailSingle();
    void testThumbnailPreference();
    void testThumbnailBackendHandoff();
    void testThumbnailSupersededValidation();
    void testThumbnailVersionChangesDuringRead();
    void testThumbnailPreferenceDoesNotRescan();
    void testThumbnailFadeReversal();
    void testThumbnailFullscreenTransition();
    void testThumbnailVersionedCacheReuse();
    void testThumbnailFocusRefreshesDirtyListing();
    void testThumbnailNativeHDR();
    void testThumbnailDragOwnership();
    void testThumbnailLiveListing_data();
    void testThumbnailLiveListing();
    void testThumbnailLiveReplacement_data();
    void testThumbnailLiveReplacement();
    void testThumbnailProxyFallback();
    void testFolderStripLatency();
    void testThumbnailOffscreenDecode();
    void testThumbnailClickWithBusySharedPool();
    void testThumbnailValidationRetry();
    void testThumbnailLateValidation();
    void testThumbnailExpandedWebp();
    void testThumbnailEmbeddedRaw();
    void testThumbnailPreviewStates();
    void testThumbnailUnderSpeculativeBudgetExhaustion();
    void testThumbnailLoopContinuity();
    void testThumbnailLoopDeduplication();
    void testThumbnailIncrementalDrawing();
    void testThumbnailIncrementalDrawing_data();
    void testThumbnailPreviewKeepsGuiResponsive();
    void testThumbnailPreviewResizeRetainsDemand();
    void testFileInfoKeepsGuiResponsive();
    void testConversionSourceAdmissionKeepsGuiResponsive();
    void testFrameExportKeepsGuiResponsive();
    void testRecentOpenKeepsGuiResponsive();
    void testRecentAuditIgnoresSupersededList();

    void testDeleteConfirmationKeepsTarget();
    void testDeleteConfirmationRejectsReplacement();
    void testEPSOutputLimit();
    void testEPSDiagnosticLimit();
    void testEPSResourceCompatibility();
    void testEPSRendererTimeout();
    void testClipboardFullResolution();
    void testClipboardRepresentations();
    void testClipboardImageWithoutFile();
    void testPageColorSettings();
    void testImageDropAcceptance();
    void testDropNeverMovesSource();
    void testComparisonInfoTracksPane();
    void testComparisonOpenWithTracksPane();
    void testRecentExitsComparison();
    void testDownloadDocumentState_data();
    void testDownloadDocumentState();
    void testRenameKeepsConfirmedIdentity_data();
    void testRenameKeepsConfirmedIdentity();
    void testRenameRejectsDirectoryChange();
    void testTrashAcceptsReadOnlyFile();
    void testReloadAfterMissingFile();
    void testComparisonFileActionsFollowActivePane();
    void testDownloadUsesFinalImageFormat_data();
    void testDownloadUsesFinalImageFormat();
    void testOpenAndNavigationYieldForFileProbe_data();
    void testOpenAndNavigationYieldForFileProbe();
    void testAsyncDirectoryOpen();
    void testDownloadedSourcesRetire();
    void testSourceLeaseAsyncLifetime();
    void testSourceLeaseConsumers();
    void testUndoDeleteRetry();
    void testUndoDeleteHistory();
    void testFrameExportFormats();
    void testFrameExportRejected();
    void testFrameExportWrite();
    void testFrameExportSnapshot();
    void testGoMenuNavigationAvailability();
    void testSlideshowNeedsTarget();
    void testDeleteDoesNotWrap();
    void testAnimationMenuStepping();
    void testAnimationThumbnailSeekResumeKeepsZoom_data();
    void testAnimationThumbnailSeekResumeKeepsZoom();
    void testAnimationSpeedMenu();
    void testAnimationPauseMenuAfterFinish();
    void testStartupMenusReadyBeforeEvents();
    void testLateMenuState_data();
    void testLateMenuState();
    void testLateFullscreenMenu();
    void testLatePauseMenu();
    void testFullscreenDefaultShortcutIsEnterAndConfigurable();
    void testEnterDoesNotBypassClearedFullscreenShortcut();
    void testConfiguredFullscreenShortcutStillWorks();
    void testEscapeIsReservedForWindowLifecycle();
    void testPracticalTitlebarTextUsesFilenameAndSequence();
    void testDefaultTitlebarTextIsPractical();
    void testVerboseTitlebarTextUsesAllRequestedFields();
    void testThemeSettingsReplaceRemovedColorControls();
    void testSettingsDialogUsesNativeTabContractAndImmediatePersistence();
    void testSettingsDialogUsesFixedWidthAndTabHeights();
    void testSettingsGeneralScrollbarOnOpen_data();
    void testSettingsGeneralScrollbarOnOpen();
    void testSettingsGeneralScrollbarOnTabReturn();
    void testSettingsGeneralScrollbarWithOverflow();
    void testSettingsGeneralOpensInsideWorkArea_data();
    void testSettingsGeneralOpensInsideWorkArea();
    void testSettingsGeneralFitsHeight_data();
    void testSettingsGeneralFitsHeight();
    void testSettingsTabTransitionAndMouseReopen();
    void testSettingsTabSwitchDoesNotFocusAppearance();
    void testLocalizedSettingsFormsUseSharedLabelColumns();
    void testMacMenuTranslationCatalogsAreComplete();
    void testFullscreenMenuIconsRespectMainMenuPolicy();
    void testExitFullscreenActionUsesEscapePath();
    void testOptionsDialogCentersOnMainWindow();
    void testSettingsBlocksMainWindowInput_data();
    void testSettingsBlocksMainWindowInput();
    void testTitlebarHiddenPersistsToNewWindow();
    void testTitlebarPresentationDuringFullScreen_data();
    void testTitlebarPresentationDuringFullScreen();
    void testFullScreenDefersExpensiveRefinement_data();
    void testFullScreenDefersExpensiveRefinement();
    void testFullScreenVisualContinuity_data();
    void testFullScreenVisualContinuity();
    void testHDRFullScreenVisualContinuity_data();
    void testHDRFullScreenVisualContinuity();
    void testFullScreenBottomBackgroundHandoff_data();
    void testFullScreenBottomBackgroundHandoff();
    void testNativeFullScreenRoundTrip_data();
    void testNativeFullScreenRoundTrip();
    void testSmoothScalingDefaultIsBilinear();
    void testSettingsSpacingUsesNativeStyle();
    void testSettingsDefaultViewerSwitchLayout();
    void testSettingsDefaultViewerSwitchActivation();
    void testSettingsEveryTabFitsEveryLanguage();
    void testSettingsNativeAppearance_data();
    void testSettingsNativeAppearance();
    void testSettingsShortcutsThemeChange();
    void testSettingsHoverDoesNotShowTooltips();
    void testSettingsControlsKeepBindingsAndKeyboard();
    void testSettingsPopupEscapeClearsHighlight();
    void testNewWindowStartsMaximized_data();
    void testNewWindowStartsMaximized();
    void testMaximizeRestoreAndResize();
    void testSystemThemeResolvesFromControlledAppearance();
    void testHelpMenuContract();
    void testWebsiteHelpActionAndContextMenuContract();
    void testSortConfigurationIsIgnoredAndContextMenuHasNoSortMenu();
    void testEditMenuRemovesMacOSServiceItems();
    void testNativeDialogsFollowSelectedTheme();
    void testNativeMessageBoxesUseCocoaAlertsAcrossAppearanceAndSeverity();
    void testNativeMessageBoxStandardButtonResponses();
    void testLanguageRestartAlertCentersOnSettings();
    void testOpenUrlDialogFollowsSelectedTheme();
    void testZoomCustomDialogStartsAtCurrentLevel();
    void testZoomCustomDialogPreservesSubOnePercentFit();
    void testThemeAppliesNativeAppearanceAndViewportBackground();
    void testCheckerboardOverridesThemeAndRestoresBackground();
    void testNavigationEdgeActivationExcludesTitlebar();
    void testNavigationButtonSizingAndNoDelay();
    void testNavigationArtworkStylesAreSingleCompositedButtons();
    void testNativeNavigationGroupOpacity_data();
    void testNativeNavigationGroupOpacity();
    void testNavigationButtonsUseDarkArtwork_data();
    void testNavigationButtonsUseDarkArtwork();
    void testNavigationButtonUsesTransparentPaintOnlyFade();
    void testNavigationButtonsFadeTransition();
    void testNavigationButtonsClickSwitchesFiles();
    void testNavigationClickIsolation_data();
    void testNavigationClickIsolation();
    void testPreviousNavigationButtonAtFirst();
    void testNextNavigationButtonAtLast();
    void testNavigationBoundaryHintFeedbackAndAppearance();
    void testNavigationBoundaryHintTracksViewport_data();
    void testNavigationBoundaryHintTracksViewport();
    void testViewportImageRemainsSharpAfterFocusLoss();
};

class ShortcutSettingsTests : public QObject
{
    Q_OBJECT

private slots:
    void testToggleFitAnd100IsTheOnlyFitShortcutAction();
    void testToggleFitAnd100DefaultsToZ();
    void testToggleFitAnd100ChangesBetweenFitAnd100Percent();
    void testToggleFitAnd100Translations();
    void testPrimaryStandardShortcutDoesNotExposeActionName();
    void testShortcutsColumnFillsRemainingWidth();
    void testDoubleClickOpensShortcutEditor();
    void testShortcutUpdateKeepsSettingsWidth();
    void testEscapeRejectsShortcutEditorLikeCancel();
    void testShortcutCategoriesConflictAndRestore();
};

class TestableImageCore : public QVImageCore
{
public:
    using QVImageCore::handleColorSpaceConversion;
    using QVImageCore::loadPixmap;
    using QVImageCore::QVImageCore;
};

class PaintRegionRecorder : public QObject
{
public:
    void clear() { areas.clear(); }
    const QVector<qint64> &recordedAreas() const { return areas; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched)
        if (event->type() == QEvent::Paint) {
            const auto *paintEvent = static_cast<QPaintEvent *>(event);
            qint64 area = 0;
            for (const QRect &rect : paintEvent->region())
                area += static_cast<qint64>(rect.width()) * rect.height();
            areas.append(area);
        }
        return false;
    }

private:
    QVector<qint64> areas;
};

class OptionsDialogPresentationRecorder : public QObject
{
public:
    bool wasShown() const { return shown; }
    QRect firstShownFrame() const { return shownFrame; }
    int moveEventsAfterShow() const { return movesAfterShow; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        auto *dialog = qobject_cast<QVOptionsDialog *>(watched);
        if (!dialog)
            return false;

        if (event->type() == QEvent::Show && !shown) {
            shown = true;
            shownFrame = dialog->frameGeometry();
            qInfo() << "OPTIONS_FIRST_SHOW_FRAME" << shownFrame;
        } else if (event->type() == QEvent::Move && shown) {
            ++movesAfterShow;
        }
        return false;
    }

private:
    bool shown{ false };
    QRect shownFrame;
    int movesAfterShow{ 0 };
};

class FullScreenExitGeometryRecorder : public QObject
{
public:
    int geometryEventsAfterExit() const { return postExitGeometryEvents; }

    void reset()
    {
        exitObserved = false;
        postExitGeometryEvents = 0;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        auto *window = qobject_cast<MainWindow *>(watched);
        if (!window)
            return false;

        if (event->type() == QEvent::WindowStateChange) {
            const auto *stateEvent = static_cast<QWindowStateChangeEvent *>(event);
            if (stateEvent->oldState().testFlag(Qt::WindowFullScreen)
                && !window->windowState().testFlag(Qt::WindowFullScreen))
                exitObserved = true;
        } else if (exitObserved
                   && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
            ++postExitGeometryEvents;
        }
        return false;
    }

private:
    bool exitObserved{ false };
    int postExitGeometryEvents{ 0 };
};

static QString createQtRasterTestImage(const QTemporaryDir &dir, const QString &name,
                                       const QColor color, const QSize size)
{
    // XPM is intentionally outside the macOS Image I/O native-SDR path.  It
    // keeps this trajectory on QGraphicsView/QPixmap so the production
    // expensive-scaling timer remains observable instead of being bypassed
    // by the independent Metal presentation path.
    const QString path = dir.filePath(name + ".xpm");
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    if (!image.save(path, "XPM"))
        return { };
    return path;
}

template <typename Predicate>
static bool waitForTestCondition(Predicate predicate, const int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (true) {
        if (predicate())
            return true;
        if (timer.elapsed() >= timeoutMs)
            return false;
        QTest::qWait(20);
    }
}

static QString createTransparentImage(const QTemporaryDir &dir, const QString &name,
                                      const QSize size = QSize(1, 1))
{
    const QString path = dir.filePath(name + ".png");
    QImage image(size, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    if (!image.save(path))
        return { };
    return path;
}

static QString createHighResolutionDetailImage(const QTemporaryDir &dir, const QString &name,
                                               const QSize size = QSize(2400, 1600))
{
    const QString path = dir.filePath(name + ".png");
    QImage image(size, QImage::Format_RGB32);
    for (int y = 0; y < size.height(); ++y) {
        for (int x = 0; x < size.width(); ++x)
            image.setPixelColor(
                    x, y, ((x + y) % 2 == 0) ? QColorConstants::White : QColorConstants::Black);
    }
    if (!image.save(path))
        return { };
    return path;
}

static QString createTiffImage(const QTemporaryDir &dir, const QString &name,
                               const QString &extension = QStringLiteral("tiff"))
{
    const QString path = dir.filePath(name + "." + extension);
    // Keep this fixture independent of Qt image plugins. Image I/O is the
    // subject under test, so the test must not require a TIFF writer plugin.
    static const QByteArray tinyTiffBase64 =
            "SUkqAAgAAAAKAAABAwABAAAABAAAAAEBAwABAAAAAwAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAA"
            "AAAgAAABEBBAABAAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAAwAAABcBBAABAAAAJAAAABwBAwABAAAAAQAA"
            "AAAAAAAIAAgACAAAgIAAgIAAgIAAgIAAgIAAgIAAgIAAgIAAgIAAgIAAgIAAgIA=";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QByteArray::fromBase64(tinyTiffBase64)) <= 0)
        return { };
    return path;
}

static QString createEPSVectorImage(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name + ".eps");
    const QByteArray content =
            "%!PS-Adobe-3.0 EPSF-3.0\n"
            "%%BoundingBox: 0 0 8 4\n"
            "%%HiResBoundingBox: 0 0 8 4\n"
            "%%Pages: 1\n"
            "%%EndComments\n"
            "0 setgray\n"
            "newpath 0 0 moveto 8 0 lineto 8 4 lineto 0 4 lineto closepath fill\n"
            "1 setgray\n"
            "newpath 1 1 moveto 3 1 lineto 3 3 lineto 1 3 lineto closepath fill\n"
            "newpath 5 1 moveto 7 1 lineto 7 3 lineto 5 3 lineto closepath fill\n"
            "showpage\n"
            "%%EOF\n";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return { };
    return path;
}

static QString createTransparentEPSVectorImage(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name + ".eps");
    const QByteArray content =
            "%!PS-Adobe-3.0 EPSF-3.0\n"
            "%%BoundingBox: 0 0 120 40\n"
            "%%HiResBoundingBox: 0 0 120 40\n"
            "%%Pages: 1\n"
            "%%EndComments\n"
            "1 setgray\n"
            "newpath 48 12 moveto 72 12 lineto 72 28 lineto 48 28 lineto closepath fill\n"
            "showpage\n"
            "%%EOF\n";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return { };
    return path;
}

static QString createTransparentSVGVectorImage(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name + ".svg");
    const QByteArray content =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"120\" height=\"40\" "
            "viewBox=\"0 0 120 40\"><rect x=\"48\" y=\"12\" width=\"24\" "
            "height=\"16\" fill=\"#fff\"/></svg>";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return { };
    return path;
}

static QString createLargeEPSVectorImage(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name + ".eps");
    const QByteArray content =
            "%!PS-Adobe-3.0 EPSF-3.0\n"
            "%%BoundingBox: 0 0 16 12\n"
            "%%HiResBoundingBox: 0 0 16 12\n"
            "%%Pages: 1\n"
            "%%EndComments\n"
            "0 setgray\n"
            "newpath 0 0 moveto 16 0 lineto 16 12 lineto 0 12 lineto closepath fill\n"
            "1 setgray\n"
            "newpath 2 2 moveto 6 2 lineto 6 10 lineto 2 10 lineto closepath fill\n"
            "newpath 10 2 moveto 14 2 lineto 14 10 lineto 10 10 lineto closepath fill\n"
            "showpage\n"
            "%%EOF\n";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return { };
    return path;
}

static QString createSVGVectorImage(const QTemporaryDir &dir, const QString &name)
{
    const QString path = dir.filePath(name + ".svg");
    const QByteArray content =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"120\" height=\"40\" viewBox=\"0 0 "
            "120 40\">"
            "<rect width=\"120\" height=\"40\" rx=\"8\" fill=\"#000\"/>"
            "<path d=\"M12 8 L32 20 L12 32 Z M108 8 L88 20 L108 32 Z\" fill=\"#fff\"/>"
            "<circle cx=\"60\" cy=\"20\" r=\"10\" fill=\"#fff\"/>"
            "</svg>";
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size())
        return { };
    return path;
}

static QString epsSamplePath(const QTemporaryDir &fallbackDirectory,
                             bool *usesExternalSample = nullptr)
{
    const QString configuredPath = QString::fromUtf8(qgetenv("FOVELLE_EPS_SAMPLE"));
    const QString suppliedPath = configuredPath.isEmpty()
            ? QStringLiteral("/Users/inostarlin/Downloads/Download-on-the-App-Store/US/"
                             "Download_on_App_Store/Black_lockup/EPS/"
                             "Download_on_the_App_Store_Badge_US-UK_blk_092917.eps")
            : configuredPath;
    if (QFileInfo::exists(suppliedPath)) {
        if (usesExternalSample)
            *usesExternalSample = true;
        return suppliedPath;
    }

    if (usesExternalSample)
        *usesExternalSample = false;
    return createEPSVectorImage(fallbackDirectory, "fallback-vector");
}

static QString svgSamplePath(const QTemporaryDir &fallbackDirectory,
                             bool *usesExternalSample = nullptr)
{
    const QString configuredPath = QString::fromUtf8(qgetenv("FOVELLE_SVG_SAMPLE"));
    const QString suppliedPath = configuredPath.isEmpty()
            ? QStringLiteral("/Users/inostarlin/Downloads/Download-on-the-App-Store/US/"
                             "Download_on_App_Store/Black_lockup/SVG/"
                             "Download_on_the_App_Store_Badge_US-UK_RGB_blk_092917.svg")
            : configuredPath;
    if (QFileInfo::exists(suppliedPath)) {
        if (usesExternalSample)
            *usesExternalSample = true;
        return suppliedPath;
    }

    if (usesExternalSample)
        *usesExternalSample = false;
    return createSVGVectorImage(fallbackDirectory, "fallback-vector");
}

static void sendMouseMove(QWidget *widget, const QPoint &position,
                          const Qt::MouseButtons buttons = Qt::NoButton)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(position),
                      QPointF(widget->mapToGlobal(position)), Qt::NoButton, buttons,
                      Qt::NoModifier);
#else
    QMouseEvent event(QEvent::MouseMove, position, widget->mapToGlobal(position), Qt::NoButton,
                      buttons, Qt::NoModifier);
#endif
    QCoreApplication::sendEvent(widget, &event);
}

static bool sendNativeGesture(QVGraphicsView *view, const Qt::NativeGestureType type,
                              const QPoint &position, const qreal value = 0.0,
                              const QPointF &delta = { })
{
    QWidget *receiver = view->viewport();
    const QPointF localPosition(position);
    // The production handler consumes local viewport coordinates.  Keep the
    // synthetic scene coordinate independent from QWidget parent hierarchy so
    // the test remains deterministic for native Cocoa widgets.
    const QPointF scenePosition(position);
    const QPointF globalPosition(receiver->mapToGlobal(position));
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    QNativeGestureEvent event(type, QPointingDevice::primaryPointingDevice(), 2, localPosition,
                              scenePosition, globalPosition, value, delta);
#else
    QNativeGestureEvent event(type, nullptr, localPosition, scenePosition, globalPosition, value, 0,
                              0);
#endif
    const bool delivered = QCoreApplication::sendEvent(receiver, &event);
    return delivered && event.isAccepted();
}

static bool sendDiscreteZoomWheel(QVGraphicsView *view, const QPoint &position, const int delta)
{
    const QPointingDevice wheelDevice(
            QStringLiteral("zoom acceptance mouse"), 91, QInputDevice::DeviceType::Mouse,
            QPointingDevice::PointerType::Generic, QInputDevice::Capability::Scroll, 3, 0);
    QWheelEvent event(QPointF(position), QPointF(view->viewport()->mapToGlobal(position)),
                      QPoint(0, delta), QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false, Qt::MouseEventNotSynthesized, &wheelDevice);
    const bool delivered = QCoreApplication::sendEvent(view->viewport(), &event);
    return delivered && event.isAccepted();
}

static bool waitForZoomTerminal(QVGraphicsView *view, const int timeoutMs = 2000)
{
    return waitForTestCondition(
            [view]() {
                QCoreApplication::sendPostedEvents();
                const auto timerIsActive = [view](const QString &name) {
                    const auto *timer = view->findChild<QTimer *>(name);
                    return timer && timer->isActive();
                };
                return !view->isZoomTransitionRunning()
                        && !timerIsActive(QStringLiteral("zoomAnchorSettleTimer"))
                        && !timerIsActive(QStringLiteral("zoomAnchorPostLayoutTimer"))
                        && !timerIsActive(QStringLiteral("constrainBoundsTimer"))
                        && !timerIsActive(QStringLiteral("expensiveScaleTimer"))
                        && !timerIsActive(QStringLiteral("verticalScrollBarGeometryTimer"));
            },
            timeoutMs);
}

static void stopZoomIssueWriters(QVGraphicsView *view)
{
    if (!view)
        return;

    if (auto *animation =
                view->findChild<QPropertyAnimation *>(QStringLiteral("zoomTransitionAnimation")))
        animation->stop();
    for (QTimer *timer :
         { view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")),
           view->findChild<QTimer *>(QStringLiteral("zoomAnchorPostLayoutTimer")),
           view->findChild<QTimer *>(QStringLiteral("constrainBoundsTimer")),
           view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer")),
           view->findChild<QTimer *>(QStringLiteral("verticalScrollBarGeometryTimer")) }) {
        if (timer)
            timer->stop();
    }
}

static bool containsColor(const QImage &image, const QRect &area, const QColor &color)
{
    const QRect clippedArea = area.intersected(image.rect());
    for (int y = clippedArea.top(); y <= clippedArea.bottom(); ++y) {
        for (int x = clippedArea.left(); x <= clippedArea.right(); ++x) {
            if (image.pixelColor(x, y) == color)
                return true;
        }
    }
    return false;
}

static double sampledChannelDifference(const QImage &actual, const QImage &expected)
{
    if (actual.size() != expected.size() || actual.isNull())
        return std::numeric_limits<double>::infinity();

    qint64 difference = 0;
    qint64 channelSamples = 0;
    for (int y = 0; y < actual.height(); y += 8) {
        for (int x = 0; x < actual.width(); x += 8) {
            const QColor lhs = actual.pixelColor(x, y);
            const QColor rhs = expected.pixelColor(x, y);
            difference += qAbs(lhs.red() - rhs.red()) + qAbs(lhs.green() - rhs.green())
                    + qAbs(lhs.blue() - rhs.blue()) + qAbs(lhs.alpha() - rhs.alpha());
            channelSamples += 4;
        }
    }
    return channelSamples > 0 ? static_cast<double>(difference) / channelSamples
                              : std::numeric_limits<double>::infinity();
}

static QImage compositeVectorReference(const QImage &raster)
{
    QImage reference(raster.size(), QImage::Format_ARGB32_Premultiplied);
    reference.fill(Qt::black);
    const QImage srgb = raster.colorSpace().isValid()
            ? raster.convertedToColorSpace(QColorSpace::SRgb)
            : raster;
    QPainter painter(&reference);
    painter.drawImage(QPoint(), srgb.convertToFormat(reference.format()));
    painter.end();
    return reference;
}

static QString createBase64Image(const QTemporaryDir &dir, const QString &name,
                                 const QString &extension, const QByteArray &base64)
{
    const QString path = dir.filePath(name + "." + extension);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QByteArray::fromBase64(base64)) <= 0)
        return { };
    return path;
}

class ScopedOptionValues
{
public:
    explicit ScopedOptionValues(const QHash<QString, QVariant> &values)
    {
        QSettings settings;
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const QString fullKey = QStringLiteral("options/") + it.key();
            savedValues.insert(it.key(), { settings.contains(fullKey), settings.value(fullKey) });
            settings.setValue(fullKey, it.value());
        }
        settings.sync();
        qvApp->getSettingsManager().loadSettings();
    }

    ~ScopedOptionValues()
    {
        QSettings settings;
        for (auto it = savedValues.cbegin(); it != savedValues.cend(); ++it) {
            const QString fullKey = QStringLiteral("options/") + it.key();
            if (it.value().first)
                settings.setValue(fullKey, it.value().second);
            else
                settings.remove(fullKey);
        }
        settings.sync();
        qvApp->getSettingsManager().loadSettings();
    }

private:
    QHash<QString, QPair<bool, QVariant>> savedValues;
};

class UrlHandlerProbe : public QObject
{
    Q_OBJECT

public:
    QUrl receivedUrl;

public slots:
    void capture(const QUrl &url) { receivedUrl = url; }
};

class SourceLanguageTranslator final : public QTranslator
{
public:
    bool isEmpty() const override { return false; }

    QString translate(const char *context, const char *sourceText,
                      const char *disambiguation = nullptr, int n = -1) const override
    {
        Q_UNUSED(context)
        Q_UNUSED(disambiguation)
        Q_UNUSED(n)
        return QString::fromUtf8(sourceText);
    }
};

class AboutSampleTranslator final : public QTranslator
{
public:
    QString credits;
    Qt::LayoutDirection direction = Qt::LeftToRight;

    bool isEmpty() const override { return false; }

    QString translate(const char *context, const char *sourceText, const char *, int) const override
    {
        if (qstrcmp(sourceText, "QT_LAYOUT_DIRECTION") == 0)
            return direction == Qt::RightToLeft ? QStringLiteral("RTL") : QStringLiteral("LTR");
        if (qstrcmp(context, "QVAboutDialog") == 0 && qstrncmp(sourceText, "Copyright ", 10) == 0)
            return credits;
        return { };
    }
};

static QString settingsFormGeometryFailure(QWidget *page)
{
    int labelLeft = -1;
    int popupRight = -1;

    for (auto *form : page->findChildren<QGridLayout *>()) {
        for (int row = 0; row < form->rowCount(); ++row) {
            auto *labelItem = form->itemAtPosition(row, 0);
            auto *fieldItem = form->itemAtPosition(row, 1);
            if (!labelItem || !fieldItem || labelItem == fieldItem)
                continue;
            auto *label = qobject_cast<QLabel *>(labelItem->widget());
            auto *field = fieldItem->widget();
            if (!label || !label->buddy()
                || (label->buddy() != field && !field->isAncestorOf(label->buddy())))
                return QStringLiteral("Missing form label for ") + field->objectName();

            const QRect labelRect(label->mapTo(page, QPoint()), label->size());
            const QRect fieldRect(field->mapTo(page, QPoint()), field->size());
            if (labelRect.right() >= fieldRect.left()
                || label->height() < label->heightForWidth(label->width()))
                return QStringLiteral("Clipped label for ") + field->objectName();
            if (labelLeft == -1)
                labelLeft = labelRect.left();
            if (labelRect.left() != labelLeft)
                return QStringLiteral("Misaligned label for ") + field->objectName();

            if (qobject_cast<QComboBox *>(field)) {
                if (popupRight == -1)
                    popupRight = fieldRect.right();
                if (fieldRect.right() != popupRight)
                    return QStringLiteral("Misaligned popup %1 at %2, expected %3")
                            .arg(field->objectName())
                            .arg(fieldRect.right())
                            .arg(popupRight);
            }
        }
    }
    return popupRight > 0 ? QString() : QStringLiteral("No settings popup was checked");
}

class ScopedEnvironmentValue
{
public:
    explicit ScopedEnvironmentValue(const QByteArray &name)
        : variableName(name),
          existed(qEnvironmentVariableIsSet(name.constData())),
          value(qgetenv(name.constData()))
    {
    }

    ~ScopedEnvironmentValue()
    {
        if (existed)
            qputenv(variableName, value);
        else
            qunsetenv(variableName);
    }

private:
    QByteArray variableName;
    bool existed;
    QByteArray value;
};

class ScopedSettingPreserver
{
public:
    explicit ScopedSettingPreserver(QString key) : settingKey(std::move(key))
    {
        QSettings settings;
        existed = settings.contains(settingKey);
        savedValue = settings.value(settingKey);
    }

    ~ScopedSettingPreserver()
    {
        QSettings settings;
        if (existed)
            settings.setValue(settingKey, savedValue);
        else
            settings.remove(settingKey);
        settings.sync();
    }

private:
    QString settingKey;
    QVariant savedValue;
    bool existed{ false };
};

// MainWindow restores its last geometry before show() and writes it again on
// close().  Zoom acceptance tests need a known viewport threshold, so remove
// only that one setting for the lifetime of the test and restore it after the
// window has closed.
class ScopedWindowGeometry
{
public:
    ScopedWindowGeometry()
    {
        QSettings settings;
        existed = settings.contains(QStringLiteral("geometry"));
        savedValue = settings.value(QStringLiteral("geometry"));
        settings.remove(QStringLiteral("geometry"));
        settings.sync();
    }

    ~ScopedWindowGeometry()
    {
        QSettings settings;
        if (existed)
            settings.setValue(QStringLiteral("geometry"), savedValue);
        else
            settings.remove(QStringLiteral("geometry"));
        settings.sync();
    }

private:
    QVariant savedValue;
    bool existed{ false };
};

class ScopedShortcutValues
{
public:
    explicit ScopedShortcutValues(const QHash<QString, QVariant> &values)
    {
        QSettings settings;
        for (auto it = values.cbegin(); it != values.cend(); ++it) {
            const QString fullKey = QStringLiteral("shortcuts/") + it.key();
            savedValues.insert(it.key(), { settings.contains(fullKey), settings.value(fullKey) });
            settings.setValue(fullKey, it.value());
        }
        settings.sync();
        qvApp->getShortcutManager().updateShortcuts();
    }

    ~ScopedShortcutValues()
    {
        QSettings settings;
        for (auto it = savedValues.cbegin(); it != savedValues.cend(); ++it) {
            const QString fullKey = QStringLiteral("shortcuts/") + it.key();
            if (it.value().first)
                settings.setValue(fullKey, it.value().second);
            else
                settings.remove(fullKey);
        }
        settings.sync();
        qvApp->getShortcutManager().updateShortcuts();
    }

private:
    QHash<QString, QPair<bool, QVariant>> savedValues;
};

static QJsonArray zoomTraceRect(const QRect &rect)
{
    return QJsonArray{ rect.x(), rect.y(), rect.width(), rect.height() };
}

static QJsonArray zoomTraceRectF(const QRectF &rect)
{
    return QJsonArray{ rect.x(), rect.y(), rect.width(), rect.height() };
}

static QJsonArray zoomTracePoint(const QPointF &point)
{
    return QJsonArray{ point.x(), point.y() };
}

struct ZoomTraceSample
{
    QString phase;
    QString eventObject;
    bool checkable{ false };
    qint64 monotonicNs{ 0 };
    int animationTime{ -1 };
    qreal logicalZoom{ 0.0 };
    qreal displayedZoom{ 0.0 };
    QTransform transform;
    QRectF sceneRect;
    QRectF imageRect;
    QRect viewportRect;
    QRect viewportGlobalRect;
    QRect usableViewportRect;
    qreal devicePixelRatio{ 1.0 };
    bool horizontalVisible{ false };
    int horizontalMinimum{ 0 };
    int horizontalMaximum{ 0 };
    int horizontalValue{ 0 };
    int horizontalPageStep{ 0 };
    bool verticalVisible{ false };
    int verticalMinimum{ 0 };
    int verticalMaximum{ 0 };
    int verticalValue{ 0 };
    int verticalExpected{ 0 };
    int verticalPageStep{ 0 };
    QRect verticalBarGlobalRect;
    QRect verticalBarContainerGlobalRect;
    QRect verticalThumbActualRect;
    QRect verticalThumbExpectedRect;
    QPointF anchorUV;
    QPointF anchorScene;
    QPointF anchorViewportTarget;
    QPointF anchorViewportActual;
    qreal anchorErrorX{ 0.0 };
    qreal anchorErrorY{ 0.0 };

    QJsonObject toJson() const
    {
        return QJsonObject{
            { QStringLiteral("phase"), phase },
            { QStringLiteral("event_object"), eventObject },
            { QStringLiteral("checkable"), checkable },
            { QStringLiteral("monotonic_ns"), monotonicNs },
            { QStringLiteral("animation_time"), animationTime },
            { QStringLiteral("logical_zoom"), logicalZoom },
            { QStringLiteral("displayed_zoom"), displayedZoom },
            { QStringLiteral("transform"),
              QJsonArray{ transform.m11(), transform.m12(), transform.m21(), transform.m22(),
                          transform.dx(), transform.dy() } },
            { QStringLiteral("scene_rect"), zoomTraceRectF(sceneRect) },
            { QStringLiteral("image_rect"), zoomTraceRectF(imageRect) },
            { QStringLiteral("viewport_rect"), zoomTraceRect(viewportRect) },
            { QStringLiteral("viewport_global_rect"), zoomTraceRect(viewportGlobalRect) },
            { QStringLiteral("usable_viewport_rect"), zoomTraceRect(usableViewportRect) },
            { QStringLiteral("device_pixel_ratio"), devicePixelRatio },
            { QStringLiteral("h_visible"), horizontalVisible },
            { QStringLiteral("h_min"), horizontalMinimum },
            { QStringLiteral("h_max"), horizontalMaximum },
            { QStringLiteral("h_value"), horizontalValue },
            { QStringLiteral("h_page_step"), horizontalPageStep },
            { QStringLiteral("v_visible"), verticalVisible },
            { QStringLiteral("v_min"), verticalMinimum },
            { QStringLiteral("v_max"), verticalMaximum },
            { QStringLiteral("v_value"), verticalValue },
            { QStringLiteral("v_expected"), verticalExpected },
            { QStringLiteral("v_page_step"), verticalPageStep },
            { QStringLiteral("v_bar_global_rect"), zoomTraceRect(verticalBarGlobalRect) },
            { QStringLiteral("v_bar_container_global_rect"),
              zoomTraceRect(verticalBarContainerGlobalRect) },
            { QStringLiteral("v_thumb_actual_rect"), zoomTraceRect(verticalThumbActualRect) },
            { QStringLiteral("v_thumb_expected_rect"), zoomTraceRect(verticalThumbExpectedRect) },
            { QStringLiteral("anchor_uv"), zoomTracePoint(anchorUV) },
            { QStringLiteral("anchor_scene"), zoomTracePoint(anchorScene) },
            { QStringLiteral("anchor_viewport_target"), zoomTracePoint(anchorViewportTarget) },
            { QStringLiteral("anchor_viewport_actual"), zoomTracePoint(anchorViewportActual) },
            { QStringLiteral("anchor_error_x"), anchorErrorX },
            { QStringLiteral("anchor_error_y"), anchorErrorY },
        };
    }
};

enum class ZoomAnchorPolicy {
    ViewportCenter,
    FixedImagePoint,
};

static QString zoomTraceSampleError(const ZoomTraceSample &sample);

static QRect zoomScrollBarThumbRect(QScrollBar *scrollBar, const int sliderPosition)
{
    QStyleOptionSlider option;
    option.initFrom(scrollBar);
    option.orientation = scrollBar->orientation();
    option.minimum = scrollBar->minimum();
    option.maximum = scrollBar->maximum();
    option.singleStep = scrollBar->singleStep();
    option.pageStep = scrollBar->pageStep();
    option.sliderPosition = sliderPosition;
    option.sliderValue = sliderPosition;
    option.upsideDown =
            scrollBar->orientation() == Qt::Horizontal ? scrollBar->invertedAppearance() : false;
    return scrollBar->style()->subControlRect(QStyle::CC_ScrollBar, &option,
                                              QStyle::SC_ScrollBarSlider, scrollBar);
}

class ZoomTraceProbe final : public QObject
{
public:
    ZoomTraceProbe(MainWindow *window, QVGraphicsView *view, const ZoomAnchorPolicy anchorPolicy,
                   const QPoint fixedAnchor, const QPointF anchorUV)
        : window(window),
          view(view),
          anchorPolicy(anchorPolicy),
          fixedAnchor(fixedAnchor),
          anchorUV(anchorUV)
    {
        clock.start();

        const auto addWatchedObject = [this](QObject *object) {
            if (!object || watchedObjects.contains(object))
                return;
            watchedObjects.insert(object);
            object->installEventFilter(this);
        };
        addWatchedObject(view);
        addWatchedObject(view->viewport());
        addWatchedObject(view->horizontalScrollBar());
        addWatchedObject(view->verticalScrollBar());
        addWatchedObject(view->horizontalScrollBar()->parentWidget());
        addWatchedObject(view->verticalScrollBar()->parentWidget());

        auto *animation =
                view->findChild<QPropertyAnimation *>(QStringLiteral("zoomTransitionAnimation"));
        if (animation) {
            connect(animation, &QPropertyAnimation::valueChanged, this,
                    [this, animation](const QVariant &) {
                        record(QStringLiteral("animation-value"), false, animation->currentTime());
                    });
            connect(animation, &QPropertyAnimation::stateChanged, this,
                    [this, animation](QAbstractAnimation::State, QAbstractAnimation::State) {
                        record(QStringLiteral("animation-state"), false, animation->currentTime());
                    });
            connect(animation, &QPropertyAnimation::finished, this, [this, animation]() {
                record(QStringLiteral("animation-finished"), true, animation->currentTime());
            });
        }

        auto *horizontal = view->horizontalScrollBar();
        auto *vertical = view->verticalScrollBar();
        connect(horizontal, &QScrollBar::valueChanged, this,
                [this](int) { record(QStringLiteral("h-value"), false); });
        connect(vertical, &QScrollBar::valueChanged, this,
                [this](int) { record(QStringLiteral("v-value"), false); });
        connect(horizontal, &QScrollBar::rangeChanged, this,
                [this](int, int) { record(QStringLiteral("h-range"), false); });
        connect(vertical, &QScrollBar::rangeChanged, this,
                [this](int, int) { record(QStringLiteral("v-range"), false); });
        connect(horizontal, &QScrollBar::actionTriggered, this,
                [this](int) { record(QStringLiteral("h-action"), false); });
        connect(vertical, &QScrollBar::actionTriggered, this,
                [this](int) { record(QStringLiteral("v-action"), false); });

        for (QTimer *timer :
             { view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")),
               view->findChild<QTimer *>(QStringLiteral("constrainBoundsTimer")),
               view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer")),
               view->findChild<QTimer *>(QStringLiteral("verticalScrollBarGeometryTimer")) }) {
            if (!timer)
                continue;
            connect(timer, &QTimer::timeout, this, [this, timer]() {
                record(timer->objectName() + QStringLiteral("-timeout"), true,
                       currentAnimationTime());
            });
        }
    }

    ~ZoomTraceProbe() override
    {
        for (QObject *object : std::as_const(watchedObjects))
            object->removeEventFilter(this);
    }

    void clearTrace()
    {
        samples.clear();
        firstImmediateError.clear();
        firstBadFrame = { };
        worstFrame = { };
        terminalFrame = { };
        pendingFrameCaptureIndexes.clear();
        worstDeviation = -1;
        firstBadSampleIndex = -1;
        worstSampleIndex = -1;
        firstCheckableBarGeometry.reset();
        firstCheckableBarContainerGeometry.reset();
        eventRevision = 0;
        clock.restart();
    }

    int eventRevisionValue() const { return eventRevision; }

    const QVector<ZoomTraceSample> &getSamples() const { return samples; }

    const QString &firstImmediateErrorMessage() const { return firstImmediateError; }

    void saveFailureFrames(const QString &path, QWidget *fallbackWindow)
    {
        capturePendingFrames();
        const QImage fallback = fallbackWindow ? captureFrame() : QImage();
        const auto choose = [&fallback](const QImage &preferred) {
            return preferred.isNull() ? fallback : preferred;
        };
        choose(firstBadFrame).save(QDir(path).filePath(QStringLiteral("first-bad-frame.png")));
        choose(worstFrame).save(QDir(path).filePath(QStringLiteral("worst-frame.png")));
        choose(terminalFrame).save(QDir(path).filePath(QStringLiteral("terminal-frame.png")));
    }

    // QWidget::grab() can synchronously request a repaint.  Capture only
    // after the event-loop turn that produced a sample has returned; doing it
    // from an event filter or a signal callback would re-enter paintEvent.
    void capturePendingFrames()
    {
        if (samples.isEmpty()
            || (pendingFrameCaptureIndexes.isEmpty()
                && samples.constLast().phase != QStringLiteral("manual-terminal")
                && samples.constLast().phase != QStringLiteral("live-terminal")))
            return;

        const QImage frame = captureFrame();
        if (frame.isNull())
            return;
        for (const qsizetype sampleIndex : std::as_const(pendingFrameCaptureIndexes)) {
            if (sampleIndex == firstBadSampleIndex && firstBadFrame.isNull())
                firstBadFrame = frame;
            if (sampleIndex == worstSampleIndex)
                worstFrame = frame;
        }
        pendingFrameCaptureIndexes.clear();
        if (samples.constLast().phase == QStringLiteral("manual-terminal")
            || samples.constLast().phase == QStringLiteral("live-terminal"))
            terminalFrame = frame;
    }

    bool hasPhase(const QString &phase) const
    {
        return std::any_of(
                samples.cbegin(), samples.cend(),
                [&phase](const ZoomTraceSample &sample) { return sample.phase == phase; });
    }

    void record(const QString &phase, const bool checkable, const int animationTime = -1,
                const QString &eventObject = { })
    {
        ++eventRevision;
        ZoomTraceSample sample;
        sample.phase = phase;
        sample.eventObject = eventObject;
        sample.checkable = checkable;
        sample.monotonicNs = clock.nsecsElapsed();
        sample.animationTime = animationTime >= 0 ? animationTime : currentAnimationTime();
        sample.logicalZoom = view->getZoomLevel();
        sample.displayedZoom = view->animatedZoomLevel();
        sample.transform = view->transform();
        sample.sceneRect = view->sceneRect();
        sample.imageRect = view->scene()->itemsBoundingRect();
        sample.viewportRect = view->viewport()->rect();
        sample.viewportGlobalRect =
                QRect(view->viewport()->mapToGlobal(QPoint(0, 0)), view->viewport()->size());
        sample.usableViewportRect = sample.viewportRect;
        sample.usableViewportRect.setTop(window->getViewportPosition().obscuredHeight);
        sample.devicePixelRatio = view->devicePixelRatioF();

        auto *horizontal = view->horizontalScrollBar();
        auto *vertical = view->verticalScrollBar();
        // Cocoa may keep an overlay scrollbar widget hidden while the range
        // is already available (for example when another native window is
        // active).  The scrollability transition is the deterministic oracle
        // for this regression; retain the field name for the JSON contract.
        sample.horizontalVisible = horizontal->maximum() > horizontal->minimum();
        sample.horizontalMinimum = horizontal->minimum();
        sample.horizontalMaximum = horizontal->maximum();
        sample.horizontalValue = horizontal->value();
        sample.horizontalPageStep = horizontal->pageStep();
        sample.verticalVisible = vertical->maximum() > vertical->minimum();
        sample.verticalMinimum = vertical->minimum();
        sample.verticalMaximum = vertical->maximum();
        sample.verticalValue = vertical->value();
        sample.verticalPageStep = vertical->pageStep();
        sample.verticalBarGlobalRect = QRect(vertical->mapToGlobal(QPoint(0, 0)), vertical->size());
        QWidget *verticalBarContainer = vertical->parentWidget();
        if (!verticalBarContainer || verticalBarContainer == view
            || verticalBarContainer == view->viewport())
            verticalBarContainer = vertical;
        sample.verticalBarContainerGlobalRect = QRect(
                verticalBarContainer->mapToGlobal(QPoint(0, 0)), verticalBarContainer->size());

        if (sample.verticalVisible) {
            const QRect actualThumb = zoomScrollBarThumbRect(vertical, vertical->sliderPosition());
            sample.verticalThumbActualRect =
                    QRect(vertical->mapToGlobal(actualThumb.topLeft()), actualThumb.size());
        }

        if (!sample.imageRect.isEmpty()) {
            sample.anchorScene =
                    QPointF(sample.imageRect.left() + anchorUV.x() * sample.imageRect.width(),
                            sample.imageRect.top() + anchorUV.y() * sample.imageRect.height());
        }
        sample.anchorUV = anchorUV;
        sample.anchorViewportTarget = anchorPolicy == ZoomAnchorPolicy::ViewportCenter
                ? QPointF(sample.usableViewportRect.center())
                : QPointF(fixedAnchor);
        sample.anchorViewportActual = view->mapFromScene(sample.anchorScene);
        // AC-ZOOM-VBAR-ANCHOR: the same normalized image point must remain at
        // the input target throughout the transaction.
        sample.anchorErrorX = sample.anchorViewportActual.x() - sample.anchorViewportTarget.x();
        sample.anchorErrorY = sample.anchorViewportActual.y() - sample.anchorViewportTarget.y();
        // In the overflowing vertical axis, QGraphicsView's integer value is
        // the transformed image-point ordinate relative to the target
        // viewport ordinate.  Derive this independently from the actual bar
        // value; using value + anchorError would make the check tautological.
        sample.verticalExpected = qRound(sample.transform.map(sample.anchorScene).y()
                                         - sample.anchorViewportTarget.y());

        if (sample.verticalVisible) {
            const int expectedPosition =
                    qBound(sample.verticalMinimum, sample.verticalExpected, sample.verticalMaximum);
            const QRect expectedThumb = zoomScrollBarThumbRect(vertical, expectedPosition);
            sample.verticalThumbExpectedRect =
                    QRect(vertical->mapToGlobal(expectedThumb.topLeft()), expectedThumb.size());
        }

        samples.append(std::move(sample));

        const ZoomTraceSample &storedSample = samples.constLast();
        if (storedSample.checkable) {
            const QString sampleError = zoomTraceSampleError(storedSample);
            if (firstImmediateError.isEmpty() && !sampleError.isEmpty())
                firstImmediateError = sampleError;

            // AC-ZOOM-VBAR-GEOMETRY: value equality cannot detect a moved
            // scrollbar container; compare its physical global geometry.
            if (!firstCheckableBarGeometry.has_value()) {
                firstCheckableBarGeometry = storedSample.verticalBarGlobalRect;
                firstCheckableBarContainerGeometry = storedSample.verticalBarContainerGlobalRect;
            } else {
                const QRect &baselineBar = firstCheckableBarGeometry.value();
                const QRect &baselineContainer = firstCheckableBarContainerGeometry.value();
                const bool barMoved = storedSample.verticalBarGlobalRect.x() != baselineBar.x()
                        || storedSample.verticalBarGlobalRect.y() != baselineBar.y()
                        || storedSample.verticalBarGlobalRect.width() != baselineBar.width();
                const bool containerMoved =
                        storedSample.verticalBarContainerGlobalRect.x() != baselineContainer.x()
                        || storedSample.verticalBarContainerGlobalRect.y() != baselineContainer.y()
                        || storedSample.verticalBarContainerGlobalRect.width()
                                != baselineContainer.width();
                if (firstImmediateError.isEmpty() && (barMoved || containerMoved)) {
                    firstImmediateError = QStringLiteral(
                            "vertical scrollbar/container geometry moved during trajectory");
                    if (firstBadSampleIndex < 0)
                        firstBadSampleIndex = samples.size() - 1;
                    pendingFrameCaptureIndexes.insert(samples.size() - 1);
                }
            }

            const int deviation =
                    qMax(qAbs(storedSample.verticalValue - storedSample.verticalExpected),
                         qRound(qAbs(storedSample.anchorErrorY)));
            if (deviation > worstDeviation) {
                worstDeviation = deviation;
                worstSampleIndex = samples.size() - 1;
                pendingFrameCaptureIndexes.insert(samples.size() - 1);
            }
            if (!sampleError.isEmpty() && firstBadSampleIndex < 0) {
                firstBadSampleIndex = samples.size() - 1;
                pendingFrameCaptureIndexes.insert(samples.size() - 1);
            }
        }
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!watchedObjects.contains(watched))
            return false;
        if (capturingFrame)
            return false;

        QString phase;
        switch (event->type()) {
        case QEvent::Paint:
            phase = QStringLiteral("paint");
            break;
        case QEvent::Resize:
            phase = QStringLiteral("resize");
            break;
        case QEvent::Move:
            phase = QStringLiteral("move");
            break;
        case QEvent::LayoutRequest:
            phase = QStringLiteral("layout-request");
            break;
        case QEvent::Show:
            phase = QStringLiteral("show");
            break;
        case QEvent::Hide:
            phase = QStringLiteral("hide");
            break;
        default:
            break;
        }
        if (!phase.isEmpty())
            record(phase, event->type() == QEvent::Paint, currentAnimationTime(),
                   QStringLiteral("%1:%2").arg(
                           QString::fromLatin1(watched->metaObject()->className()),
                           watched->objectName()));
        return false;
    }

private:
    QImage captureFrame()
    {
        if (capturingFrame || !window)
            return { };
        QScopedValueRollback<bool> captureGuard(capturingFrame, true);
        return window->grab().toImage();
    }

    int currentAnimationTime() const
    {
        const auto *animation =
                view->findChild<QPropertyAnimation *>(QStringLiteral("zoomTransitionAnimation"));
        return animation ? animation->currentTime() : -1;
    }

    MainWindow *window;
    QVGraphicsView *view;
    ZoomAnchorPolicy anchorPolicy;
    QPoint fixedAnchor;
    QPointF anchorUV;
    QElapsedTimer clock;
    QSet<QObject *> watchedObjects;
    QVector<ZoomTraceSample> samples;
    QString firstImmediateError;
    QImage firstBadFrame;
    QImage worstFrame;
    QImage terminalFrame;
    int worstDeviation{ -1 };
    qsizetype firstBadSampleIndex{ -1 };
    qsizetype worstSampleIndex{ -1 };
    std::optional<QRect> firstCheckableBarGeometry;
    std::optional<QRect> firstCheckableBarContainerGeometry;
    QSet<qsizetype> pendingFrameCaptureIndexes;
    bool capturingFrame{ false };
    int eventRevision{ 0 };
};

struct ZoomIssueSample
{
    QString phase;
    QRect imageRect;
    QRect usableViewportRect;
    int horizontalMinimum{ 0 };
    int horizontalMaximum{ 0 };
    int horizontalValue{ 0 };
    int verticalMinimum{ 0 };
    int verticalMaximum{ 0 };
    int verticalValue{ 0 };
    std::optional<qreal> anchorError;
    std::optional<QPointF> anchorDelta;
};

// This probe observes the geometry that Qt actually exposes to the user. It
// deliberately listens to range, layout, paint, and animation events because
// a scrollbar flash or a late position jump can exist for only one event-loop
// turn and still be visible on Cocoa.
class ZoomIssueProbe final : public QObject
{
public:
    ZoomIssueProbe(MainWindow *window, QVGraphicsView *view) : window(window), view(view)
    {
        const auto watch = [this](QObject *object) {
            if (!object || watchedObjects.contains(object))
                return;
            watchedObjects.insert(object);
            object->installEventFilter(this);
        };
        watch(view);
        watch(view->viewport());
        watch(view->horizontalScrollBar());
        watch(view->verticalScrollBar());
        watch(view->horizontalScrollBar()->parentWidget());
        watch(view->verticalScrollBar()->parentWidget());

        connect(view->horizontalScrollBar(), &QScrollBar::rangeChanged, this,
                [this](int, int) { record(QStringLiteral("horizontal-range")); });
        connect(view->verticalScrollBar(), &QScrollBar::rangeChanged, this,
                [this](int, int) { record(QStringLiteral("vertical-range")); });
        connect(view->horizontalScrollBar(), &QScrollBar::valueChanged, this,
                [this](int) { record(QStringLiteral("horizontal-value")); });
        connect(view->verticalScrollBar(), &QScrollBar::valueChanged, this,
                [this](int) { record(QStringLiteral("vertical-value")); });

        if (auto *animation = view->findChild<QPropertyAnimation *>(
                    QStringLiteral("zoomTransitionAnimation"))) {
            connect(animation, &QPropertyAnimation::valueChanged, this,
                    [this](const QVariant &) { record(QStringLiteral("animation-value")); });
            connect(animation, &QPropertyAnimation::finished, this,
                    [this]() { record(QStringLiteral("animation-finished")); });
        }

        for (QTimer *timer :
             { view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")),
               view->findChild<QTimer *>(QStringLiteral("zoomAnchorPostLayoutTimer")),
               view->findChild<QTimer *>(QStringLiteral("constrainBoundsTimer")),
               view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer")),
               view->findChild<QTimer *>(QStringLiteral("verticalScrollBarGeometryTimer")) }) {
            if (!timer)
                continue;
            connect(timer, &QTimer::timeout, this,
                    [this, timer]() { record(timer->objectName() + QStringLiteral("-timeout")); });
        }
    }

    ~ZoomIssueProbe() override
    {
        for (QObject *object : std::as_const(watchedObjects))
            object->removeEventFilter(this);
    }

    void setAnchor(const QPointF &scenePoint, const QPoint &viewportPoint,
                   const bool followsUsableViewportCenter = false)
    {
        anchorScene = scenePoint;
        anchorViewport = viewportPoint;
        anchorFollowsUsableViewportCenter = followsUsableViewportCenter;
    }

    void setNoTransientScrollbars(const bool enabled) { checkNoTransientScrollbars = enabled; }

    void setFixedAnchorTolerance(const qreal tolerance)
    {
        fixedAnchorTolerance = qMax<qreal>(0.0, tolerance);
    }

    void setFixedAnchorTolerances(const qreal horizontalTolerance, const qreal verticalTolerance)
    {
        fixedAnchorToleranceX = qMax<qreal>(0.0, horizontalTolerance);
        fixedAnchorToleranceY = qMax<qreal>(0.0, verticalTolerance);
    }

    void record(const QString &phase, const bool observableFrame = false)
    {
        if (!view || !view->scene())
            return;

        ZoomIssueSample sample;
        sample.phase = phase;
        sample.imageRect = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
        sample.usableViewportRect = view->viewport()->rect();
        sample.usableViewportRect.setTop(window->getViewportPosition().obscuredHeight);

        auto *horizontal = view->horizontalScrollBar();
        auto *vertical = view->verticalScrollBar();
        sample.horizontalMinimum = horizontal->minimum();
        sample.horizontalMaximum = horizontal->maximum();
        sample.horizontalValue = horizontal->value();
        sample.verticalMinimum = vertical->minimum();
        sample.verticalMaximum = vertical->maximum();
        sample.verticalValue = vertical->value();

        if (anchorScene.has_value() && anchorViewport.has_value()) {
            const QPointF expectedAnchor = anchorFollowsUsableViewportCenter
                    ? QPointF(sample.usableViewportRect.center())
                    : QPointF(anchorViewport.value());
            const QPointF anchorDelta = view->mapFromScene(anchorScene.value()) - expectedAnchor;
            sample.anchorError = QLineF(anchorDelta, QPointF()).length();
            sample.anchorDelta = anchorDelta;
        }

        samples.append(sample);

        if (!firstError.isEmpty())
            return;

        const bool renderedFrame = observableFrame
                && (phase == QStringLiteral("paint") || phase == QStringLiteral("initial")
                    || phase == QStringLiteral("initial-fit")
                    || phase == QStringLiteral("terminal"));
        const bool scrollbarVisibilityFrame = observableFrame
                && (renderedFrame || phase == QStringLiteral("show")
                    || phase == QStringLiteral("hide"));

        const bool horizontalHasRange = sample.horizontalMaximum > sample.horizontalMinimum;
        const bool verticalHasRange = sample.verticalMaximum > sample.verticalMinimum;
        if (checkNoTransientScrollbars && scrollbarVisibilityFrame
            && sample.imageRect.width() <= sample.usableViewportRect.width() + 1
            && horizontalHasRange) {
            firstError =
                    QStringLiteral(
                            "%1: horizontal range %2..%3 while image width %4 fits usable width %5")
                            .arg(phase)
                            .arg(sample.horizontalMinimum)
                            .arg(sample.horizontalMaximum)
                            .arg(sample.imageRect.width())
                            .arg(sample.usableViewportRect.width());
            return;
        }
        if (checkNoTransientScrollbars && scrollbarVisibilityFrame
            && sample.imageRect.height() <= sample.usableViewportRect.height() + 1
            && verticalHasRange) {
            firstError =
                    QStringLiteral(
                            "%1: vertical range %2..%3 while image height %4 fits usable height %5")
                            .arg(phase)
                            .arg(sample.verticalMinimum)
                            .arg(sample.verticalMaximum)
                            .arg(sample.imageRect.height())
                            .arg(sample.usableViewportRect.height());
            return;
        }

        const qreal renderedAnchorToleranceX = anchorFollowsUsableViewportCenter ? 8.0
                : phase == QStringLiteral("resize") ? fixedAnchorTolerance
                                                    : fixedAnchorToleranceX;
        const qreal renderedAnchorToleranceY = anchorFollowsUsableViewportCenter ? 8.0
                : phase == QStringLiteral("resize") ? fixedAnchorTolerance
                                                    : fixedAnchorToleranceY;
        if (sample.anchorError.has_value() && sample.anchorDelta.has_value() && renderedFrame
            && (qAbs(sample.anchorDelta->x()) > renderedAnchorToleranceX
                || qAbs(sample.anchorDelta->y()) > renderedAnchorToleranceY)) {
            firstError = QStringLiteral("%1: fixed scene anchor moved %2 DIP from its input point")
                                 .arg(phase)
                                 .arg(sample.anchorError.value());
        }
    }

    const QVector<ZoomIssueSample> &getSamples() const { return samples; }

    const QString &firstErrorMessage() const { return firstError; }

    bool sawHorizontalRange() const
    {
        return std::any_of(samples.cbegin(), samples.cend(), [](const ZoomIssueSample &sample) {
            return sample.horizontalMaximum > sample.horizontalMinimum;
        });
    }

    bool sawVerticalRange() const
    {
        return std::any_of(samples.cbegin(), samples.cend(), [](const ZoomIssueSample &sample) {
            return sample.verticalMaximum > sample.verticalMinimum;
        });
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (!watchedObjects.contains(watched))
            return false;

        switch (event->type()) {
        case QEvent::Paint:
            record(QStringLiteral("paint"), true);
            break;
        case QEvent::Resize:
            record(QStringLiteral("resize"), true);
            break;
        case QEvent::LayoutRequest:
            record(QStringLiteral("layout-request"));
            break;
        case QEvent::Show:
            record(QStringLiteral("show"), true);
            break;
        case QEvent::Hide:
            record(QStringLiteral("hide"), true);
            break;
        default:
            break;
        }
        return false;
    }

private:
    MainWindow *window;
    QVGraphicsView *view;
    QSet<QObject *> watchedObjects;
    QVector<ZoomIssueSample> samples;
    QString firstError;
    std::optional<QPointF> anchorScene;
    std::optional<QPoint> anchorViewport;
    bool anchorFollowsUsableViewportCenter{ false };
    qreal fixedAnchorTolerance{ 2.0 };
    qreal fixedAnchorToleranceX{ 2.0 };
    qreal fixedAnchorToleranceY{ 2.0 };
    bool checkNoTransientScrollbars{ false };
};

static bool zoomTraceIsQuiet(ZoomTraceProbe &probe, const int maxTurns = 10)
{
    int quietTurns = 0;
    for (int turn = 0; turn < maxTurns; ++turn) {
        const int before = probe.eventRevisionValue();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
        QCoreApplication::sendPostedEvents();
        const int after = probe.eventRevisionValue();
        if (after == before)
            ++quietTurns;
        else
            quietTurns = 0;
        if (quietTurns >= 2)
            return true;
    }
    return false;
}

static void stopZoomTraceTimers(QVGraphicsView *view)
{
    for (QTimer *timer : { view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")),
                           view->findChild<QTimer *>(QStringLiteral("zoomAnchorPostLayoutTimer")),
                           view->findChild<QTimer *>(QStringLiteral("constrainBoundsTimer")),
                           view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer")) }) {
        if (timer)
            timer->stop();
    }
}

static bool zoomTraceTimersAreInactive(QVGraphicsView *view)
{
    for (QTimer *timer :
         { view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")),
           view->findChild<QTimer *>(QStringLiteral("zoomAnchorPostLayoutTimer")),
           view->findChild<QTimer *>(QStringLiteral("constrainBoundsTimer")),
           view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer")),
           view->findChild<QTimer *>(QStringLiteral("verticalScrollBarGeometryTimer")) }) {
        if (timer && timer->isActive())
            return false;
    }
    return true;
}

static QString zoomTraceSampleError(const ZoomTraceSample &sample)
{
    const auto rectDistance = [](const QRect &lhs, const QRect &rhs) {
        return std::max({ qAbs(lhs.top() - rhs.top()), qAbs(lhs.center().y() - rhs.center().y()),
                          qAbs(lhs.bottom() - rhs.bottom()) });
    };
    // AC-ZOOM-VBAR-VALUE: derive the expected value from the current
    // transform and image anchor, never from the actual value.
    if (!sample.verticalVisible || sample.verticalMaximum <= sample.verticalMinimum)
        return QStringLiteral("vertical scrollbar is not visible or has no range");
    if (sample.verticalExpected < sample.verticalMinimum + 2
        || sample.verticalExpected > sample.verticalMaximum - 2)
        return QStringLiteral("expected vertical value %1 is too close to range [%2,%3]")
                .arg(sample.verticalExpected)
                .arg(sample.verticalMinimum)
                .arg(sample.verticalMaximum);
    if (qAbs(sample.verticalValue - sample.verticalExpected) > 1)
        return QStringLiteral("vertical value %1 differs from expected %2")
                .arg(sample.verticalValue)
                .arg(sample.verticalExpected);
    if (qAbs(sample.anchorErrorY) > 2.0)
        return QStringLiteral("vertical anchor error is (%1,%2) DIP")
                .arg(sample.anchorErrorX)
                .arg(sample.anchorErrorY);
    // AC-ZOOM-VBAR-THUMB: compare against the current platform style geometry.
    if (rectDistance(sample.verticalThumbActualRect, sample.verticalThumbExpectedRect) > 1)
        return QStringLiteral("vertical thumb differs from style oracle: actual=%1,%2,%3,%4 "
                              "expected=%5,%6,%7,%8")
                .arg(sample.verticalThumbActualRect.x())
                .arg(sample.verticalThumbActualRect.y())
                .arg(sample.verticalThumbActualRect.width())
                .arg(sample.verticalThumbActualRect.height())
                .arg(sample.verticalThumbExpectedRect.x())
                .arg(sample.verticalThumbExpectedRect.y())
                .arg(sample.verticalThumbExpectedRect.width())
                .arg(sample.verticalThumbExpectedRect.height());
    return { };
}

static QString validateZoomTrace(const QVector<ZoomTraceSample> &samples, const bool zoomIn,
                                 const bool requireHorizontalToggle)
{
    bool hasCheckableSample = false;
    bool hasHorizontalStart = false;
    bool hasHorizontalTarget = false;
    bool previousHorizontalVisible = false;
    bool hasPreviousHorizontal = false;
    int firstBadIndex = -1;
    QString firstBad;
    int maximumDeviation = 0;
    int maximumDeviationIndex = -1;
    std::optional<QRect> firstVerticalBarGeometry;
    std::optional<QRect> firstVerticalBarContainerGeometry;

    for (qsizetype index = 0; index < samples.size(); ++index) {
        const ZoomTraceSample &sample = samples.at(index);
        if (!sample.checkable)
            continue;

        hasCheckableSample = true;
        if (!hasPreviousHorizontal) {
            previousHorizontalVisible = sample.horizontalVisible;
            hasPreviousHorizontal = true;
            hasHorizontalStart = sample.horizontalVisible == !zoomIn;
        } else {
            if (zoomIn && previousHorizontalVisible && !sample.horizontalVisible) {
                if (firstBadIndex < 0) {
                    firstBadIndex = static_cast<int>(index);
                    firstBad =
                            QStringLiteral("horizontal scrollbar toggled in the wrong direction");
                }
            }
            if (!zoomIn && !previousHorizontalVisible && sample.horizontalVisible) {
                if (firstBadIndex < 0) {
                    firstBadIndex = static_cast<int>(index);
                    firstBad =
                            QStringLiteral("horizontal scrollbar toggled in the wrong direction");
                }
            }
            previousHorizontalVisible = sample.horizontalVisible;
        }
        hasHorizontalTarget |= sample.horizontalVisible == zoomIn;

        if (!firstVerticalBarGeometry.has_value()) {
            firstVerticalBarGeometry = sample.verticalBarGlobalRect;
            firstVerticalBarContainerGeometry = sample.verticalBarContainerGlobalRect;
        } else {
            const QRect &baselineBar = firstVerticalBarGeometry.value();
            const QRect &baselineContainer = firstVerticalBarContainerGeometry.value();
            const bool barGeometryMoved = sample.verticalBarGlobalRect.x() != baselineBar.x()
                    || sample.verticalBarGlobalRect.y() != baselineBar.y()
                    || sample.verticalBarGlobalRect.width() != baselineBar.width();
            const bool containerGeometryMoved =
                    sample.verticalBarContainerGlobalRect.x() != baselineContainer.x()
                    || sample.verticalBarContainerGlobalRect.y() != baselineContainer.y()
                    || sample.verticalBarContainerGlobalRect.width() != baselineContainer.width();
            if (firstBadIndex < 0 && (barGeometryMoved || containerGeometryMoved)) {
                firstBadIndex = static_cast<int>(index);
                firstBad = QStringLiteral("vertical scrollbar/container moved: baseline "
                                          "bar=%1,%2,%3,%4 current=%5,%6,%7,%8")
                                   .arg(baselineBar.x())
                                   .arg(baselineBar.y())
                                   .arg(baselineBar.width())
                                   .arg(baselineBar.height())
                                   .arg(sample.verticalBarGlobalRect.x())
                                   .arg(sample.verticalBarGlobalRect.y())
                                   .arg(sample.verticalBarGlobalRect.width())
                                   .arg(sample.verticalBarGlobalRect.height());
            }
        }

        const int deviation = qMax(qAbs(sample.verticalValue - sample.verticalExpected),
                                   qRound(qAbs(sample.anchorErrorY)));
        if (deviation > maximumDeviation) {
            maximumDeviation = deviation;
            maximumDeviationIndex = static_cast<int>(index);
        }

        const QString sampleError = zoomTraceSampleError(sample);
        if (firstBadIndex < 0 && !sampleError.isEmpty()) {
            firstBadIndex = static_cast<int>(index);
            firstBad = sampleError;
        }
    }

    if (!hasCheckableSample)
        return QStringLiteral("no committed or paint samples were recorded");
    if (requireHorizontalToggle && !hasHorizontalStart)
        return QStringLiteral("the horizontal scrollbar never started visible");
    if (requireHorizontalToggle && !hasHorizontalTarget)
        return QStringLiteral("the horizontal scrollbar never reached its target visibility");
    if (firstBadIndex >= 0)
        return QStringLiteral("first bad sample %1: %2; maximum deviation=%3 at sample %4")
                .arg(firstBadIndex)
                .arg(firstBad)
                .arg(maximumDeviation)
                .arg(maximumDeviationIndex);
    return { };
}

static void writeZoomTraceFailure(const QString &caseId, const QString &stage,
                                  const QVector<ZoomTraceSample> &samples, ZoomTraceProbe *probe,
                                  QWidget *window, const QString &error)
{
    const QString path =
            QDir(QCoreApplication::applicationDirPath())
                    .filePath(QStringLiteral("../test-results/zoom-vbar/%1/%2").arg(caseId, stage));
    QDir().mkpath(path);

    QJsonArray trace;
    for (const ZoomTraceSample &sample : samples)
        trace.append(sample.toJson());
    QJsonObject report{
        { QStringLiteral("error"), error },
        { QStringLiteral("sample_count"), samples.size() },
        { QStringLiteral("trace"), trace },
    };
    QFile traceFile(QDir(path).filePath(QStringLiteral("trace.json")));
    if (traceFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        traceFile.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
        traceFile.close();
    }

    if (probe)
        probe->saveFailureFrames(path, window);
    else if (window)
        window->grab().toImage().save(QDir(path).filePath(QStringLiteral("terminal-frame.png")));
}

static std::optional<QVImageLoader::Result> loadImage(const QString &path)
{
    QVImageLoader loader;
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    const quint64 requestId = loader.requestImage(path);
    loader.setDesiredImages({ { path, 0 } });
    QElapsedTimer timeout;
    timeout.start();
    while (timeout.elapsed() < 5000) {
        for (const auto &signal : readySpy) {
            if (signal.at(0).toULongLong() != requestId)
                continue;
            return qvariant_cast<QVImageLoader::Result>(signal.at(1));
        }
        readySpy.wait(qMax(1, 5000 - static_cast<int>(timeout.elapsed())));
    }
    return { };
}

static const QByteArray tinyWebpBase64 =
        "UklGRlIAAABXRUJQVlA4WAoAAAAQAAAAAAAAAAAAQUxQSAIAAAAArlZQOCAqAAAAkAEAnQEqAQABAAIANCWgAnS6AA"
        "OYAP7wumv/BBbUemHHh/c1FbFtAAAA";

static const QByteArray tinyAvifBase64 =
        "AAAAIGZ0eXBhdmlmAAAAAGF2aWZtaWYxbWlhZk1BMUEAAAG7bWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAcGljdAAAAA"
        "AAAAAAAAAAAAAAAAAOcGl0bQAAAAAAAQAAADppbG9jAAAAAEQAAAMAAQAAAAEAAAI9AAAAHwACAAAAAQAAAisAAAAS"
        "AAMAAAABAAAB4wAAAEgAAABbaWluZgAAAAAAAwAAABppbmZlAgAAAAABAABhdjAxQ29sb3IAAAAAGmluZmUCAAAAAA"
        "IAAGF2MDFBbHBoYQAAAAAZaW5mZQIAAAAAAwAARXhpZkV4aWYAAAAAKGlyZWYAAAAAAAAADmF1eGwAAgABAAEAAAAO"
        "Y2RzYwADAAEAAQAAAMNpcHJwAAAAnWlwY28AAAAUaXNwZQAAAAAAAAABAAAAAQAAABBwaXhpAAAAAAMICAgAAAAMYX"
        "YxQ4EgAAAAAAATY29scm5jbHgAAQANAAaAAAAADnBpeGkAAAAAAQgAAAAMYXYxQ4EAHAAAAAA4YXV4QwAAAAB1cm46"
        "bXBlZzptcGVnQjpjaWNwOnN5c3RlbXM6YXV4aWxpYXJ5OmFscGhhAAAAAB5pcG1hAAAAAAAAAAIAAQQBAoMEAAIEAQ"
        "WGBwAAAIFtZGF0AAAAAE1NACoAAAAIAAGHaQAEAAAAAQAAABoAAAAAAAOgAQADAAAAAQABAACgAgAEAAAAAQAAAAGg"
        "AwAEAAAAAQAAAAEAAAAAEgAKBBgABhUyCBAATiImmSrQEgAKBzgABhAQ0GkyEhAAAE4dz4eZAFvClYOQUfU8Kg==";

static const QByteArray tinyAnimatedPngBase64 =
        "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAACGFjVEwAAAACAAAAAPONk3AAAAAaZmNUTAAAAAAAAA"
        "ACAAAAAgAAAAAAAAAAAAEACgAA6FTcAAAAABFJREFUeJxj+P+fgQGEGWAMAE/CB/"
        "njowPaAAAAGmZjVEwAAAABAAAAAgAAAAIAAAAAAAAAAAABAAoAAHMnNtQAAAAVZmRBVAAAAAJ4nGP4z8DwH4QZYAwA"
        "R8oH+YqD/xkAAAAASUVORK5CYII=";

static const QByteArray orientedWebpBase64 =
        "UklGRmYAAABXRUJQVlA4WAoAAAAIAAAAAQAAAgAAVlA4TCUAAAAvAYAAAC8gEEjaH3qN+RcQFPk/"
        "2vwHH0QCg0AgDVFkMMAR/Y8GAEVYSUYaAAAATU0AKgAAAAgAAQESAAMAAAABAAYAAAAAAAA=";

static const QByteArray orientedAvifBase64 =
        "AAAAIGZ0eXBhdmlmAAAAAGF2aWZtaWYxbWlhZk1BMUEAAAD1bWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAcGljdAAAAA"
        "AAAAAAAAAAAAAAAAAOcGl0bQAAAAAAAQAAAB5pbG9jAAAAAEQAAAEAAQAAAAEAAAEdAAAAYwAAAChpaW5mAAAAAAAB"
        "AAAAGmluZmUCAAAAAAEAAGF2MDFDb2xvcgAAAAB0aXBycAAAAFRpcGNvAAAAFGlzcGUAAAAAAAAAAgAAAAMAAAAQcG"
        "l4aQAAAAADCAgIAAAADGF2MUOBIAAAAAAAE2NvbHJuY2x4AAEADQAAgAAAAAlpcm90AQAAABhpcG1hAAAAAAAAAAEA"
        "AQUBAoMEhQAAAGttZGF0EgAKBzgAcwgIaAEyVhAAAIu7FZVujlR7Yotii5zIf////////"
        "81uz4UZYgX13041615VbWdWdWb15VbWdWezuZv/////73qwfKnW17zgsHyp1tesH216wfKnW16wfKnSp2tA";

static void reportFullscreenMetric(const QString &phase, qint64 elapsedMs)
{
    qInfo().noquote() << QStringLiteral("FS_METRIC %1_ms=%2").arg(phase).arg(elapsedMs);
}

static std::optional<qint64> currentThreadCpuTimeNanoseconds()
{
#ifdef CLOCK_THREAD_CPUTIME_ID
    timespec value{ };
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &value) != 0)
        return std::nullopt;
    return static_cast<qint64>(value.tv_sec) * 1000000000LL + static_cast<qint64>(value.tv_nsec);
#else
    return std::nullopt;
#endif
}

void ImageLoaderTests::testImageLoaderLoadsWebpWithImageIOFallback()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("webp"));
    const QString path = createBase64Image(dir, "native-webp", "webp", tinyWebpBase64);
    QVERIFY(!path.isEmpty());

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY(!result->image.isNull());
    QCOMPARE(result->image.size(), QSize(1, 1));
    QVERIFY(!result->errorData.has_value());
}

// TC-ORI-WEBP
// Test purpose: verify that a WebP EXIF orientation is applied by both the native decoder and the
// loader. Preconditions: macOS Image I/O advertises WebP support and a temporary directory is
// writable. Input data: a lossless 2x3 WebP whose EXIF orientation is RightTop (90-degree clockwise
// display). Steps: decode through QVCocoaFunctions, then open the same file through QVImageLoader.
// Expected result: both paths produce a 3x2 image with the rotated corner colors and no error data.
// Postcondition: the temporary fixture and all loader resources are released.
void ImageLoaderTests::testImageLoaderAppliesWebpOrientation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("webp"));
    const QString path = createBase64Image(dir, "oriented-webp", "webp", orientedWebpBase64);
    QVERIFY(!path.isEmpty());

    QString nativeError;
    const QImage nativeImage = QVCocoaFunctions::readAdditionalImage(path, &nativeError);
    QVERIFY2(!nativeImage.isNull(), qPrintable(nativeError));
    QCOMPARE(nativeImage.size(), QSize(3, 2));
    QCOMPARE(nativeImage.pixelColor(0, 0), QColor(Qt::magenta));
    QCOMPARE(nativeImage.pixelColor(2, 0), QColor(Qt::red));
    QCOMPARE(nativeImage.pixelColor(0, 1), QColor(Qt::cyan));
    QCOMPARE(nativeImage.pixelColor(2, 1), QColor(Qt::green));

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QCOMPARE(result->image.size(), QSize(3, 2));
    QVERIFY(!result->errorData.has_value());
}

// TC-ORI-AVIF
// Test purpose: verify that an AVIF rotation item is applied by both the native decoder and the
// loader. Preconditions: macOS Image I/O advertises AVIF support and a temporary directory is
// writable. Input data: a lossless 2x3 AVIF carrying an irot rotation item, encoded from the same
// color fixture. Steps: decode through QVCocoaFunctions, then open the same file through
// QVImageLoader. Expected result: both paths produce the rotated 3x2 image without an
// unsupported-format error. Postcondition: the temporary fixture and all loader resources are
// released.
void ImageLoaderTests::testImageLoaderAppliesAvifOrientation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("avif"));
    const QString path = createBase64Image(dir, "oriented-avif", "avif", orientedAvifBase64);
    QVERIFY(!path.isEmpty());

    QString nativeError;
    const QImage nativeImage = QVCocoaFunctions::readAdditionalImage(path, &nativeError);
    QVERIFY2(!nativeImage.isNull(), qPrintable(nativeError));
    QCOMPARE(nativeImage.size(), QSize(3, 2));

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QCOMPARE(result->image.size(), QSize(3, 2));
    QVERIFY(!result->errorData.has_value());
}

void ImageLoaderTests::testImageLoaderLoadsAvifWithImageIOFallback()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("avif"));
    const QString path = createBase64Image(dir, "native-avif", "avif", tinyAvifBase64);
    QVERIFY(!path.isEmpty());

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY(!result->image.isNull());
    QCOMPARE(result->image.size(), QSize(1, 1));
    QVERIFY(!result->errorData.has_value());
}

// TC-IMG-TIFF
// Test purpose: verify TIFF is decoded through the Image I/O path and remains
// available to the normal asynchronous image loader.
// Preconditions: macOS Image I/O advertises public.tiff and the temporary
// directory is writable.
// Input data: a deterministic 4x3 TIFF fixture.
// Steps: read the fixture through the native bridge and QVImageLoader.
// Expected result: Image I/O reports public.tiff; both images are non-empty,
// correctly sized, and carry no loader error.
// Postcondition: temporary TIFF and loader resources are released.
void ImageLoaderTests::testImageLoaderLoadsTiffWithImageIO()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("tiff"));
    const QString path = createTiffImage(dir, "native-tiff");
    QVERIFY(!path.isEmpty());

    const auto nativeResult = QVCocoaFunctions::readImageWithImageIO(path);
    QVERIFY(nativeResult.isImageIOType);
    QCOMPARE(nativeResult.typeIdentifier, QStringLiteral("public.tiff"));
    QVERIFY(!nativeResult.image.isNull());
    QCOMPARE(nativeResult.image.size(), QSize(4, 3));

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY(!result->image.isNull());
    QCOMPARE(result->image.size(), QSize(4, 3));
    QVERIFY(!result->errorData.has_value());
}

// TC-EPS-UNIT-FORMAT
// Test purpose: verify that EPS, EPSF, and EPSI are advertised by the native
// format registry used by the application.
// Preconditions: the macOS test process has initialized QVCocoaFunctions.
// Input data: the three conventional Encapsulated PostScript extensions.
// Operation steps: query the additional-format list, support predicate, and
// application extension set for every alias.
// Expected result: every alias is advertised and accepted.
// Postconditions: no settings or files are changed.
void ImageLoaderTests::testEPSFormatIsAdvertised()
{
    const QList<QByteArray> formats{ "eps", "epsf", "epsi" };
    const auto advertisedFormats = QVCocoaFunctions::getAdditionalImageFormats();
    for (const QByteArray &format : formats) {
        QVERIFY(advertisedFormats.contains(format));
        QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat(format));
        QVERIFY(qvApp->getAllFileExtensionList().contains("." + QString::fromUtf8(format)));
    }
}

// TC-EPS-UNIT-RENDER
// Test purpose: prove that EPS uses its authoritative PostScript program rather
// than the low-resolution embedded placement preview.
// Preconditions: Ghostscript is installed; a readable sample is available, or
// a writable temporary directory can hold the deterministic vector fixture.
// Input data: the supplied DOS EPS (120x40 points with a 120x40 TIFF preview),
// or an 8x4 EPS containing two vector white squares on black.
// Operation steps: request a 2048px render and inspect UTI, logical page size,
// raster size, alpha/luminance distribution, and the sample's upright layout.
// Expected result: the result is a cropped, high-resolution PostScript render;
// for the supplied badge, its larger lower lettering remains below the caption.
// Postconditions: the child process and temporary conversion files are released.
void ImageLoaderTests::testEPSPostScriptRender()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool usesExternalSample = false;
    const QString path = epsSamplePath(dir, &usesExternalSample);
    QVERIFY(!path.isEmpty());

    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isImageIOType);
    QCOMPARE(result.typeIdentifier, QStringLiteral("com.adobe.encapsulated-postscript"));
    QVERIFY(!result.image.isNull());
    QVERIFY(!result.intrinsicSize.isEmpty());
    QVERIFY(result.vectorImage.isValid());
    QCOMPARE(result.vectorImage.format, Qv::VectorImageFormat::Pdf);
    QCOMPARE(result.vectorImage.logicalSize, QSizeF(result.intrinsicSize));
    QVERIFY(result.vectorImage.encodedData.startsWith("%PDF-"));
    QCOMPARE(qMax(result.image.width(), result.image.height()), 2048);
    QVERIFY(result.image.size() != result.intrinsicSize);

    QString pdfError;
    const auto pdfDocument =
            QVCocoaFunctions::createPDFVectorDocument(result.vectorImage.encodedData, &pdfError);
    QVERIFY2(pdfDocument, qPrintable(pdfError));
    const QSize renderedSize = result.intrinsicSize.scaled(2048, 2048, Qt::KeepAspectRatio);
    const QImage renderedImage = pdfDocument->renderTile(
            result.vectorImage.logicalSize, QRectF(QPointF(), result.vectorImage.logicalSize),
            renderedSize, &pdfError);
    QVERIFY2(!renderedImage.isNull(), qPrintable(pdfError));
    QCOMPARE(qMax(renderedImage.width(), renderedImage.height()), 2048);

    QVGraphicsImageItem sceneItem;
    sceneItem.setPixmap(QPixmap::fromImage(result.image));
    QVERIFY(sceneItem.setVectorImage(result.vectorImage));
    QImage sceneRender(renderedImage.size(), QImage::Format_ARGB32_Premultiplied);
    QStyleOptionGraphicsItem sceneOption;
    sceneOption.exposedRect = sceneItem.boundingRect();
    const auto paintSceneItem = [&]() {
        sceneRender.fill(Qt::transparent);
        QPainter scenePainter(&sceneRender);
        scenePainter.scale(renderedImage.width() / result.vectorImage.logicalSize.width(),
                           renderedImage.height() / result.vectorImage.logicalSize.height());
        sceneItem.paint(&scenePainter, &sceneOption);
    };
    paintSceneItem();
    QElapsedTimer exactTileTimer;
    exactTileTimer.start();
    while (sceneItem.vectorRenderCount() == 0 && exactTileTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
        paintSceneItem();
    }
    QVERIFY2(sceneItem.vectorRenderCount() > 0,
             "the asynchronous exact PDF tile did not become paintable");
    QVERIFY(sampledChannelDifference(sceneRender, compositeVectorReference(renderedImage)) < 3.0);
    const quint64 pdfTileGenerationCount = sceneItem.vectorTileGenerationCount();
    for (int repaint = 0; repaint < 8; ++repaint)
        paintSceneItem();
    QTest::qWait(50);
    QCoreApplication::processEvents();
    QCOMPARE(sceneItem.vectorTileGenerationCount(), pdfTileGenerationCount);

    const QRectF upperSourceRect(0, 0, result.vectorImage.logicalSize.width(),
                                 result.vectorImage.logicalSize.height() / 2.0);
    const QImage upperTile = pdfDocument->renderTile(
            result.vectorImage.logicalSize, upperSourceRect,
            QSize(renderedImage.width(), renderedImage.height() / 2), &pdfError);
    QVERIFY2(!upperTile.isNull(), qPrintable(pdfError));
    qint64 upperTileDifference = 0;
    qint64 upperTileSamples = 0;
    for (int y = 0; y < upperTile.height(); y += 8) {
        for (int x = 0; x < upperTile.width(); x += 8) {
            const QColor actual = upperTile.pixelColor(x, y);
            const QColor expected = renderedImage.pixelColor(x, y);
            upperTileDifference += qAbs(actual.red() - expected.red())
                    + qAbs(actual.green() - expected.green())
                    + qAbs(actual.blue() - expected.blue())
                    + qAbs(actual.alpha() - expected.alpha());
            upperTileSamples += 4;
        }
    }
    QVERIFY(upperTileSamples > 0);
    QVERIFY(static_cast<double>(upperTileDifference) / upperTileSamples < 3.0);

    if (usesExternalSample) {
        QCOMPARE(result.intrinsicSize, QSize(120, 40));
        QVERIFY(renderedImage.width() >= 2000);

        qint64 upperLightPixels = 0;
        qint64 lowerLightPixels = 0;
        qint64 opaqueDarkPixels = 0;
        for (int y = 0; y < renderedImage.height(); y += 2) {
            for (int x = 0; x < renderedImage.width(); x += 2) {
                const QColor pixel = renderedImage.pixelColor(x, y);
                if (pixel.alpha() < 220)
                    continue;
                const int luminance = pixel.lightness();
                if (luminance >= 220) {
                    if (y < renderedImage.height() / 2)
                        ++upperLightPixels;
                    else
                        ++lowerLightPixels;
                } else if (luminance <= 32) {
                    ++opaqueDarkPixels;
                }
            }
        }
        QVERIFY(opaqueDarkPixels > renderedImage.width() * renderedImage.height() / 16);
        QVERIFY(lowerLightPixels > upperLightPixels);
    } else {
        QCOMPARE(result.intrinsicSize, QSize(8, 4));
        const QColor background =
                renderedImage.pixelColor(renderedImage.width() / 2, renderedImage.height() / 8);
        const QColor square =
                renderedImage.pixelColor(renderedImage.width() / 4, renderedImage.height() / 2);
        QVERIFY(background.lightness() < 32);
        QVERIFY(square.lightness() > 220);
    }
}

// TC-EPS-UNIT-LOADER
// Test purpose: verify that EPS pixels travel through the production
// asynchronous QVImageLoader path with the same result contract as other images.
// Preconditions: Ghostscript and the EPS sample or deterministic vector
// fallback are readable.
// Input data: the path returned by epsSamplePath.
// Operation steps: request the image, wait for imageReady, and inspect the
// result, source identity, and error state.
// Expected result: one matching request completes with a retained PDF vector
// document, a bounded PDF-derived fallback, no error data, and its logical EPS page size.
// Postconditions: the loader and temporary fixture are destroyed.
void ImageLoaderTests::testImageLoaderLoadsEPS()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = epsSamplePath(dir);
    QVERIFY(!path.isEmpty());

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY(!result->image.isNull());
    QVERIFY(!result->errorData.has_value());
    QVERIFY(!result->intrinsicSize.isEmpty());
    QVERIFY(result->vectorImage.isValid());
    QCOMPARE(result->vectorImage.format, Qv::VectorImageFormat::Pdf);
    QVERIFY(qMax(result->image.width(), result->image.height()) <= 2048);
    QVERIFY(result->image.size() != result->intrinsicSize);
    QCOMPARE(result->absoluteFilePath, QFileInfo(path).absoluteFilePath());
}

// TC-EPS-CONSISTENCY
// Test purpose: verify that the first visible EPS result and the stable vector
// result are rendered from the same authoritative PDF document.
// Preconditions: Ghostscript and a readable EPS sample are available, or the
// deterministic vector fallback can be created.
// Input data: the supplied EPS sample or deterministic PostScript fixture.
// Operation steps: request through QVImageLoader, inspect the first result,
// then rasterize its PDF at exactly the first result's fallback size.
// Expected result: the first result is already a PDF vector result, and its
// fallback pixels match the same PDF render within the existing tolerance;
// no embedded placement preview is published to the UI.
// Postconditions: the loader, PDF document, and temporary source are released.
void ImageLoaderTests::testEPSInitialFrameMatchesStableRender()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool usesExternalSample = false;
    const QString sourcePath = epsSamplePath(dir, &usesExternalSample);
    QString path = sourcePath;
    if (usesExternalSample) {
        path = dir.filePath(QStringLiteral("placement-preview.eps"));
        QVERIFY(QFile::copy(sourcePath, path));
    }
    QVERIFY(!path.isEmpty());

    QVImageLoader loader;
    QSignalSpy readySpy(&loader, &QVImageLoader::imageReady);
    QElapsedTimer requestTimer;
    requestTimer.start();
    const quint64 requestId = loader.requestImage(path);
    loader.setDesiredImages({ { path, 0 } });
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() > 0, 1000);
    const qint64 initialMilliseconds = requestTimer.elapsed();
    const auto first = qvariant_cast<QVImageLoader::Result>(readySpy.at(0).at(1));
    QCOMPARE(readySpy.at(0).at(0).toULongLong(), requestId);
    QVERIFY(!first.image.isNull());
    QVERIFY(first.vectorImage.isValid());
    QCOMPARE(first.vectorImage.format, Qv::VectorImageFormat::Pdf);
    QVERIFY(!first.errorData.has_value());

    QString pdfError;
    const auto pdfDocument =
            QVCocoaFunctions::createPDFVectorDocument(first.vectorImage.encodedData, &pdfError);
    QVERIFY2(pdfDocument, qPrintable(pdfError));
    const QImage stableRender = pdfDocument->renderTile(
            first.vectorImage.logicalSize, QRectF(QPointF(), first.vectorImage.logicalSize),
            first.image.size(), &pdfError);
    QVERIFY2(!stableRender.isNull(), qPrintable(pdfError));
    QVERIFY2(sampledChannelDifference(first.image, stableRender) < 3.0,
             "the first EPS fallback does not match the stable authoritative PDF render");
    qInfo().noquote()
            << QStringLiteral(
                       "EPS_INITIAL_STABLE initial_ms=%1 fallback=%2x%3 decode_ms=%4 diff=%5")
                       .arg(initialMilliseconds)
                       .arg(first.image.width())
                       .arg(first.image.height())
                       .arg(first.decodeMilliseconds, 0, 'f', 3)
                       .arg(sampledChannelDifference(first.image, stableRender), 0, 'f', 4);
}

// TC-EPS-PERF-CACHE
// Test purpose: verify that the bounded native EPS conversion cache removes
// the repeat Ghostscript conversion from the display path.
// Preconditions: Ghostscript and a readable EPS sample are available.
// Input data: a unique copy of the supplied EPS (or deterministic fixture).
// Operation steps: measure one conversion miss and one identity-matching hit.
// Expected result: the repeat read reports a cache hit and returns the same PDF vector.
// Postconditions: the temporary source is deleted with its directory.
void ImageLoaderTests::testEPSRenderCacheCutsConversionLatency()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool usesExternalSample = false;
    const QString sourcePath = epsSamplePath(dir, &usesExternalSample);
    QString path = sourcePath;
    if (usesExternalSample) {
        path = dir.filePath(QStringLiteral("cache-latency.eps"));
        QVERIFY(QFile::copy(sourcePath, path));
    }
    QVERIFY(!path.isEmpty());

    QElapsedTimer missTimer;
    missTimer.start();
    const auto miss = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    const qint64 missMilliseconds = missTimer.elapsed();
    QVERIFY2(miss.errorString.isEmpty(), qPrintable(miss.errorString));
    QVERIFY(miss.vectorImage.isValid());

    const ScopedEnvironmentValue restoreCacheLog("FOVELLE_EPS_RENDER_LOG");
    qputenv("FOVELLE_EPS_RENDER_LOG", "1");
    const QByteArray hitMessage =
            "FOVELLE_EPS_RENDER cache=hit " + QFileInfo(path).absoluteFilePath().toUtf8();
    QTest::ignoreMessage(QtInfoMsg, hitMessage.constData());
    QElapsedTimer hitTimer;
    hitTimer.start();
    const auto hit = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    const qint64 hitMilliseconds = hitTimer.elapsed();
    QVERIFY2(hit.errorString.isEmpty(), qPrintable(hit.errorString));
    QVERIFY(hit.vectorImage.isValid());
    QCOMPARE(hit.vectorImage.encodedData, miss.vectorImage.encodedData);
    QCOMPARE(hit.intrinsicSize, miss.intrinsicSize);
    qInfo().noquote() << QStringLiteral("EPS_CONVERSION_CACHE miss_ms=%1 hit_ms=%2 ratio=%3")
                                 .arg(missMilliseconds)
                                 .arg(hitMilliseconds)
                                 .arg(missMilliseconds > 0 ? static_cast<double>(hitMilliseconds)
                                                      / missMilliseconds
                                                           : 0.0,
                                      0, 'f', 4);
}

// TC-EPS-UNIT-STATIC-DOCUMENT
// Test purpose: ensure animation probing cannot replace the authoritative EPS
// render after the first authoritative result.
// Preconditions: the production loader has returned a valid EPS result.
// Input data: the same supplied or deterministic EPS fixture.
// Operation steps: feed the result into QVImageCore, process delayed movie
// callbacks, and compare the retained pixmap size and movie state.
// Expected result: the PDF vector document remains loaded and no movie runs.
// Postconditions: QVImageCore and any image-reader device are destroyed.
void ImageLoaderTests::testEPSRenderSurvivesStaticMovieProbe()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = epsSamplePath(dir);
    QVERIFY(!path.isEmpty());

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY(!result->errorData.has_value());
    const QSize renderedSize = result->image.size();
    QVERIFY(result->vectorImage.isValid());

    QWidget owner;
    owner.resize(32, 32);
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    TestableImageCore imageCore(&owner);
    imageCore.loadPixmap(*result);
    QCOMPARE(imageCore.getLoadedMovie().state(), QVMovie::NotRunning);
    QVERIFY(imageCore.getLoadedVectorImage().isValid());
    QCOMPARE(imageCore.getLoadedPixmap().size(), renderedSize);
    QTest::qWait(1100);
    QCOMPARE(imageCore.getLoadedMovie().state(), QVMovie::NotRunning);
    QVERIFY(imageCore.getLoadedVectorImage().isValid());
    QCOMPARE(imageCore.getLoadedPixmap().size(), renderedSize);
}

void ImageLoaderTests::testImageLoaderLoadsSVGAsVectorDocument()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = svgSamplePath(dir);
    QVERIFY(!path.isEmpty());

    const auto result = loadImage(path);
    QVERIFY(result.has_value());
    QVERIFY2(!result->errorData.has_value(),
             result->errorData.has_value() ? qPrintable(result->errorData->errorString) : "");
    QVERIFY(result->vectorImage.isValid());
    QCOMPARE(result->vectorImage.format, Qv::VectorImageFormat::Svg);
    QCOMPARE(result->vectorImage.sourcePath, QFileInfo(path).absoluteFilePath());
    QCOMPARE(result->vectorImage.logicalSize, QSizeF(result->intrinsicSize));
    QVERIFY(!result->image.isNull());
    QVERIFY(qMax(result->image.width(), result->image.height()) <= 512);

    const QSize renderedSize = result->intrinsicSize.scaled(2048, 2048, Qt::KeepAspectRatio);
    QImage reference(renderedSize, QImage::Format_ARGB32_Premultiplied);
    reference.fill(Qt::transparent);
    QSvgRenderer referenceRenderer(path);
    QVERIFY(referenceRenderer.isValid());
    QPainter referencePainter(&reference);
    referenceRenderer.render(&referencePainter, QRectF(QPointF(), QSizeF(renderedSize)));
    referencePainter.end();

    QVGraphicsImageItem sceneItem;
    sceneItem.setPixmap(QPixmap::fromImage(result->image));
    QVERIFY(sceneItem.setVectorImage(result->vectorImage));
    QImage sceneRender(renderedSize, QImage::Format_ARGB32_Premultiplied);
    QStyleOptionGraphicsItem sceneOption;
    sceneOption.exposedRect = sceneItem.boundingRect();
    const auto paintSceneItem = [&]() {
        sceneRender.fill(Qt::transparent);
        QPainter scenePainter(&sceneRender);
        scenePainter.scale(renderedSize.width() / result->vectorImage.logicalSize.width(),
                           renderedSize.height() / result->vectorImage.logicalSize.height());
        sceneItem.paint(&scenePainter, &sceneOption);
    };
    paintSceneItem();
    QElapsedTimer exactTileTimer;
    exactTileTimer.start();
    while (sceneItem.vectorRenderCount() == 0 && exactTileTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTest::qWait(5);
        paintSceneItem();
    }
    QVERIFY2(sceneItem.vectorRenderCount() > 0,
             "the asynchronous exact SVG tile did not become paintable");
    QVERIFY(sampledChannelDifference(sceneRender, reference) < 3.0);
    const quint64 svgTileGenerationCount = sceneItem.vectorTileGenerationCount();
    for (int repaint = 0; repaint < 8; ++repaint)
        paintSceneItem();
    QTest::qWait(50);
    QCoreApplication::processEvents();
    QCOMPARE(sceneItem.vectorTileGenerationCount(), svgTileGenerationCount);
}

// TC-EPS-UNIT-INTERACTION-QUALITY
// Test purpose: ensure the temporary tile used while panning is not rendered
// below the display density, which would make EPS and SVG edges visibly
// pixelated until the gesture ends.
// Preconditions: the deterministic EPS/SVG fixtures (or configured samples)
// are readable and the asynchronous vector worker can run.
// Input data: one EPS and one SVG rendered at a 2048-pixel terminal size.
// Operation steps: enable vector interaction, paint until its worker tile is
// available, then compare it with a direct full-resolution vector reference.
// Expected result: the interaction tile is at least the target pixel size and
// its displayed pixels remain within the existing vector-render tolerance.
// Postconditions: all temporary vector documents and worker resources are released.
void ImageLoaderTests::testVectorInteractionPreservesTerminalDensity()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QList<QPair<QString, QString>> documents{ { QStringLiteral("eps"), epsSamplePath(dir) },
                                                    { QStringLiteral("svg"), svgSamplePath(dir) } };
    for (const auto &document : documents) {
        QVERIFY2(!document.second.isEmpty(), qPrintable(document.first));
        const auto result = loadImage(document.second);
        QVERIFY2(result.has_value(), qPrintable(document.first));
        QVERIFY2(result->vectorImage.isValid(), qPrintable(document.first));

        const QSize renderedSize = result->intrinsicSize.scaled(2048, 2048, Qt::KeepAspectRatio);
        QVERIFY(!renderedSize.isEmpty());

        QImage reference(renderedSize, QImage::Format_ARGB32_Premultiplied);
        reference.fill(Qt::transparent);
        if (result->vectorImage.format == Qv::VectorImageFormat::Pdf) {
            QString pdfError;
            const auto pdfDocument = QVCocoaFunctions::createPDFVectorDocument(
                    result->vectorImage.encodedData, &pdfError);
            QVERIFY2(pdfDocument, qPrintable(pdfError));
            const QImage renderedReference = pdfDocument->renderTile(
                    result->vectorImage.logicalSize,
                    QRectF(QPointF(), result->vectorImage.logicalSize), renderedSize, &pdfError);
            QVERIFY2(!renderedReference.isNull(), qPrintable(pdfError));
            reference = renderedReference;
        } else {
            QSvgRenderer referenceRenderer(document.second);
            QVERIFY(referenceRenderer.isValid());
            QPainter referencePainter(&reference);
            referencePainter.setRenderHint(QPainter::Antialiasing, true);
            referencePainter.setRenderHint(QPainter::TextAntialiasing, true);
            referenceRenderer.render(&referencePainter, QRectF(QPointF(), QSizeF(renderedSize)));
        }

        QVGraphicsImageItem sceneItem;
        sceneItem.setPixmap(QPixmap::fromImage(result->image));
        QVERIFY(sceneItem.setVectorImage(result->vectorImage));
        sceneItem.setVectorInteractionActive(true);

        QImage actual(renderedSize, QImage::Format_ARGB32_Premultiplied);
        QStyleOptionGraphicsItem sceneOption;
        sceneOption.exposedRect = sceneItem.boundingRect();
        const auto paintSceneItem = [&]() {
            actual.fill(Qt::transparent);
            QPainter scenePainter(&actual);
            scenePainter.scale(
                    static_cast<qreal>(renderedSize.width()) / sceneItem.boundingRect().width(),
                    static_cast<qreal>(renderedSize.height()) / sceneItem.boundingRect().height());
            sceneItem.paint(&scenePainter, &sceneOption);
        };

        paintSceneItem();
        QElapsedTimer renderTimer;
        renderTimer.start();
        while (sceneItem.vectorRenderCount() == 0 && renderTimer.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QTest::qWait(5);
            paintSceneItem();
        }
        QVERIFY2(sceneItem.vectorRenderCount() > 0,
                 qPrintable(document.first + QStringLiteral(" interaction tile did not render")));
        QVERIFY2(sceneItem.lastVectorRasterSize().width() >= renderedSize.width()
                         && sceneItem.lastVectorRasterSize().height() >= renderedSize.height(),
                 qPrintable(document.first + QStringLiteral(" interaction tile is undersampled: ")
                            + QStringLiteral("%1x%2")
                                      .arg(sceneItem.lastVectorRasterSize().width())
                                      .arg(sceneItem.lastVectorRasterSize().height())));
        QVERIFY2(sampledChannelDifference(actual, compositeVectorReference(reference)) < 3.0,
                 qPrintable(document.first
                            + QStringLiteral(" interaction tile differs from reference")));
    }
}

// TC-EPS-UNIT-MALFORMED
// Test purpose: verify that malformed DOS EPS input fails closed without a
// crash or false-positive image.
// Preconditions: a writable temporary directory is available.
// Input data: a truncated DOS EPS binary wrapper without PostScript content.
// Operation steps: write the malformed header and call the bounded renderer.
// Expected result: the result keeps the EPS type identifier, has no image, and
// reports a non-empty error string.
// Postconditions: the malformed fixture and decoder result are released.
void ImageLoaderTests::testMalformedEPSFailsSafely()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("malformed.eps");
    QByteArray header(32, '\0');
    header[0] = static_cast<char>(0xC5);
    header[1] = static_cast<char>(0xD0);
    header[2] = static_cast<char>(0xD3);
    header[3] = static_cast<char>(0xC6);
    header[20] = 32;
    header[24] = 100;
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(header), header.size());
    file.close();

    const auto result = QVCocoaFunctions::readImageWithImageIO(path);
    QCOMPARE(result.typeIdentifier, QStringLiteral("com.adobe.encapsulated-postscript"));
    QVERIFY(result.image.isNull());
    QVERIFY(!result.errorString.isEmpty());
}

// TC-EPS-UNIT-DEPENDENCY
// Test purpose: ensure a missing Ghostscript executable produces an actionable
// error and cannot fall back to the EPS placement preview.
// Preconditions: a readable EPS fixture and writable process environment exist.
// Input data: the EPS path plus an explicitly invalid FOVELLE_GHOSTSCRIPT path.
// Operation steps: load through QVImageLoader, restore the environment, and
// inspect the final image/error result.
// Expected result: no image is returned and the error names Ghostscript and
// explains how to provide it.
// Postconditions: the original FOVELLE_GHOSTSCRIPT environment is restored.
void ImageLoaderTests::testEPSMissingRendererFailsActionably()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = epsSamplePath(dir);
    QVERIFY(!path.isEmpty());

    constexpr auto Variable = "FOVELLE_GHOSTSCRIPT";
    const bool variableWasSet = qEnvironmentVariableIsSet(Variable);
    const QByteArray previousValue = qgetenv(Variable);
    qputenv(Variable, "/path/that/does/not/contain/ghostscript");
    const auto result = loadImage(path);
    if (variableWasSet)
        qputenv(Variable, previousValue);
    else
        qunsetenv(Variable);

    QVERIFY(result.has_value());
    QVERIFY(result->image.isNull());
    QVERIFY(result->errorData.has_value());
    QVERIFY(result->errorData->errorString.contains(QStringLiteral("requires Ghostscript")));
    QVERIFY(result->errorData->errorString.contains(QStringLiteral("FOVELLE_GHOSTSCRIPT")));
}

// TC-RAW-TYPE-DETECTION
// Test purpose: prove RAW classification is based on Image I/O's content UTI,
// not the filename extension used by the caller.
// Preconditions: Image I/O can decode public.tiff; a temporary directory is writable.
// Input data: a valid TIFF copied to a misleading .nef filename.
// Steps: pass the disguised file to readImageWithImageIO and inspect its UTI,
// isRaw flag, and rendered pixels.
// Expected result: the source is identified as public.tiff and isRaw is false;
// the file still renders successfully despite the .nef suffix.
// Postcondition: temporary files and native image resources are released.
void ImageLoaderTests::testImageIOUsesContentTypeInsteadOfFilenameExtension()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString tiffPath = createTiffImage(dir, "content-identified");
    QVERIFY(!tiffPath.isEmpty());
    const QString disguisedPath = dir.filePath("content-identified.nef");
    QVERIFY(QFile::copy(tiffPath, disguisedPath));

    const auto result = QVCocoaFunctions::readImageWithImageIO(disguisedPath);
    QVERIFY(result.isImageIOType);
    QCOMPARE(result.typeIdentifier, QStringLiteral("public.tiff"));
    QVERIFY(!result.isRaw);
    QVERIFY(!result.image.isNull());
    QCOMPARE(result.image.size(), QSize(4, 3));
}

// TC-IMG-FULL-RES
// Test purpose: prove that a source larger than the screen-sized loader hint is
// retained as a full-resolution native graph while its Qt placeholder stays
// bounded.
// Preconditions: Image I/O supports PNG; a temporary directory is writable;
// the deterministic fixture is larger than the loader's 1920px default hint.
// Input data: a 2400x1600 one-pixel checkerboard PNG.
// Steps: decode through Image I/O with a small hint, then load through the
// asynchronous QVImageLoader using its production default.
// Expected result: the direct unbounded bridge can still return 2400x1600;
// production loading reports that intrinsic size through SDRImage while the
// immediately paintable Qt proxy is no larger than 1920 pixels.
// Postcondition: the temporary source and loader resources are released.
void ImageLoaderTests::testImageLoaderPreservesSourceResolutionForZoom()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSize sourceSize(2400, 1600);
    const QString path = createHighResolutionDetailImage(dir, "full-resolution-detail", sourceSize);
    QVERIFY(!path.isEmpty());

    const auto nativeResult = QVCocoaFunctions::readImageWithImageIO(path);
    QVERIFY(nativeResult.isImageIOType);
    QCOMPARE(nativeResult.intrinsicSize, sourceSize);
    QVERIFY(nativeResult.sdrImage);
    QCOMPARE(nativeResult.sdrImage->pixelSize(), sourceSize);
    QCOMPARE(nativeResult.image.size(), sourceSize);
    QVERIFY(nativeResult.image.pixelColor(0, 0) != nativeResult.image.pixelColor(1, 0));

    const auto loaderResult = loadImage(path);
    QVERIFY(loaderResult.has_value());
    QVERIFY(!loaderResult->errorData.has_value());
    QCOMPARE(loaderResult->intrinsicSize, sourceSize);
    QVERIFY(loaderResult->sdrImage);
    QCOMPARE(loaderResult->sdrImage->pixelSize(), sourceSize);
    QVERIFY(!loaderResult->image.isNull());
    QCOMPARE(qMax(loaderResult->image.width(), loaderResult->image.height()), 1920);
}

// TC-HDR-UNIT-TRANSITION
// Test purpose: verify the Quick Look-like activation curve is bounded,
// deterministic, smooth at both endpoints, and monotonic.
// Preconditions: no display or image fixture is required.
// Input data: progress values below zero, from 0 through 1 in 1/100 steps,
// and above one.
// Steps: evaluate easedHDRTransition for every value and compare neighbors.
// Expected result: output is clamped to [0,1], starts at 0, ends at 1, and
// never decreases.
// Postcondition: no global or display state changes.
void HDRPolicyTests::testHDRBrightnessTimingAndBezier()
{
    using QVCocoaFunctions::hdrBrightnessProgress;
    QCOMPARE(hdrBrightnessProgress(0), 0.0);
    QVERIFY(std::abs(hdrBrightnessProgress(200) - 0.5) < 1e-8);
    QCOMPARE(hdrBrightnessProgress(400), 1.0);
    QVERIFY(std::abs(hdrBrightnessProgress(100) - 0.129161931) < 1e-8);
    QVERIFY(std::abs(hdrBrightnessProgress(300) - 0.870838069) < 1e-8);
    for (int refresh : { 30, 60, 120, 144 }) {
        double previous = 0;
        const double interval = 1000.0 / refresh;
        for (double time = interval; time < 400 + interval; time += interval) {
            const double progress = hdrBrightnessProgress(time);
            QVERIFY(progress >= previous && progress <= 1);
            previous = progress;
        }
        QCOMPARE(previous, 1.0);
    }
}

void HDRPolicyTests::testHDRBrightnessPreservesEndpointColors_data()
{
    QTest::addColumn<QVector<float>>("source");
    QTest::addColumn<QVector<float>>("expected");
    QTest::addColumn<float>("headroom");
    QTest::newRow("reference-white") << QVector<float>{ 1.0F, 1.0F, 1.0F, 1.0F }
                                     << QVector<float>{ 1.0F, 1.0F, 1.0F, 1.0F } << 1.0F;
    QTest::newRow("shadow-and-midtone") << QVector<float>{ 0.02F, 0.18F, 0.62F, 1.0F }
                                        << QVector<float>{ 0.02F, 0.18F, 0.62F, 1.0F } << 2.5F;
    QTest::newRow("colored-highlight-at-open") << QVector<float>{ 4.0F, 2.0F, 1.0F, 1.0F }
                                               << QVector<float>{ 1.0F, 0.5F, 0.25F, 1.0F } << 1.0F;
    QTest::newRow("peak-limited-display") << QVector<float>{ 4.0F, 2.0F, 1.0F, 1.0F }
                                          << QVector<float>{ 2.0F, 1.0F, 0.5F, 1.0F } << 2.0F;
    QTest::newRow("premultiplied-alpha") << QVector<float>{ 2.0F, 1.0F, 0.5F, 0.5F }
                                         << QVector<float>{ 0.5F, 0.25F, 0.125F, 0.5F } << 1.0F;
    QTest::newRow("sufficient-headroom") << QVector<float>{ 4.0F, 0.7F, 0.2F, 1.0F }
                                         << QVector<float>{ 4.0F, 0.7F, 0.2F, 1.0F } << 4.0F;
}

void HDRPolicyTests::testHDRBrightnessPreservesEndpointColors()
{
    QFETCH(QVector<float>, source);
    QFETCH(QVector<float>, expected);
    QFETCH(float, headroom);
    std::array<float, 4> pixel{ };
    std::copy(source.cbegin(), source.cend(), pixel.begin());
    const auto actual = QVCocoaFunctions::probeHDRBrightnessPixel(pixel, 4.0F, headroom);
    for (int channel = 0; channel < 4; ++channel) {
        QVERIFY2(std::abs(actual[channel] - expected[channel]) < 0.003F,
                 qPrintable(QString("channel=%1 actual=%2 expected=%3")
                                    .arg(channel)
                                    .arg(actual[channel])
                                    .arg(expected[channel])));
    }
}

void HDRPolicyTests::testHDRBrightnessLinearLightPixels()
{
    namespace C = QVCocoaFunctions;
    const std::array<float, 4> highlight{ 3.0F, 1.5F, 0.75F, 1.0F };
    const auto close = [](float a, float b) { return std::abs(a - b) < 0.003F; };
    float previous = 1.0F;
    for (int time = 0; time <= 400; time += 20) {
        const float target = 1.0F + 2.0F * C::hdrBrightnessProgress(time);
        const auto pixel = C::probeHDRBrightnessPixel(highlight, 3.0F, target);
        QVERIFY(pixel[0] + 0.0001F >= previous);
        QVERIFY(close(pixel[0], target));
        QVERIFY(close(pixel[1], target * 0.5F));
        QVERIFY(close(pixel[2], target * 0.25F));
        QVERIFY(close(pixel[3], 1.0F));
        previous = pixel[0];
    }
}

void HDRPolicyTests::testTransitionCurveIsBoundedAndMonotonic()
{
    QCOMPARE(QVCocoaFunctions::easedHDRTransition(-1.0), 0.0);
    QCOMPARE(QVCocoaFunctions::easedHDRTransition(0.0), 0.0);
    QCOMPARE(QVCocoaFunctions::easedHDRTransition(1.0), 1.0);
    QCOMPARE(QVCocoaFunctions::easedHDRTransition(2.0), 1.0);

    qreal previous = 0.0;
    for (int index = 1; index <= 100; ++index) {
        const qreal value = QVCocoaFunctions::easedHDRTransition(index / 100.0);
        QVERIFY(value >= previous);
        QVERIFY(value >= 0.0 && value <= 1.0);
        previous = value;
    }
}

// Exercise the actual display-link pipeline, cancellation and EDR retargeting.
namespace {
bool showActiveHDRTestViewport(QWidget &viewport)
{
    viewport.show();
    viewport.raise();
    viewport.activateWindow();
    return QTest::qWaitForWindowActive(&viewport) && QTest::qWaitForWindowExposed(&viewport);
}
} // namespace

void HDRPolicyTests::testHDRBrightnessNativePresentation()
{
    const auto sample = qEnvironmentVariable("FOVELLE_HDR_JPEG_SAMPLE");
    const QString path = sample.isEmpty()
            ? QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg")
            : sample;
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(path, 512);
    QVERIFY(decoded.hdrImage);
    const QString rawPath = QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/bayer.dng");
    const auto raw = QVCocoaFunctions::readImageWithImageIO(rawPath, 512);
    QVERIFY(raw.hdrImage);

    ScopedHDRTestDisplay display(3.0F);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    QVERIFY(renderer.isAvailable());
    const QPolygonF corners{ QPointF(0, 0), QPointF(320, 0), QPointF(320, 160), QPointF(0, 160) };
    const auto state = [&] { return renderer.diagnostics(); };
    const auto redraw = [&] { renderer.render(viewport.size(), corners, 1.0); };
    QVERIFY(renderer.setImage(decoded.hdrImage));
    redraw();
    QTRY_VERIFY_WITH_TIMEOUT(state().firstFramePresented, 10000);
    QCOMPARE(observedTransition(state()).firstHeadroom, 1.0F);
    QVERIFY(!state().firstVisibleFrameUsesFinalHeadroom);
    QTRY_VERIFY_WITH_TIMEOUT(observedTransition(state()).intermediateBrightness > 0, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedBrightnessProgress, 1.0F, 3000);
    QVERIFY(state().presentedHeadroom > 1.0F);

    // The existing texture and brightness survive a viewport layout change.
    renderer.invalidateGeometry();
    viewport.resize(350, 250);
    redraw();
    QVERIFY(state().firstFramePresented);
    QCOMPARE(state().layerOpacity, 1.0F);

    // Record intermediate ramp samples even when a virtual display
    // delivers them all between two samples taken by the Qt test thread.
    const auto initialRamp = observedTransition(state()).intermediateBrightness;
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1.1");
    redraw();
    QTRY_VERIFY_WITH_TIMEOUT(state().presentedHeadroom < 2.8F, 3000);
    QVERIFY(observedTransition(state()).intermediateBrightness > initialRamp);
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "2");
    redraw();
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, 2.0F, 3000);
    QCOMPARE(observedTransition(state()).firstHeadroom, 1.0F);

    QVERIFY(renderer.setImage(raw.hdrImage));
    redraw();
    QVERIFY(state().holdingPreviousFrame);
    QVERIFY(renderer.setImage(decoded.hdrImage));
    redraw();
    QTRY_VERIFY_WITH_TIMEOUT(state().firstFramePresented, 10000);
    QCOMPARE(observedTransition(state()).firstHeadroom, 1.0F);
    QCOMPARE(state().contentHeadroom, decoded.hdrMetadata.contentHeadroom);
    QVERIFY(!state().holdingPreviousFrame);
    QVERIFY(!renderer.setImage({ }));
    QVERIFY(!state().imageActive);
}

void HDRPolicyTests::testSlowMetalPan()
{
    ScopedHDRTestDisplay display(3.0F);
    ScopedEnvironmentValue forceMetal("FOVELLE_TEST_HDR_FORCE_METAL");
    ScopedEnvironmentValue slow("FOVELLE_TEST_SLOW_METAL_ENCODE");
    // A CAMetalDisplayLink can stop vending drawables while the encoder holds
    // one. Use the independent display clock to exercise backpressure.
    ScopedEnvironmentValue interrupt("FOVELLE_TEST_INTERRUPT_HDR_DISPLAY_LINK");
    qputenv("FOVELLE_TEST_INTERRUPT_HDR_DISPLAY_LINK", "1");
    qputenv("FOVELLE_TEST_HDR_FORCE_METAL", "1");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    const QPolygonF image{ QPointF(-100, -60), QPointF(540, -60), QPointF(540, 260),
                           QPointF(-100, 260) };
    QVERIFY(renderer.setImage(decoded.hdrImage));
    renderer.render(viewport.size(), image, 1.0);
    QTRY_COMPARE_WITH_TIMEOUT(renderer.diagnostics().presentedBrightnessProgress, 1.0F, 4000);
    QTRY_VERIFY(renderer.diagnostics().displayLinkPaused);
    const auto before = renderer.diagnostics();
    QVERIFY(before.usesRecoveryDisplayLink);
    qputenv("FOVELLE_TEST_SLOW_METAL_ENCODE", "1");
    renderer.render(viewport.size(), image.translated(-1.5, 2.25), 1.0, true);
    // Only an asynchronous encoder lets the UI thread observe this interval.
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().metalEncoding, 1500);
    qunsetenv("FOVELLE_TEST_SLOW_METAL_ENCODE");
    const auto last = image.translated(-4.75, 8.125);
    renderer.render(viewport.size(), last, 1.0, true);
    const auto during = renderer.diagnostics();
    QVERIFY(during.metalEncoding);
    QCOMPARE(during.framesInFlight, 1);
    QCOMPARE(during.submittedFrameCount, before.submittedFrameCount);
    QCOMPARE(during.requestedRenderGeneration, before.requestedRenderGeneration + 2);
    QTRY_COMPARE_WITH_TIMEOUT(renderer.diagnostics().presentedRenderGeneration,
                              during.requestedRenderGeneration, 2000);
    QTRY_VERIFY(renderer.diagnostics().displayLinkPaused);
    const auto parked = renderer.diagnostics();
    QCOMPARE(parked.submittedImageBounds, last.boundingRect());
    QCOMPARE(parked.framesInFlight, 0);
    QVERIFY(parked.lastScheduledTimestamp > before.lastScheduledTimestamp);
    QVERIFY(parked.deferredDisplayLinkCallbackCount > before.deferredDisplayLinkCallbackCount);

    qputenv("FOVELLE_TEST_SLOW_METAL_ENCODE", "1");
    renderer.render(viewport.size(), image, 1.0, true);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().metalEncoding, 1500);
    QVERIFY(!renderer.setImage({ }));
    QTest::qWait(250);
    const auto cleared = renderer.diagnostics();
    QVERIFY(!cleared.imageActive);
    QCOMPARE(cleared.framesInFlight, 0);
    QCOMPARE(cleared.submittedFrameCount, 0ULL);
    QCOMPARE(cleared.lastScheduledTimestamp, 0.0);
}

void HDRPolicyTests::testHDRPanCoalescesAndParks_data()
{
    QTest::addColumn<bool>("interruptPacing");
    QTest::newRow("display-link") << false;
    QTest::newRow("recover-display-link") << true;
}

void HDRPolicyTests::testHDRPanCoalescesAndParks()
{
    QFETCH(bool, interruptPacing);
    ScopedHDRTestDisplay display(3.0F);
    ScopedEnvironmentValue forceMetal("FOVELLE_TEST_HDR_FORCE_METAL");
    ScopedEnvironmentValue interruptMetal("FOVELLE_TEST_INTERRUPT_HDR_DISPLAY_LINK");
    qputenv("FOVELLE_TEST_HDR_FORCE_METAL", "1");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    const QPolygonF image{ QPointF(-100, -60), QPointF(540, -60), QPointF(540, 260),
                           QPointF(-100, 260) };
    QVERIFY(renderer.setImage(decoded.hdrImage));
    renderer.render(viewport.size(), image, 1.0);
    QTRY_COMPARE_WITH_TIMEOUT(renderer.diagnostics().presentedBrightnessProgress, 1.0F, 4000);
    QTRY_VERIFY(renderer.diagnostics().displayLinkPaused);
    const auto before = renderer.diagnostics();
    const float rate = std::min(120, before.displayMaximumFramesPerSecond);
    QCOMPARE(before.requestedFrameRateMinimum, rate);
    QCOMPARE(before.requestedFrameRatePreferred, rate);

    QPolygonF last = image;
    last.translate(-36.25, -21.125);
    if (interruptPacing)
        qputenv("FOVELLE_TEST_INTERRUPT_HDR_DISPLAY_LINK", "1");
    renderer.render(viewport.size(), image.translated(-12, -7), 1.0, true);
    renderer.render(viewport.size(), image.translated(-24, -14), 1.0, true);
    renderer.render(viewport.size(), last, 1.0, true);
    const auto requested = renderer.diagnostics().requestedRenderGeneration;
    QCOMPARE(requested, before.requestedRenderGeneration + 3);
    QTRY_COMPARE_WITH_TIMEOUT(renderer.diagnostics().presentedRenderGeneration, requested, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().displayLinkPaused, 1500);
    const auto after = renderer.diagnostics();
    if (interruptPacing)
        QVERIFY(after.usesRecoveryDisplayLink);
    QCOMPARE(after.submittedImageBounds, last.boundingRect());
    QCOMPARE(after.requestedRenderGeneration, requested);
    QCOMPARE(after.geometryGeneration, before.geometryGeneration);
    QCOMPARE(after.coalescedRenderRequestCount, before.coalescedRenderRequestCount + 2);
    const auto submissions = after.displayLinkInteractiveSubmissionCount
            - before.displayLinkInteractiveSubmissionCount;
    QVERIFY(submissions >= 1 && submissions <= 2);
    QTest::qWait(200);
    const auto parked = renderer.diagnostics();
    QCOMPARE(parked.presentedRenderGeneration, requested);
    QCOMPARE(parked.renderCount, after.renderCount);
    QVERIFY(parked.submittedFrameCount
            >= parked.presentedFrameCount + parked.zeroPresentedTimeCount);
    QVERIFY(parked.lastSubmittedTimestamp > 0);
    QVERIFY(parked.lastCallbackTimestamp > 0);
}

void HDRPolicyTests::testHDRSettledSurfacePanAndRetarget_data()
{
    QTest::addColumn<bool>("expensive");
    QTest::newRow("bilinear") << false;
    QTest::newRow("expensive") << true;
}

void HDRPolicyTests::testHDRSettledSurfacePanAndRetarget()
{
    QFETCH(bool, expensive);
    ScopedHDRTestDisplay display(3.0F);
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    if (expensive)
        renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Expensive);
    QVERIFY(renderer.setImage(decoded.hdrImage));
    const QPolygonF image{ QPointF(-100, -60), QPointF(540, -60), QPointF(540, 260),
                           QPointF(-100, 260) };
    renderer.render(viewport.size(), image, 1.0);
    const auto state = [&] { return renderer.diagnostics(); };
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedBrightnessProgress, 1.0F, 6000);
    QTRY_VERIFY_WITH_TIMEOUT(state().persistentHDRSurfaceReady, 3000);
    const auto before = state();
    for (int i = 1; i <= 3; ++i) {
        const auto step = image.translated(-12 * i, -7 * i);
        renderer.render(viewport.size(), step, 1.0, true);
        const auto current = state();
        QCOMPARE(current.submittedImageBounds, step.boundingRect());
        QCOMPARE(current.presentedRenderGeneration, current.requestedRenderGeneration);
        QCOMPARE(current.submittedFrameCount, before.submittedFrameCount);
    }
    QTest::qWait(200);
    const auto panned = state();
    QCOMPARE(panned.submittedImageBounds, image.translated(-36, -21).boundingRect());
    QCOMPARE(panned.compositorGeometryUpdateCount, before.compositorGeometryUpdateCount + 3);
    QCOMPARE(panned.displayLinkInteractiveSubmissionCount,
             before.displayLinkInteractiveSubmissionCount);
    QVERIFY(panned.displayLinkPaused);

    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "2");
    const auto final = image.translated(-48, -28);
    renderer.render(viewport.size(), final, 1.0, true);
    const auto switching = state();
    QVERIFY(switching.persistentHDRSurfaceReady);
    QCOMPARE(switching.layerOpacity, 1.0F);
    QCOMPARE(switching.submittedImageBounds, final.boundingRect());
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, 2.0F, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(state().persistentHDRSurfaceReady, 3000);
    QCOMPARE(state().geometryGeneration, before.geometryGeneration);
    QCOMPARE(state().submittedImageBounds, final.boundingRect());
    QVERIFY(drawableAdvanced(panned, state()));
}

void HDRPolicyTests::testHDRSettledSurfaceMatchesMetalPixels()
{
    ScopedHDRTestDisplay display;
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1");
    ScopedEnvironmentValue forceMetal("FOVELLE_TEST_HDR_FORCE_METAL");
    qunsetenv("FOVELLE_TEST_HDR_FORCE_METAL");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    renderer.setSmoothScalingMode(Qv::SmoothScalingMode::Disabled);
    const QPolygonF corners{ QPointF(-48, -28), QPointF(336, -28), QPointF(336, 164),
                             QPointF(-48, 164) };
    const auto grab = [&] {
        const QPoint origin = viewport.mapToGlobal(QPoint());
        return viewport.screen()
                ->grabWindow(0, origin.x(), origin.y(), viewport.width(), viewport.height())
                .toImage();
    };
    QVERIFY(renderer.setImage(decoded.hdrImage, false));
    renderer.render(viewport.size(), corners, 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().persistentHDRSurfaceReady, 5000);
    QTest::qWait(80);
    const QImage cached = grab();
    QVERIFY(!cached.isNull());

    qputenv("FOVELLE_TEST_HDR_FORCE_METAL", "1");
    QVERIFY(renderer.setImage(decoded.hdrImage, false));
    renderer.render(viewport.size(), corners, 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().firstFramePresented, 5000);
    QCOMPARE(observedTransition(renderer.diagnostics()).firstBlend, 0.0F);
    QCOMPARE(renderer.diagnostics().presentedHDRBlend, 0.0F);
    QTest::qWait(80);
    QVERIFY(!renderer.diagnostics().persistentHDRSurfaceReady);
    const QImage metal = grab();

    const auto sdr = QVCocoaFunctions::createSDRImage(decoded.image, false);
    QVERIFY(sdr);
    QVERIFY(renderer.setSDRImage(sdr, false));
    renderer.render(viewport.size(), corners, 1.0);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().firstFramePresented, 5000);
    QTest::qWait(80);
    const QImage baseline = grab();
    QCOMPARE(baseline.size(), metal.size());
    QCOMPARE(metal.size(), cached.size());
    QVERIFY(metal.pixelColor(metal.width() / 5, metal.height() / 5)
            != metal.pixelColor(4 * metal.width() / 5, 4 * metal.height() / 5));
    for (int y = 1; y <= 4; ++y) {
        for (int x = 1; x <= 4; ++x) {
            const QPoint point(x * metal.width() / 5, y * metal.height() / 5);
            const QColor expected = baseline.pixelColor(point);
            for (const auto &actual : { cached.pixelColor(point), metal.pixelColor(point) }) {
                QVERIFY2(std::abs(actual.red() - expected.red()) <= 12
                                 && std::abs(actual.green() - expected.green()) <= 12
                                 && std::abs(actual.blue() - expected.blue()) <= 12,
                         qPrintable(QString("screen point (%1,%2), SDR %3, HDR path %4")
                                            .arg(point.x())
                                            .arg(point.y())
                                            .arg(expected.name(), actual.name())));
            }
        }
    }
}

void HDRPolicyTests::testHDRSurfaceWithPreloadOccupancy_data()
{
    QTest::addColumn<bool>("exhausted");
    QTest::newRow("available") << false;
    QTest::newRow("above-former-presentation-limit") << true;
}

void HDRPolicyTests::testHDRSurfaceWithPreloadOccupancy()
{
    QFETCH(bool, exhausted);
    ScopedHDRTestDisplay display;
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    const auto initial = QvImage::speculativeHeadroom();
    QVERIFY(initial > 0);
    {
        // Account for another window without allocating several GiB in CI.
        QvImage::ResourceReservation other;
        if (exhausted) {
            other = QvImage::reserveResources(initial + 512ULL * 1024 * 1024, true);
            QVERIFY(other);
            QVERIFY(!QvImage::reserveResources(1, false));
        }
        QVCocoaFunctions::HDRRenderer renderer(&viewport);
        const auto state = [&] { return renderer.diagnostics(); };
        const QPolygonF corners{ QPointF(0, 0), QPointF(320, 0), QPointF(320, 160),
                                 QPointF(0, 160) };
        QVERIFY(renderer.setImage(decoded.hdrImage));
        renderer.render(viewport.size(), corners, 1.0);
        QTRY_VERIFY_WITH_TIMEOUT(state().persistentHDRSurfaceReady, 5000);
        const auto before = state();
        QVERIFY(before.persistentHDRSurfaceBytes > 0);
        if (exhausted)
            QCOMPARE(QvImage::speculativeHeadroom(), quint64(0));
        else
            QVERIFY(initial - QvImage::speculativeHeadroom()
                    >= 2 * before.persistentHDRSurfaceBytes);
        renderer.render(viewport.size(), corners.translated(7, 5), 1.0, true);
        QCOMPARE(state().compositorGeometryUpdateCount, before.compositorGeometryUpdateCount + 1);
        QCOMPARE(state().submittedFrameCount, before.submittedFrameCount);
        QCOMPARE(state().geometryGeneration, before.geometryGeneration);
    }
    QTRY_COMPARE_WITH_TIMEOUT(QvImage::speculativeHeadroom(), initial, 3000);
}

void HDRPolicyTests::testHDRBrightnessWaitsForStableHeadroom()
{
    ScopedHDRTestDisplay display(3.0F);
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR "/portable-hdr/gain-map.jpg"), 512);
    QVERIFY(decoded.hdrImage);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    const QPolygonF corners{ QPointF(0, 0), QPointF(320, 0), QPointF(320, 160), QPointF(0, 160) };
    const auto redraw = [&] { renderer.render(viewport.size(), corners, 1.0); };
    QVERIFY(renderer.setImage(decoded.hdrImage));
    redraw();
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().firstFramePresented, 5000);
    for (int pulse = 0; pulse < 2; ++pulse) {
        qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1.20");
        redraw();
        QTest::qWait(32);
        qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1");
        redraw();
        QTest::qWait(32);
        QCOMPARE(renderer.diagnostics().presentedHeadroom, 1.0F);
        QCOMPARE(observedTransition(renderer.diagnostics()).intermediateBrightness, quint64(0));
    }
    // The periodic monitor alone must wake a parked renderer.
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "2");
    QTRY_COMPARE_WITH_TIMEOUT(renderer.diagnostics().presentedHeadroom, 2.0F, 4000);
    QCOMPARE(observedTransition(renderer.diagnostics()).firstHeadroom, 1.0F);
}

void HDRPolicyTests::testHDRBrightnessFollowsRisingHeadroom_data()
{
    testHDRBrightnessRepeatsAfterStall_data();
}

void HDRPolicyTests::testHDRBrightnessFollowsRisingHeadroom()
{
    QFETCH(QString, path);
    ScopedHDRTestDisplay display(3.0F);
    qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", "1.2");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(path, 512);
    QVERIFY(decoded.hdrImage);
    QVERIFY(decoded.hdrMetadata.contentHeadroom >= 3.0F);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    QVERIFY(renderer.setImage(decoded.hdrImage));
    const QPolygonF corners{ QPointF(0, 0), QPointF(320, 0), QPointF(320, 160), QPointF(0, 160) };
    const auto state = [&] { return renderer.diagnostics(); };

    // The display can raise its headroom once per refresh. Don't consume
    // multiple steps for the same drawable when the virtual screen stalls.
    double lastCallback = 0;
    QEventLoop playback;
    QTimer sweep;
    sweep.setTimerType(Qt::PreciseTimer);
    int tick = 0;
    float available = 1.2F;
    float previous = 1.0F;
    float early = 0.0F;
    float late = 0.0F;
    bool bounded = true;
    connect(&sweep, &QTimer::timeout, &playback, [&] {
        const auto frame = state();
        if (!frame.firstFramePresented || frame.lastCallbackTimestamp <= lastCallback)
            return;
        lastCallback = frame.lastCallbackTimestamp;
        bounded &= frame.presentedHeadroom >= previous && frame.presentedHeadroom <= available;
        previous = frame.presentedHeadroom;
        if (tick == 20)
            early = previous;
        if (tick == 50)
            late = previous;
        if (tick == 60) {
            playback.quit();
            return;
        }
        available = 1.2F + 0.03F * ++tick;
        qputenv("FOVELLE_TEST_DISPLAY_CURRENT_HEADROOM", QByteArray::number(available));
    });
    QTimer::singleShot(8000, &playback, &QEventLoop::quit);
    sweep.start(16);
    renderer.render(viewport.size(), corners, 1.0);
    playback.exec();
    sweep.stop();
    qInfo() << "HDR_RISING" << early << late << previous << state().presentedFrameCount
            << state().zeroPresentedTimeCount << state().usesRecoveryDisplayLink;
    QCOMPARE(tick, 60);
    QCOMPARE(observedTransition(state()).firstHeadroom, 1.0F);
    QVERIFY(bounded);
    QVERIFY(early > 1.01F);
    QVERIFY(late > 2.2F);
    QTRY_COMPARE_WITH_TIMEOUT(state().presentedHeadroom, 3.0F, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(state().displayLinkPaused, 3000);
    QVERIFY(observedTransition(state()).intermediateBrightness >= 5);
}

void HDRPolicyTests::testHDRBrightnessRepeatsAfterStall_data()
{
    QTest::addColumn<QString>("path");
    QTest::newRow("portable") << QStringLiteral(FOVELLE_TEST_FIXTURE_DIR
                                                "/portable-hdr/gain-map.jpg");
    if (const QString sample = qEnvironmentVariable("FOVELLE_HDR_JPEG_SAMPLE"); !sample.isEmpty())
        QTest::newRow("local-sample") << sample;
}

void HDRPolicyTests::testHDRBrightnessRepeatsAfterStall()
{
    QFETCH(QString, path);
    ScopedHDRTestDisplay display(3.0F);
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(path, 512);
    QVERIFY(decoded.hdrImage);
    const float endpoint = std::min(3.0F, decoded.hdrMetadata.contentHeadroom);
    QVERIFY(endpoint > 1.01F);
    QWidget viewport;
    viewport.resize(320, 160);
    QVERIFY(showActiveHDRTestViewport(viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    const QPolygonF corners{ QPointF(0, 0), QPointF(320, 0), QPointF(320, 160), QPointF(0, 160) };
    constexpr char stallRequest[] = "FOVELLE_TEST_STALL_HDR_RAMP";
    ScopedEnvironmentValue injectStall(stallRequest);
    for (bool stall : { false, true }) {
        QVERIFY(renderer.setImage(decoded.hdrImage));
        if (stall)
            qputenv(stallRequest, "1");
        renderer.render(viewport.size(), corners, 1.0);
        QEventLoop playback;
        QTimer sample;
        sample.setInterval(4);
        connect(&sample, &QTimer::timeout, &playback, [&] {
            const auto progress = renderer.diagnostics().presentedBrightnessProgress;
            if (progress == 1.0F)
                playback.quit();
        });
        QTimer::singleShot(8000, &playback, &QEventLoop::quit);
        sample.start();
        playback.exec();
        const auto final = renderer.diagnostics();
        const auto samples = observedTransition(final);
        qInfo() << "HDR_REOPEN" << stall << samples.firstHeadroom << final.presentedHeadroom
                << samples.intermediateBrightness << samples.maximumBrightnessStep;
        QVERIFY(!qEnvironmentVariableIsSet(stallRequest));
        QCOMPARE(samples.firstHeadroom, 1.0F);
        QCOMPARE(final.presentedHeadroom, endpoint);
        QCOMPARE(final.presentedBrightnessProgress, 1.0F);
        QVERIFY(samples.intermediateBrightness >= 5);
        QVERIFY(samples.maximumBrightnessStep < 0.16);
    }
}

void HDRPolicyTests::testHDRPresentationUsesSDRAndHDRPixels()
{
    const std::array<float, 4> sdr{ 0.16F, 0.24F, 0.32F, 0.5F };
    const std::array<float, 4> hdr{ 1.5F, 0.9F, 0.6F, 0.5F };
    for (const float blend : { 0.0F, 0.25F, 1.0F }) {
        const auto pixels = QVCocoaFunctions::probeHDRPresentationPixel(hdr, &sdr, 3.0F, blend);
        for (size_t channel = 0; channel < hdr.size(); ++channel)
            QVERIFY(std::abs(pixels[channel]
                             - (sdr[channel] + (hdr[channel] - sdr[channel]) * blend))
                    < 0.002F);
    }
    const auto fallback = QVCocoaFunctions::probeHDRPresentationPixel(hdr, nullptr, 3.0F, 0.0F);
    QVERIFY(std::abs(fallback[0] - 0.5F) < 0.002F);
    QVERIFY(std::abs(fallback[1] - 0.3F) < 0.002F);
    QVERIFY(std::abs(fallback[3] - hdr[3]) < 0.002F);
}

// CR-04: read the full-resolution texture prepared for native presentation.
void HDRPolicyTests::testHDRBrightnessNativeColorFidelity()
{
    const QString path = qEnvironmentVariable("FOVELLE_HDR_JPEG_SAMPLE");
    if (!QFileInfo::exists(path))
        QSKIP("Set FOVELLE_HDR_JPEG_SAMPLE to a gain-map JPEG");
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(path, 512);
    QVERIFY(decoded.hdrImage);
    const float headroom = std::max(16.0F, decoded.hdrMetadata.contentHeadroom);
    ScopedHDRTestDisplay display(headroom);
    QWidget viewport;
    viewport.resize(320, 240);
    viewport.show();
    QVERIFY(QTest::qWaitForWindowExposed(&viewport));
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    QVERIFY(renderer.setImage(decoded.hdrImage));
    renderer.render(viewport.size(),
                    { QPointF(0, 0), QPointF(320, 0), QPointF(320, 240), QPointF(0, 240) }, 1);
    QTRY_VERIFY_WITH_TIMEOUT(renderer.diagnostics().firstFramePresented, 30000);
    const auto actual = renderer.probePreparedHDRPixels();
    // Compare equal sampling order: both endpoints are evaluated at full
    // source resolution before downsampling. Gain maps and resampling do not commute.
    const auto expected =
            QVCocoaFunctions::probeHDRBrightnessImage(decoded.hdrImage, headroom, 1, true, true);
    QCOMPARE(actual.size(), 64 * 64 * 4);
    QCOMPARE(expected.size(), actual.size());
    double maximum = 0;
    for (int i = 0; i < actual.size(); ++i) {
        QVERIFY(std::isfinite(actual[i]) && std::isfinite(expected[i]));
        maximum = std::max(maximum, double(std::abs(actual[i] - expected[i])));
    }
    qInfo() << "HDR_CACHE_COLOR max_error=" << maximum;
    QVERIFY2(maximum <= 0.01, "Prepared linear HDR texture changes decoded source colors");
}

// TC-HDR-UNIT-FIRST-VISIBLE-FINAL
// Test purpose: verify an app-generated partial-headroom frame can never be
// selected as the first visible Metal presentation.
// Preconditions: the pure reveal policy helper is available.
// Input data: matched drawable geometry and progress around the 0.999 final
// endpoint boundary.
// Steps: evaluate isFinalHDRFrameReadyForReveal for every input.
// Expected result: all partial endpoints are rejected; only final endpoints
// are eligible for reveal.
// Postcondition: no clocks, timers, images, or display state change.
void HDRPolicyTests::testFinalFrameRevealRejectsPartialHeadroom()
{
    QVERIFY(!QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, -1.0));
    QVERIFY(!QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 0.0));
    QVERIFY(!QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 0.5));
    QVERIFY(!QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 0.998));
    QVERIFY(QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 0.999));
    QVERIFY(QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 1.0));
    QVERIFY(QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 2.0));
}

// TC-HDR-UNIT-HEADROOM-CLAMP
// Test purpose: verify image highlights never request more headroom than both
// the content and current display permit.
// Preconditions: the pure policy helper is available.
// Input data: content/display pairs 4/6, 8/3, and unknown-content/3 at full
// transition, plus 4/4 at half transition.
// Steps: evaluate effectiveHDRHeadroom for each pair.
// Expected result: full results are 4, 3, and 3; the half result is strictly
// between 1 and 4.
// Postcondition: no global or display state changes.
void HDRPolicyTests::testHDRHeadroomIsClampedToContentAndDisplay()
{
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(4.0, 6.0, 1.0), 4.0);
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(8.0, 3.0, 1.0), 3.0);
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(0.0, 3.0, 1.0), 3.0);
    const qreal midpoint = QVCocoaFunctions::effectiveHDRHeadroom(4.0, 4.0, 0.5);
    QVERIFY(midpoint > 1.0 && midpoint < 4.0);
}

// TC-HDR-UNIT-SDR-FALLBACK
// Test purpose: verify an SDR-only display deterministically collapses HDR
// content to unit headroom at every transition phase.
// Preconditions: the pure policy helper is available.
// Input data: content headroom 4.9473, display headroom 1, and progress values
// 0, 0.5, and 1.
// Steps: evaluate effectiveHDRHeadroom for each progress value.
// Expected result: every result is exactly 1, selecting the SDR/tone-mapped
// representation without clipping through an SDR image-view path.
// Postcondition: no global or display state changes.
void HDRPolicyTests::testSDRDisplayForcesUnitHeadroom()
{
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(4.9473, 1.0, 0.0), 1.0);
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(4.9473, 1.0, 0.5), 1.0);
    QCOMPARE(QVCocoaFunctions::effectiveHDRHeadroom(4.9473, 1.0, 1.0), 1.0);
}

// TC-HDR-UNIT-EDR-BOOTSTRAP
// Test purpose: verify potential capability never overrides current availability.
// Preconditions: the pure rendering-headroom policy helper is available.
// Input data: SDR-only, clean-start XDR with known/unknown content headroom,
// and an already-active XDR current headroom.
// Steps: evaluate displayHeadroomForRendering for all four states.
// Expected result: current one remains SDR even on XDR; active current wins.
// Postcondition: no display or process environment state changes.
void HDRPolicyTests::testDisplayHeadroomBootstrapsFromPotentialCapability()
{
    QCOMPARE(QVCocoaFunctions::displayHeadroomForRendering(1.0, 1.0, 5.0), 1.0);
    QCOMPARE(QVCocoaFunctions::displayHeadroomForRendering(1.0, 16.0, 4.9473), 1.0);
    QCOMPARE(QVCocoaFunctions::displayHeadroomForRendering(1.0, 4.0, 0.0), 1.0);
    QCOMPARE(QVCocoaFunctions::displayHeadroomForRendering(3.5, 16.0, 5.0), 3.5);
}

// TC-HDR-UNIT-FIRST-VISIBLE-GEOMETRY
// Test purpose: verify a final-headroom frame is not revealed unless its
// physical drawable dimensions match the stable viewport contract.
// Preconditions: the pure reveal policy helper is available.
// Input data: final progress with matching and mismatching geometry.
// Steps: evaluate isFinalHDRFrameReadyForReveal twice.
// Expected result: mismatching geometry is rejected and matching geometry is
// accepted.
// Postcondition: no layer, image, or display state changes.
void HDRPolicyTests::testFinalFrameRevealRequiresMatchedGeometry()
{
    QVERIFY(!QVCocoaFunctions::isFinalHDRFrameReadyForReveal(false, 1.0));
    QVERIFY(QVCocoaFunctions::isFinalHDRFrameReadyForReveal(true, 1.0));
}

// TC-HDR-UNIT-GEOMETRY-EQUIVALENCE
// Test purpose: verify Metal geometry stabilization compares the complete
// viewport contract, not only zoom or drawable dimensions.
// Preconditions: the pure geometry comparator is available.
// Input data: identical four-corner geometry, sub/over-tolerance deltas,
// a different viewport, and a polygon with one missing corner.
// Steps: compare each candidate against the same reference contract.
// Expected result: only identical and 0.005-pixel-delta geometry are
// equivalent at the default 0.01-pixel tolerance.
// Postcondition: no widget or renderer state changes.
void HDRPolicyTests::testHDRViewportGeometryEquivalenceUsesCompleteContract()
{
    const QSize viewport(1200, 775);
    const QPolygonF reference{ QPointF(100.0, 20.0), QPointF(900.0, 20.0), QPointF(900.0, 740.0),
                               QPointF(100.0, 740.0) };
    QPolygonF withinTolerance = reference;
    withinTolerance[2] += QPointF(0.005, -0.005);
    QPolygonF outsideTolerance = reference;
    outsideTolerance[2] += QPointF(0.02, 0.0);
    QPolygonF missingCorner = reference;
    missingCorner.removeLast();

    QVERIFY(QVGraphicsView::hdrViewportGeometryEquivalent(viewport, reference, viewport,
                                                          reference));
    QVERIFY(QVGraphicsView::hdrViewportGeometryEquivalent(viewport, reference, viewport,
                                                          withinTolerance));
    QVERIFY(!QVGraphicsView::hdrViewportGeometryEquivalent(viewport, reference, viewport,
                                                           outsideTolerance));
    QVERIFY(!QVGraphicsView::hdrViewportGeometryEquivalent(viewport, reference, QSize(1199, 775),
                                                           reference));
    QVERIFY(!QVGraphicsView::hdrViewportGeometryEquivalent(viewport, reference, viewport,
                                                           missingCorner));
}

// TC-HDR-UNIT-PERSISTENT-LAYER-COORDINATES
// Test purpose: verify the persistent Core Animation HDR surface has one stable
// unflipped container contract and consumes QGraphicsView viewport coordinates
// without a second vertical conversion.
// Preconditions: no native view, display, or HDR fixture is required.
// Input data: fitted and rotated four-corner viewport geometries, plus a
// positive vertical translation.
// Steps: build the layer transform and map all four source-image corners.
// Expected result: the standalone layer is unflipped, every source corner lands
// on the corresponding Qt corner, and moving Qt geometry down moves the native
// geometry down by the same amount.
// Postcondition: no native layer or renderer state is created.
void HDRPolicyTests::testPersistentHDRLayerUsesStableQtViewportCoordinates()
{
    const QSizeF sourceSize(6048.0, 8064.0);
    QVERIFY(!QVCocoaFunctions::persistentHDRLayerGeometryFlipped());
    const auto verifyCornerMapping = [&](const QPolygonF &corners) {
        const QTransform transform =
                QVCocoaFunctions::persistentHDRLayerTransform(sourceSize, corners);
        const QPolygonF sourceCorners{ QPointF(0.0, 0.0), QPointF(sourceSize.width(), 0.0),
                                       QPointF(sourceSize.width(), sourceSize.height()),
                                       QPointF(0.0, sourceSize.height()) };
        for (qsizetype index = 0; index < sourceCorners.size(); ++index)
            QVERIFY(QLineF(transform.map(sourceCorners.at(index)), corners.at(index)).length()
                    < 1e-9);
    };

    const QPolygonF fitted{ QPointF(505.0, 27.0), QPointF(1222.75, 27.0), QPointF(1222.75, 984.0),
                            QPointF(505.0, 984.0) };
    verifyCornerMapping(fitted);

    QPolygonF translated = fitted;
    for (QPointF &corner : translated)
        corner += QPointF(0.0, 37.0);
    const QTransform fittedTransform =
            QVCocoaFunctions::persistentHDRLayerTransform(sourceSize, fitted);
    const QTransform translatedTransform =
            QVCocoaFunctions::persistentHDRLayerTransform(sourceSize, translated);
    QCOMPARE(translatedTransform.map(QPointF(0.0, 0.0)).y()
                     - fittedTransform.map(QPointF(0.0, 0.0)).y(),
             37.0);

    const QPolygonF rotated{ QPointF(140.0, 80.0), QPointF(940.0, 280.0), QPointF(760.0, 1000.0),
                             QPointF(-40.0, 800.0) };
    verifyCornerMapping(rotated);
}

// TC-SDR-TILE-COORDINATES
// Test purpose: keep the CGImage top-row crop contract separate from Core
// Image's bottom-left composition contract for sources larger than one texture.
void HDRPolicyTests::testSDRTilePlacementConvertsTopRowsToCoreImageCoordinates()
{
    constexpr int sourceHeight = 17646;
    QCOMPARE(QVCocoaFunctions::coreImageTileRect(QRect(0, 0, 2048, 2048), sourceHeight),
             QRect(0, 15598, 2048, 2048));
    QCOMPARE(QVCocoaFunctions::coreImageTileRect(QRect(2048, 16384, 2048, 1262), sourceHeight),
             QRect(2048, 0, 2048, 1262));
    QCOMPARE(QVCocoaFunctions::coreImageTileRect(QRect(2046, 2046, 2052, 2052), sourceHeight),
             QRect(2046, 13548, 2052, 2052));
    QVERIFY(QVCocoaFunctions::coreImageTileRect(QRect(0, sourceHeight, 1, 1), sourceHeight)
                    .isEmpty());
}

void HDRPolicyTests::testDisplayFrameRatePolicy()
{
    const auto verify = [](qreal displayMax, qreal minimum, qreal maximum, bool capable) {
        const auto policy = QVCocoaFunctions::displayFrameRatePolicy(displayMax);
        QCOMPARE(policy.minimum, minimum);
        QCOMPARE(policy.maximum, maximum);
        QCOMPARE(policy.preferred, maximum);
        QCOMPARE(policy.displayCanPresent240FPS, capable);
    };
    verify(0.0, 60.0, 60.0, false);
    verify(120.0, 120.0, 120.0, false);
    verify(180.0, 180.0, 180.0, false);
    verify(240.0, 240.0, 240.0, true);
    verify(360.0, 240.0, 360.0, true);
}

// TC-HDR-UNIT-CONTENT-HEADROOM
// Test purpose: ensure unknown RAW metadata is resolved from the measured
// float endpoint rather than from unrelated display capability.
// Preconditions: the pure headroom resolver is available.
// Input data: reported, unknown+measured, and invalid/empty combinations.
// Steps: call resolvedHDRContentHeadroom for each combination.
// Expected result: a valid report wins; otherwise the measured peak is used;
// invalid input falls back to SDR headroom one.
// Postcondition: no image or display state changes.
void HDRPolicyTests::testRawContentHeadroomUsesMeasuredPeakWhenUnknown()
{
    QCOMPARE(QVCocoaFunctions::resolvedHDRContentHeadroom(4.0, 1.8), 4.0);
    QCOMPARE(QVCocoaFunctions::resolvedHDRContentHeadroom(0.0, 1.8321), 1.8321);
    QCOMPARE(QVCocoaFunctions::resolvedHDRContentHeadroom(0.0, 0.7), 1.0);
    QCOMPARE(QVCocoaFunctions::resolvedHDRContentHeadroom(-1.0, -2.0), 1.0);
}

// TC-HDR-UNIT-PRESENTATION-REUSE
// Test purpose: verify only a fully prepared and presented HDR endpoint can be
// reused during zoom, pan, or resize without an SDR fallback.
// Preconditions: the pure reuse policy is available.
// Input data: all four combinations of presented/prepared.
// Steps: call canReuseHDRPresentation for every combination.
// Expected result: only true/true permits reuse.
// Postcondition: no renderer generation or widget state changes.
void HDRPolicyTests::testPreparedHDRPresentationCanBeReusedAcrossGeometry()
{
    QVERIFY(!QVGraphicsView::canReuseHDRPresentation(false, false));
    QVERIFY(!QVGraphicsView::canReuseHDRPresentation(true, false));
    QVERIFY(!QVGraphicsView::canReuseHDRPresentation(false, true));
    QVERIFY(QVGraphicsView::canReuseHDRPresentation(true, true));
}

// TC-HDR-UNIT-THEME-BACKGROUND
// Test purpose: keep Qt and Metal viewport backgrounds on one exact contract.
// Preconditions: no native window is required.
// Input data: light and dark application themes.
// Steps: resolve each theme through the shared helper.
// Expected result: light is #969696 and dark is #212121.
// Postcondition: no palette or settings changes.
void HDRPolicyTests::testViewportBackgroundColorsMatchTheme()
{
    QCOMPARE(Qv::viewportBackgroundColor(Qv::Theme::Light), QColor("#969696"));
    QCOMPARE(Qv::viewportBackgroundColor(Qv::Theme::Dark), QColor("#212121"));
}

// TC-HDR-UNIT-RENDERER-CONTRACT
// Test purpose: verify the native renderer declares the precision, color
// management, and EDR surface required by the production pipeline.
// Preconditions: the Cocoa Qt platform and a Metal-capable target Mac are
// available.
// Input data: a 320x200 native QWidget viewport with no source image.
// Steps: create HDRRenderer and inspect its non-invasive diagnostics.
// Expected result: the renderer is available and reports RGBA16Float,
// extended-linear Display P3, ColorSync, and wants-EDR enabled.
// Postcondition: the temporary native layer and widget are destroyed.
void HDRPolicyTests::testRendererUsesFloatEDRColorManagedSurface()
{
    QWidget viewport;
    viewport.resize(320, 200);
    QVCocoaFunctions::HDRRenderer renderer(&viewport);
    QVERIFY(renderer.isAvailable());
    const auto diagnostics = renderer.diagnostics();
    QVERIFY(diagnostics.rendererAvailable);
    QVERIFY(diagnostics.usesRGBA16Float);
    QVERIFY(diagnostics.usesExtendedLinearDisplayP3);
    QVERIFY(diagnostics.usesColorSync);
    QVERIFY(diagnostics.wantsExtendedDynamicRangeContent);
    QVERIFY(diagnostics.clearsEntireDrawableOpaque);
    QVERIFY(diagnostics.usesCoreImageManagedIntermediates);
    QVERIFY(diagnostics.cachesIntermediates);
    QVERIFY(diagnostics.usesCAMetalDisplayLink);
    QVERIFY(diagnostics.encodesMetalOffMainThread);
    QCOMPARE(diagnostics.backgroundRed, 150);
    QCOMPARE(diagnostics.backgroundGreen, 150);
    QCOMPARE(diagnostics.backgroundBlue, 150);
    QVERIFY(!diagnostics.imageActive);
}

// TC-HDR-UNIT-SDR-CLASSIFICATION
// Test purpose: verify a conventional SDR file is not promoted to the native
// HDR graph merely because the renderer supports EDR.
// Preconditions: Image I/O supports PNG and a temporary directory is writable.
// Input data: a deterministic 32x32 sRGB PNG.
// Steps: decode the PNG through readImageWithImageIO and inspect both outputs.
// Expected result: the SDR QImage is valid, the HDR handle is null, and
// decodedToHDR is false.
// Postcondition: the temporary PNG and decoder resources are released.
void HDRPolicyTests::testSDRImageStaysOnSDRPath()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = createTestImage(directory, "sdr-contract", Qt::red);
    QVERIFY(!path.isEmpty());
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY(!result.image.isNull());
    QVERIFY(!result.hdrImage);
    QVERIFY(!result.hdrMetadata.decodedToHDR);
    QVERIFY(!result.isRaw);
}

// TC-HDR-UNIT-FORMAT-COVERAGE
// Test purpose: verify the native platform decoder advertises every requested
// RAW family and the principal metadata-bearing non-RAW HDR containers.
// Preconditions: tests run on the target macOS Image I/O installation.
// Input data: dng, nef, cr3, arw, raf, jpeg, heif, heic, and avif extensions.
// Steps: query supportsAdditionalImageFormat for each extension.
// Expected result: every extension is supported by Image I/O on the target.
// Postcondition: the cached Image I/O type list is released normally.
void HDRPolicyTests::testRequiredHDRFormatsAreAdvertised()
{
    const QList<QByteArray> formats{ "dng",  "nef",  "cr3",  "arw", "raf",
                                     "jpeg", "heif", "heic", "avif" };
    for (const QByteArray &format : formats)
        QVERIFY2(QVCocoaFunctions::supportsAdditionalImageFormat(format), format.constData());
}

// TC-HDR-INT-GAINMAP-JPEG
// Test purpose: verify the supplied iPhone JPEG is reconstructed as a
// full-resolution adaptive HDR graph rather than flattened to an SDR bitmap.
// Preconditions: FOVELLE_HDR_JPEG_SAMPLE points to the supplied readable file
// and macOS 15+ Image I/O/Core Image APIs are available.
// Input data: IMG_1735.JPG and a 2048px-only SDR fallback budget.
// Steps: decode once, then inspect content UTI, gain-map metadata, headroom,
// intrinsic dimensions, native handle, and fallback dimensions.
// Expected result: public.jpeg is non-RAW; at least one gain map exists;
// decodedToHDR and the native handle are true; content headroom exceeds 1;
// the graph keeps full resolution while only its SDR fallback is bounded.
// Postcondition: all native image graphs and fallback pixels are released.
// CR-03: real multi-format image grids compared to decoded HDR, independently
// of implementation formulas or render-ready flags. Sufficient headroom means
// the final output must preserve the native endpoint's colors everywhere.
void HDRSampleTests::testHDRColorFidelity_data()
{
    QTest::addColumn<QString>("path");
    QTest::newRow("gain-map-jpeg") << qEnvironmentVariable("FOVELLE_HDR_JPEG_SAMPLE");
    QTest::newRow("processed-dng") << qEnvironmentVariable("FOVELLE_HDR_RAW_SAMPLE");
    QTest::newRow("plain-dng") << qEnvironmentVariable("FOVELLE_HDR_PLAIN_DNG_SAMPLE");
    QTest::newRow("nef") << qEnvironmentVariable("FOVELLE_HDR_NEF_SAMPLE");
}

void HDRSampleTests::testHDRColorFidelity()
{
    QFETCH(QString, path);
    QVERIFY2(QFileInfo::exists(path), qPrintable(path));
    const auto decoded = QVCocoaFunctions::readImageWithImageIO(path, 512);
    QVERIFY(decoded.hdrImage);
    const float headroom = std::max(16.0F, decoded.hdrMetadata.contentHeadroom);
    const auto reference =
            QVCocoaFunctions::probeHDRBrightnessImage(decoded.hdrImage, headroom, 1, true);
    const auto actual = QVCocoaFunctions::probeHDRBrightnessImage(decoded.hdrImage, headroom, 1);
    QCOMPARE(reference.size(), 64 * 64 * 4);
    QCOMPARE(actual.size(), reference.size());
    double maximum = 0, sum = 0;
    int mismatched = 0;
    for (int pixel = 0; pixel < 64 * 64; ++pixel) {
        bool differs = false;
        for (int channel = 0; channel < 3; ++channel) {
            const int index = pixel * 4 + channel;
            QVERIFY(std::isfinite(actual[index]) && std::isfinite(reference[index]));
            const double error = std::abs(actual[index] - reference[index]);
            maximum = std::max(maximum, error);
            sum += error;
            differs |= error > 0.01;
        }
        mismatched += differs;
    }
    qInfo().noquote() << QString("HDR_COLOR max_error=%1 mean_error=%2 mismatched_pixels=%3/4096")
                                 .arg(maximum, 0, 'g', 8)
                                 .arg(sum / (64 * 64 * 3), 0, 'g', 8)
                                 .arg(mismatched);
    QVERIFY2(maximum <= 0.01, "Final rendered colors differ from decoded HDR endpoint");
}

void HDRSampleTests::testGainMapJPEGCreatesNativeHDRGraph()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_JPEG_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isImageIOType);
    QCOMPARE(result.typeIdentifier, QStringLiteral("public.jpeg"));
    QVERIFY(!result.isRaw);
    QVERIFY(result.hdrImage);
    QVERIFY(result.hdrMetadata.decodedToHDR);
    QVERIFY(result.hdrMetadata.hasAppleGainMap || result.hdrMetadata.hasISOGainMap);
    QVERIFY(result.hdrMetadata.contentHeadroom > 1.0F);
    QCOMPARE(result.hdrMetadata.sourceKind, QStringLiteral("adaptive-hdr"));
    QVERIFY(result.intrinsicSize.width() > 2048 || result.intrinsicSize.height() > 2048);
    QVERIFY(!result.image.isNull());
    QVERIFY(qMax(result.image.width(), result.image.height()) <= 2048);
}

// TC-HDR-INT-GAINMAP-JPEG-PEAK
// Test purpose: prove the supplied JPEG's reconstructed adaptive-HDR graph
// contains extended-linear pixel values above its SDR representation.
// Preconditions: the sample is readable and Image I/O can expand its gain map.
// Input data: IMG_1735.JPG's retained SDR and HDR CI graphs.
// Steps: reduce both graphs with CIAreaMaximum in extended-linear Display P3
// and compare their largest RGB components.
// Expected result: HDR exceeds 1.05 and is at least 0.05 above SDR.
// Postcondition: the probe context and both graph references are released.
void HDRSampleTests::testGainMapJPEGHDRContainsAboveSDRValues()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_JPEG_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.hdrImage);
    const auto statistics = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    qInfo("FOVELLE_JPEG_PEAK sdr_max=%.9f hdr_max=%.9f",
          static_cast<double>(statistics.sdrMaximumComponent),
          static_cast<double>(statistics.hdrMaximumComponent));
    QVERIFY(statistics.valid);
    QVERIFY(statistics.hdrMaximumComponent > 1.05F);
    QVERIFY(statistics.hdrMaximumComponent > statistics.sdrMaximumComponent + 0.05F);
}

// TC-HDR-INT-RAW-DNG-PROCESSED-GAINMAP
// Test purpose: verify the supplied DNG follows the full-resolution processed
// preview plus its authored Adaptive-HDR gain map, matching Quick Look's public
// representation without flattening either endpoint.
// Preconditions: FOVELLE_HDR_RAW_SAMPLE points to the supplied readable DNG
// and the installed Apple RAW camera decoder supports it.
// Input data: IMG_8625.DNG and a 2048px-only SDR fallback budget.
// Steps: decode once, then inspect content UTI, RAW flags, precision, intrinsic
// dimensions, native handle, preview usage, and fallback dimensions.
// Expected result: the source remains camera RAW; a 16-bit-contract native
// processed/gain-map graph is present; full dimensions are retained while only
// the SDR Qt fallback is bounded.
// Postcondition: all native RAW graphs and fallback pixels are released.
void HDRSampleTests::testDNGCreatesProcessedGainMapHDRGraph()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_RAW_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isImageIOType);
    QVERIFY(result.isRaw);
    QVERIFY(result.typeIdentifier.contains(QStringLiteral("raw")));
    QVERIFY(result.hdrImage);
    QVERIFY(result.hdrMetadata.decodedToHDR);
    QVERIFY(!result.hdrMetadata.usesRawExtendedDynamicRange);
    QVERIFY(result.hdrMetadata.usesProcessedRawPreview);
    QVERIFY(result.usedRawPreview);
    QVERIFY(result.hdrMetadata.hasAppleGainMap || result.hdrMetadata.hasISOGainMap);
    QCOMPARE(result.hdrMetadata.sourceKind, QStringLiteral("camera-raw-processed-gain-map"));
    QCOMPARE(result.hdrMetadata.bitsPerComponent, 16);
    QVERIFY(result.intrinsicSize.width() > 2048 || result.intrinsicSize.height() > 2048);
    QVERIFY(!result.image.isNull());
    QVERIFY(qMax(result.image.width(), result.image.height()) <= 2048);
}

// TC-HDR-INT-RAW-DNG-GAINMAP-PEAK
// Test purpose: prove the supplied DNG's reconstructed gain-map graph contains real
// extended-linear values above SDR white, rather than only carrying HDR flags.
// Preconditions: the sample is readable and Apple CIRAWFilter supports it.
// Input data: IMG_8625.DNG processed preview and gain-map HDR endpoint.
// Steps: reduce both floating-point CI graphs with CIAreaMaximum and compare
// their largest RGB component in extended-linear Display P3.
// Expected result: SDR is at most 1.01; EDR is above 1.05 and exceeds SDR by
// at least 0.05.
// Postcondition: the one-pixel probes, CI context, and RAW graphs are released.
void HDRSampleTests::testDNGProcessedGainMapContainsAboveSDRValues()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_RAW_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.hdrImage);
    const auto statistics = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    qInfo("FOVELLE_RAW_PEAK sdr_max=%.9f hdr_max=%.9f",
          static_cast<double>(statistics.sdrMaximumComponent),
          static_cast<double>(statistics.hdrMaximumComponent));
    QVERIFY(statistics.valid);
    QVERIFY(statistics.sdrMaximumComponent <= 1.01F);
    QVERIFY(statistics.hdrMaximumComponent > 1.05F);
    QVERIFY(statistics.hdrMaximumComponent > statistics.sdrMaximumComponent + 0.05F);
}

// TC-HDR-INT-RAW-DNG-GAINMAP-HEADROOM
// Test purpose: verify gain-map metadata headroom is preserved as the content
// contract and safely bounds the measured half-float endpoint.
// Preconditions: the supplied DNG is readable by CIRAWFilter.
// Input data: decoder metadata plus a float CIAreaMaximum probe.
// Steps: decode once, probe the retained HDR graph, compare both values.
// Expected result: metadata headroom is above 1.5, is not lower than the
// measured half-float maximum, and differs by no more than quantization margin.
// Postcondition: decoder graphs and probe context are released.
void HDRSampleTests::testDNGGainMapHeadroomMatchesMetadataContract()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_RAW_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    const auto statistics = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    qInfo("FOVELLE_RAW_HEADROOM metadata=%.9f measured=%.9f",
          static_cast<double>(result.hdrMetadata.contentHeadroom),
          static_cast<double>(statistics.hdrMaximumComponent));
    QVERIFY(statistics.valid);
    QVERIFY(result.hdrMetadata.contentHeadroom > 1.5F);
    QVERIFY(result.hdrMetadata.contentHeadroom + 0.001F >= statistics.hdrMaximumComponent);
    QVERIFY(qAbs(result.hdrMetadata.contentHeadroom - statistics.hdrMaximumComponent) <= 0.05F);
}

// TC-HDR-INT-RAW-DNG-REPEATABILITY
// Test purpose: prove repeated evaluation of the retained RAW endpoints does
// not produce timing-dependent partial or different pixel ranges.
// Preconditions: the supplied DNG has decoded into independent SDR/HDR graphs.
// Input data: two consecutive float endpoint probes of the same handle.
// Steps: call probeHDRPixelStatistics twice and compare both endpoints.
// Expected result: both probes are valid and each maximum agrees within 0.001.
// Postcondition: no filter properties are mutated between probes.
void HDRSampleTests::testDNGProcessedGraphRepeatedFloatProbeIsStable()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_RAW_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    const auto first = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    const auto second = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    QVERIFY(first.valid);
    QVERIFY(second.valid);
    QVERIFY(qAbs(first.sdrMaximumComponent - second.sdrMaximumComponent) <= 0.001F);
    QVERIFY(qAbs(first.hdrMaximumComponent - second.hdrMaximumComponent) <= 0.001F);
}

// TC-HDR-INT-RAW-PLAIN-DNG
// Test purpose: verify a DNG without the processed-preview gain-map contract
// follows the same immutable sensor-RAW EDR path used by other camera RAWs.
// Preconditions: FOVELLE_HDR_PLAIN_DNG_SAMPLE points to sample1.dng and the
// installed Apple RAW decoder supports its camera.
// Input data: sample1.dng and a 2048-pixel SDR fallback limit.
// Steps: decode with the production Image I/O bridge, inspect the retained
// graph contract, and compare SDR/HDR float peaks.
// Expected result: the native graph is camera-raw, uses RAW EDR rather than a
// processed preview, preserves 16-bit precision, and exceeds SDR white.
// Postcondition: native graphs, probe context, and fallback pixels are released.
void HDRSampleTests::testPlainDNGCreatesNativeRawEDRGraph()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_PLAIN_DNG_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isRaw);
    QVERIFY(result.hdrImage);
    QVERIFY(result.hdrMetadata.decodedToHDR);
    QVERIFY(result.hdrMetadata.usesRawExtendedDynamicRange);
    QVERIFY(!result.hdrMetadata.usesProcessedRawPreview);
    QVERIFY(!result.usedRawPreview);
    QCOMPARE(result.hdrMetadata.sourceKind, QStringLiteral("camera-raw"));
    QCOMPARE(result.hdrMetadata.bitsPerComponent, 16);
    QVERIFY(qMax(result.intrinsicSize.width(), result.intrinsicSize.height()) > 2048);
    QVERIFY(!result.image.isNull());
    QVERIFY(qMax(result.image.width(), result.image.height()) <= 2048);
    const auto statistics = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    qInfo("FOVELLE_PLAIN_DNG_PEAK sdr_max=%.9f hdr_max=%.9f",
          static_cast<double>(statistics.sdrMaximumComponent),
          static_cast<double>(statistics.hdrMaximumComponent));
    QVERIFY(statistics.valid);
    QVERIFY(statistics.hdrMaximumComponent > statistics.sdrMaximumComponent + 0.05F);
}

// TC-HDR-INT-RAW-NEF
// Test purpose: verify a conventional Nikon RAW retains independent full-size
// SDR/HDR CIRAWFilter recipes with camera defaults intact.
// Preconditions: FOVELLE_HDR_NEF_SAMPLE points to sample1.nef and the installed
// Apple RAW decoder supports the camera.
// Input data: sample1.nef and a 2048-pixel fallback limit.
// Steps: decode once and inspect RAW classification, source recipe, flags,
// native handle, precision, full size, and bounded fallback.
// Expected result: sourceKind is camera-raw, extendedDynamicRangeAmount is the
// HDR strategy, no processed preview is primary, and the graph exceeds SDR.
// Postcondition: native graphs and fallback pixels are released.
void HDRSampleTests::testNEFCreatesNativeRawEDRGraph()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_NEF_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isRaw);
    QVERIFY(result.hdrImage);
    QVERIFY(result.hdrMetadata.decodedToHDR);
    QVERIFY(result.hdrMetadata.usesRawExtendedDynamicRange);
    QVERIFY(!result.hdrMetadata.usesProcessedRawPreview);
    QVERIFY(!result.usedRawPreview);
    QCOMPARE(result.hdrMetadata.sourceKind, QStringLiteral("camera-raw"));
    QCOMPARE(result.hdrMetadata.bitsPerComponent, 16);
    QVERIFY(qMax(result.intrinsicSize.width(), result.intrinsicSize.height()) > 2048);
    QVERIFY(!result.image.isNull());
    QVERIFY(qMax(result.image.width(), result.image.height()) <= 2048);
    const auto statistics = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    qInfo("FOVELLE_NEF_PEAK sdr_max=%.9f hdr_max=%.9f",
          static_cast<double>(statistics.sdrMaximumComponent),
          static_cast<double>(statistics.hdrMaximumComponent));
    QVERIFY(statistics.valid);
    QVERIFY(statistics.hdrMaximumComponent > statistics.sdrMaximumComponent + 0.05F);
}

// TC-HDR-INT-RAW-NEF-REPEATABILITY
// Test purpose: ensure the immutable Nikon RAW endpoints evaluate identically
// across consecutive probes, independent of later zoom/pan geometry.
// Preconditions: sample1.nef decoded to two independent CIRAWFilter graphs.
// Input data: two consecutive full-graph float reductions.
// Steps: probe both endpoints twice without mutating filter properties.
// Expected result: both probes are valid and agree within 0.001.
// Postcondition: no renderer or source state is changed.
void HDRSampleTests::testNEFRawRepeatedFloatProbeIsStable()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_NEF_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    const auto first = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    const auto second = QVCocoaFunctions::probeHDRPixelStatistics(result.hdrImage);
    QVERIFY(first.valid);
    QVERIFY(second.valid);
    QVERIFY(qAbs(first.sdrMaximumComponent - second.sdrMaximumComponent) <= 0.001F);
    QVERIFY(qAbs(first.hdrMaximumComponent - second.hdrMaximumComponent) <= 0.001F);
}

// TC-HDR-INT-RAW-NEF-ORIENTATION
// Test purpose: ensure the bounded cold-open proxy and the native RAW graph
// use the same EXIF-oriented coordinate space.
// Preconditions: FOVELLE_HDR_NEF_SAMPLE points to a readable NEF.
// Input data: one NEF and a 2048-pixel fallback limit.
// Steps: decode through the production path and compare proxy/native shape.
// Expected result: both representations are portrait or landscape together,
// with no 90-degree transposition.
// Postcondition: native graphs and proxy pixels are released.
void HDRSampleTests::testNEFProxyOrientationMatchesNativeGraph()
{
    const QString path = QString::fromUtf8(qgetenv("FOVELLE_HDR_NEF_SAMPLE"));
    QVERIFY2(!path.isEmpty() && QFileInfo::exists(path), qPrintable(path));
    const auto result = QVCocoaFunctions::readImageWithImageIO(path, 2048);
    QVERIFY2(result.errorString.isEmpty(), qPrintable(result.errorString));
    QVERIFY(result.isRaw);
    QVERIFY(result.hdrImage);
    QVERIFY(!result.image.isNull());
    QVERIFY(result.intrinsicSize.isValid());
    QVERIFY(result.intrinsicSize.width() > 0);
    QVERIFY(result.intrinsicSize.height() > 0);

    const bool proxyPortrait = result.image.height() > result.image.width();
    const bool nativePortrait = result.intrinsicSize.height() > result.intrinsicSize.width();
    QCOMPARE(proxyPortrait, nativePortrait);

    const double proxyAspect = static_cast<double>(result.image.width()) / result.image.height();
    const double nativeAspect =
            static_cast<double>(result.intrinsicSize.width()) / result.intrinsicSize.height();
    QVERIFY2(qAbs(proxyAspect - nativeAspect) < 0.02,
             qPrintable(QStringLiteral("proxy=%1 native=%2")
                                .arg(proxyAspect, 0, 'f', 6)
                                .arg(nativeAspect, 0, 'f', 6)));
}

void ActionManagerTests::testClonedActionsUntracked()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    // Get initial counts of certain actions
    int fullscreenCount = qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length();
    int openCount = qvApp->getActionManager().getAllInstancesOfAction("open").length();
    qDebug() << fullscreenCount;

    // Have window clone actions
    MainWindow window;
    window.show();
    // Make sure they were cloned
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length()
            != fullscreenCount);
    QVERIFY(qvApp->getActionManager().getAllInstancesOfAction("open").length() != openCount);
    // Untrack them
    window.close();

    // Make sure the count has not changed from the initial
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("fullscreen").length(),
             fullscreenCount);
    QCOMPARE(qvApp->getActionManager().getAllInstancesOfAction("open").length(), openCount);

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ActionManagerTests::testApplicationIdentity()
{
    QCOMPARE(QCoreApplication::organizationName(), QString("Fovelle"));
    QCOMPARE(QCoreApplication::organizationDomain(), QString("io.github.inostarlin-passion"));
    QCOMPARE(QCoreApplication::applicationName(), QString("Fovelle"));
    QCOMPARE(QGuiApplication::applicationDisplayName(), QString("Fovelle"));
    QCOMPARE(QCoreApplication::applicationVersion(), QStringLiteral(VERSION_STRING));
}

// TC-APP-VERSION
// Test purpose: verify the application reports the released semantic version.
// Preconditions: the QVApplication has been constructed with the CMake version
// definitions.
// Input data: QCoreApplication::applicationVersion().
// Steps: read the runtime application version.
// Expected result: the value is exactly the version read by the build system
// from the repository VERSION file.
// Postcondition: no application or settings state changes.
void FeatureTests::testApplicationVersionIsCurrent()
{
    QCOMPARE(QCoreApplication::applicationVersion(), QStringLiteral(VERSION_STRING));
}

// TC-TITLEBAR-APP-ICON
// Test purpose: verify that a newly created image window has no window-level icon.
// Preconditions: the QApplication has been constructed and the bundle is available.
// Input data: a new MainWindow with no document loaded.
// Steps: construct the window and inspect its explicit QWidget icon.
// Expected result: the window icon is null; application/bundle identity is tested separately.
// Postcondition: the window is closed without changing application settings.
void FeatureTests::testWindowIconIsCleared()
{
    QVERIFY(qvApp->windowIcon().isNull());
    MainWindow window;
    QVERIFY(window.windowIcon().isNull());
    window.close();
    QVERIFY(QFile::exists(":/icons/Fovelle.png"));
}

// TC-TITLEBAR-DOCUMENT-ICON
// Test purpose: verify that opening an image does not associate a document path with the native
// window. Preconditions: Cocoa is available, a visible MainWindow can load a temporary PNG, and
// quit-on-last-window is disabled. Input data: one valid 32x32 PNG file. Steps: show the window,
// open the PNG, wait for the pixmap, then inspect QWidget and QWindow path state. Expected result:
// the image loads and the QWidget/QWindow file paths remain empty; the title still contains the
// filename. Postcondition: the temporary file and test window are released and the original quit
// policy is restored.
void FeatureTests::testTitlebarDocumentProxyIsClearedForLoadedFile()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "titlebar-document", Qt::blue);
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QVERIFY(window.windowHandle());

    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    QVERIFY(window.windowIcon().isNull());
    QVERIFY(window.windowFilePath().isEmpty());
    QVERIFY(window.windowHandle()->filePath().isEmpty());
    QVERIFY(window.windowTitle().contains(QFileInfo(imagePath).fileName()));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-TITLEBAR-IDEMPOTENCE
// Test purpose: verify that repeated document transitions and titlebar state changes cannot restore
// either icon. Preconditions: Cocoa is available, a visible MainWindow can load two temporary PNG
// files, and quit-on-last-window is disabled. Input data: two valid PNG files and repeated titlebar
// hidden/visible transitions. Steps: load each file, toggle the titlebar state, and inspect the
// window icon and native file path after every transition. Expected result: every observation has a
// null window icon and an empty native file path. Postcondition: the window is closed and the
// original quit policy is restored.
void FeatureTests::testTitlebarIconClearingIsIdempotent()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstImagePath = createTestImage(dir, "titlebar-first", Qt::red);
    const QString secondImagePath = createTestImage(dir, "titlebar-second", Qt::green);
    QVERIFY(!firstImagePath.isEmpty());
    QVERIFY(!secondImagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    const auto verifyTitlebarState = [&]() {
        QVERIFY(window.windowIcon().isNull());
        QVERIFY(window.windowFilePath().isEmpty());
        QVERIFY(window.windowHandle());
        QVERIFY(window.windowHandle()->filePath().isEmpty());
    };

    window.openFile(firstImagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    verifyTitlebarState();

    window.setTitlebarHidden(true);
    verifyTitlebarState();
    window.setTitlebarHidden(false);
    verifyTitlebarState();

    window.openFile(secondImagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    verifyTitlebarState();

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-VIEW-ZOOM-ACTIONS
// Test purpose: verify that the View menu exposes the new combined fit/100%
// action and no longer exposes the removed image/window sizing actions.
// Preconditions: ActionManager has built the production menu clones.
// Input data: every action in each non-context View menu clone.
// Steps: inspect action data keys and classify the main-menu View clone.
// Expected result: Toggle Fit and 100% and Full Screen are present; Original
// Size, Zoom to Fit, and Navigation Resets Zoom are absent.
// Postcondition: no menu or settings state is changed.
void FeatureTests::testViewMenuRemovesLegacyActions()
{
    bool foundMainMenu = false;
    bool foundFullscreen = false;
    bool foundToggleFitAnd100 = false;
    const auto viewMenus = qvApp->getActionManager().getAllClonesOfMenu("view");
    QVERIFY(!viewMenus.isEmpty());

    for (const auto *viewMenu : viewMenus) {
        if (viewMenu->property("isContextMenu").toBool())
            continue;

        foundMainMenu = true;
        for (const auto *action : viewMenu->actions()) {
            const QString key = action->data().toStringList().value(0);
            QVERIFY(key != QStringLiteral("originalsize"));
            QVERIFY(key != QStringLiteral("zoomtofit"));
            QVERIFY(key != QStringLiteral("navresetszoom"));
            QVERIFY(key != QStringLiteral("matchimagesize"));
            if (key == QStringLiteral("fullscreen"))
                foundFullscreen = true;
            if (key == QStringLiteral("togglefitand100"))
                foundToggleFitAnd100 = true;
        }
    }

    QVERIFY(foundMainMenu);
    QVERIFY(foundFullscreen);
    QVERIFY(foundToggleFitAnd100);
}

void FeatureTests::testSettingsFormatsIncludeNativeImageFormats()
{
    const auto additionalFormats = QVCocoaFunctions::getAdditionalImageFormats();
    QVERIFY(additionalFormats.contains("webp"));
    QVERIFY(additionalFormats.contains("avif"));
    QVERIFY(QVCocoaFunctions::supportsAdditionalImageFormat("avifs"));
    QVERIFY(qvApp->getAllFileExtensionList().contains(".webp"));
    QVERIFY(qvApp->getAllFileExtensionList().contains(".avif"));
    QVERIFY(qvApp->getAllFileExtensionList().contains(".avifs"));
}

// TC-PREFERENCES-FORMATS-REMOVED
// Test purpose: verify the Formats page and its old table are removed while
// the native image-extension registry remains available to the application.
// Preconditions: the application has initialized its Image I/O-backed
// extension registry and the options dialog can be constructed.
// Input data: the production QVOptionsDialog object tree and category model.
// Steps: construct the dialog, inspect its categories and search for the old
// Formats page/table object names.
// Expected result: exactly three categories exist; General replaces the former
// Display/Miscellaneous pair; Formats, formats, and
// formatsTable do not exist; native extensions remain advertised.
// Postcondition: the dialog is destroyed without changing user settings.
void FeatureTests::testSettingsFormatsPaneIsRemoved()
{
    QVERIFY(qvApp->getAllFileExtensionList().contains(".webp"));
    QVERIFY(qvApp->getAllFileExtensionList().contains(".avif"));

    QVOptionsDialog dialog;
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 3);
    QStringList categoryTexts;
    for (int index = 0; index < tabs->count(); ++index)
        categoryTexts.append(tabs->tabText(index));
    QCOMPARE(categoryTexts,
             QStringList({ QStringLiteral("General"), QStringLiteral("Shortcuts"),
                           QStringLiteral("Mouse") }));
    QVERIFY(!categoryTexts.contains(QStringLiteral("Formats")));
    QVERIFY(!dialog.findChild<QWidget *>("formats"));
    QVERIFY(!dialog.findChild<QTableWidget *>("formatsTable"));
}

// TC-SETTINGS-GENERAL-CONTENTS
// Test purpose: verify the General page owns the former Display and
// Miscellaneous controls while the removed sorting/preloading controls are
// absent from the production object tree.
// Preconditions: the QVApplication and SettingsManager are initialized.
// Input data: a freshly constructed QVOptionsDialog.
// Steps: inspect the native category model, General controls, and removed
// object names.
// Expected result: the first category is General; Language is present; the
// sorting, ascending/descending, and preloading controls are absent; the
// compatibility default remains the fixed Adjacent distance.
// Postcondition: the dialog is destroyed without changing user settings.
void FeatureTests::testSettingsGeneralLanguageAndRemovedOptions()
{
    QVOptionsDialog dialog;
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *language = dialog.findChild<QComboBox *>("langComboBox");
    QVERIFY(tabs);
    QVERIFY(language);
    QCOMPARE(tabs->count(), 3);
    QCOMPARE(tabs->tabText(0), QStringLiteral("General"));
    QVERIFY(dialog.findChild<QLabel *>("langComboLabel"));
    QVERIFY(!dialog.findChild<QWidget *>("sortComboBox"));
    QVERIFY(!dialog.findChild<QWidget *>("descendingRadioButton0"));
    QVERIFY(!dialog.findChild<QWidget *>("descendingRadioButton1"));
    QVERIFY(!dialog.findChild<QWidget *>("preloadingComboBox"));
    QCOMPARE(qvApp->getSettingsManager().getInteger("preloadingmode", true),
             Qv::AdjacentPreloadDistance);
}

// AC-PRELOAD-FORCED-ADJACENT
// Test purpose: verify that a persisted Disabled value cannot turn off the
// fixed adjacent preloading policy.
// Preconditions: a Cocoa MainWindow, QVImageLoader, and a writable temporary
// folder are available.
// Input data: a four-image folder and options/preloadingmode=0.
// Steps: open the first image, observe loader priorities, and wait for the
// neighboring image request.
// Expected result: the foreground image has priority 0 and the immediate
// neighbor is requested at priority 1 despite the persisted Disabled value.
// Postcondition: the window closes and the original setting is restored.
void FeatureTests::testPreloadingIgnoresDisabledUserSetting()
{
    ScopedOptionValues options({ { "preloadingmode", 0 }, { "loopfoldersenabled", false } });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString currentPath = createTestImage(directory, "01-current", Qt::red);
    const QString adjacentPath = createTestImage(directory, "02-adjacent", Qt::green);
    const QString distantPath = createTestImage(directory, "03-distant", Qt::blue);
    const QString lastPath = createTestImage(directory, "04-last", Qt::yellow);
    QVERIFY(!currentPath.isEmpty());
    QVERIFY(!adjacentPath.isEmpty());
    QVERIFY(!distantPath.isEmpty());
    QVERIFY(!lastPath.isEmpty());

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    auto *loader = view->findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy startedSpy(loader, &QVImageLoader::loadStarted);
    QVERIFY(startedSpy.isValid());

    window.openFile(currentPath);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              QFileInfo(currentPath).absoluteFilePath(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                for (const auto &record : startedSpy) {
                    if (record.at(0).toString() == QFileInfo(adjacentPath).absoluteFilePath()
                        && record.at(1).toInt() == 1)
                        return true;
                }
                return false;
            }(),
            5000);

    bool sawForeground = false;
    bool sawAdjacent = false;
    for (const auto &record : startedSpy) {
        const QString path = record.at(0).toString();
        const int priority = record.at(1).toInt();
        sawForeground = sawForeground
                || (path == QFileInfo(currentPath).absoluteFilePath() && priority == 0);
        sawAdjacent = sawAdjacent
                || (path == QFileInfo(adjacentPath).absoluteFilePath() && priority == 1);
        QVERIFY(priority <= 1);
        QVERIFY(path != QFileInfo(distantPath).absoluteFilePath());
        if (path == lastPath)
            QCOMPARE(priority, 1);
    }
    QVERIFY(sawForeground);
    QVERIFY(sawAdjacent);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-PRELOAD-FORCED-ADJACENT-BOUND
// Test purpose: verify that a persisted Extended value cannot expand the fixed
// policy beyond the two immediate neighbors.
// Preconditions: a Cocoa MainWindow, QVImageLoader, and a writable temporary
// folder are available.
// Input data: a four-image folder and options/preloadingmode=2.
// Steps: open the second image, observe all loader requests after the
// foreground load, and classify their priorities and paths.
// Expected result: both immediate neighbors are requested at priority 1; no
// distance-2 image is requested and no priority above 1 is emitted.
// Postcondition: the window closes and the original setting is restored.
void FeatureTests::testPreloadingIgnoresExtendedUserSetting()
{
    ScopedOptionValues options({ { "preloadingmode", 2 }, { "loopfoldersenabled", false } });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString firstPath = createTestImage(directory, "01-first", Qt::red);
    const QString currentPath = createTestImage(directory, "02-current", Qt::green);
    const QString nextPath = createTestImage(directory, "03-next", Qt::blue);
    const QString distantPath = createTestImage(directory, "04-distant", Qt::yellow);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!currentPath.isEmpty());
    QVERIFY(!nextPath.isEmpty());
    QVERIFY(!distantPath.isEmpty());

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    auto *loader = view->findChild<QVImageLoader *>();
    QVERIFY(loader);
    QSignalSpy startedSpy(loader, &QVImageLoader::loadStarted);
    QVERIFY(startedSpy.isValid());

    window.openFile(currentPath);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              QFileInfo(currentPath).absoluteFilePath(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
            [&]() {
                bool sawFirst = false;
                bool sawNext = false;
                for (const auto &record : startedSpy) {
                    sawFirst = sawFirst
                            || record.at(0).toString() == QFileInfo(firstPath).absoluteFilePath();
                    sawNext = sawNext
                            || record.at(0).toString() == QFileInfo(nextPath).absoluteFilePath();
                }
                return sawFirst && sawNext;
            }(),
            5000);

    bool sawForeground = false;
    bool sawFirst = false;
    bool sawNext = false;
    for (const auto &record : startedSpy) {
        const QString path = record.at(0).toString();
        const int priority = record.at(1).toInt();
        sawForeground = sawForeground
                || (path == QFileInfo(currentPath).absoluteFilePath() && priority == 0);
        sawFirst = sawFirst || (path == QFileInfo(firstPath).absoluteFilePath() && priority == 1);
        sawNext = sawNext || (path == QFileInfo(nextPath).absoluteFilePath() && priority == 1);
        QVERIFY(priority <= 1);
        QVERIFY(path != QFileInfo(distantPath).absoluteFilePath());
    }
    QVERIFY(sawForeground);
    QVERIFY(sawFirst);
    QVERIFY(sawNext);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SETTINGS-MOUSE-CURSOR-REMOVED
// Test purpose: verify the Mouse page no longer exposes the obsolete Cursor
// panel or either of its auto-hide controls.
// Preconditions: the production options dialog can be constructed.
// Input data: the Mouse page object tree.
// Steps: inspect the named group, controls, and form layout objects.
// Expected result: Cursor, cursorGroup, cursorLayout, and both auto-hide
// controls are absent from the Settings dialog.
// Postcondition: the dialog is destroyed without changing cursor behavior
// settings used by the graphics view.
void FeatureTests::testSettingsMouseCursorPanelIsRemoved()
{
    QVOptionsDialog dialog;
    QVERIFY(!dialog.findChild<QGroupBox *>(QStringLiteral("cursorGroup")));
    QVERIFY(!dialog.findChild<QFormLayout *>(QStringLiteral("cursorLayout")));
    QVERIFY(!dialog.findChild<QCheckBox *>(QStringLiteral("cursorAutoHideFullscreenCheckbox")));
    QVERIFY(!dialog.findChild<QDoubleSpinBox *>(
            QStringLiteral("cursorAutoHideFullscreenDelaySpinBox")));
}

// TC-SETTINGS-LANGUAGE-CATALOG
// Test purpose: verify the language selector exposes exactly the requested
// five languages plus System Language in the required order and labels.
// Preconditions: the production options dialog can be constructed.
// Input data: the langComboBox contents.
// Steps: enumerate every visible item and its persisted language code.
// Expected result: System Language is first, followed by English, Simplified
// Chinese, Traditional Chinese, Spanish, and Japanese.
// Postcondition: no settings are changed.
void FeatureTests::testSettingsLanguageCatalogIsFixed()
{
    ScopedOptionValues options({ { "language", QStringLiteral("system") } });
    QVOptionsDialog dialog;
    auto *language = dialog.findChild<QComboBox *>("langComboBox");
    QVERIFY(language);
    QCOMPARE(language->count(), 6);
    const QStringList expectedLabels{ QStringLiteral("System Language"), QStringLiteral("English"),
                                      QStringLiteral("简体中文"),        QStringLiteral("繁體中文"),
                                      QStringLiteral("Español"),         QStringLiteral("日本語") };
    for (int index = 0; index < expectedLabels.size(); ++index)
        QCOMPARE(language->itemText(index), expectedLabels.value(index));
    QCOMPARE(language->itemData(0).toString(), QStringLiteral("system"));
    QCOMPARE(language->itemData(1).toString(), QStringLiteral("en"));
    QCOMPARE(language->itemData(2).toString(), QStringLiteral("zh_Hans"));
    QCOMPARE(language->itemData(3).toString(), QStringLiteral("zh_Hant"));
    QCOMPARE(language->itemData(4).toString(), QStringLiteral("es"));
    QCOMPARE(language->itemData(5).toString(), QStringLiteral("ja"));
    QCOMPARE(language->currentData().toString(), QStringLiteral("system"));
}

// TC-SETTINGS-LANGUAGE-DEFAULT
// Test purpose: verify a new installation's Language default is System
// Language rather than a hard-coded English selection.
// Preconditions: SettingsManager has initialized its default-value library.
// Input data: the language setting requested with defaults=true.
// Steps: read the default value without consulting persisted user settings.
// Expected result: the default language code is system.
// Postcondition: no persistent setting is modified.
void FeatureTests::testSettingsLanguageDefaultsToSystem()
{
    QCOMPARE(qvApp->getSettingsManager().getString(QStringLiteral("language"), true),
             QStringLiteral("system"));
}

// TC-SETTINGS-SYSTEM-LANGUAGE-FALLBACK
// Test purpose: verify supported system locales map to the five allowed
// language codes and an unsupported locale deterministically maps to English.
// Preconditions: the pure SettingsManager locale mapper is available.
// Input data: representative English, Simplified Chinese, Traditional
// Chinese, Spanish, Japanese, and German locales.
// Steps: call languageCodeForLocale for each controlled locale.
// Expected result: supported locales map to their catalog code; German, which
// is outside the application list, maps to en.
// Postcondition: no process locale or persistent setting is changed.
void FeatureTests::testSystemLanguageMappingFallsBackToEnglish()
{
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("en-US"))),
             QStringLiteral("en"));
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("zh-CN"))),
             QStringLiteral("zh_Hans"));
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("zh-TW"))),
             QStringLiteral("zh_Hant"));
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("es-ES"))),
             QStringLiteral("es"));
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("ja-JP"))),
             QStringLiteral("ja"));
    QCOMPARE(SettingsManager::languageCodeForLocale(QLocale(QStringLiteral("de-DE"))),
             QStringLiteral("en"));
}

// AC-FILEINFO-MODIFIED-FORMAT
// Test purpose: verify the File Info Modified value follows the UI-language
// format contract captured in 不同语言的修改时间格式.xlsx.
// Preconditions: the deterministic Qt locale formatter is available and a
// temporary file can be used to exercise QVInfoDialog::updateInfo().
// Input data: 2026-09-01 13:55 and the five supported explicit UI language
// codes, plus one real QFileInfo for the dialog wiring path.
// Steps: compare the formatter output with every reference example, then set
// the language setting and inspect the live modifiedLabel text.
// Expected result: English, Simplified Chinese, Traditional Chinese, Spanish,
// and Japanese each produce the exact reference string and the dialog uses the
// same formatter for its Modified field.
// Postcondition: the temporary language setting, dialog, and file are released.
// Independent EXIF fixture writer: JPEG APP1 + little-endian TIFF IFD.
// Does not call the production metadata extraction code.
static QString createCameraModelJpeg(const QTemporaryDir &dir, const QString &name,
                                     const QByteArray &model, quint16 tag = 0x0110,
                                     bool wrongType = false, bool withCapture = false)
{
    const QString path = dir.filePath(name + ".jpg");
    QImage image(16, 16, QImage::Format_RGB32);
    image.fill(Qt::green);
    if (!image.save(path, "JPEG"))
        return { };
    if (tag == 0)
        return path;
    QByteArray tiff;
    QDataStream stream(&tiff, QIODevice::WriteOnly);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.writeRawData("II", 2);
    stream << quint16(42) << quint32(8) << quint16(withCapture ? 3 : 1);
    const QByteArray value = model + '\0';
    const auto modelOffset = quint32(withCapture ? 50 : 26);
    const auto padding = withCapture && value.size() % 2 != 0 ? 1 : 0;
    stream << tag << quint16(wrongType ? 3 : 2) << quint32(wrongType ? 1 : value.size());
    if (wrongType)
        stream << quint32(42);
    else if (value.size() <= 4) {
        QByteArray inlineValue = value;
        inlineValue.resize(4, '\0');
        stream.writeRawData(inlineValue.constData(), 4);
    } else
        stream << modelOffset;
    if (withCapture) {
        stream << quint16(0x0112) << quint16(3) << quint32(1) << quint32(6);
        stream << quint16(0x8769) << quint16(4) << quint32(1)
               << (modelOffset + quint32(value.size() + padding));
    }
    stream << quint32(0);
    if (!wrongType && value.size() > 4)
        stream.writeRawData(value.constData(), value.size());
    if (padding)
        stream.writeRawData("\0", 1);
    if (withCapture) {
        const quint32 dataOffset = quint32(tiff.size()) + 2 + 6 * 12 + 4;
        const QByteArray lens("Test prime\0", 11);
        const QByteArray date("2026:08:17 17:32:00\0", 20);
        stream << quint16(6);
        stream << quint16(0x829a) << quint16(5) << quint32(1) << dataOffset;
        stream << quint16(0x8827) << quint16(3) << quint32(1) << quint32(100);
        stream << quint16(0x9003) << quint16(2) << quint32(date.size()) << quint32(dataOffset + 16);
        stream << quint16(0x9204) << quint16(10) << quint32(1) << quint32(dataOffset + 8);
        stream << quint16(0x9209) << quint16(3) << quint32(1) << quint32(0);
        stream << quint16(0xa434) << quint16(2) << quint32(lens.size())
               << quint32(dataOffset + 16 + date.size());
        stream << quint32(0) << quint32(1) << quint32(250) << qint32(0) << qint32(1);
        stream.writeRawData(date.constData(), date.size());
        stream.writeRawData(lens.constData(), lens.size());
    }
    QByteArray payload("Exif\0\0", 6);
    payload += tiff;
    const int length = payload.size() + 2;
    QByteArray app1 = QByteArray::fromHex("ffe1");
    app1 += char(length >> 8);
    app1 += char(length & 255);
    app1 += payload;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return { };
    QByteArray jpeg = file.readAll();
    file.close();
    jpeg.insert(2, app1);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(jpeg) != jpeg.size())
        return { };
    return path;
}

void FeatureTests::testCameraModelMetadata_data()
{
    QTest::addColumn<QByteArray>("model");
    QTest::addColumn<int>("tag");
    QTest::addColumn<bool>("wrongType");
    QTest::addColumn<QString>("expected");
    QTest::newRow("model") << QByteArray("  EOS R5  ") << 0x0110 << false << QString("EOS R5");
    QTest::newRow("blank") << QByteArray("   ") << 0x0110 << false << QString();
    QTest::newRow("make-only") << QByteArray("Canon") << 0x010f << false << QString();
    QTest::newRow("no-exif") << QByteArray() << 0 << false << QString();
    QTest::newRow("wrong-type") << QByteArray() << 0x0110 << true << QString();
}

void FeatureTests::testCameraModelMetadata()
{
    QFETCH(QByteArray, model);
    QFETCH(int, tag);
    QFETCH(bool, wrongType);
    QFETCH(QString, expected);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = createCameraModelJpeg(dir, "camera", model, quint16(tag), wrongType);
    QVERIFY(!path.isEmpty());
    const auto result = loadImage(path);
    QVERIFY(result);
    QVERIFY(!result->errorData);
    QCOMPARE(result->cameraModel, expected);
    QCOMPARE(result->intrinsicSize, QSize(16, 16));
    const auto missing = loadImage(dir.filePath("missing.jpg"));
    QVERIFY(missing);
    QVERIFY(missing->errorData);
    QVERIFY(missing->cameraModel.isEmpty());
}

void FeatureTests::testCameraModelNavigation()
{
    SourceLanguageTranslator english;
    QCoreApplication::installTranslator(&english);
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&english); });
    QTemporaryDir dir;
    const auto first = createCameraModelJpeg(dir, "first", "EOS R5");
    const auto second = createTestImage(dir, "no-model", Qt::red);
    const auto third = createCameraModelJpeg(dir, "third", "ILCE-7M4");
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&] { window.close(); });
    window.show();
    const QList<QPair<QString, QString>> inputs{
        { first, "EOS R5" }, { second, "Unknown" }, { third, "ILCE-7M4" }, { first, "EOS R5" }
    };
    for (const auto &input : inputs) {
        QVERIFY(!input.first.isEmpty());
        window.openFile(input.first);
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  input.first, 5000);
        window.showFileInfo();
        auto *dialog = window.findChild<QVInfoDialog *>();
        QVERIFY(dialog);
        auto *label = dialog->findChild<QLabel *>("cameraModelLabel");
        QVERIFY(label);
        QTRY_COMPARE_WITH_TIMEOUT(label->text(), input.second, 1000);
        QCOMPARE(window.getCurrentFileDetails().cameraModel,
                 input.second == "Unknown" ? QString() : input.second);
        dialog->close();
        window.showFileInfo();
        QTRY_COMPARE_WITH_TIMEOUT(label->text(), input.second, 1000);
    }
}

void FeatureTests::testCameraModelPresentation()
{
    SourceLanguageTranslator english;
    QCoreApplication::installTranslator(&english);
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&english); });
    QVInfoDialog dialog;
    const QString literal = "<b>Camera & Model</b>";
    dialog.setInfo({ }, QSize(16, 16), 0, literal);
    auto *label = dialog.findChild<QLabel *>("cameraModelLabel");
    QVERIFY(label);
    QCOMPARE(label->text(), literal);
    QCOMPARE(label->textFormat(), Qt::PlainText);
    QVERIFY(label->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
    label->setSelection(0, label->text().size());
    QCOMPARE(label->selectedText(), literal);
    QVERIFY(label->wordWrap());
    dialog.setInfo({ }, QSize(16, 16), 0, QString("Long Camera Model ").repeated(20));
    dialog.show();
    QTest::qWait(50);
    QVERIFY(label->width() <= 420);
    QVERIFY2(label->height() >= label->heightForWidth(label->width()),
             "Camera model text is clipped");
    QVERIFY(dialog.rect().contains(QRect(label->mapTo(&dialog, QPoint(0, 0)), label->size())));
    const auto evidence = qEnvironmentVariable("FOVELLE_CAMERA_EVIDENCE_DIR");
    if (!evidence.isEmpty())
        QVERIFY(dialog.grab().save(QDir(evidence).filePath("camera-model-long.png")));
    dialog.setInfo({ }, QSize(16, 16), 0);
    QTRY_COMPARE(label->text(), QString("Unknown"));
}

void FeatureTests::testFileInfoGroupedPresentation()
{
    SourceLanguageTranslator english;
    QCoreApplication::installTranslator(&english);
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&english); });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString literal =
            "<b>Image & Name<b> " + QString("long-image-name-").repeated(8) + ".png";
    const QString path = dir.filePath(literal);
    QImage fixture(1, 1, QImage::Format_RGB32);
    fixture.fill(Qt::red);
    QVERIFY(fixture.save(path));
    QVInfoDialog dialog;
    dialog.setInfo(QFileInfo(path), QSize(80000, 80000), 3);
    QvColor::Information color;
    color.source.origin = QvColor::Origin::ICC;
    color.source.spaceName = "Display P3";
    color.source.iccState = QvColor::ICCState::Embedded;
    color.source.iccData = QColorSpace(QColorSpace::DisplayP3).iccProfile();
    color.hasOutput = true;
    color.outputSpace = "sRGB";
    dialog.setColorInfoProvider([&] { return color; });
    dialog.show();
    const auto *file = dialog.findChild<QLabel *>("fileInfoFileSection");
    const auto *image = dialog.findChild<QLabel *>("fileInfoImageSection");
    const auto *profile = dialog.findChild<QLabel *>("fileInfoColorSection");
    auto *name = dialog.findChild<QLabel *>("nameLabel");
    auto *size = dialog.findChild<QLabel *>("dimensionsLabel");
    auto *ratio = dialog.findChild<QLabel *>("ratioLabel");
    auto *frames = dialog.findChild<QLabel *>("framesLabel");
    QVERIFY(file && image && profile && name && size && ratio && frames);
    QVERIFY(file->y() < name->y() && name->y() < image->y() && image->y() < profile->y());
    QCOMPARE(name->textFormat(), Qt::PlainText);
    QCOMPARE(name->text(), literal);
    name->setSelection(0, name->text().size());
    QCOMPARE(name->selectedText(), name->text());
    QVERIFY(name->wordWrap());
    QVERIFY(size->text().contains("6400.0 MP"));
    QCOMPARE(ratio->text(), QString("1:1"));
    QCOMPARE(frames->text(), QString("3"));
    QCOMPARE(dialog.findChild<QLabel *>("sourceColorSpaceLabel")->text(),
             QString("Embedded ICC: Display P3"));
    QVERIFY(dialog.findChild<QLabel *>("iccProfileLabel")->text().contains("Embedded ICC"));
    QCOMPARE(dialog.findChild<QLabel *>("outputColorSpaceLabel")->text(), QString("sRGB"));
    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    if (!evidence.isEmpty())
        QVERIFY(dialog.grab().save(QDir(evidence).filePath("file-info.png")));
    dialog.setInfo(QFileInfo(path), { }, 0);
    QTRY_COMPARE(ratio->text(), QString("Unknown"));
    QVERIFY(!frames->isVisible());
}

void FeatureTests::testFileInfoUnbrokenValue()
{
    QVInfoDialog dialog;
    const QString value = QString(210, QLatin1Char('W')) + QStringLiteral("<end>");
    dialog.setInfo(QFileInfo(QDir::temp().filePath(value)), QSize(16, 16), 0);
    dialog.show();
    auto *name = dialog.findChild<QLabel *>("nameLabel");
    auto *area = dialog.findChild<QScrollArea *>("fileInfoScrollArea");
    QVERIFY(name && area);
    QCOMPARE(name->text(), value);
    QTRY_VERIFY(area->horizontalScrollBar()->maximum() > 0);
    area->horizontalScrollBar()->setValue(area->horizontalScrollBar()->maximum());
    const int end = name->mapTo(area->viewport(), QPoint(name->width() - 1, 0)).x();
    QVERIFY(end >= 0 && end < area->viewport()->width());
    QVERIFY(dialog.width() <= 540);
    name->setSelection(0, value.size());
    QCOMPARE(name->selectedText(), value);
}

void FeatureTests::testFileInfoFixedSize()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = createTestImage(dir, "inspector", Qt::red, QSize(120, 80));
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog && dialog->isVisible());
    auto *scroll = dialog->findChild<QScrollArea *>("fileInfoScrollArea");
    QVERIFY(scroll);

    QvColor::Information color;
    dialog->setColorInfoProvider([&] { return color; });
    QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
    const QSize compact = dialog->size();
    const QSize resizeDelta(80, 80);
    dialog->resize(compact - resizeDelta);
    QCOMPARE(dialog->size(), compact);
    dialog->resize(compact + resizeDelta);
    QCOMPARE(dialog->size(), compact);
    QCOMPARE(dialog->minimumSize(), compact);
    QCOMPARE(dialog->maximumSize(), compact);
    QVERIFY(nativeWindowHasFixedContentSize(dialog->windowHandle(), compact));

    color.source.iccState = QvColor::ICCState::Embedded;
    color.source.profileDescription = QStringLiteral("Color profile description ").repeated(230);
    QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
    QVERIFY(dialog->height() > compact.height());
    QCOMPARE(dialog->width(), compact.width());
    QVERIFY(dialog->height() <= 680);
    QVERIFY(nativeWindowHasFixedContentSize(dialog->windowHandle(), dialog->size()));

    color = { };
    QTRY_COMPARE(dialog->size(), compact);
    QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
    QVERIFY(nativeWindowHasFixedContentSize(dialog->windowHandle(), compact));
}

void FeatureTests::testFileInfoInspector()
{
    SourceLanguageTranslator english;
    QCoreApplication::installTranslator(&english);
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(&english); });
    QTemporaryDir dir;
    const auto jpg = createCameraModelJpeg(dir, "camera", "EOS R5", 0x0110, false, true);
    const auto png = dir.filePath("alpha.png");
    QImage image(17, 23, QImage::Format_ARGB32);
    image.fill(QColor(0, 100, 200, 128));
    QVERIFY(image.save(png));
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    window.openFile(jpg);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    window.showFileInfo();
    auto *dialog = window.findChild<QVInfoDialog *>();
    QVERIFY(dialog);
    const auto label = [dialog](const char *name) { return dialog->findChild<QLabel *>(name); };
    QTRY_COMPARE(label("typeLabel")->text(), QString("JPEG"));
    QVERIFY(label("fileInfoCaptureSection") && label("fileInfoCaptureSection")->isVisible());
    QCOMPARE(label("cameraModelLabel")->text(), QString("EOS R5"));
    QVERIFY(!label("cameraModelCaption")->text().endsWith(':'));
    QVERIFY(label("bitDepthLabel")->text().contains("8"));
    QCOMPARE(label("colorModelLabel")->text(), QString("RGB"));
    QVERIFY(!label("alphaChannelLabel")->text().isEmpty());
    QCOMPARE(label("orientationLabel")->text(), QString("Rotated 90° clockwise"));
    QCOMPARE(label("lensModelLabel")->text(), QString("Test prime"));
    QCOMPARE(label("shutterSpeedLabel")->text(), QString("1/250 s"));
    QCOMPARE(label("exposureCompensationLabel")->text(), QString("0 EV"));
    QCOMPARE(label("flashLabel")->text(), QString("Did not fire"));
    QVERIFY(!label("dateTakenLabel")->text().isEmpty());
    dialog->close();
    window.openFile(png);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), png);
    window.showFileInfo();
    QTRY_VERIFY(!label("fileInfoCaptureSection")->isVisible());
    QCOMPARE(label("alphaChannelLabel")->text(), QString("Yes"));

    nativeActivateTestWindow(dialog->windowHandle());
    QVERIFY(QTest::qWaitForWindowActive(dialog));
    auto *name = label("nameLabel");
    QTest::mouseClick(name, Qt::LeftButton, Qt::NoModifier, QPoint(3, name->height() / 2));
    QVERIFY(name->hasFocus());
    name->setSelection(0, 5);
    QKeyEvent overrideEvent(QEvent::ShortcutOverride, Qt::Key_C, Qt::ControlModifier);
    overrideEvent.ignore();
    QApplication::sendEvent(name, &overrideEvent);
    QVERIFY(overrideEvent.isAccepted());
    QApplication::clipboard()->setText(QStringLiteral("before copy"));
    QTest::keySequence(name, QKeySequence(QKeySequence::Copy));
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("alpha"));

    QvColor::Information state;
    state.source.spaceName = "Display P3";
    state.source.iccState = QvColor::ICCState::Embedded;
    state.source.profileDescription = QString("color profile description ").repeated(230);
    state.hasOutput = true;
    state.outputSpace = "Extended Linear Display P3";
    state.gainMap = true;
    state.hdrSource = true;
    state.contentHeadroom = 4;
    state.gainMapSize = QSize(16, 24);
    state.source.properties.exposureBias = 0;
    state.source.properties.iso = 102400;
    state.source.properties.dateTaken = "unknown date";
    dialog->setColorInfoProvider([&] { return state; });
    auto *scroll = dialog->findChild<QScrollArea *>("fileInfoScrollArea");
    QVERIFY(scroll);
    QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
    QVERIFY(dialog->height() <= 680);
    QVERIFY(label("fileInfoHdrSection")->isVisible());
    QCOMPARE(label("gainMapDimensionsLabel")->text(), QString("16 × 24"));
    QVERIFY(label("exposureCompensationLabel")->text().contains('0'));
    QCOMPARE(label("isoLabel")->text(), QLocale().toString(102400));
    QCOMPARE(label("dateTakenLabel")->text(), QString("Unreadable"));
    QVERIFY(label("fileInfoRenderingSection")->isVisible());
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    QVERIFY(scroll->viewport()->rect().contains(
            label("outputColorSpaceLabel")->mapTo(scroll->viewport(), QPoint(1, 1))));
    state.hdrSource = state.gainMap = false;
    state.source.properties.depth = 10;
    QTRY_VERIFY(!label("fileInfoHdrSection")->isVisible());
    dialog->close();
}

void FeatureTests::testCameraModelTranslations()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QFAIL("Camera model acceptance requires compiled translation catalogs");
#else
    const QList<QStringList> languages{
        { "en", "Camera model", "Unknown" },
        { "zh_Hans", QString::fromUtf8("拍摄机型"), QString::fromUtf8("未知") },
        { "zh_Hant", QString::fromUtf8("拍攝機型"), QString::fromUtf8("未知") },
        { "es", QString::fromUtf8("Modelo de cámara"), "Desconocido" },
        { "ja", QString::fromUtf8("撮影機種"), QString::fromUtf8("不明") }
    };
    QVInfoDialog dialog;
    for (const auto &language : languages) {
        SourceLanguageTranslator english;
        QTranslator catalog;
        QTranslator *translator = &english;
        if (language[0] != "en") {
            QVERIFY(catalog.load(
                    QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language[0])));
            translator = &catalog;
        }
        QVERIFY(QCoreApplication::installTranslator(translator));
        const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(translator); });
        QEvent changed(QEvent::LanguageChange);
        QCoreApplication::sendEvent(&dialog, &changed);
        auto *caption = dialog.findChild<QLabel *>("cameraModelCaption");
        auto *label = dialog.findChild<QLabel *>("cameraModelLabel");
        QVERIFY(caption);
        QVERIFY(label);
        QCOMPARE(caption->text(), language[1]);
        dialog.setInfo({ }, QSize(16, 16), 0, "EOS R5");
        QCOMPARE(label->text(), QString("EOS R5"));
        dialog.setInfo({ }, QSize(16, 16), 0);
        QCOMPARE(label->text(), language[2]);
    }
#endif
}

void FeatureTests::testFileInfoModifiedUsesUiLanguageFormats()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    const QDateTime referenceDateTime(QDate(2026, 9, 1), QTime(13, 55),
                                      QTimeZone::systemTimeZone());
#else
    const QDateTime referenceDateTime(QDate(2026, 9, 1), QTime(13, 55), Qt::LocalTime);
#endif
    const QList<QPair<QString, QString>> expectedFormats{
        { QStringLiteral("en"), QStringLiteral("Sep 1, 2026, 1:55 PM") },
        { QStringLiteral("zh_Hans"), QStringLiteral("2026年9月1日 13:55") },
        { QStringLiteral("zh_Hant"), QStringLiteral("2026年9月1日 下午1:55") },
        { QStringLiteral("es"), QStringLiteral("1 sept 2026, 13:55") },
        { QStringLiteral("ja"), QStringLiteral("2026年9月1日 13:55") },
    };
    for (const auto &[language, expected] : expectedFormats)
        QCOMPARE(QVInfoDialog::formatModifiedDateTime(referenceDateTime, language), expected);
    QCOMPARE(QVInfoDialog::formatModifiedDateTime(referenceDateTime, QStringLiteral("system")),
             QLocale::system().toString(referenceDateTime, QLocale::ShortFormat));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath =
            createTestImage(directory, QStringLiteral("modified-format"), Qt::darkGray);
    QVERIFY(!imagePath.isEmpty());
    const QFileInfo fileInfo(imagePath);
    const QString activeLanguage = qvApp->getSettingsManager().getString("language");
    for (const auto &[language, expected] : expectedFormats) {
        ScopedOptionValues options({ { QStringLiteral("language"), language } });
        QVInfoDialog dialog;
        dialog.setInfo(fileInfo, QSize(32, 32), 0);
        auto *modifiedLabel = dialog.findChild<QLabel *>(QStringLiteral("modifiedLabel"));
        QVERIFY(modifiedLabel);
        QTRY_COMPARE(modifiedLabel->text(),
                     QVInfoDialog::formatModifiedDateTime(fileInfo.lastModified(), activeLanguage));
        Q_UNUSED(expected)
    }
}

// TC-SETTINGS-AUTO-UPDATE-LABEL
// Test purpose: verify the update-frequency label uses the new concise
// English wording and no longer exposes the former phrase.
// Preconditions: the production options dialog can be constructed in English.
// Input data: the updateFrequencyLabel text from a fresh dialog.
// Steps: construct the dialog and inspect the label text.
// Expected result: the label is exactly "Auto update check:".
// Postcondition: the dialog is destroyed without changing update settings.
void FeatureTests::testAutoUpdateCheckLabelIsRenamed()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    QVOptionsDialog dialog;
    auto *label = dialog.findChild<QLabel *>(QStringLiteral("updateFrequencyLabel"));
    QVERIFY(label);
    QCOMPARE(label->text(), QStringLiteral("Check for updates"));
    QVERIFY(!label->text().contains(QStringLiteral("Automatically check for updates")));
}

// TC-SETTINGS-LABELS-AND-MOUSE-OPTIONS
// Test purpose: verify the four requested General labels and the fixed Mouse
// page surface in the live Settings dialog.
// Preconditions: the production QVApplication and options dialog are ready.
// Input data: an English dialog, its General labels, the after-delete model,
// and the named Mouse controls.
// Steps: construct the dialog, inspect the exact renamed text and option data,
// then search for every removed Mouse control.
// Expected result: all four labels use the new wording; the DoNothing value is
// displayed as No Action; navigation and middle-button mode controls are gone;
// the fixed defaults are disabled navigation and Click mode.
// Postcondition: the dialog and temporary language setting are restored.
void FeatureTests::testSettingsRenamedLabelsAndRemovedMouseOptions()
{
    ScopedOptionValues options({ { QStringLiteral("language"), QStringLiteral("en") } });
    SourceLanguageTranslator sourceTranslator;
    QVERIFY(QCoreApplication::installTranslator(&sourceTranslator));

    QVOptionsDialog dialog;
    auto *checkerboard =
            dialog.findChild<QCheckBox *>(QStringLiteral("checkerboardBackgroundCheckbox"));
    auto *reuseWindow = dialog.findChild<QCheckBox *>(QStringLiteral("reuseWindowCheckbox"));
    auto *afterDeleteLabel = dialog.findChild<QLabel *>(QStringLiteral("label_10"));
    auto *afterDelete = dialog.findChild<QComboBox *>(QStringLiteral("afterDeletionComboBox"));
    QVERIFY(checkerboard);
    QVERIFY(reuseWindow);
    QVERIFY(afterDeleteLabel);
    QVERIFY(afterDelete);
    QCOMPARE(checkerboard->accessibleName(), QStringLiteral("Checkerboard background"));
    QCOMPARE(reuseWindow->accessibleName(), QStringLiteral("Open images in the same window"));
    QCOMPARE(afterDeleteLabel->text(), QStringLiteral("After deleting files"));
    const int noActionIndex = afterDelete->findData(static_cast<int>(Qv::AfterDelete::DoNothing));
    QVERIFY(noActionIndex >= 0);
    QCOMPARE(afterDelete->itemText(noActionIndex), QStringLiteral("No Action"));

    QVERIFY(!dialog.findChild<QCheckBox *>(QStringLiteral("navigationRegionsCheckbox")));
    QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("middleButtonModeLabel")));
    QVERIFY(!dialog.findChild<QWidget *>(QStringLiteral("middleButtonModeHost")));
    QVERIFY(!dialog.findChild<QRadioButton *>(QStringLiteral("middleButtonModeClickRadioButton")));
    QVERIFY(!dialog.findChild<QRadioButton *>(QStringLiteral("middleButtonModeDragRadioButton")));
    QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("middleDragLabel")));
    QVERIFY(!dialog.findChild<QComboBox *>(QStringLiteral("middleDragComboBox")));
    QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("altMiddleDragLabel")));
    QVERIFY(!dialog.findChild<QComboBox *>(QStringLiteral("altMiddleDragComboBox")));

    const auto &settings = qvApp->getSettingsManager();
    QCOMPARE(settings.getBoolean(QStringLiteral("navigationregionsenabled"), true), false);
    QCOMPARE(settings.getEnum<Qv::ClickOrDrag>(QStringLiteral("viewportmiddlebuttonmode"), true),
             Qv::ClickOrDrag::Click);
    QVERIFY(QCoreApplication::removeTranslator(&sourceTranslator));
}

// TC-SETTINGS-MOUSE-MIGRATION
// Test purpose: verify an existing profile cannot revive either removed Mouse
// option or a removed preload mode after migration.
// Preconditions: the application settings store is writable and firstlaunch
// is marked as an initialized profile so only the normal migration runs.
// Input data: legacy navigation=true, middle-button mode=Drag, and
// preloadingmode=0 values.
// Steps: save the legacy values, run migrateOldSettings(), reload the manager,
// and inspect both persisted and in-memory values.
// Expected result: all values are deterministically rewritten to false, Click,
// and the fixed Adjacent distance, respectively.
// Postcondition: the original profile values are restored.
void FeatureTests::testRemovedMouseSettingsMigrateToFixedDefaults()
{
    ScopedSettingPreserver firstLaunch(QStringLiteral("firstlaunch"));
    QSettings settings;
    settings.setValue(QStringLiteral("firstlaunch"), true);
    ScopedOptionValues options({ { QStringLiteral("navigationregionsenabled"), true },
                                 { QStringLiteral("viewportmiddlebuttonmode"),
                                   static_cast<int>(Qv::ClickOrDrag::Drag) },
                                 { QStringLiteral("preloadingmode"), 0 } });

    SettingsManager::migrateOldSettings();
    settings.sync();
    QCOMPARE(settings.value(QStringLiteral("options/navigationregionsenabled")).toBool(), false);
    QCOMPARE(settings.value(QStringLiteral("options/viewportmiddlebuttonmode")).toInt(),
             static_cast<int>(Qv::ClickOrDrag::Click));
    QCOMPARE(settings.value(QStringLiteral("options/preloadingmode")).toInt(),
             Qv::AdjacentPreloadDistance);
    qvApp->getSettingsManager().loadSettings();
    QCOMPARE(qvApp->getSettingsManager().getBoolean(QStringLiteral("navigationregionsenabled")),
             false);
    QCOMPARE(qvApp->getSettingsManager().getEnum<Qv::ClickOrDrag>(
                     QStringLiteral("viewportmiddlebuttonmode")),
             Qv::ClickOrDrag::Click);
    QCOMPARE(qvApp->getSettingsManager().getInteger(QStringLiteral("preloadingmode")),
             Qv::AdjacentPreloadDistance);
}

void FeatureTests::testFileAssociationStatusFromSystem()
{
    using State = QVCocoaFunctions::FileAssociationState;
    using Status = QVCocoaFunctions::FileAssociationStatus;
    const auto status = QVCocoaFunctions::readFileAssociations({ ".JPG", "jpg", "PNG", " ", "." });
    QCOMPARE(status.associated + status.other + status.unknown, 2);
    QCOMPARE((Status{ 0, 2, 0 }.state()), State::None);
    QCOMPARE((Status{ 1, 1, 0 }.state()), State::Partial);
    QCOMPARE((Status{ 2, 0, 0 }.state()), State::All);
    QCOMPARE((Status{ 2, 0, 1 }.state()), State::Unknown);
    QCOMPARE((Status{ 0, 2, 1 }.state()), State::Unknown);
    QCOMPARE(Status{ }.state(), State::Unknown);
}

void FeatureTests::testFileAssociationSerialRequests()
{
    using Attempt = QVCocoaFunctions::FileAssociationAttempt;
    struct Observation
    {
        QStringList launched;
        std::optional<Attempt> result;
        bool duplicateRan{ false };
    };
    const auto observed = std::make_shared<Observation>();
    const QStringList formats{ "png", "jpg", "jpeg", "gif", "tiff" };
    const auto request = [observed](const QString &id, auto finish) {
        observed->launched.append(id);
        const int count = observed->launched.count();
        QTimer::singleShot(0, qApp, [count, finish] {
            finish(count == 2 ? QStringLiteral("simulated failure") : QString(), count == 3);
        });
    };

    QVCocoaFunctions::associateAllSupportedFormats(
            formats, [observed](Attempt attempt) { observed->result = std::move(attempt); },
            request);
    QVERIFY(QVCocoaFunctions::isChangingFileAssociations());
    QCOMPARE(observed->launched.count(), 1);
    QVCocoaFunctions::associateAllSupportedFormats(
            formats, [observed](Attempt) { observed->duplicateRan = true; }, request);
    QTRY_VERIFY(observed->result);
    QVERIFY(!observed->duplicateRan);
    QVERIFY(!QVCocoaFunctions::isChangingFileAssociations());
    QCOMPARE(observed->launched.count(), 3);
    QCOMPARE(QSet<QString>(observed->launched.cbegin(), observed->launched.cend()).size(), 3);
    QVERIFY(observed->result->cancelled);
    QCOMPARE(observed->result->failures.size(), 1);
    QVERIFY(observed->result->failures.first().contains(QStringLiteral("simulated failure")));
}

// TC-PREFERENCES-DEFAULTS
// Test purpose: verify every fixed default requested by the new Preferences
// contract and verify that each removed option has no UI object.
// Preconditions: SettingsManager has initialized its default-value library.
// Input data: SettingsManager defaults and the production options dialog.
// Steps: read defaults with defaults=true, construct the dialog, and inspect
// the object names of all removed controls plus the new update controls.
// Expected result: fixed defaults match the specification; all removed
// controls are absent; update frequency has four choices and defaults Weekly.
// Postcondition: no persistent settings are changed.
void FeatureTests::testPreferencesDefaultsAndRemovedControls()
{
    const auto &settings = qvApp->getSettingsManager();
    QCOMPARE(settings.getBoolean("fullscreendetails", true), false);
    QCOMPARE(settings.getBoolean("mainmenuicons", true), false);
    QCOMPARE(settings.getBoolean("contextmenuicons", true), true);
    QCOMPARE(settings.getBoolean("submenuicons", true), true);
    QCOMPARE(settings.getBoolean("persistsession", true), false);
    QCOMPARE(settings.getBoolean("slideshowkeepswindowontop", true), false);
    QCOMPARE(settings.getBoolean("allowmimecontentdetection", true), true);
    QCOMPARE(settings.getBoolean("skiphidden", true), true);
    QCOMPARE(settings.getBoolean("saverecents", true), true);
    QCOMPARE(settings.getBoolean("scalingtwoenabled", true), true);
    QCOMPARE(settings.getBoolean("smoothscalinglimitenabled", true), false);
    QCOMPARE(settings.getBoolean("cursorzoom", true), true);
    QCOMPARE(settings.getBoolean("onetoonepixelsizing", true), false);
    QCOMPARE(settings.getEnum<Qv::CalculatedZoomMode>("calculatedzoommode", true),
             Qv::CalculatedZoomMode::ZoomToFit);
    QCOMPARE(settings.getBoolean("fitzoomlimitenabled", true), false);
    QCOMPARE(settings.getBoolean("navresetszoom", true), true);
    QCOMPARE(settings.getBoolean("constrainimageposition", true), true);
    QCOMPARE(settings.getBoolean("constraincentersmallimage", true), true);
    QCOMPARE(settings.getBoolean("originalsizeastoggle", true), false);
    QCOMPARE(settings.getEnum<Qv::ColorSpaceConversion>("colorspaceconversion", true),
             Qv::ColorSpaceConversion::AutoDetect);
    QCOMPARE(settings.getBoolean("navigationregionsenabled", true), false);
    QCOMPARE(settings.getEnum<Qv::ClickOrDrag>("viewportmiddlebuttonmode", true),
             Qv::ClickOrDrag::Click);
    QCOMPARE(settings.getInteger("navspeed", true), 50);
    QVERIFY(!settings.getSettings().contains("loopfoldersenabled"));
    QCOMPARE(settings.getEnum<Qv::UpdateCheckFrequency>("updatecheckfrequency", true),
             Qv::UpdateCheckFrequency::Weekly);

    QVOptionsDialog dialog;
    const QStringList removedObjects{ QStringLiteral("windowResizeComboBox"),
                                      QStringLiteral("afterMatchingSizeComboBox"),
                                      QStringLiteral("minWindowResizeSpinBox"),
                                      QStringLiteral("maxWindowResizeSpinBox"),
                                      QStringLiteral("detailsInFullscreen"),
                                      QStringLiteral("mainMenuIconsCheckbox"),
                                      QStringLiteral("contextMenuIconsCheckbox"),
                                      QStringLiteral("submenuIconsCheckbox"),
                                      QStringLiteral("persistSessionCheckbox"),
                                      QStringLiteral("slideshowKeepsWindowOnTopCheckbox"),
                                      QStringLiteral("mimeContentDetectionCheckbox"),
                                      QStringLiteral("skipHiddenCheckbox"),
                                      QStringLiteral("saveRecentsCheckbox"),
                                      QStringLiteral("scalingTwoCheckbox"),
                                      QStringLiteral("smoothScalingLimitCheckbox"),
                                      QStringLiteral("scaleFactorSpinBox"),
                                      QStringLiteral("cursorZoomCheckbox"),
                                      QStringLiteral("oneToOnePixelSizingCheckbox"),
                                      QStringLiteral("zoomDefaultComboBox"),
                                      QStringLiteral("fitZoomLimitCheckbox"),
                                      QStringLiteral("fitOverscanSpinBox"),
                                      QStringLiteral("navResetsZoomCheckbox"),
                                      QStringLiteral("constrainImagePositionCheckbox"),
                                      QStringLiteral("constrainCentersSmallImageCheckbox"),
                                      QStringLiteral("originalSizeAsToggleCheckbox"),
                                      QStringLiteral("colorSpaceConversionComboBox"),
                                      QStringLiteral("navSpeedSpinBox"),
                                      QStringLiteral("loopFoldersCheckbox"),
                                      QStringLiteral("updateCheckbox"),
                                      QStringLiteral("formatsTable"),
                                      QStringLiteral("navigationRegionsCheckbox"),
                                      QStringLiteral("middleButtonModeLabel"),
                                      QStringLiteral("middleButtonModeHost"),
                                      QStringLiteral("middleButtonModeClickRadioButton"),
                                      QStringLiteral("middleButtonModeDragRadioButton"),
                                      QStringLiteral("middleDragLabel"),
                                      QStringLiteral("middleDragComboBox"),
                                      QStringLiteral("altMiddleDragLabel"),
                                      QStringLiteral("altMiddleDragComboBox") };
    for (const auto &objectName : removedObjects)
        QVERIFY2(!dialog.findChild<QWidget *>(objectName), qPrintable(objectName));

    auto *theme = dialog.findChild<QComboBox *>("themeComboBox");
    QVERIFY(theme);
    auto *appearanceLabel = dialog.findChild<QLabel *>("appearanceLabel");
    QVERIFY(appearanceLabel);
    QCOMPARE(appearanceLabel->text(), QStringLiteral("Appearance"));
    QCOMPARE(theme->itemText(0), QStringLiteral("Light"));
    QCOMPARE(theme->itemText(1), QStringLiteral("Dark"));
    auto *frequency = dialog.findChild<QComboBox *>("updateFrequencyComboBox");
    QVERIFY(frequency);
    QCOMPARE(frequency->count(), 4);
    QCOMPARE(frequency->itemText(0), QStringLiteral("Never"));
    QCOMPARE(frequency->itemText(1), QStringLiteral("Daily"));
    QCOMPARE(frequency->itemText(2), QStringLiteral("Weekly"));
    QCOMPARE(frequency->itemText(3), QStringLiteral("Monthly"));
    QCOMPARE(frequency->currentData().toInt(), static_cast<int>(Qv::UpdateCheckFrequency::Weekly));
    auto *viewerSwitch = dialog.findChild<QCheckBox *>("defaultImageViewerSwitch");
    QVERIFY(viewerSwitch);
    QVERIFY(dialog.findChild<QWidget *>("fileAssociations")->isAncestorOf(viewerSwitch));
}

// TC-SETTINGS-GROUPS-DEFAULTS
// Test purpose: verify the General page's eight semantic groups, their exact
// option membership/order, and the two requested default values.
// Preconditions: SettingsManager and the production QVOptionsDialog can be
// constructed.
// Input data: the General page object tree and the default setting library.
// Steps: read the defaults, enumerate the direct group hierarchy, inspect
// each group's form contract, and verify every named option belongs to its
// expected group.
// Expected result: groups 1 through 8 match the specification in order;
// every General form uses style-resolved vertical spacing (-1), has no extra
// bottom padding, and Appearance/Smooth scaling default to Dark/Bilinear.
// Postcondition: the dialog is destroyed and no persistent setting changes.
void FeatureTests::testSettingsGeneralGroupsAndDefaults()
{
    const auto &settings = qvApp->getSettingsManager();
    QCOMPARE(settings.getEnum<Qv::Theme>(QStringLiteral("theme"), true), Qv::Theme::Dark);
    QCOMPARE(settings.getEnum<Qv::SmoothScalingMode>(QStringLiteral("smoothscalingmode"), true),
             Qv::SmoothScalingMode::Bilinear);

    ScopedOptionValues options({ { QStringLiteral("theme"), static_cast<int>(Qv::Theme::Dark) },
                                 { QStringLiteral("smoothscalingmode"),
                                   static_cast<int>(Qv::SmoothScalingMode::Bilinear) } });

    QVOptionsDialog dialog;
    auto *generalContent = dialog.findChild<QWidget *>(QStringLiteral("generalContent"));
    QVERIFY(generalContent);
    const QList<QPair<QString, QStringList>> expectedGroups{
        { "languageAppearance",
          { "langComboBox", "themeComboBox", "checkerboardBackgroundCheckbox" } },
        { "imageBrowsing",
          { "smoothScalingComboBox", "smallImagesOneToOneCheckbox", "keepZoomCheckbox",
            "reuseWindowCheckbox" } },
        { "slideshow", { "slideshowDirectionComboBox", "slideshowTimerSpinBox" } },
        { "fileManagement", { "afterDeletionComboBox", "askDeleteCheckbox" } },
        { "softwareUpdates", { "updateFrequencyComboBox" } },
        { "fileAssociations", { "defaultImageViewerSwitch" } },
    };
    auto *layout = generalContent->layout();
    QCOMPARE(layout->count(), expectedGroups.size());
    for (int index = 0; index < expectedGroups.size(); ++index) {
        const auto &[name, controls] = expectedGroups.at(index);
        auto *group = layout->itemAt(index)->widget();
        QVERIFY(group);
        QCOMPARE(group->objectName(), name);
        for (const auto &control : controls)
            QVERIFY2(group->findChild<QWidget *>(control), qPrintable(control));
    }

    auto *theme = dialog.findChild<QComboBox *>(QStringLiteral("themeComboBox"));
    auto *smoothScaling = dialog.findChild<QComboBox *>(QStringLiteral("smoothScalingComboBox"));
    QVERIFY(theme);
    QVERIFY(smoothScaling);
    QCOMPARE(theme->currentData().toInt(), static_cast<int>(Qv::Theme::Dark));
    QCOMPARE(smoothScaling->currentData().toInt(),
             static_cast<int>(Qv::SmoothScalingMode::Bilinear));
}

// TC-SETTINGS-COOLDOWN-REMOVED
// Test purpose: verify the discrete-action cooldown is enabled by default
// while its obsolete user-facing checkbox is absent from Mouse.
// Preconditions: the application SettingsManager and QVOptionsDialog can be
// constructed.
// Input data: the scrollactioncooldown default value and the Mouse object tree.
// Steps: inspect the setting library, construct Settings, and search for the
// former checkbox and its visible text.
// Expected result: the default is true and no cooldown checkbox or label is
// exposed by the dialog.
// Postcondition: the dialog is destroyed without changing persistent settings.
void FeatureTests::testSettingsCooldownOptionIsRemovedAndDefaultEnabled()
{
    const auto setting =
            qvApp->getSettingsManager().getSettings().value(QStringLiteral("scrollactioncooldown"));
    QVERIFY(setting.defaultValue.isValid());
    QVERIFY(setting.defaultValue.toBool());

    QVOptionsDialog dialog;
    QVERIFY(!dialog.findChild<QCheckBox *>(QStringLiteral("scrollActionCooldownCheckbox")));
    for (auto *checkBox : dialog.findChildren<QCheckBox *>())
        QVERIFY(!checkBox->text().contains(QStringLiteral("Cooldown"), Qt::CaseInsensitive));
}

// TC-UPDATE-FREQUENCY-POLICY
// Purpose: verify the intervals actually applied to Sparkle's scheduler.
// Preconditions: pure interval helper is available. Inputs: all four enum values.
// Steps: compare helper results with 0, 1 day, 7 days, 30 days.
// Expected: Never disables checks; remaining values specify those intervals.
// Postconditions: no network or persistent settings change.
void FeatureTests::testUpdateCheckFrequencyPolicy()
{
    QCOMPARE(UpdateChecker::checkIntervalSeconds(Qv::UpdateCheckFrequency::Never), 0);
    QCOMPARE(UpdateChecker::checkIntervalSeconds(Qv::UpdateCheckFrequency::Daily), 86400);
    QCOMPARE(UpdateChecker::checkIntervalSeconds(Qv::UpdateCheckFrequency::Weekly), 604800);
    QCOMPARE(UpdateChecker::checkIntervalSeconds(Qv::UpdateCheckFrequency::Monthly), 2592000);
}

// Purpose: exercise production feed/key validation and unconfigured updater lifecycle.
// Preconditions: plain test executable has no production updater Info.plist.
// Inputs: valid/invalid HTTPS URLs and valid/truncated/malformed Ed25519 keys.
// Steps: validate each pair; initialize a temporary updater twice with Never.
// Expected: only canonical HTTPS + 32-byte public key passes; missing config
// produces a readable error, leaves no active update, and is safe to destroy.
// Postconditions: no network request and no updater defaults changed.
void FeatureTests::testUpdateConfigurationValidation()
{
    const QString key = QString::fromLatin1(QByteArray(32, 'x').toBase64());
    QVERIFY(UpdateChecker::isConfigurationValid("https://example.com/appcast.xml", key));
    for (const QString &feed :
         { QString(), QString("http://example.com/appcast.xml"), QString("file:///tmp/feed.xml"),
           QString("https:///feed.xml"), QString("https://user:password@example.com/feed.xml") })
        QVERIFY(!UpdateChecker::isConfigurationValid(feed, key));
    for (const QString &invalid : { QString(), key.left(40), key + "!", QString(44, 'x') })
        QVERIFY(!UpdateChecker::isConfigurationValid("https://example.com/appcast.xml", invalid));
    UpdateChecker checker;
    checker.initialize(Qv::UpdateCheckFrequency::Never);
    checker.initialize(Qv::UpdateCheckFrequency::Daily);
    QVERIFY(!checker.configurationError().isEmpty());
    QVERIFY(!checker.getIsChecking());
}

// TC-IMG-SMALL-SETTING
// Test purpose: verify that the Image settings page exposes and persists the
// new small-image 1:1 option.
// Preconditions: a QVApplication exists and the settings store is writable.
// Input data: the option starts disabled, then the Image-page checkbox is enabled.
// Steps: construct QVOptionsDialog, locate the named checkbox, change it,
// and read the persisted SettingsManager value immediately.
// Expected result: the checkbox is present, labeled for 1:1 display, and the
// saved setting becomes true.
// Postcondition: ScopedOptionValues restores the user's original setting.
void FeatureTests::testSmallImageOneToOneSettingIsExposedInImageOptions()
{
    ScopedOptionValues options({ { "smallimageoneone", false } });

    QVOptionsDialog dialog;
    auto *checkbox = dialog.findChild<QCheckBox *>("smallImagesOneToOneCheckbox");
    QVERIFY(checkbox);
    QVERIFY(checkbox->text().contains(QStringLiteral("1:1")));
    QVERIFY(!checkbox->isChecked());

    checkbox->setChecked(true);
    QVERIFY(qvApp->getSettingsManager().getBoolean("smallimageoneone"));
}

// TC-ISSUE-864-OPENWITH-TEARDOWN
// Purpose: cancel owner delivery promptly; drain work before application teardown.
// D3: block a genuinely running provider; window destruction must cancel
// delivery without waiting. Values are shared; cleanup always releases work.
void FeatureTests::testOpenWithWorkerTeardownContract_data()
{
    QTest::addColumn<int>("setupDelayMs");
    QTest::addColumn<int>("enumerationDelayMs");
    QTest::newRow("normal-startup") << 0 << -1;
    QTest::newRow("slow-startup") << 5100 << -1;
    QTest::newRow("controlled-platform-latency") << 0 << 5200;
}

void FeatureTests::testOpenWithWorkerTeardownContract()
{
    QFETCH(int, setupDelayMs);
    QFETCH(int, enumerationDelayMs);
    auto gate = std::make_shared<QSemaphore>();
    auto entered = std::make_shared<std::atomic<bool>>(false);
    auto finished = std::make_shared<std::atomic<bool>>(false);
    auto gateTimedOut = std::make_shared<std::atomic<bool>>(false);
    const auto release = qScopeGuard([gate] {
        gate->release();
        QvAsync::drain(5000);
    });
    const MainWindow::OpenWithProvider provider = [=](const QString &path) {
        entered->store(true);
        // Bound a regression that waits for the provider during window shutdown.
        if (!gate->tryAcquire(1, 10000)) {
            gateTimedOut->store(true);
            return QList<OpenWith::OpenWithItem>{ };
        }
        const auto items = enumerationDelayMs < 0 ? OpenWith::getOpenWithItems(path)
                                                  : QList<OpenWith::OpenWithItem>{ };
        finished->store(true);
        return items;
    };
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restore = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    QTemporaryDir dir;
    const QString path = createTestImage(dir, "openwith-teardown", Qt::darkCyan);
    QElapsedTimer timer;
    {
        MainWindow window(nullptr, { }, false, provider);
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openFile(path);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
        QTest::qWait(setupDelayMs);
        window.requestPopulateOpenWithMenu();
        QTRY_VERIFY_WITH_TIMEOUT(entered->load(), 1000);
        timer.start();
        window.close();
        window.shutdownBackgroundWork();
        window.shutdownBackgroundWork();
    }
    const qint64 elapsed = timer.elapsed();
    const bool wasFinished = finished->load();
    gate->release();
    QVERIFY(QvAsync::drain(5000));
    QCoreApplication::processEvents(); // queued deliveries after owner destruction
    qInfo() << "OPENWITH_WINDOW teardown_ms=" << elapsed;
    QVERIFY2(!gateTimedOut->load(), "Window shutdown waited for the blocked provider");
    QVERIFY2(!wasFinished, "Provider must still be running when window destruction returns");
}

void GraphicsViewTests::testMouseWheelUsesOneDiscreteStep()
{
    const qreal factor = QVGraphicsView::wheelZoomFactor(240, 1.25, false);
    QVERIFY(qFuzzyCompare(factor, 1.25));
    QVERIFY(qFuzzyCompare(QVGraphicsView::wheelZoomFactor(-240, 1.25, false), 0.8));
}

void GraphicsViewTests::testTouchpadWheelCanUseFractionalSteps()
{
    const qreal factor = QVGraphicsView::wheelZoomFactor(240, 1.25, true);
    QVERIFY(qFuzzyCompare(factor, 1.5625));
}

// AC-ANCHOR-MOUSE-PREFERRED
// AC-ANCHOR-PROJECT-FEASIBLE
// TC-ANCHOR-FEASIBLE-PROJECTION
// Test purpose: keep the nearest feasible-anchor contract explicit after
// removing the geometric transition-duration mechanism.
// Preconditions: the pure zoom helpers are available.
// Input data: a valid image rectangle, target geometry, and an outside point.
// Steps: project the point into the feasible target-anchor set.
// Expected result: the projection is deterministic and no duration API is
// required to describe a zoom request.
// Postcondition: no application or persistent state changes.
void GraphicsViewTests::testZoomAnchorProjectionIsNearestFeasible()
{
    const QPointF projected = QVGraphicsView::projectZoomAnchorForTarget(
            QRectF(100.0, 100.0, 400.0, 300.0), QSizeF(800.0, 600.0),
            QRectF(0.0, 0.0, 640.0, 480.0), QPointF(640.0, 400.0));
    QVERIFY(projected.x() < 640.0);
    QVERIFY(projected.y() < 400.0);
    QCOMPARE(QVGraphicsView::projectZoomAnchorForTarget(
                     QRectF(100.0, 100.0, 400.0, 300.0), QSizeF(400.0, 300.0),
                     QRectF(0.0, 0.0, 640.0, 480.0), QPointF(250.0, 200.0)),
             QPointF(250.0, 200.0));
}

// AC-ANCHOR-NO-POST-CORRECTION
// AC-ANCHOR-HBAR-TOPOLOGY
// TC-HBAR-FOUR-IN-ONE-OUT
// Test purpose: reproduce the reported 4-in/1-out sequence and verify the
// fixed image point across both horizontal scrollbar topology changes.
// Preconditions: a visible Cocoa window uses Fit, AsNeeded scrollbars, and a
// 3840:4407 raster whose fourth 1.25x step overflows horizontally.
// Input data: four real mouse-wheel detents followed by one reverse detent.
// Steps: load the fixture, place the cursor inside the fitted image, capture
// one scene anchor, send the four forward events and one reverse event, then
// inspect every recorded range/layout/paint sample in the committed geometry.
// Expected result: H range follows 0 -> non-zero -> 0; the fixed anchor's
// cross-axis (Y) samples stay within two DIP at every paint/terminal frame,
// and X stays within two DIP whenever a real H range makes that placement
// physically attainable.  Only the pre-layout resize sample may use the
// native bar half-extent allowance.
// Postcondition: all zoom writers stop and temporary state is released.
void GraphicsViewTests::testWheelZoomCrossesHorizontalScrollbarWithoutPositionJump()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configuredSample = QString::fromUtf8(qgetenv("FOVELLE_SCROLLBAR_ZOOM_SAMPLE"));
    const QString providedSample = configuredSample.isEmpty()
            ? QStringLiteral("/Volumes/CRYSTAL/画作/GALLERY/153 Poolside - Yellow Towel - 永井博 "
                             "2019.jpeg")
            : configuredSample;
    const bool usesProvidedSample =
            QFileInfo(providedSample).isFile() && QFileInfo(providedSample).isReadable();
    const QString imagePath = usesProvidedSample
            ? providedSample
            : createQtRasterTestImage(dir, QStringLiteral("hbar-four-in-one-out"), Qt::darkCyan,
                                      QSize(3840, 4407));
    QVERIFY(!imagePath.isEmpty());
    qInfo().noquote() << "FOVELLE_SCROLLBAR_ZOOM_SAMPLE"
                      << (usesProvidedSample ? "provided" : "synthetic") << imagePath;

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1000, 550);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    if (usesProvidedSample)
        QCOMPARE(view->getCurrentFileDetails().loadedPixmapSize, QSize(3840, 4407));
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);

    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect fitImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    QVERIFY(fitImage.width() < usable.width());

    // The first three detents establish the same intermediate state as the
    // reported sequence: the vertical bar is already present, but the image
    // still fits horizontally. The probe starts immediately before the
    // fourth detent so its samples isolate the H-bar topology change.
    const QPoint warmupTarget = usable.center();
    for (int step = 0; step < 3; ++step) {
        QVERIFY(sendDiscreteZoomWheel(view, warmupTarget, 120));
        QVERIFY(waitForZoomTerminal(view));
    }
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());

    usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect preBoundaryImage =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    // Choose a deliberately non-central point near the right side of the
    // fitted image.  At the first overflowing frame the native H range is
    // only a few DIP wide; this point lies inside that feasible placement
    // interval instead of asking the scrollbar to preserve an impossible
    // centered placement while the viewport is one pixel too small.
    QPoint target(preBoundaryImage.left() + (preBoundaryImage.width() * 65) / 100,
                  usable.center().y() + 20);
    target.setX(qBound(preBoundaryImage.left() + 8, target.x(), preBoundaryImage.right() - 8));
    target.setY(qBound(preBoundaryImage.top() + 8, target.y(), preBoundaryImage.bottom() - 8));
    QVERIFY(usable.contains(target));
    QVERIFY(preBoundaryImage.contains(target));
    QVERIFY(target != preBoundaryImage.center());
    sendMouseMove(view->viewport(), target);
    const QPointF anchorScene = view->mapToScene(target);

    ZoomIssueProbe probe(&window, view);
    // A real wheel event carries one fixed viewport position.  The expected
    // scene point must therefore remain at that exact point while the H-bar
    // changes the usable viewport; a moving-center oracle would hide the
    // position jump this test is meant to catch.
    probe.setAnchor(anchorScene, target, false);
    // A Resize event is observed before QGraphicsView finishes its native
    // viewport relayout. Permit only the half-extent of the bar plus one DIP
    // of integer/layout rounding; paint samples remain the strict oracle.
    probe.setFixedAnchorTolerance(view->horizontalScrollBar()->sizeHint().height() / 2.0 + 1.0);
    // When the image fits horizontally Qt intentionally switches back to
    // alignment indentation, so an arbitrary non-central X anchor is not a
    // feasible invariant until a horizontal range exists again.  Keep the
    // strict two-DIP Y check (the H bar's cross-axis effect) and apply the
    // strict X check only on samples with a real H range below.
    probe.setFixedAnchorTolerances(12.0, 2.0);
    probe.record(QStringLiteral("initial-fit"), true);

    QVERIFY(sendDiscreteZoomWheel(view, target, 120));
    QVERIFY(waitForZoomTerminal(view));
    probe.record(QStringLiteral("four-forward-terminal"), true);
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());

    QVERIFY(sendDiscreteZoomWheel(view, target, -120));
    QVERIFY(waitForZoomTerminal(view));
    probe.record(QStringLiteral("one-reverse-terminal"), true);
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());

    bool sawHorizontalOverflow = false;
    bool sawZeroAfterOverflow = false;
    qreal worstVisibleAnchorErrorY = 0.0;
    qreal worstOverflowAnchorErrorX = 0.0;
    for (const ZoomIssueSample &sample : probe.getSamples()) {
        const bool hasHorizontalRange = sample.horizontalMaximum > sample.horizontalMinimum;
        if (hasHorizontalRange)
            sawHorizontalOverflow = true;
        else if (sawHorizontalOverflow)
            sawZeroAfterOverflow = true;
        if (sample.anchorError.has_value() && sample.anchorDelta.has_value()
            && (sample.phase == QStringLiteral("paint")
                || sample.phase == QStringLiteral("four-forward-terminal")
                || sample.phase == QStringLiteral("one-reverse-terminal"))) {
            worstVisibleAnchorErrorY =
                    qMax(worstVisibleAnchorErrorY, qAbs(sample.anchorDelta->y()));
            if (hasHorizontalRange)
                worstOverflowAnchorErrorX =
                        qMax(worstOverflowAnchorErrorX, qAbs(sample.anchorDelta->x()));
        }
    }
    QVERIFY(sawHorizontalOverflow);
    QVERIFY(sawZeroAfterOverflow);
    // The resize event can expose the pre-relayout geometry to the probe.  A
    // fitting axis legitimately falls back to QGraphicsView alignment, so
    // X is strict only while H has a real range; Y remains strict throughout
    // because it is the cross-axis affected by the H-bar geometry.
    QVERIFY2(
            worstVisibleAnchorErrorY <= 2.0,
            qPrintable(QStringLiteral("worst anchor error: %1 DIP").arg(worstVisibleAnchorErrorY)));
    QVERIFY2(worstOverflowAnchorErrorX <= 2.0,
             qPrintable(QStringLiteral("worst overflowing-X anchor error: %1 DIP")
                                .arg(worstOverflowAnchorErrorX)));
    QVERIFY2(probe.firstErrorMessage().isEmpty(), qPrintable(probe.firstErrorMessage()));
}

// AC-ZOOM-NO-ANIMATION-STATIC
// AC-ZOOM-NO-ANIMATION-INPUT
// AC-ZOOM-NO-ANIMATION-SHORTCUT
// AC-ZOOM-NO-ANIMATION-MENU
// TC-ZOOM-SYNC-ALL-ENTRY-POINTS
// Test purpose: verify that wheel input and the title-bar/context View → Zoom
// In actions, the configured keyboard shortcut, and the Toggle action all
// commit synchronously without a geometric transition.
// Preconditions: a visible MainWindow has loaded a large raster in Original
// Size mode, smooth scaling is disabled, and both menus are materialized.
// Input data: one mouse-wheel step, one title-bar Zoom In action, one context
// menu Zoom In action, and the Toggle Fit and 100% keyboard shortcut.
// Steps: inspect the absent animation object and menu clones, dispatch each
// source, assert the logical target immediately, and observe a quiet window.
// Expected result: every source has no running geometric transition; the
// displayed and logical zooms agree immediately and scroll values remain fixed.
// Postcondition: the window, settings, and temporary image close.
void GraphicsViewTests::testZoomTransitionCoversWheelKeyboardAndMenus()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("viewportverticalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::Zoom) },
              { QStringLiteral("viewporthorizontalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::None) } });
    ScopedShortcutValues shortcuts({ { QStringLiteral("togglefitand100"),
                                       QStringList{ QKeySequence(Qt::Key_Z).toString() } } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("zoom-transition-entry-points"),
                                              Qt::darkCyan, QSize(1200, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(!view->findChild<QObject *>(QStringLiteral("zoomTransitionAnimation")));

    const auto actionKey = [](const QAction *action) {
        return action ? action->data().toStringList().value(0) : QString();
    };
    const auto findAction = [&actionKey](QMenu *menu, const QString &key) {
        for (QAction *action : ActionManager::getAllNestedActions(menu->actions())) {
            if (actionKey(action) == key)
                return action;
        }
        return static_cast<QAction *>(nullptr);
    };

    QMenu *contextMenu = window.getContextMenuForTesting();
    QVERIFY(contextMenu);
    const auto viewMenus =
            qvApp->getActionManager().getAllClonesOfMenu(QStringLiteral("view"), &window);
    QVERIFY(viewMenus.size() >= 2);
    QAction *titleBarZoomIn = nullptr;
    QAction *contextZoomIn = nullptr;
    for (QMenu *menu : viewMenus) {
        QAction *zoomAction = findAction(menu, QStringLiteral("zoomin"));
        QVERIFY(zoomAction);
        if (menu->parentWidget() == contextMenu || menu->property("isContextMenu").toBool())
            contextZoomIn = zoomAction;
        else
            titleBarZoomIn = zoomAction;
        QVERIFY(findAction(menu, QStringLiteral("togglefitand100")));
    }
    QVERIFY(titleBarZoomIn);
    QVERIFY(contextZoomIn);

    const auto settle = [view]() {
        QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1200);
    };
    const auto assertImmediate = [view, &settle](const QString &source) {
        Q_UNUSED(source);
        QVERIFY(!view->isZoomTransitionRunning());
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->animatedZoomLevel(),
                                                     view->getZoomLevel()));
        const qreal committedZoom = view->getZoomLevel();
        const int hValue = view->horizontalScrollBar()->value();
        const int vValue = view->verticalScrollBar()->value();
        QTest::qWait(250);
        settle();
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), committedZoom));
        QCOMPARE(view->horizontalScrollBar()->value(), hValue);
        QCOMPARE(view->verticalScrollBar()->value(), vValue);
    };

    // Mouse wheel source.
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    settle();
    const QPoint wheelPosition = view->viewport()->rect().center();
    const QPointingDevice wheelDevice(
            QStringLiteral("zoom transition mouse"), 41, QInputDevice::DeviceType::Mouse,
            QPointingDevice::PointerType::Generic, QInputDevice::Capability::Scroll, 3, 0);
    QWheelEvent wheelEvent(QPointF(wheelPosition),
                           QPointF(view->viewport()->mapToGlobal(wheelPosition)), QPoint(0, 120),
                           QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false,
                           Qt::MouseEventNotSynthesized, &wheelDevice);
    QVERIFY(QCoreApplication::sendEvent(view->viewport(), &wheelEvent));
    QVERIFY(wheelEvent.isAccepted());
    assertImmediate(QStringLiteral("wheel"));

    // Title-bar View → Zoom In source.
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    settle();
    ActionManager::actionTriggered(titleBarZoomIn, &window);
    assertImmediate(QStringLiteral("titlebar-view-zoom-in"));

    // Right-click View → Zoom In source.
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    settle();
    ActionManager::actionTriggered(contextZoomIn, &window);
    assertImmediate(QStringLiteral("context-view-zoom-in"));

    // Keyboard shortcut source. Deliver the configured sequence through the
    // QWidget shortcut machinery, rather than invoking QAction::trigger().
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    settle();
    QAction *toggleAction = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggleAction);
    view->viewport()->setFocus(Qt::OtherFocusReason);
    QVERIFY(!toggleAction->shortcuts().isEmpty());
    QTest::keySequence(view->viewport(), toggleAction->shortcuts().constFirst());
    assertImmediate(QStringLiteral("keyboard-toggle-fit-and-100"));

    window.close();
}

// AC-ZOOM-ANCHOR-PROJECTION
// TC-ZOOM-ANCHOR-INSIDE-OUTSIDE
// Test purpose: verify strict mouse-point zoom inside the image and boundary
// projection for left, upper-right, and lower-left blank-space requests.
// Preconditions: the pure projection contract is available and a visible
// window can display a small image surrounded by blank viewport space.
// Input data: a 300x200 image rectangle plus inside, left, upper-right, and
// lower-left viewport points.
// Steps: assert the pure mapping cases, then zoom from the left blank area and
// compare the final screen position of the projected scene anchor.
// Expected result: inside points remain unchanged; every outside coordinate is
// clamped independently to the nearest image edge/corner, never to image
// center or blank-space coordinates.  The dynamic part additionally verifies
// that the final scrollbar clamp does not make blank space scrollable.
// Postcondition: the temporary window, image, and settings are released.
void GraphicsViewTests::testZoomAnchorProjectsInsideAndOutsideImage()
{
    const QRectF imageRect(100.0, 100.0, 300.0, 200.0);
    QCOMPARE(QVGraphicsView::projectZoomAnchor(imageRect, QPointF(250.0, 180.0)),
             QPointF(250.0, 180.0));
    QCOMPARE(QVGraphicsView::projectZoomAnchor(imageRect, QPointF(20.0, 160.0)),
             QPointF(100.0, 160.0));
    QCOMPARE(QVGraphicsView::projectZoomAnchor(imageRect, QPointF(460.0, 40.0)),
             QPointF(400.0, 100.0));
    QCOMPARE(QVGraphicsView::projectZoomAnchor(imageRect, QPointF(20.0, 360.0)),
             QPointF(100.0, 300.0));

    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("zoom-anchor-projection"),
                                              Qt::darkYellow, QSize(400, 300));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1500);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(!view->horizontalScrollBar()->isVisible()
                                     && !view->verticalScrollBar()->isVisible(),
                             1500);

    const QRect imageViewportRect =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QRect viewportRect = view->viewport()->rect();
    const QPoint requested(qMax(viewportRect.left(), imageViewportRect.left() - 20),
                           imageViewportRect.center().y());
    QVERIFY2(requested.x() < imageViewportRect.left(),
             "The small-image fixture did not leave a left blank-space anchor");
    const QPoint projected =
            QVGraphicsView::projectZoomAnchor(QRectF(imageViewportRect), requested).toPoint();

    const qreal targetZoom =
            qMax<qreal>(2.0,
                        qMax((viewportRect.width() + 20.0) / imageViewportRect.width(),
                             (viewportRect.height() + 20.0) / imageViewportRect.height()));
    view->zoomAbsolute(targetZoom, requested);
    QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1500);
    const QRect imageAfter = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QRect viewportAfter = view->viewport()->rect();
    QVERIFY2(imageAfter.left() <= viewportAfter.left() + 2,
             "The outside-image anchor created a left blank region");
    QVERIFY2(imageAfter.right() >= viewportAfter.right() - 2,
             "The outside-image anchor created a right blank region");
    QVERIFY2(imageAfter.top() <= viewportAfter.top() + 2,
             "The outside-image anchor created a top blank region");
    QVERIFY2(imageAfter.bottom() >= viewportAfter.bottom() - 2,
             "The outside-image anchor created a bottom blank region");

    window.close();
}

// AC-SB-NO-STALE-RANGE
// TC-SB-ZOOMOUT-ATOMIC
// Test purpose: verify that an outside-image zoom-in followed by the inverse
// zoom-out sequence removes every temporary vertical range once the displayed
// image is smaller than the usable viewport.
// Preconditions: a visible Cocoa window uses a generated raster, fit-to-window
// is settled, and both cursor zoom and AsNeeded scrollbars are enabled.
// Input data: a 1600x900 image, a cursor just outside its lower-right edge,
// three real wheel-in events, and three inverse real wheel-out events.
// Steps: fit the image, dispatch the wheel-in sequence, wait for the vertical
// overflow, dispatch the inverse sequence, then wait for animation, anchor,
// constraint, and scrollbar-geometry writers to become quiet.
// Expected result: the image is smaller than the usable viewport and both
// scrollbar ranges are zero; no range reappears during two extra quiet turns.
// Postcondition: the temporary image, window, cursor state, and settings are
// released.
void GraphicsViewTests::testZoomOutClearsStaleVerticalScrollRange()
{
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("zoom-out-stale-range"),
                                              Qt::darkCyan, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);

    const QRect imageAtFit = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QRect usable = [&]() {
        QRect result = view->viewport()->rect();
        result.setTop(window.getViewportPosition().obscuredHeight);
        return result;
    }();
    const QPoint outside(view->viewport()->rect().right() - 2,
                         view->viewport()->rect().bottom() - 2);
    QVERIFY2(outside.x() > imageAtFit.right() || outside.y() > imageAtFit.bottom(),
             "fixture did not leave lower-right blank space at fit");
    QVERIFY(usable.contains(outside));
    QCursor::setPos(view->viewport()->mapToGlobal(outside));

    for (int step = 0; step < 3; ++step)
        QVERIFY(sendDiscreteZoomWheel(view, outside, 120));
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());

    for (int step = 0; step < 3; ++step)
        QVERIFY(sendDiscreteZoomWheel(view, outside, -120));
    QVERIFY(waitForZoomTerminal(view));
    QCoreApplication::processEvents();

    const QRect finalImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QRect finalUsable = [&]() {
        QRect result = view->viewport()->rect();
        result.setTop(window.getViewportPosition().obscuredHeight);
        return result;
    }();
    QVERIFY2(finalImage.width() <= finalUsable.width() + 1,
             "final image width still exceeds the usable viewport");
    QVERIFY2(finalImage.height() <= finalUsable.height() + 1,
             "final image height still exceeds the usable viewport");
    QVERIFY2(view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum(),
             "vertical range retained a stale zoom-anchor margin");
    QVERIFY2(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum(),
             "horizontal range retained a stale zoom-anchor margin");

    const auto rangeTuple = [&]() {
        return QVector<int>{ view->horizontalScrollBar()->minimum(),
                             view->horizontalScrollBar()->maximum(),
                             view->verticalScrollBar()->minimum(),
                             view->verticalScrollBar()->maximum() };
    };
    const QVector<int> settledRanges = rangeTuple();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    QCOMPARE(rangeTuple(), settledRanges);

    window.close();
}

// AC-DRAG-CONTINUOUS
// AC-DRAG-PRESERVES-OVERFLOW-BARS
// TC-DRAG-CONTINUITY-ATOMIC
// TC-DRAG-OVERFLOW-ATOMIC
// Test purpose: verify that beginning a real image drag cancels only the old
// anchor authority and does not rebuild away a still-valid scroll range.
// Preconditions: a visible window is fitted, then zoomed with three wheel
// steps so both image axes genuinely overflow; the drag action is Pan.
// Input data: a lower-right cursor anchor, three wheel-in events, and one
// interior mouse drag with a (32,24) viewport delta.
// Steps: complete the zoom, record an image scene point and both ranges, send
// mouse press/move/release through the viewport, and wait through the delayed
// constraint/settle window.
// Expected result: the image point moves by exactly the pointer delta within
// two DIP, both real overflow ranges remain non-zero, and the final quiet
// state is identical to the immediate post-release state.
// Postcondition: all input state is released and scoped settings are restored.
void GraphicsViewTests::testMousePanKeepsOverflowRangeAndContinuity()
{
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("viewportdragaction"),
                static_cast<int>(Qv::ViewportDragAction::Pan) },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("drag-after-zoom"),
                                              Qt::darkMagenta, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);

    const QPoint wheelAnchor(view->viewport()->rect().right() - 2,
                             view->viewport()->rect().bottom() - 2);
    QCursor::setPos(view->viewport()->mapToGlobal(wheelAnchor));
    for (int step = 0; step < 3; ++step)
        QVERIFY(sendDiscreteZoomWheel(view, wheelAnchor, 120));
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());

    const QPoint dragStart = view->viewport()->rect().center();
    const QPoint dragDelta(32, 24);
    const QPoint dragEnd = dragStart + dragDelta;
    const QPointF trackedScene = view->mapToScene(dragStart);
    const QPointF trackedBefore = view->mapFromScene(trackedScene);
    const int hMaximumBefore = view->horizontalScrollBar()->maximum();
    const int vMaximumBefore = view->verticalScrollBar()->maximum();

    QTest::mouseMove(view->viewport(), dragStart);
    QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, dragStart);
    QTest::mouseMove(view->viewport(), dragEnd, 10);
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, dragEnd);
    QCoreApplication::processEvents();

    const QPointF trackedAfter = view->mapFromScene(trackedScene);
    QVERIFY2(QLineF(trackedBefore, trackedAfter - QPointF(dragDelta)).length() <= 2.0,
             "image position did not follow the mouse delta continuously");
    QVERIFY2(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum(),
             "horizontal overflow range disappeared at drag start");
    QVERIFY2(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(),
             "vertical overflow range disappeared at drag start");
    QVERIFY(qAbs(view->horizontalScrollBar()->maximum() - hMaximumBefore) <= 2);
    QVERIFY(qAbs(view->verticalScrollBar()->maximum() - vMaximumBefore) <= 2);

    const QPointF releasedPosition = view->mapFromScene(trackedScene);
    QVERIFY(waitForZoomTerminal(view));
    QCOMPARE(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum(), true);
    QCOMPARE(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(), true);
    const QPointF quietPosition = view->mapFromScene(trackedScene);
    QVERIFY(QLineF(releasedPosition, quietPosition).length() <= 1.0);

    window.close();
}

// AC-KBD-ZOOM-CURSOR-ANCHOR
// TC-KBD-ZOOM-ATOMIC
// Test purpose: verify that the real Zoom In and Zoom Out shortcuts retain
// the image content under the cursor instead of silently using the viewport
// center.
// Preconditions: a visible window has a 1600x900 raster at fit-to-window and
// the two zoom actions have deterministic shortcuts.
// Input data: one non-central image point, a real configured shortcut for
// Zoom In, then the same point at 125% and a real Zoom Out shortcut.
// Steps: place the system cursor at the point, record its scene coordinate,
// dispatch each shortcut, and wait until all zoom-related writers are quiet.
// Expected result: after both transitions the tracked scene point returns to
// the same viewport coordinate within two DIP; its error is not the center
// anchor produced by the former implementation.
// Postcondition: temporary shortcuts, cursor, image, and window are released.
void GraphicsViewTests::testKeyboardZoomUsesCursorAnchor()
{
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false } });
    ScopedShortcutValues shortcuts(
            { { QStringLiteral("zoomin"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_Equal).toString() } },
              { QStringLiteral("zoomout"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_Minus).toString() } } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("keyboard-cursor-anchor"),
                                              Qt::darkGreen, QSize(2400, 1600));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);

    auto chooseNonCentralImagePoint = [view]() {
        const QRect imageRect =
                view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
        QPoint result = imageRect.center() + QPoint(70, 35);
        result.setY(imageRect.center().y());
        result.setX(qBound(imageRect.left() + 8, result.x(), imageRect.right() - 8));
        result.setY(qBound(imageRect.top() + 8, result.y(), imageRect.bottom() - 8));
        return result;
    };
    const QPoint cursorPoint = chooseNonCentralImagePoint();
    const QRect usable = [&]() {
        QRect result = view->viewport()->rect();
        result.setTop(window.getViewportPosition().obscuredHeight);
        return result;
    }();
    QVERIFY(usable.contains(cursorPoint));
    QVERIFY(cursorPoint != usable.center());
    sendMouseMove(view->viewport(), cursorPoint);
    const QPoint cursorTargetIn = cursorPoint;
    const QPointF anchorSceneIn = view->mapToScene(cursorTargetIn);

    QAction *zoomInAction = qvApp->getActionManager().getAction(QStringLiteral("zoomin"));
    QAction *zoomOutAction = qvApp->getActionManager().getAction(QStringLiteral("zoomout"));
    QVERIFY(zoomInAction);
    QVERIFY(zoomOutAction);
    QVERIFY(!zoomInAction->shortcuts().isEmpty());
    QVERIFY(!zoomOutAction->shortcuts().isEmpty());

    QTest::keySequence(&window, zoomInAction->shortcuts().constFirst());
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(QLineF(view->mapFromScene(anchorSceneIn), cursorTargetIn).length() <= 2.0);
    QVERIFY(view->getZoomLevel() > 0.0);

    // Return to a known overflowing frame and exercise the opposite keyboard
    // direction with the same non-central cursor coordinate.
    view->zoomAbsolute(1.25, Qv::CalculateViewportCenterPos);
    QVERIFY(waitForZoomTerminal(view));
    sendMouseMove(view->viewport(), cursorPoint);
    const QPoint cursorTargetOut = cursorPoint;
    const QPointF anchorSceneOut = view->mapToScene(cursorTargetOut);
    QTest::keySequence(&window, zoomOutAction->shortcuts().constFirst());
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(QLineF(view->mapFromScene(anchorSceneOut), cursorTargetOut).length() <= 2.0);

    window.close();
}

// AC-TOGGLE-DIRECTIONAL-ANCHOR
// AC-TOGGLE-VISUAL-STATE
// TC-TOGGLE-DIRECTIONAL-ANCHOR
// TC-TOGGLE-DIRECTIONAL-ATOMIC
// TC-TOGGLE-VISUAL-ATOMIC
// Test purpose: verify the Toggle Fit and 100% state machine from the
// displayed frame, including cursor anchoring for enlargement and viewport
// centering for reduction.
// Preconditions: a visible window has a large raster, fit-to-window is
// settled, and the combined action is available.
// Input data: a non-central cursor point, a fit→100% toggle, then a 100%→fit
// toggle while the cursor is moved away from the viewport center.
// Steps: trigger the action, check the cursor anchor at 100%, move the cursor,
// record the usable-center scene point, trigger again, and check actual fit.
// Expected result: the first enlargement keeps the cursor content point; the
// reduction keeps the usable viewport center content point and ends with no
// scrollbar range.
// Postcondition: action state, cursor, image, window, and settings are released.
void GraphicsViewTests::testToggleFitAnd100UsesDisplayedStateAndDirectionalAnchor()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("toggle-directional-anchor"),
                                              Qt::darkBlue, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);
    QAction *toggle = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggle);

    const QRect fitImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPoint cursorPoint = fitImage.center() + QPoint(65, 28);
    QVERIFY(view->viewport()->rect().contains(cursorPoint));
    sendMouseMove(view->viewport(), cursorPoint);
    QCoreApplication::processEvents();
    const QPoint cursorTarget = cursorPoint;
    QVERIFY(cursorTarget != view->viewport()->rect().center());
    const QPointF cursorAnchorScene = view->mapToScene(cursorTarget);

    ActionManager::actionTriggered(toggle, &window);
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0));
    QVERIFY(QLineF(view->mapFromScene(cursorAnchorScene), cursorTarget).length() <= 2.0);

    // Establish the content center first.  The shrink half of Toggle uses
    // the viewport center, while the cursor is deliberately moved elsewhere
    // so a cursor-anchored implementation cannot satisfy this assertion.
    view->centerImage();
    QCoreApplication::processEvents();
    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QPoint newCursor = usable.topLeft() + QPoint(30, 30);
    sendMouseMove(view->viewport(), newCursor);
    const QPoint centerBeforeResize = usable.center();
    const QPointF centerAnchorScene = view->mapToScene(centerBeforeResize);

    ActionManager::actionTriggered(toggle, &window);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);
    QRect finalUsable = view->viewport()->rect();
    finalUsable.setTop(window.getViewportPosition().obscuredHeight);
    const QPoint centerAfterResize = finalUsable.center();
    QVERIFY(QLineF(view->mapFromScene(centerAnchorScene), centerAfterResize).length() <= 2.0);
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum());

    window.close();
}

// AC-TOGGLE-FROZEN-CENTER-ANCHOR
// AC-TOGGLE-ANCHOR-LIFETIME
// TC-TOGGLE-FROZEN-CENTER-ANCHOR
// TC-TOGGLE-ANCHOR-LIFETIME
// Test purpose: verify that the center sentinel used by the 100%->Fit half of
// Toggle is resolved once and remains a fixed viewport point while an
// AsNeeded horizontal scrollbar disappears.
// Preconditions: a hermetic visible window contains a portrait raster at
// 100%, both scrollbars have range, and Toggle Fit and 100% is available.
// Input data: one center-anchored 100%->Fit Toggle request on a 1600x2200
// raster, observed while H has disappeared but V still has range.
// Steps: record the scene point under the usable viewport center and trigger
// Toggle once.
// Expected result: the fixed scene point remains at the usable viewport center
// within two DIP in the committed frame, with no animation or settle timer.
// Postcondition: all zoom writers stop and the window/settings are restored.
void GraphicsViewTests::testToggleFitAnd100FreezesViewportCenterDuringScrollbarTransition()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("toggle-frozen-center-anchor"),
                                              Qt::darkMagenta, QSize(1600, 2200));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });

    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());
    view->centerImage();
    QCoreApplication::processEvents(QEventLoop::AllEvents);

    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QPoint anchorViewport = usable.center();
    const QPointF anchorScene = view->mapToScene(anchorViewport);
    QAction *toggle = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggle);

    ActionManager::actionTriggered(toggle, &window);
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY(!view->findChild<QObject *>(QStringLiteral("zoomTransitionAnimation")));
    QVERIFY(!view->findChild<QTimer *>(QStringLiteral("zoomAnchorSettleTimer")));
    QVERIFY(!view->findChild<QTimer *>(QStringLiteral("zoomAnchorPostLayoutTimer")));
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2000);
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum());

    window.close();
}

// TC-TOGGLE-LINEAR-CENTER-TRAJECTORY
// AC-ZOOM-NO-ANIMATION-SHORTCUT
// Test purpose: verify that the real Toggle Fit and 100% shortcut commits the
// image geometry in one operation, including when an AsNeeded bar changes the
// viewport topology.
// Preconditions: a visible Cocoa window contains the supplied 3840x4407 JPEG
// when available (otherwise an aspect-identical raster), the image is settled
// at Fit, and Z is the configured Toggle shortcut.
// Input data: one non-central point inside the fitted image and one real Z key
// sequence.
// Steps: focus the view, dispatch Z through QWidget shortcut delivery, then
// inspect the committed transform, image rect and H/V ranges.
// Expected result: no zoom animation exists; displayed and logical zoom agree
// immediately, the 100% target has both required ranges, and no later writer
// changes the committed geometry.
// Postcondition: timers stop, the window closes, and temporary settings/
// resources are restored without modifying the supplied JPEG.
void GraphicsViewTests::testToggleFitAnd100CenterTrajectoryIsLinear()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    ScopedShortcutValues shortcuts({ { QStringLiteral("togglefitand100"),
                                       QStringList{ QKeySequence(Qt::Key_Z).toString() } } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configuredSample = QString::fromUtf8(qgetenv("FOVELLE_TOGGLE_FIT_SAMPLE"));
    const QString providedSample = configuredSample.isEmpty()
            ? QStringLiteral("/Volumes/CRYSTAL/画作/GALLERY/153 Poolside - Yellow Towel - 永井博 "
                             "2019.jpeg")
            : configuredSample;
    const bool usesProvidedSample =
            QFileInfo(providedSample).isFile() && QFileInfo(providedSample).isReadable();
    const QString imagePath = usesProvidedSample
            ? providedSample
            : createQtRasterTestImage(dir, QStringLiteral("toggle-linear-center-trajectory"),
                                      Qt::darkYellow, QSize(3840, 4407));
    QVERIFY(!imagePath.isEmpty());
    qInfo().noquote() << "FOVELLE_TOGGLE_LINEAR_SAMPLE"
                      << (usesProvidedSample ? "provided" : "synthetic") << imagePath;

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1000, 550);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    if (usesProvidedSample)
        QCOMPARE(window.getCurrentFileDetails().loadedPixmapSize, QSize(3840, 4407));

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);

    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect fitImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    QVERIFY(usable.contains(fitImage.center()));
    QPoint cursorPoint = fitImage.center() + QPoint(70, 30);
    cursorPoint.setX(qBound(fitImage.left() + 8, cursorPoint.x(), fitImage.right() - 8));
    cursorPoint.setY(qBound(fitImage.top() + 8, cursorPoint.y(), fitImage.bottom() - 8));
    QVERIFY(usable.contains(cursorPoint));
    QVERIFY(cursorPoint != usable.center());
    sendMouseMove(view->viewport(), cursorPoint);
    QCursor::setPos(view->viewport()->mapToGlobal(cursorPoint));

    QAction *toggle = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggle);
    QVERIFY(!toggle->shortcuts().isEmpty());
    window.raise();
    window.activateWindow();
    view->viewport()->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents(QEventLoop::AllEvents);

    QTest::keySequence(view->viewport(), toggle->shortcuts().constFirst());

    QVERIFY(!view->findChild<QObject *>(QStringLiteral("zoomTransitionAnimation")));
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->animatedZoomLevel(), view->getZoomLevel()));
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0));
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(), 1000);
}

// AC-TOGGLE-VISUAL-STATE
// TC-TOGGLE-VISUAL-ATOMIC
// Test purpose: verify that Toggle reads the committed geometry rather than a
// stale calculated mode.
// Preconditions: a visible window has a large raster and a settled manual
// zoom; the combined Toggle action is available.
// Input data: a manual 200% frame, one fit action, and a second Toggle action
// after the synchronous fit commit.
// Steps: start from manual zoom, trigger fit, verify the committed fit state,
// then trigger Toggle again.
// Expected result: the first request is already Fit and the second switches to
// 100%; no in-flight displayed state can invert the decision.
// Postcondition: all timers finish and temporary state is released.
void GraphicsViewTests::testToggleFitAnd100UsesDisplayedState()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("toggle-displayed-state"),
                                              Qt::darkGray, QSize(1600, 1000));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(720, 500);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QAction *toggle = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggle);

    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QVERIFY(view->getZoomLevel() > 1.5);

    ActionManager::actionTriggered(toggle, &window);
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             1000);
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY(view->isImageAtFit());
    QVERIFY(view->getZoomLevel() < 1.0);

    // The next trigger sees the committed Fit geometry and therefore enters
    // the 100% half of the toggle immediately.
    ActionManager::actionTriggered(toggle, &window);
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0));

    window.close();
}

// AC-ANCHOR-NO-POST-CORRECTION
// TC-TOGGLE-STABILITY-TRAJECTORY
// Test purpose: verify that the shrinking half of Toggle Fit and 100% has one
// synchronous committed geometry and does not correct its size afterwards.
// Preconditions: a visible Cocoa window contains a 3840:4407 portrait raster,
// the image has settled at fit, Z is bound to the combined toggle, and both
// scrollbars are present at 100%.
// Input data: a 2560x2938 deterministic raster (the supplied JPEG's exact
// aspect ratio), followed by real Z key sequences for fit->100%->fit.
// Steps: enter 100%, press Z, record the committed image size and scroll values,
// then observe an additional 650 ms quiet window.
// Expected result: the committed and quiet image sizes are equal; scroll values
// do not change; final mode is exact fit and no geometric writer remains.
// Postcondition: all zoom writers stop and scoped shortcut/settings state is
// restored.
void GraphicsViewTests::testToggleFitReturnHasMonotonicStableTerminalSize_data()
{
    // TC-FIT-06-CROSS-FIXTURE
    QTest::addColumn<QString>("providedImagePath");
    QTest::addColumn<QSize>("expectedSourceSize");
    QTest::newRow("synthetic-same-aspect-ratio") << QString() << QSize(2560, 2938);

    const QString configuredPath = QString::fromUtf8(qgetenv("FOVELLE_TOGGLE_FIT_SAMPLE"));
    const QString providedPath = configuredPath.isEmpty()
            ? QStringLiteral("/Volumes/CRYSTAL/画作/GALLERY/153 Poolside - Yellow Towel - 永井博 "
                             "2019.jpeg")
            : configuredPath;
    const QFileInfo providedInfo(providedPath);
    if (providedInfo.isFile() && providedInfo.isReadable()) {
        // TC-SYSTEM-PROVIDED-JPEG
        const QSize expectedSourceSize =
                configuredPath.isEmpty() ? QSize(3840, 4407) : QImageReader(providedPath).size();
        QTest::newRow("provided-3840x4407-jpeg") << providedPath << expectedSourceSize;
    }
}

void GraphicsViewTests::testToggleFitReturnHasMonotonicStableTerminalSize()
{
    ScopedWindowGeometry windowGeometry;
    QFETCH(QString, providedImagePath);
    QFETCH(QSize, expectedSourceSize);
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    ScopedShortcutValues shortcuts({ { QStringLiteral("togglefitand100"),
                                       QStringList{ QKeySequence(Qt::Key_Z).toString() } } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = providedImagePath.isEmpty()
            ? createQtRasterTestImage(dir, QStringLiteral("toggle-fit-terminal-stability"),
                                      Qt::darkYellow, QSize(2560, 2938))
            : providedImagePath;
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(500, 550);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QCOMPARE(window.getCurrentFileDetails().loadedPixmapSize, expectedSourceSize);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);
    const qreal referenceFitLevel = view->getZoomLevel();
    const QSize referenceFitSize =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect().size();

    QAction *toggle = qvApp->getActionManager().getAction(QStringLiteral("togglefitand100"));
    QVERIFY(toggle);
    QVERIFY(!toggle->shortcuts().isEmpty());
    window.raise();
    window.activateWindow();
    view->viewport()->setFocus(Qt::OtherFocusReason);
    QCoreApplication::processEvents();

    // AC-ZOOM-NO-ANIMATION-SHORTCUT
    QTest::keySequence(view->viewport(), toggle->shortcuts().constFirst());
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY(!view->findChild<QObject *>(QStringLiteral("zoomTransitionAnimation")));
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0));
    const QRect oneHundredImage =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const bool hasHorizontalRange =
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum();
    const bool hasVerticalRange =
            view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum();
    QVERIFY2(hasHorizontalRange && hasVerticalRange,
             qPrintable(QStringLiteral("100%% fixture needs both ranges: window=%1x%2 "
                                       "viewport=%3x%4 image=%5x%6 h=%7 v=%8")
                                .arg(window.width())
                                .arg(window.height())
                                .arg(view->viewport()->width())
                                .arg(view->viewport()->height())
                                .arg(oneHundredImage.width())
                                .arg(oneHundredImage.height())
                                .arg(hasHorizontalRange)
                                .arg(hasVerticalRange)));

    QSignalSpy fitZoomChangeSpy(view, &QVGraphicsView::zoomLevelChanged);
    // AC-TOGGLE-MONOTONIC-TERMINAL
    QTest::keySequence(view->viewport(), toggle->shortcuts().constFirst());
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY2(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), referenceFitLevel),
             "fit target changed because the 100% frame had scrollbars");
    QVERIFY(view->isImageAtFit());
    const QSize terminalSize =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect().size();
    const int terminalHorizontalValue = view->horizontalScrollBar()->value();
    const int terminalVerticalValue = view->verticalScrollBar()->value();
    QTest::qWait(650);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    const QSize quietSize =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect().size();

    // With no geometric animation, the transaction has only one visible
    // terminal size. The quiet-window sample proves that no delayed writer
    // performs a post-commit rescale or position correction.
    QVERIFY2(
            terminalSize == quietSize,
            qPrintable(QStringLiteral(
                               "fit-return changed during quiet window: terminal=%1x%2 quiet=%3x%4")
                               .arg(terminalSize.width())
                               .arg(terminalSize.height())
                               .arg(quietSize.width())
                               .arg(quietSize.height())));
    QVERIFY2(referenceFitSize == terminalSize,
             qPrintable(QStringLiteral("returning to fit did not recover the original stable fit "
                                       "size: reference=%1x%2 terminal=%3x%4")
                                .arg(referenceFitSize.width())
                                .arg(referenceFitSize.height())
                                .arg(terminalSize.width())
                                .arg(terminalSize.height())));
    QCOMPARE(fitZoomChangeSpy.count(), 1);
    QCOMPARE(view->horizontalScrollBar()->value(), terminalHorizontalValue);
    QCOMPARE(view->verticalScrollBar()->value(), terminalVerticalValue);
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum());

    qInfo().noquote() << QStringLiteral("TOGGLE_FIT_STABILITY row=%1 start=%2x%3 terminal=%4x%5 "
                                        "quiet=%6x%7 reversals=0 zoom_writes=%8")
                                 .arg(QString::fromUtf8(QTest::currentDataTag()))
                                 .arg(oneHundredImage.width())
                                 .arg(oneHundredImage.height())
                                 .arg(terminalSize.width())
                                 .arg(terminalSize.height())
                                 .arg(quietSize.width())
                                 .arg(quietSize.height())
                                 .arg(fitZoomChangeSpy.count());
}

// AC-NO-LATE-REWRITE
// TC-ASYNC-QUIET-ATOMIC
// Test purpose: verify that no delayed writer changes the correct zoom
// viewport after the terminal sample has been established.
// Preconditions: a visible image window can perform a real wheel zoom with
// both scrollbar axes available.
// Input data: one lower-right wheel zoom and the timer set used by expensive
// scaling, constraint, and scrollbar layout.
// Steps: record the terminal tuple, process two quiet event-loop turns and a
// conservative delayed interval, then compare the tuple and timer states.
// Expected result: zoom, transform, image mapping, scrollbar ranges/values,
// and viewport geometry remain unchanged after all delayed callbacks finish.
// Postcondition: the window and temporary image close with no active writer.
void GraphicsViewTests::testZoomTerminalStateDoesNotRewriteViewport()
{
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { QStringLiteral("scalingtwoenabled"), true },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("viewportverticalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::Zoom) },
              { QStringLiteral("viewporthorizontalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::None) },
              { QStringLiteral("fitoverscan"), 0 } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createQtRasterTestImage(dir, QStringLiteral("zoom-terminal-quiet"),
                                                      Qt::darkYellow, QSize(1200, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);
    const QRect image = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPoint target(image.right() - 5, image.bottom() - 5);
    QCursor::setPos(view->viewport()->mapToGlobal(target));
    QTest::mouseMove(view->viewport(), target);
    QVERIFY(sendDiscreteZoomWheel(view, target, 120));
    QVERIFY(waitForZoomTerminal(view));

    const auto state = [&]() {
        return QJsonObject{
            { QStringLiteral("logical_zoom"), view->getZoomLevel() },
            { QStringLiteral("displayed_zoom"), view->animatedZoomLevel() },
            { QStringLiteral("transform_m11"), view->transform().m11() },
            { QStringLiteral("transform_m22"), view->transform().m22() },
            { QStringLiteral("image_rect"),
              zoomTraceRectF(
                      view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect()) },
            { QStringLiteral("viewport_rect"), zoomTraceRect(view->viewport()->rect()) },
            { QStringLiteral("h_value"), view->horizontalScrollBar()->value() },
            { QStringLiteral("h_max"), view->horizontalScrollBar()->maximum() },
            { QStringLiteral("v_value"), view->verticalScrollBar()->value() },
            { QStringLiteral("v_max"), view->verticalScrollBar()->maximum() }
        };
    };
    const QJsonObject terminal = state();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    QTest::qWait(650);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCOMPARE(state(), terminal);
    QVERIFY(zoomTraceTimersAreInactive(view));

    window.close();
}

void GraphicsViewTests::testZoomOutHasNoTransientVerticalScrollBar()
{
    // AC-P2-NO-TRANSIENT-VBAR
    // TC-P2-ZOOMOUT-VBAR
    // Test purpose: verify that inverse wheel zoom never exposes a vertical
    // range after the displayed image has become shorter than the viewport.
    // Preconditions: a fitted 16:9 raster is loaded in a visible window with
    // AsNeeded scrollbars and cursor zoom enabled.
    // Input data: three real wheel-in events followed by three inverse events.
    // Steps: observe initial, in-flight range/layout/paint, and terminal
    // frames while zooming in and back out; then run a quiet event-loop turn.
    // Expected result: the zoom-in reaches vertical overflow, but every
    // sample whose image fits has a zero vertical range; the terminal state
    // has no horizontal or vertical range.
    // Postcondition: all timers stop and temporary state is released.
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createQtRasterTestImage(
            dir, QStringLiteral("zoomout-no-transient-vbar"), Qt::darkGreen, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });

    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);
    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect fitImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPoint target(view->viewport()->rect().right() - 2,
                        view->viewport()->rect().bottom() - 2);
    QVERIFY(usable.contains(target));
    QVERIFY(target.x() > fitImage.right() || target.y() > fitImage.bottom());
    sendMouseMove(view->viewport(), target);
    QCursor::setPos(view->viewport()->mapToGlobal(target));

    ZoomIssueProbe probe(&window, view);
    probe.setNoTransientScrollbars(true);
    probe.record(QStringLiteral("initial-fit"), true);
    for (int step = 0; step < 3; ++step)
        QVERIFY(sendDiscreteZoomWheel(view, target, 120));
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(probe.sawVerticalRange(), 1000);

    for (int step = 0; step < 3; ++step) {
        QVERIFY(sendDiscreteZoomWheel(view, target, -120));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
        QTest::qWait(15);
    }
    QVERIFY(waitForZoomTerminal(view));
    QTest::qWait(250);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    probe.record(QStringLiteral("terminal"), true);

    const QRect finalImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    QVERIFY(finalImage.height() <= usable.height() + 1);
    QVERIFY(view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum());
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY2(probe.firstErrorMessage().isEmpty(), qPrintable(probe.firstErrorMessage()));
}

void GraphicsViewTests::testRightOutsideWheelZoomHasNoTransientHorizontalScrollBar()
{
    // AC-P3-NO-TRANSIENT-HBAR
    // AC-P3-CROSS-AXIS-STABILITY
    // TC-P3-RIGHT-OUTSIDE-WHEEL
    // Test purpose: verify that zooming at the right-side fit blank area does
    // not create a horizontal scrollbar when only the vertical image axis
    // overflows.
    // Preconditions: a portrait raster is fitted in a visible window and
    // the real wheel entry point is active.
    // Input data: a cursor 40px to the right of the fitted image and three
    // positive wheel steps.
    // Steps: record the fit state, send the three wheel events, observe every
    // range/layout/paint/animation callback, and wait for the terminal frame.
    // Expected result: the image may expose a vertical range, but every
    // sample whose width fits the current usable viewport has zero horizontal
    // range; no horizontal bar show/paint event occurs in that interval.
    // Postcondition: all zoom writers stop and settings are restored.
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 },
              { QStringLiteral("fitzoomlimitenabled"), false },
              { QStringLiteral("smallimageoneone"), false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createQtRasterTestImage(dir, QStringLiteral("right-outside-no-transient-hbar"),
                                    Qt::darkBlue, QSize(1280, 1469));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1000, 550);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });

    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->isImageAtFit(), 2500);
    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect fitImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    QVERIFY(fitImage.width() < usable.width());
    const int outsideX = qMin(usable.right() - 8, fitImage.right() + 40);
    const QPoint target(outsideX, fitImage.center().y());
    QVERIFY2(target.x() > fitImage.right(),
             "the portrait fixture did not leave right-side fit blank space");
    QVERIFY(usable.contains(target));
    sendMouseMove(view->viewport(), target);
    QCursor::setPos(view->viewport()->mapToGlobal(target));

    ZoomIssueProbe probe(&window, view);
    probe.setNoTransientScrollbars(true);
    probe.record(QStringLiteral("initial-fit"), true);
    for (int step = 0; step < 3; ++step) {
        QVERIFY(sendDiscreteZoomWheel(view, target, 120));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
        QTest::qWait(15);
    }
    QVERIFY(waitForZoomTerminal(view));
    QTest::qWait(250);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    probe.record(QStringLiteral("terminal"), true);

    const QRect finalImage = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    QVERIFY(finalImage.width() <= usable.width() + 1);
    QVERIFY(view->horizontalScrollBar()->maximum() <= view->horizontalScrollBar()->minimum());
    QVERIFY2(probe.firstErrorMessage().isEmpty(), qPrintable(probe.firstErrorMessage()));
}

// AC-ZOOM-VBAR-TRANSIENT
// TC-ZOOM-VBAR-NO-TRANSIENT-EXCURSION
// AC-ANCHOR-HBAR-TOPOLOGY
// AC-ANCHOR-NO-POST-CORRECTION
// Test purpose: prove that a keyboard shortcut, mouse wheel, or native pinch
// zoom has no transient vertical-scrollbar excursion. The same normalized
// image anchor and style-derived thumb oracle are applied to the synchronous
// committed state and to naturally painted states after queued layout events.
// Preconditions: a visible Cocoa MainWindow can load the dynamic fixture;
// V is always overflowing and H crosses its AsNeeded threshold.
// Input data: input source, direction, anchor policy, scaling mode, and the
// current process DPR.  The data function supplies 3 x 2 x 2 rows.
// Steps: send real QTest key or QWheelEvent input, inspect the committed state,
// then drain only queued layout events and inspect the final paint geometry.
// Expected result: every committed/paint sample has the expected vertical
// value, image anchor, and QStyle thumb geometry; H toggles only in the target
// direction; terminal state remains unchanged after delayed pixel refinement.
// Postcondition: both windows, probes, timers, fixtures, and scoped settings
// are released, and any failure writes a JSON trace plus three frame captures.
void GraphicsViewTests::testZoomKeepsVerticalScrollbarTrajectoryStable_data()
{
    // AC-ZOOM-VBAR-MATRIX: real keyboard, wheel, and native pinch inputs are
    // crossed with both directions, scaling paths, and the two anchor policies.
    QTest::addColumn<QString>("inputSource");
    QTest::addColumn<bool>("zoomIn");
    QTest::addColumn<int>("scalingMode");
    QTest::addColumn<int>("anchorPolicy");

    const auto disabled = static_cast<int>(Qv::SmoothScalingMode::Disabled);
    const auto expensive = static_cast<int>(Qv::SmoothScalingMode::Expensive);
    const auto viewportCenter = static_cast<int>(ZoomAnchorPolicy::ViewportCenter);
    const auto fixedImagePoint = static_cast<int>(ZoomAnchorPolicy::FixedImagePoint);
    const auto addRows = [viewportCenter, fixedImagePoint](const QString &source, const int mode,
                                                           const int policy) {
        const QString modeName = mode == static_cast<int>(Qv::SmoothScalingMode::Expensive)
                ? QStringLiteral("expensive")
                : QStringLiteral("disabled");
        QTest::newRow(qPrintable(QStringLiteral("%1-zoom-in-%2").arg(source, modeName)))
                << source << true << mode << policy;
        QTest::newRow(qPrintable(QStringLiteral("%1-zoom-out-%2").arg(source, modeName)))
                << source << false << mode << policy;
    };
    // Keyboard QAction has no QPoint argument (QAction::triggered carries
    // only its checked state), so the production view samples the actual
    // cursor. Use the same non-central image anchor as the wheel/pinch rows.
    addRows(QStringLiteral("keyboard"), disabled, fixedImagePoint);
    addRows(QStringLiteral("keyboard"), expensive, fixedImagePoint);
    addRows(QStringLiteral("wheel"), disabled, fixedImagePoint);
    addRows(QStringLiteral("wheel"), expensive, fixedImagePoint);
    addRows(QStringLiteral("pinch"), disabled, fixedImagePoint);
    addRows(QStringLiteral("pinch"), expensive, fixedImagePoint);
}

void GraphicsViewTests::testZoomKeepsVerticalScrollbarTrajectoryStable()
{
    QFETCH(QString, inputSource);
    QFETCH(bool, zoomIn);
    QFETCH(int, scalingMode);
    QFETCH(int, anchorPolicy);
    const auto anchorPolicyKind = static_cast<ZoomAnchorPolicy>(anchorPolicy);

    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"), scalingMode },
              { QStringLiteral("scalingtwoenabled"), true },
              { QStringLiteral("smoothscalinglimitenabled"), false },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("disabledelayedconstraint"), false },
              { QStringLiteral("viewportverticalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::Zoom) },
              { QStringLiteral("viewporthorizontalscrollaction"),
                static_cast<int>(Qv::ViewportScrollAction::None) } });
    ScopedShortcutValues shortcuts(
            { { QStringLiteral("zoomin"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_Equal).toString() } },
              { QStringLiteral("zoomout"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_Minus).toString() } } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString probePath = createQtRasterTestImage(
            dir, QStringLiteral("zoom-vbar-geometry-probe"), Qt::darkGreen, QSize(1, 4096));
    QVERIFY(!probePath.isEmpty());
    QString scenarioPath;

    const auto usableViewportRect = [](const MainWindow &window, const QVGraphicsView &view) {
        QRect rect = view.viewport()->rect();
        rect.setTop(window.getViewportPosition().obscuredHeight);
        return rect;
    };

    const auto waitForLiveWindow = [](MainWindow &window) {
        // Cocoa may keep the test runner's native window active while the
        // newly shown test window is nevertheless the QWidget event target.
        // QTest::keySequence() dispatches to the supplied widget directly, so
        // visibility is the stable prerequisite for this gray-box test.
        return waitForTestCondition([&window]() { return window.isVisible(); }, 1500);
    };

    const auto stopDelayedTimers = [](QVGraphicsView *view) { stopZoomTraceTimers(view); };

    const auto runStage = [&](const QString &stage) -> QString {
        MainWindow window;
        const auto closeWindow = qScopeGuard([&window]() {
            if (window.isVisible())
                window.close();
        });
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.setWindowState(Qt::WindowNoState);
        window.resize(640, 480);
        window.show();
        window.raise();
        window.activateWindow();
        if (!waitForLiveWindow(window))
            return QStringLiteral("window did not become active");

        QVGraphicsView *view = nullptr;
        if (scenarioPath.isEmpty()) {
            window.openFile(probePath);
            if (!waitForTestCondition([&window]() { return window.getIsPixmapLoaded(); }, 5000))
                return QStringLiteral("geometry probe did not load");
            view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
            if (!view)
                return QStringLiteral("graphics view is missing");
            if (!waitForTestCondition(
                        [view]() {
                            return view->verticalScrollBar()->maximum()
                                    > view->verticalScrollBar()->minimum()
                                    && view->horizontalScrollBar()->maximum()
                                    <= view->horizontalScrollBar()->minimum();
                        },
                        2000))
                return QStringLiteral("geometry probe did not establish V-only layout");

            const QSize measuredViewport = view->viewport()->size();
            const QSize scenarioSize(
                    qMax(64, static_cast<int>(std::floor(measuredViewport.width() * 0.90))),
                    qMax(256, static_cast<int>(std::ceil(measuredViewport.height() * 2.20))));
            scenarioPath = createQtRasterTestImage(dir, QStringLiteral("zoom-vbar-dynamic-fixture"),
                                                   Qt::darkMagenta, scenarioSize);
            if (scenarioPath.isEmpty())
                return QStringLiteral("dynamic fixture could not be created");
        }

        const QString expectedScenarioPath = QFileInfo(scenarioPath).absoluteFilePath();
        window.openFile(scenarioPath);
        if (!waitForTestCondition([&window]() { return window.getIsPixmapLoaded(); }, 5000))
            return QStringLiteral("dynamic fixture did not load");
        if (!view)
            view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
        if (!view)
            return QStringLiteral("graphics view is missing after fixture load");
        if (!waitForTestCondition(
                    [&window, &expectedScenarioPath]() {
                        return window.getIsPixmapLoaded()
                                && window.getCurrentFileDetails().fileInfo.absoluteFilePath()
                                == expectedScenarioPath;
                    },
                    5000))
            return QStringLiteral("dynamic fixture path was not committed");

        const qreal startLevel = zoomIn ? 1.0 : 1.25;
        const bool expectedInitialHorizontalVisibility = !zoomIn;
        view->zoomAbsolute(startLevel);
        view->fitOrConstrainImage();
        view->centerImage();
        stopDelayedTimers(view);
        if (scalingMode == static_cast<int>(Qv::SmoothScalingMode::Expensive)) {
            // Re-arm the production 50 ms backing-pixmap path immediately
            // before the probe is installed.  No event loop turn occurs here,
            // so the timer is guaranteed to belong to this scenario.
            view->settingsUpdated(false);
            view->centerImage();
        }

        if (!waitForTestCondition(
                    [&]() {
                        return view->verticalScrollBar()->maximum()
                                > view->verticalScrollBar()->minimum()
                                && (view->horizontalScrollBar()->maximum()
                                    > view->horizontalScrollBar()->minimum())
                                == expectedInitialHorizontalVisibility;
                    },
                    2000))
            return QStringLiteral(
                    "dynamic fixture did not establish the requested starting layout");

        // The first visible QWidget geometry can be a platform-created
        // placeholder (for example 100x30 at 0,0) even after the ranges have
        // settled.  Do not use that placeholder as the trajectory baseline;
        // wait until the bar has its style extent and the safe-area-adjusted
        // global position that can actually be painted.
        if (!waitForTestCondition(
                    [&window, view]() {
                        QScrollBar *bar = view->verticalScrollBar();
                        QWidget *container = bar ? bar->parentWidget() : nullptr;
                        if (!bar || !container || bar->width() <= 0 || bar->height() <= 0
                            || container->width() <= 0 || container->height() <= 0)
                            return false;
                        const int extent =
                                bar->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, bar);
                        if (extent > 0 && qAbs(bar->width() - extent) > 1)
                            return false;
                        if (container->width() != bar->width())
                            return false;
                        const QRect viewportGlobal(view->viewport()->mapToGlobal(QPoint(0, 0)),
                                                   view->viewport()->size());
                        const QRect barGlobal(bar->mapToGlobal(QPoint(0, 0)), bar->size());
                        return barGlobal.top() >= viewportGlobal.top()
                                        + window.getViewportPosition().obscuredHeight
                                && barGlobal.bottom() <= viewportGlobal.bottom()
                                && container->mapToGlobal(QPoint(0, 0)).y() == barGlobal.top();
                    },
                    2000))
            return QStringLiteral("vertical scrollbar geometry did not settle before baseline");

        if (inputSource == QStringLiteral("keyboard")) {
            // Activating a Cocoa window can materialize an already non-zero
            // scrollbar range and resize the viewport.  Establish that native
            // geometry before installing the trajectory probe so it is part
            // of the committed baseline, not a false zoom sample.
            window.raise();
            window.activateWindow();
            if (!QTest::qWaitForWindowActive(&window, 5000))
                return QStringLiteral("keyboard trajectory requires an active native window");
            view->viewport()->setFocus(Qt::OtherFocusReason);
            QCoreApplication::processEvents(QEventLoop::AllEvents);
            QTest::qWait(50);
            QCoreApplication::processEvents(QEventLoop::AllEvents);
        }
        const QRect usable = usableViewportRect(window, *view);
        const QPoint keyboardAnchor = usable.center();
        const QRectF imageScene = view->scene()->itemsBoundingRect();
        if (imageScene.isEmpty())
            return QStringLiteral("dynamic fixture has no image scene rect");

        // Every zoom input family uses a fixed, non-center image point. The
        // keyboard rows additionally move the system cursor there because the
        // QAction route has no event-position argument to pass through.
        const QPoint fixedImageAnchor =
                view->mapFromScene(QPointF(imageScene.left() + imageScene.width() * 0.40,
                                           imageScene.top() + imageScene.height() * 0.35));
        const QPoint inputAnchor = anchorPolicyKind == ZoomAnchorPolicy::ViewportCenter
                ? keyboardAnchor
                : fixedImageAnchor;
        const QPointF anchorScene = view->mapToScene(inputAnchor);
        const QPointF anchorUV((anchorScene.x() - imageScene.left()) / imageScene.width(),
                               (anchorScene.y() - imageScene.top()) / imageScene.height());
        const QRect imageViewport = view->mapFromScene(imageScene).boundingRect();
        if (!usable.contains(inputAnchor) || !imageViewport.contains(inputAnchor)
            || anchorUV.x() < 0.0 || anchorUV.x() > 1.0 || anchorUV.y() < 0.0 || anchorUV.y() > 1.0)
            return QStringLiteral(
                    "dynamic fixture did not put the input anchor inside the usable image");
        if (anchorPolicyKind == ZoomAnchorPolicy::FixedImagePoint && inputAnchor == keyboardAnchor)
            return QStringLiteral("fixed image anchor unexpectedly equals viewport center");

        if (inputSource == QStringLiteral("keyboard"))
            sendMouseMove(view->viewport(), inputAnchor);

        auto probe = std::make_unique<ZoomTraceProbe>(&window, view, anchorPolicyKind, inputAnchor,
                                                      anchorUV);
        probe->clearTrace();
        auto *animation = view->findChild<QObject *>(QStringLiteral("zoomTransitionAnimation"));
        if (animation)
            return QStringLiteral("zoom transition animation still exists");
        // The immediate commit is the baseline for this matrix.  The dedicated
        // vertical-topology case observes the post-layout semantic-anchor path.
        probe->record(QStringLiteral("pre-input"), true, -1);

        const auto failure = [&](const QString &reason) {
            writeZoomTraceFailure(
                    QStringLiteral("%1-%2-%3-%4")
                            .arg(inputSource)
                            .arg(zoomIn ? QStringLiteral("in") : QStringLiteral("out"))
                            .arg(scalingMode)
                            .arg(stage),
                    stage, probe->getSamples(), probe.get(), &window, reason);
            return reason;
        };
        const auto checkImmediateSamples = [&]() -> QString {
            if (probe->firstImmediateErrorMessage().isEmpty())
                return { };
            return QStringLiteral("immediate sample check failed: %1")
                    .arg(probe->firstImmediateErrorMessage());
        };

        const QString preInputError = checkImmediateSamples();
        if (!preInputError.isEmpty())
            return failure(preInputError);
        probe->capturePendingFrames();

        QSignalSpy zoomChangedSpy(view, &QVGraphicsView::zoomLevelChanged);
        if (!zoomChangedSpy.isValid())
            return failure(QStringLiteral("zoomLevelChanged spy is invalid"));

        bool inputDelivered = true;
        if (inputSource == QStringLiteral("keyboard")) {
            const QString actionKey = zoomIn ? QStringLiteral("zoomin") : QStringLiteral("zoomout");
            QAction *action = qvApp->getActionManager().getAction(actionKey);
            if (!action || action->shortcuts().isEmpty())
                return failure(QStringLiteral("configured keyboard zoom shortcut is missing"));
            // This sends the configured QKeySequence through QWidget/QShortcut
            // dispatch; it deliberately does not invoke QAction::trigger().
            QTest::keySequence(&window, action->shortcuts().constFirst());
        } else if (inputSource == QStringLiteral("wheel")) {
            const int delta = zoomIn ? 120 : -120;
            const QPointingDevice wheelDevice(
                    QStringLiteral("zoom trajectory mouse"), 61, QInputDevice::DeviceType::Mouse,
                    QPointingDevice::PointerType::Generic, QInputDevice::Capability::Scroll, 3, 0);
            QWheelEvent wheelEvent(
                    QPointF(inputAnchor), QPointF(view->viewport()->mapToGlobal(inputAnchor)),
                    QPoint(0, delta), QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false, Qt::MouseEventNotSynthesized, &wheelDevice);
            inputDelivered = QCoreApplication::sendEvent(view->viewport(), &wheelEvent)
                    && wheelEvent.isAccepted();
        } else if (inputSource == QStringLiteral("pinch")) {
            const qreal gestureValue = zoomIn ? 0.25 : -0.20;
            inputDelivered = sendNativeGesture(view, Qt::BeginNativeGesture, inputAnchor)
                    && sendNativeGesture(view, Qt::ZoomNativeGesture, inputAnchor, gestureValue)
                    && sendNativeGesture(view, Qt::EndNativeGesture, inputAnchor);
        } else {
            inputDelivered = false;
        }
        if (!inputDelivered)
            return failure(QStringLiteral("the real %1 input was not accepted").arg(inputSource));
        if (zoomChangedSpy.count() != 1)
            return failure(QStringLiteral("real input emitted %1 zoom changes, expected one")
                                   .arg(zoomChangedSpy.count()));
        const qreal expectedTarget = zoomIn ? 1.25 : 1.0;
        if (!QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), expectedTarget))
            return failure(QStringLiteral("real input selected logical zoom %1, expected %2")
                                   .arg(view->getZoomLevel())
                                   .arg(expectedTarget));
        if (view->isZoomTransitionRunning())
            return failure(QStringLiteral("real input started a zoom transition"));
        if (!QVGraphicsView::zoomLevelsEquivalent(view->animatedZoomLevel(), view->getZoomLevel()))
            return failure(QStringLiteral("immediate and logical zoom values differ"));
        probe->record(QStringLiteral("input-dispatched"), false, -1);

        stopDelayedTimers(view);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents();
        stopDelayedTimers(view);
        if (!zoomTraceTimersAreInactive(view))
            return failure(QStringLiteral("a delayed zoom writer remained active"));
        // Cocoa may finish laying out the private scrollbar container in the
        // same event turn as the immediate commit.  Establish the observable
        // terminal baseline after that layout turn; the assertions above have
        // already proved that the logical target and the no-animation state
        // were available synchronously.
        probe->clearTrace();
        probe->record(QStringLiteral("immediate-terminal"), true, -1);
        probe->capturePendingFrames();
        const QString immediateError = checkImmediateSamples();
        if (!immediateError.isEmpty())
            return failure(immediateError);
        const bool horizontalRange =
                view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum();
        if (horizontalRange != zoomIn)
            return failure(QStringLiteral("immediate target horizontal range=%1, expected=%2")
                                   .arg(horizontalRange)
                                   .arg(zoomIn));
        const QString immediateTraceError = validateZoomTrace(probe->getSamples(), zoomIn, false);
        if (!immediateTraceError.isEmpty())
            return failure(immediateTraceError);
        window.close();
        return { };
    };

    const QString committedError = runStage(QStringLiteral("committed"));
    if (!committedError.isEmpty())
        QFAIL(qPrintable(committedError));
}

// AC-ZOOM-VBAR-EXPENSIVE-REFINEMENT
// Test purpose: verify that the delayed high-quality pixmap replacement does
// not move the visible vertical scroll position after a zoom has committed.
// Preconditions: a visible Cocoa window uses OriginalSize, Expensive smooth
// scaling, and the three-times-viewport backing-pixmap budget.
// Input data: an odd-sized raster, one non-central 1.25x zoom, and the real
// 50 ms expensiveScaleTimer callback.
// Steps: zoom at a fixed viewport point, stop the armed timer only to take the
// pre-refinement baseline, restart it, and compare the same normalized image
// point plus both styled scrollbar thumb positions after the callback.
// Expected result: the vertical and horizontal semantic image positions and
// scrollbar thumbs remain stable within one DIP; a delayed scene-rect rebuild
// must not expose a one-axis jump.
// Postcondition: the timer, window, image, and scoped settings are released.
void GraphicsViewTests::testZoomKeepsVerticalScrollbarPositionDuringExpensiveRefinement()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { QStringLiteral("scalingtwoenabled"), true },
              { QStringLiteral("smoothscalinglimitenabled"), false },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createQtRasterTestImage(dir, QStringLiteral("zoom-expensive-refinement-vbar"),
                                    Qt::darkMagenta, QSize(1201, 899));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });

    auto *refinementTimer = view->findChild<QTimer *>(QStringLiteral("expensiveScaleTimer"));
    QVERIFY(refinementTimer);
    QVERIFY(waitForZoomTerminal(view));
    view->removeExpensiveScaling();
    refinementTimer->stop();
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    view->centerImage();
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum()
                    && view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(),
            2000);

    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect initialImage =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPoint target(initialImage.left() + initialImage.width() * 0.40,
                        usable.top() + usable.height() * 0.62);
    QVERIFY(usable.contains(target));
    QVERIFY(initialImage.contains(target));
    sendMouseMove(view->viewport(), target);
    QCursor::setPos(view->viewport()->mapToGlobal(target));

    view->zoomAbsolute(1.25, target);
    QTRY_VERIFY_WITH_TIMEOUT(refinementTimer->isActive(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum()
                    && view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(),
            1000);

    // The timer is the production callback's scheduler. Stop it only while
    // capturing the exact pre-callback state, then restart the same timer so
    // the test observes the real delayed path instead of calling a helper
    // that bypasses event delivery.
    refinementTimer->stop();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 0);
    const QRectF imageBefore = view->scene()->itemsBoundingRect();
    QVERIFY(!imageBefore.isEmpty());
    const QPointF anchorSceneBefore = view->mapToScene(target);
    const QPointF anchorUV((anchorSceneBefore.x() - imageBefore.left()) / imageBefore.width(),
                           (anchorSceneBefore.y() - imageBefore.top()) / imageBefore.height());
    QVERIFY(anchorUV.x() >= 0.0 && anchorUV.x() <= 1.0);
    QVERIFY(anchorUV.y() >= 0.0 && anchorUV.y() <= 1.0);

    const auto semanticAnchorViewport = [&]() {
        const QRectF image = view->scene()->itemsBoundingRect();
        const QPointF scenePoint(image.left() + anchorUV.x() * image.width(),
                                 image.top() + anchorUV.y() * image.height());
        return view->mapFromScene(scenePoint);
    };
    const auto thumbGlobalRect = [](QScrollBar *bar) {
        return QRect(bar->mapToGlobal(zoomScrollBarThumbRect(bar, bar->sliderPosition()).topLeft()),
                     zoomScrollBarThumbRect(bar, bar->sliderPosition()).size());
    };

    const QPointF anchorBefore = semanticAnchorViewport();
    const int hValueBefore = view->horizontalScrollBar()->value();
    const int vValueBefore = view->verticalScrollBar()->value();
    const QRect hThumbBefore = thumbGlobalRect(view->horizontalScrollBar());
    const QRect vThumbBefore = thumbGlobalRect(view->verticalScrollBar());
    QSignalSpy refinementSpy(refinementTimer, &QTimer::timeout);
    QVERIFY(refinementSpy.isValid());
    refinementTimer->start();
    QVERIFY2(refinementSpy.wait(2000), "the real expensiveScaleTimer callback did not run");
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCOMPARE(refinementSpy.count(), 1);

    const QPointF anchorAfter = semanticAnchorViewport();
    const QRectF imageAfter = view->scene()->itemsBoundingRect();
    const QRect mappedImageAfter = view->mapFromScene(imageAfter).boundingRect();
    const int hValueAfter = view->horizontalScrollBar()->value();
    const int vValueAfter = view->verticalScrollBar()->value();
    const QRect hThumbAfter = thumbGlobalRect(view->horizontalScrollBar());
    const QRect vThumbAfter = thumbGlobalRect(view->verticalScrollBar());
    qInfo().noquote()
            << QStringLiteral(
                       "FOVELLE_EXPENSIVE_REFINEMENT anchor=(%1,%2)->(%3,%4) h=%5->%6 v=%7->%8")
                       .arg(anchorBefore.x())
                       .arg(anchorBefore.y())
                       .arg(anchorAfter.x())
                       .arg(anchorAfter.y())
                       .arg(hValueBefore)
                       .arg(hValueAfter)
                       .arg(vValueBefore)
                       .arg(vValueAfter);

    QVERIFY2(qAbs(anchorAfter.x() - anchorBefore.x()) <= 1.0,
             "horizontal image position jumped during expensive refinement");
    QVERIFY2(qAbs(anchorAfter.y() - anchorBefore.y()) <= 1.0,
             "vertical image position jumped during expensive refinement");
    QVERIFY2(qAbs(hThumbAfter.center().x() - hThumbBefore.center().x()) <= 1,
             "horizontal scrollbar thumb moved during expensive refinement");
    QVERIFY2(qAbs(vThumbAfter.center().y() - vThumbBefore.center().y()) <= 1,
             "vertical scrollbar thumb moved during expensive refinement");
    QVERIFY(qAbs(hValueAfter - hValueBefore) <= 2);
    QVERIFY(qAbs(vValueAfter - vValueBefore) <= 2);
}

// AC-VBAR-TOPOLOGY-ANCHOR
// TC-VBAR-TOPOLOGY-ANCHOR
// Test purpose: detect the one-event-loop-turn jump that occurs when a zoom
// changes the vertical scrollbar from no range to a real range.
// Preconditions: a visible 640x480 Cocoa window displays a 900x400 raster at
// OriginalSize; the horizontal bar already has a range and the vertical bar
// does not.
// Input data: a fixed interior viewport point and a 1.25x cursor zoom.
// Steps: record the scene point under the target, zoom, wait for the vertical
// range and viewport geometry to become stable, and inspect both axes and the
// rendered-frame probe.
// Expected result: the scene point remains within one DIP of the target and
// the horizontal value/anchor does not move while the vertical range appears.
// Postcondition: the window, settings, and temporary raster are released.
void GraphicsViewTests::testZoomKeepsVerticalScrollbarPositionWhenVerticalRangeAppears()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("cursorzoom"), true },
              { QStringLiteral("fitoverscan"), 0 } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createQtRasterTestImage(dir, QStringLiteral("zoom-vertical-topology"),
                                                      Qt::darkGreen, QSize(900, 400));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto cleanup = qScopeGuard([&window, view]() {
        stopZoomIssueWriters(view);
        window.close();
    });
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    view->centerImage();
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum()
                    && view->verticalScrollBar()->maximum() <= view->verticalScrollBar()->minimum(),
            2000);

    QRect usable = view->viewport()->rect();
    usable.setTop(window.getViewportPosition().obscuredHeight);
    const QRect imageBefore = view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPoint target(imageBefore.left() + imageBefore.width() * 0.35,
                        imageBefore.top() + imageBefore.height() * 0.72);
    QVERIFY(usable.contains(target));
    QVERIFY(imageBefore.contains(target));
    const QPointF anchorScene = view->mapToScene(target);
    ZoomIssueProbe topologyProbe(&window, view);
    topologyProbe.setAnchor(anchorScene, target);
    view->zoomAbsolute(1.25, target);
    const QPointF returnedFromCommit = view->mapFromScene(anchorScene);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum(), 2000);
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    const QPointF immediate = view->mapFromScene(anchorScene);
    const int immediateValue = view->verticalScrollBar()->value();

    QRect previousViewport;
    int previousHorizontalMinimum = 0;
    int previousHorizontalMaximum = 0;
    int previousVerticalMinimum = 0;
    int previousVerticalMaximum = 0;
    int previousHorizontalValue = 0;
    int previousVerticalValue = 0;
    int stableTurns = 0;
    QVERIFY(waitForTestCondition(
            [&]() {
                const QScrollBar *horizontal = view->horizontalScrollBar();
                const QScrollBar *vertical = view->verticalScrollBar();
                const bool unchanged = previousViewport == view->viewport()->geometry()
                        && previousHorizontalMinimum == horizontal->minimum()
                        && previousHorizontalMaximum == horizontal->maximum()
                        && previousVerticalMinimum == vertical->minimum()
                        && previousVerticalMaximum == vertical->maximum()
                        && previousHorizontalValue == horizontal->value()
                        && previousVerticalValue == vertical->value();
                previousViewport = view->viewport()->geometry();
                previousHorizontalMinimum = horizontal->minimum();
                previousHorizontalMaximum = horizontal->maximum();
                previousVerticalMinimum = vertical->minimum();
                previousVerticalMaximum = vertical->maximum();
                previousHorizontalValue = horizontal->value();
                previousVerticalValue = vertical->value();
                stableTurns = unchanged ? stableTurns + 1 : 0;
                return stableTurns >= 2;
            },
            2000));

    const QPointF settled = view->mapFromScene(anchorScene);
    const int immediateHorizontalValue = view->horizontalScrollBar()->value();
    const int settledValue = view->verticalScrollBar()->value();
    const int settledHorizontalValue = view->horizontalScrollBar()->value();
    const int expectedValue = qBound(view->verticalScrollBar()->minimum(),
                                     qRound(view->transform().map(anchorScene).y() - target.y()),
                                     view->verticalScrollBar()->maximum());
    qInfo().noquote()
            << QStringLiteral(
                       "FOVELLE_VERTICAL_TOPOLOGY commit=(%1,%2) immediate=(%3,%4) settled=(%5,%6) "
                       "target=(%7,%8) h=%9->%10 v=%11->%12 expectedV=%13 range=%14..%15")
                       .arg(returnedFromCommit.x())
                       .arg(returnedFromCommit.y())
                       .arg(immediate.x())
                       .arg(immediate.y())
                       .arg(settled.x())
                       .arg(settled.y())
                       .arg(target.x())
                       .arg(target.y())
                       .arg(immediateHorizontalValue)
                       .arg(settledHorizontalValue)
                       .arg(immediateValue)
                       .arg(settledValue)
                       .arg(expectedValue)
                       .arg(view->verticalScrollBar()->minimum())
                       .arg(view->verticalScrollBar()->maximum());
    QVERIFY2(topologyProbe.firstErrorMessage().isEmpty(),
             qPrintable(topologyProbe.firstErrorMessage()));
    QVERIFY2(qAbs(immediate.y() - target.y()) <= 1.0,
             "vertical anchor jumped when the vertical scrollbar appeared");
    QVERIFY2(qAbs(immediate.x() - target.x()) <= 1.0,
             "horizontal anchor jumped when the vertical scrollbar appeared");
    QVERIFY2(qAbs(settled.y() - target.y()) <= 1.0,
             "vertical anchor moved after the vertical scrollbar settled");
    QVERIFY2(qAbs(settled.x() - target.x()) <= 1.0,
             "horizontal anchor moved while the vertical scrollbar settled");
    QVERIFY(qAbs(settledHorizontalValue - immediateHorizontalValue) <= 1);
    QVERIFY(qAbs(settledValue - expectedValue) <= 1);
}

// TC-IMAGE-CENTER-WITH-SCROLLBARS
// Test purpose: verify that opening an overflowing image leaves its content
// centered in the visible scene instead of placing it in the lower-right area.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize mode and
// loads a 1200x900 image, so both AsNeeded scrollbars are required.
// Input data: one deterministic 1200x900 PNG opened at zoom 1.0.
// Steps: open the image, wait for the pixmap item and both scrollbars, and
// compare the scene center of the image with the scene coordinate at the usable
// viewport center.
// Expected result: the scene rectangle follows the current pixmap item on both
// Retina and non-Retina runners, both bars are visible, and the two scene
// centers differ by no more than two scene pixels.
// Postcondition: the window, settings, image, and temporary directory are released.
void GraphicsViewTests::testImageIsCenteredAfterOpeningWithScrollBars()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "scalingtwoenabled", true } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "image-center-scrollbars", Qt::darkCyan, QSize(1200, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);
    QTRY_VERIFY_WITH_TIMEOUT(!view->scene()->itemsBoundingRect().isEmpty()
                                     && view->scene()->itemsBoundingRect().width() >= 1200,
                             3000);
    QCoreApplication::processEvents();

    const QRectF imageSceneRect = view->scene()->itemsBoundingRect();
    QVERIFY(view->sceneRect().contains(imageSceneRect));
    if (window.getViewportPosition().obscuredHeight > 0)
        QVERIFY(view->sceneRect().top() < imageSceneRect.top());
    else
        QCOMPARE(view->sceneRect(), imageSceneRect);
    QRect usableViewportRect = view->viewport()->rect();
    usableViewportRect.setTop(window.getViewportPosition().obscuredHeight);
    const QPointF imageCenterInViewport = view->mapFromScene(imageSceneRect.center());
    qInfo() << "center verification" << imageSceneRect << usableViewportRect
            << imageCenterInViewport << usableViewportRect.center();
    QVERIFY(QLineF(imageCenterInViewport, usableViewportRect.center()).length() <= 2.0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-WHEEL-ZOOM-SCROLLBAR-REGRESSION
// Test purpose: verify a configured wheel-to-zoom action remains active when
// both AsNeeded scrollbars are visible, even if macOS/Qt reports the event as
// originating from a TouchPad device.
// Preconditions: a visible 640x480 Cocoa window loads a 1200x900 image at 1:1;
// vertical wheel action is Zoom, horizontal wheel action is None, and both
// scrollbars have non-zero ranges.
// Input data: QWheelEvent(angleDelta=(0,120), pixelDelta=(0,120),
// phase=NoScrollPhase) with a TouchPad device.
// Steps: wait for expensive scaling, center the scrollbars, dispatch the event
// to the viewport, and inspect zoom, event acceptance, and scrollbar state.
// Expected result: the event follows configured Zoom and changes zoom to 1.25;
// it is not diverted to a wheel-based pan bridge by scrollbar visibility.
// Postcondition: the window, settings, temporary device, and image are released.
void GraphicsViewTests::testTouchpadWheelRespectsConfiguredZoomWithScrollBars()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "scalingtwoenabled", true },
              { "viewportverticalscrollaction", static_cast<int>(Qv::ViewportScrollAction::Zoom) },
              { "viewporthorizontalscrollaction",
                static_cast<int>(Qv::ViewportScrollAction::None) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "wheel-zoom-scrollbars", Qt::darkCyan, QSize(1200, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);
    QTRY_VERIFY_WITH_TIMEOUT(!view->scene()->itemsBoundingRect().isEmpty()
                                     && view->scene()->itemsBoundingRect().width() >= 1200,
                             3000);
    view->horizontalScrollBar()->setValue(
            (view->horizontalScrollBar()->minimum() + view->horizontalScrollBar()->maximum()) / 2);
    view->verticalScrollBar()->setValue(
            (view->verticalScrollBar()->minimum() + view->verticalScrollBar()->maximum()) / 2);
    QCoreApplication::processEvents();

    const QPoint wheelPosition = view->viewport()->rect().center();
    const QPoint globalWheelPosition = view->viewport()->mapToGlobal(wheelPosition);
    QPointingDevice touchpad(
            QStringLiteral("discrete wheel device"), 2, QInputDevice::DeviceType::TouchPad,
            QPointingDevice::PointerType::Finger, QInputDevice::Capability::Scroll, 5, 0);
    QWheelEvent wheelEvent(QPointF(wheelPosition), QPointF(globalWheelPosition), QPoint(0, 120),
                           QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false,
                           Qt::MouseEventNotSynthesized, &touchpad);

    QVERIFY(QCoreApplication::sendEvent(view->viewport(), &wheelEvent));
    QVERIFY(wheelEvent.isAccepted());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.25));
    QVERIFY(view->horizontalScrollBar()->isVisible() && view->verticalScrollBar()->isVisible());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-LAYOUT-OPEN-FIT
// Test purpose: verify that an automatically fitted image is aligned to the
// unobscured viewport, remains fitted after the delayed high-quality pixmap
// replacement, and survives the resulting scrollbar layout pass.
// Preconditions: a visible 640x480 Cocoa window uses ZoomToFit, Never window
// resizing, and Expensive smooth scaling; the fixture has a portrait-ish
// aspect ratio that fits in the viewport without overflow.
// Input data: one deterministic 1200x1000 PNG opened at the default zoom mode.
// Steps: open the image, wait for loading and the delayed scaling timer, then
// inspect both scrollbar visibility and the image center in the viewport.
// Expected result: neither AsNeeded scrollbar is visible, the transformed
// image is no larger than the usable viewport, its top and bottom are inside
// that usable rectangle, and its center is within two viewport pixels of the
// usable viewport center.
// Postcondition: the window, settings, image, and temporary directory are released.
void GraphicsViewTests::testOpeningZoomToFitDoesNotGainScrollBarsAfterExpensiveScaling()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "scalingtwoenabled", true },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "opening-fit", Qt::darkCyan, QSize(1200, 1000));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             2000);
    QTest::qWait(150);
    QCoreApplication::processEvents();

    QVERIFY(!view->horizontalScrollBar()->isVisible());
    QVERIFY(!view->verticalScrollBar()->isVisible());
    const QRectF imageRect = view->scene()->itemsBoundingRect();
    const QRect usableViewport = [&]() {
        QRect result = view->viewport()->rect();
        result.setTop(window.getViewportPosition().obscuredHeight);
        return result;
    }();
    const QRect imageRectInViewport = view->mapFromScene(imageRect).boundingRect();
    QVERIFY(imageRectInViewport.width() <= usableViewport.width() + 2);
    QVERIFY(imageRectInViewport.height() <= usableViewport.height() + 2);
    QVERIFY(imageRectInViewport.top() >= usableViewport.top() - 2);
    QVERIFY(imageRectInViewport.bottom() <= usableViewport.bottom() + 2);
    const QPointF imageCenterInViewport = view->mapFromScene(imageRect.center());
    QVERIFY(QLineF(imageCenterInViewport, usableViewport.center()).length() <= 2.0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-LAYOUT-ROTATED-FIT
// Test purpose: verify that the titlebar compensation follows the transformed
// scene axis when a fitted image is rotated.
// Preconditions: a visible 640x480 Cocoa window uses ZoomToFit and Never
// window resizing; the fixture has a non-square aspect ratio.
// Input data: rotate the opened 800x600 PNG by 90 degrees.
// Steps: open the image, rotate it, reapply ZoomToFit, and inspect the mapped
// image rectangle and scrollbar state.
// Expected result: the rotated image has no overflow, is contained by the
// unobscured viewport, and is centered within two viewport pixels of it.
// Postcondition: the window, settings, image, and temporary directory are released.
void GraphicsViewTests::testRotatedZoomToFitUsesUnobscuredViewport()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "rotated-fit", Qt::darkMagenta, QSize(800, 600));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->rotateImage(90);
    view->fitOrConstrainImage();
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(!view->horizontalScrollBar()->isVisible()
                                     && !view->verticalScrollBar()->isVisible(),
                             2000);

    QRect usableViewport = view->viewport()->rect();
    usableViewport.setTop(window.getViewportPosition().obscuredHeight);
    const QRect imageRectInViewport =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    QVERIFY(imageRectInViewport.top() >= usableViewport.top() - 2);
    QVERIFY(imageRectInViewport.bottom() <= usableViewport.bottom() + 2);
    QVERIFY(QLineF(imageRectInViewport.center(), usableViewport.center()).length() <= 2.0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-ZOOM-CENTER-THRESHOLD
// TC-LAYOUT-ZOOM-SCROLLBAR-THRESHOLD
// Test purpose: verify that zooming across the point where AsNeeded
// scrollbars appear keeps the scene point captured at the input center at
// that same viewport point.
// Preconditions: a visible Cocoa window uses OriginalSize and loads an image
// sized to 90% of its current viewport, so the initial image fits and the next
// 1.25x step introduces overflow on both axes.
// Input data: one center-anchored zoom-in step.
// Steps: record the scene point at the usable viewport center, zoom in once,
// inspect the immediate scrollbar layout, then wait for the deferred
// anchor/layout window and inspect it again.
// Expected result: both overflow axes are available and the fixed scene point
// remains within two DIP of its input viewport point at either transition.
// Postcondition: the window, settings, image, and temporary directory are released.
void GraphicsViewTests::testZoomAcrossScrollbarThresholdKeepsViewportCenterStable()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "scalingtwoenabled", true },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->viewport()->width() >= 200 && view->viewport()->height() >= 200,
                             1000);
    QRect usableViewport = view->viewport()->rect();
    usableViewport.setTop(window.getViewportPosition().obscuredHeight);
    if (usableViewport.width() < 200 || usableViewport.height() < 200) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }

    const QSize imageSize(usableViewport.width() * 9 / 10, usableViewport.height() * 9 / 10);
    const QString imagePath =
            createTestImage(dir, "zoom-scrollbar-threshold", Qt::darkYellow, imageSize);
    QVERIFY(!imagePath.isEmpty());
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    if (!window.getIsPixmapLoaded()) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }

    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    const auto noScrollBars = [view]() {
        return !view->horizontalScrollBar()->isVisible() && !view->verticalScrollBar()->isVisible();
    };
    QTRY_VERIFY_WITH_TIMEOUT(noScrollBars(), 2000);
    if (!noScrollBars()) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }
    // The input center is a fixed viewport point for this explicit zoom
    // request.  A moving-center oracle would treat the native scrollbar
    // extent as success and conceal the position jump being tested.
    const QPoint anchorViewport = usableViewport.center();
    const QPointF anchorScene = view->mapToScene(anchorViewport);

    // This regression intentionally exercises an explicit center-anchored
    // threshold transition.  Keyboard/menu Zoom In has its own cursor-anchor
    // contract and is covered by testKeyboardZoomUsesCursorAnchor().
    view->zoomRelative(1.25, Qv::CalculateViewportCenterPos);
    const auto bothScrollBars = [view]() {
        return view->horizontalScrollBar()->isVisible() && view->verticalScrollBar()->isVisible();
    };
    QTRY_VERIFY_WITH_TIMEOUT(bothScrollBars(), 2000);
    if (!bothScrollBars()) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }
    QCoreApplication::processEvents();

    // When both bars appear in the same layout turn, the horizontal bar
    // shortens the usable vertical interval. The center therefore moves by
    // at most half of the native bar extent; the dedicated 4-in/1-out test
    // covers the stricter fixed-wheel-point contract on the H-only boundary.
    const qreal topologyTolerance = view->horizontalScrollBar()->sizeHint().height() / 2.0 + 1.0;
    const qreal anchorErrorAfterLayout =
            QLineF(view->mapFromScene(anchorScene), anchorViewport).length();
    const bool layoutStable = anchorErrorAfterLayout <= topologyTolerance;
    QVERIFY(layoutStable);
    if (!layoutStable) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }
    QTest::qWait(150);
    QCoreApplication::processEvents();
    const qreal anchorErrorAfterScaling =
            QLineF(view->mapFromScene(anchorScene), anchorViewport).length();
    const bool scalingStable = anchorErrorAfterScaling <= topologyTolerance;
    QVERIFY(scalingStable);
    if (!scalingStable) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        return;
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-GESTURE-TOUCHPAD-PAN
// Test purpose: verify that a two-finger touchpad scroll stream is interpreted
// as pixel panning rather than as a configured wheel-to-zoom action.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize, both scroll
// actions are configured as Zoom, and a 1600x900 image has both overflow axes.
// Input data: TouchPad QWheelEvents with ScrollBegin, one ScrollUpdate carrying
// pixelDelta=(80,60), and ScrollEnd.
// Steps: center both scrollbars, dispatch the synthetic phased stream, and
// inspect acceptance, scrollbar movement, and zoom.
// Expected result: the stream is accepted, both scrollbar values change within
// range, and zoom remains exactly 1.0; no pinch/zoom side effect occurs.
// Postcondition: the window, settings, device, image, and temporary directory are released.
void GraphicsViewTests::testTouchpadPanUsesPixelsWithoutChangingZoom()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "onetoonepixelsizing", false },
              { "viewportverticalscrollaction", static_cast<int>(Qv::ViewportScrollAction::Zoom) },
              { "viewporthorizontalscrollaction",
                static_cast<int>(Qv::ViewportScrollAction::Zoom) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "touchpad-pan", Qt::darkGreen, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);
    view->horizontalScrollBar()->setValue(
            (view->horizontalScrollBar()->minimum() + view->horizontalScrollBar()->maximum()) / 2);
    view->verticalScrollBar()->setValue(
            (view->verticalScrollBar()->minimum() + view->verticalScrollBar()->maximum()) / 2);
    QCoreApplication::processEvents();

    const QPoint position = view->viewport()->rect().center();
    const QPoint globalPosition = view->viewport()->mapToGlobal(position);
    QPointingDevice touchpad(
            QStringLiteral("phased touchpad"), 3, QInputDevice::DeviceType::TouchPad,
            QPointingDevice::PointerType::Finger, QInputDevice::Capability::Scroll, 5, 0);
    const auto sendWheel = [&](const Qt::ScrollPhase phase, const QPoint pixelDelta,
                               const QPoint angleDelta) {
        QWheelEvent event(QPointF(position), QPointF(globalPosition), pixelDelta, angleDelta,
                          Qt::NoButton, Qt::NoModifier, phase, false, Qt::MouseEventNotSynthesized,
                          &touchpad);
        return QCoreApplication::sendEvent(view->viewport(), &event) && event.isAccepted();
    };

    const int horizontalBefore = view->horizontalScrollBar()->value();
    const int verticalBefore = view->verticalScrollBar()->value();
    const qreal zoomBefore = view->getZoomLevel();
    QVERIFY(sendWheel(Qt::ScrollBegin, { }, { }));
    QVERIFY(sendWheel(Qt::ScrollUpdate, QPoint(80, 60), QPoint(80, 60)));
    QVERIFY(sendWheel(Qt::ScrollEnd, { }, { }));

    QVERIFY(view->horizontalScrollBar()->value() != horizontalBefore);
    QVERIFY(view->verticalScrollBar()->value() != verticalBefore);
    QVERIFY(view->horizontalScrollBar()->value() >= view->horizontalScrollBar()->minimum());
    QVERIFY(view->horizontalScrollBar()->value() <= view->horizontalScrollBar()->maximum());
    QVERIFY(view->verticalScrollBar()->value() >= view->verticalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->value() <= view->verticalScrollBar()->maximum());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), zoomBefore));

    // A phased gesture can arrive before Qt has classified the device as a touchpad.
    const int afterTrackpadPan = view->verticalScrollBar()->value();
    QWheelEvent precise(QPointF(position), QPointF(globalPosition), QPoint(0, 30), QPoint(0, 60),
                        Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false,
                        Qt::MouseEventSynthesizedBySystem);
    QVERIFY(QCoreApplication::sendEvent(view->viewport(), &precise));
    QVERIFY(precise.isAccepted());
    QCOMPARE(view->verticalScrollBar()->value(), afterTrackpadPan - 30);
    QCOMPARE(view->getZoomLevel(), zoomBefore);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-ZOOM-FULLSCREEN
// Test purpose: verify that returning to the fit ratio restores fit intent and
// that displayed image geometry returns after a native fullscreen resize.
// Preconditions: a visible non-fullscreen MainWindow can load a writable 1600x900 PNG fixture.
// Input data: one discrete zoom-in step, one inverse zoom-out step, then a fullscreen enter/exit
// transition. Steps: load the fixture, force ZoomToFit, apply the inverse wheel-equivalent steps,
// and toggle fullscreen once. Expected result: ZoomToFit remains active; a changed fullscreen
// viewport receives a recalculated zoom level; the image keeps the source aspect ratio; after exit,
// both the fit mode and original image rectangle return. Postcondition: the window closes and the
// application quit policy is restored.
void GraphicsViewTests::testFitZoomSurvivesInverseWheelStepsAndFullscreenResize()
{
    ScopedEnvironmentValue diagnosticEnvironment("FOVELLE_DIAGNOSTIC_LOG");
    qputenv("FOVELLE_DIAGNOSTIC_LOG", "1");
    ScopedOptionValues options(
            { { "titlebarhidden", false },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "fullscreen-fit", Qt::darkBlue, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto cleanup = qScopeGuard([&] {
        if (window.isFullScreen()) {
            const int exits = nativeTitlebarSnapshot(window.windowHandle()).exits;
            window.toggleFullScreen();
            waitForTestCondition(
                    [&] { return nativeTitlebarSnapshot(window.windowHandle()).exits > exits; },
                    5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    window.setWindowState(Qt::WindowNoState);
    QScreen *screen = qvApp->primaryScreen();
    QVERIFY(screen);
    QRect initialGeometry(QPoint(), QSize(640, 480));
    initialGeometry.moveCenter(screen->availableGeometry().center());
    // Do not inherit a previous test's position at the desktop/titlebar edge.
    window.setGeometry(initialGeometry);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    // showEvent queues this native style change. Apply it before measuring
    // the normal viewport so its titlebar inset matches the restored endpoint.
    QVCocoaFunctions::setFullSizeContentView(&window, true);
    qInfo() << "FIT_FULLSCREEN_NATIVE_INITIAL" << nativeWindowContentSize(window.windowHandle())
            << window.size();
    // QWidget ignores resize() to its cached size. After a native style
    // change, force a real resize so AppKit and Qt share the same baseline.
    window.showNormal();
    window.resize(641, 481);
    window.setGeometry(initialGeometry);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isMaximized() && !window.isFullScreen(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowContentSize(window.windowHandle()), window.size(), 5000);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QCoreApplication::processEvents();
    QVERIFY(view->getCalculatedZoomMode().has_value());
    QCOMPARE(view->getCalculatedZoomMode().value(), Qv::CalculatedZoomMode::ZoomToFit);

    const auto displayedImageRect = [&] {
        return view->viewportTransform().mapRect(view->scene()->itemsBoundingRect()).toRect();
    };
    const QRect normalTransitionRect = displayedImageRect();
    QVERIFY(!normalTransitionRect.isEmpty());
    qInfo() << "FIT_FULLSCREEN_BASELINE" << normalTransitionRect << view->viewport()->size()
            << window.geometry() << window.getViewportPosition().obscuredHeight << view->sceneRect()
            << window.normalGeometry();
    const int normalContentTop = window.getViewportPosition().obscuredHeight;
    const QRect normalUsableViewport = view->viewport()->rect().adjusted(0, normalContentTop, 0, 0);
    QVERIFY2(qAbs(normalTransitionRect.center().y() - normalUsableViewport.center().y()) <= 1,
             "The initial fit must be centered below the native titlebar");
    QCOMPARE(normalTransitionRect.width() * 9, normalTransitionRect.height() * 16);

    const qreal fitZoomBeforeWheel = view->getZoomLevel();
    const QPoint wheelPos = view->viewport()->rect().center();
    const QPoint globalWheelPos = view->viewport()->mapToGlobal(wheelPos);
    const auto sendMouseWheel = [&](const int delta) {
        QWheelEvent wheelEvent(QPointF(wheelPos), QPointF(globalWheelPos), QPoint(),
                               QPoint(0, delta), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                               false);
        QApplication::sendEvent(view->viewport(), &wheelEvent);
    };
    sendMouseWheel(120);
    sendMouseWheel(-120);
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), fitZoomBeforeWheel));
    QVERIFY(view->getCalculatedZoomMode().has_value());
    QCOMPARE(view->getCalculatedZoomMode().value(), Qv::CalculatedZoomMode::ZoomToFit);

    const QSize normalViewport = view->viewport()->size();
    const qreal zoomBeforeFullscreen = view->getZoomLevel();
    QElapsedTimer transitionTimer;
    transitionTimer.start();
    const auto before = nativeTitlebarSnapshot(window.windowHandle());
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).entries > before.entries,
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 5000);
    reportFullscreenMetric("enter", transitionTimer.elapsed());
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             5000);
    const QRect fullscreenTransitionRect = displayedImageRect();
    QVERIFY(!fullscreenTransitionRect.isEmpty());
    QCOMPARE(fullscreenTransitionRect.width() * 9, fullscreenTransitionRect.height() * 16);

    const QSize fullscreenViewport = view->viewport()->size();
    if (fullscreenViewport != normalViewport)
        QVERIFY(!QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), zoomBeforeFullscreen));

    transitionTimer.restart();
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).exits > before.exits,
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    reportFullscreenMetric("exit", transitionTimer.elapsed());
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.size(), QSize(640, 480), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowContentSize(window.windowHandle()), window.size(), 5000);
    qInfo() << "FIT_FULLSCREEN_RESTORED" << displayedImageRect() << view->viewport()->size()
            << window.geometry() << window.getViewportPosition().obscuredHeight << view->sceneRect()
            << window.normalGeometry();
    QTRY_COMPARE_WITH_TIMEOUT(displayedImageRect(), normalTransitionRect, 5000);
}

// AC-ZOOM-MANUAL-PAN-OVERRIDES-ANCHOR
// TC-ZOOM-FULLSCREEN-PAN-BOTTOM
// Test purpose: verify that leaving full screen does not pull a zoomed image
// away from the bottom edge selected by the vertical scrollbar, and that a
// manual scrollbar move supersedes an older delayed zoom anchor.
// Preconditions: a visible 640x480 window uses manual/original-size zoom and
// loads an image that overflows vertically at 200% in both window modes.
// Input data: one 2048x1536 PNG and a 2.0x zoom; the vertical scrollbar is at
// its maximum before full screen and is moved to its maximum again in full
// screen (the deterministic equivalent of the reported manual drag).
// Steps: zoom and pan to the bottom in a normal window, enter full screen,
// verify the bottom edge before manual recovery, move the scrollbar to its
// maximum, exit full screen, and inspect the final mapped image edge.
// Expected result: the vertical scrollbar remains at its maximum and the
// image's bottom edge remains coincident with the viewport's bottom edge; the
// delayed zoom callback does not recenter the manual endpoint.
// Postcondition: the window, settings, image, and temporary directory are released.
void GraphicsViewTests::testFullscreenExitPreservesVerticalPan()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "fullscreen-pan-bottom", Qt::darkMagenta, QSize(2048, 1536));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    const bool scrollBarsReady = waitForTestCondition(
            [&view]() {
                return view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum();
            },
            1500);
    if (!scrollBarsReady) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        QVERIFY2(scrollBarsReady, "The zoomed image did not overflow the vertical viewport");
        return;
    }
    const auto moveVerticalScrollbarToMaximum = [&view]() {
        auto *scrollBar = view->verticalScrollBar();
        scrollBar->setSliderPosition(scrollBar->maximum());
        scrollBar->triggerAction(QAbstractSlider::SliderMove);
        QCoreApplication::processEvents();
    };
    moveVerticalScrollbarToMaximum();

    const auto imageBottomAtViewportEdge = [&view]() {
        // The scene edge is transformed through floating-point device-scale
        // math and compared with QRect's inclusive integer bottom edge. Keep
        // the functional endpoint assertion below exact, but allow the
        // platform's bounded device-pixel rounding in this visual predicate.
        constexpr qreal ImageEdgeTolerance = 4.0;
        const QRectF imageRect = view->scene()->itemsBoundingRect();
        const QRect viewport = view->viewport()->rect();
        const QPointF imageBottom =
                view->mapFromScene(QPointF(imageRect.center().x(), imageRect.bottom()));
        return qAbs(imageBottom.y() - viewport.bottom()) <= ImageEdgeTolerance;
    };
    const bool normalBottomReadyBeforeEntry = waitForTestCondition(
            [&window, &view, &imageBottomAtViewportEdge]() {
                return !window.isFullScreen()
                        && qAbs(view->verticalScrollBar()->value()
                                - view->verticalScrollBar()->maximum())
                        <= 1
                        && imageBottomAtViewportEdge();
            },
            3000);
    const QSize normalViewportSize = view->viewport()->size();
    window.toggleFullScreen();
    const bool enteredFullScreen =
            waitForTestCondition([&window]() { return window.isFullScreen(); }, 4000);
    if (!enteredFullScreen) {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        QVERIFY2(enteredFullScreen, "The window did not enter full screen");
        return;
    }

    // QWindow publishes the full-screen state before AppKit finishes the
    // native completion. The edge predicate also requires the viewport to
    // have reached full-screen geometry, so it observes the end of that
    // handoff without an arbitrary sleep.
    const bool fullScreenBottomPreservedOnEntry = waitForTestCondition(
            [&window, &view, &normalViewportSize, &imageBottomAtViewportEdge]() {
                return window.isFullScreen() && view->viewport()->size() != normalViewportSize
                        && window.getViewportPosition().obscuredHeight == 0
                        && qAbs(view->verticalScrollBar()->value()
                                - view->verticalScrollBar()->maximum())
                        <= 1
                        && imageBottomAtViewportEdge();
            },
            4500);

    // This is the manual recovery from the reported symptom. It must not be
    // required for the pre-existing bottom selection to survive entry, but it
    // also must not lose the vertical edge before the exit transition.
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum()
                                        - view->verticalScrollBar()->pageStep() / 2);
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
    const bool fullScreenBottomReadyAfterManualRecovery = waitForTestCondition(
            [&window, &view, &imageBottomAtViewportEdge]() {
                return window.isFullScreen()
                        && qAbs(view->verticalScrollBar()->value()
                                - view->verticalScrollBar()->maximum())
                        <= 1
                        && imageBottomAtViewportEdge();
            },
            1000);

    const QSize fullScreenViewportSize = view->viewport()->size();
    window.toggleFullScreen();
    const bool normalBottomReadyAfterExit = waitForTestCondition(
            [&window, &view, &fullScreenViewportSize, &imageBottomAtViewportEdge]() {
                return !window.isFullScreen() && view->viewport()->size() != fullScreenViewportSize
                        && qAbs(view->verticalScrollBar()->value()
                                - view->verticalScrollBar()->maximum())
                        <= 1
                        && imageBottomAtViewportEdge();
            },
            5000);
    const bool exitedFullScreen =
            !window.isFullScreen() && view->viewport()->size() != fullScreenViewportSize;

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);

    QVERIFY2(normalBottomReadyBeforeEntry, "The zoomed image did not reach the normal bottom edge");
    QVERIFY2(scrollBarsReady, "The zoomed image did not overflow the vertical viewport");
    QVERIFY2(fullScreenBottomPreservedOnEntry,
             "The bottom edge was not preserved on full-screen entry");
    QVERIFY2(fullScreenBottomReadyAfterManualRecovery,
             "The manual full-screen scrollbar recovery did not reach the bottom");
    QVERIFY2(exitedFullScreen, "The window did not exit full screen");
    QVERIFY2(normalBottomReadyAfterExit,
             "The image bottom edge was not preserved after exiting full screen");
}

// TC-FULLSCREEN-SCROLL-TOP-EDGE
// Test purpose: reproduce the ordering-dependent blank band above a manually
// zoomed image after entering full screen.
// Preconditions: the normal window uses a full-size Cocoa content view with a
// visible titlebar; a tall SDR image overflows vertically at manual zoom 1.0.
// Input data: one 1200x2400 solid PNG and both orderings: zoom -> full screen
// and full screen -> zoom, each followed by vertical scrollbar minimum.
// Steps: verify the normal scene contains titlebar compensation, run the
// reported ordering, then repeat with the control ordering.
// Expected result: both full-screen scenes start at the image edge and that
// edge maps to the first viewport row; no stale padding remains scrollable.
// Postcondition: both windows exit full screen and all settings are restored.
void GraphicsViewTests::testFullscreenAfterOverflowRemovesTitlebarScenePadding()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    ScopedSettingPreserver titlebarSetting(QStringLiteral("options/titlebarhidden"));
    QSettings settings;
    settings.setValue(QStringLiteral("options/titlebarhidden"), false);
    settings.sync();

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "fullscreen-scroll-top", Qt::darkBlue, QSize(1200, 2400));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.getViewportPosition().obscuredHeight > 0, 3000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(view->verticalScrollBar()->isVisible(), 2000);
    const QRectF imageSceneRect = view->scene()->itemsBoundingRect();
    QVERIFY(view->sceneRect().top() < imageSceneRect.top());

    const auto normalNative = nativeTitlebarSnapshot(window.windowHandle());
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(
            nativeTitlebarSnapshot(window.windowHandle()).entries > normalNative.entries, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getViewportPosition().obscuredHeight, 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(view->verticalScrollBar()->isVisible(), 2000);
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->minimum());
    QCoreApplication::processEvents();
    const qreal zoomFirstSceneTop = view->sceneRect().top();
    const int zoomFirstImageTop = view->mapFromScene(imageSceneRect.topLeft()).y();
    const int zoomFirstViewportTop = view->viewport()->rect().top();

    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(
            nativeTitlebarSnapshot(window.windowHandle()).exits > normalNative.exits, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    window.close();

    MainWindow fullScreenFirstWindow;
    fullScreenFirstWindow.setAttribute(Qt::WA_DeleteOnClose, false);
    auto secondCleanup = qScopeGuard([&] {
        if (fullScreenFirstWindow.isFullScreen()) {
            fullScreenFirstWindow.toggleFullScreen();
            waitForTestCondition([&] { return !fullScreenFirstWindow.isFullScreen(); }, 5000);
        }
        fullScreenFirstWindow.close();
    });
    fullScreenFirstWindow.setWindowState(Qt::WindowNoState);
    fullScreenFirstWindow.resize(640, 480);
    fullScreenFirstWindow.show();
    QTRY_VERIFY_WITH_TIMEOUT(fullScreenFirstWindow.isVisible(), 1000);
    fullScreenFirstWindow.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(fullScreenFirstWindow.getIsPixmapLoaded(), 5000);
    auto *fullScreenFirstView = fullScreenFirstWindow.findChild<QVGraphicsView *>();
    QVERIFY(fullScreenFirstView);

    const auto secondNative = nativeTitlebarSnapshot(fullScreenFirstWindow.windowHandle());
    fullScreenFirstWindow.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(fullScreenFirstWindow.windowHandle()).entries
                                     > secondNative.entries,
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(fullScreenFirstWindow.isFullScreen(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(fullScreenFirstWindow.getViewportPosition().obscuredHeight, 0, 3000);
    fullScreenFirstView->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(!fullScreenFirstView->isZoomTransitionRunning(), 1500);
    QTRY_VERIFY_WITH_TIMEOUT(fullScreenFirstView->verticalScrollBar()->isVisible(), 2000);
    const QRectF fullScreenFirstImageRect = fullScreenFirstView->scene()->itemsBoundingRect();
    fullScreenFirstView->verticalScrollBar()->setValue(
            fullScreenFirstView->verticalScrollBar()->minimum());
    QCoreApplication::processEvents();
    const qreal fullScreenFirstSceneTop = fullScreenFirstView->sceneRect().top();
    const int fullScreenFirstImageTop =
            fullScreenFirstView->mapFromScene(fullScreenFirstImageRect.topLeft()).y();
    const int fullScreenFirstViewportTop = fullScreenFirstView->viewport()->rect().top();

    fullScreenFirstWindow.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(fullScreenFirstWindow.windowHandle()).exits
                                     > secondNative.exits,
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(!fullScreenFirstWindow.isFullScreen(), 5000);
    fullScreenFirstWindow.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);

    QCOMPARE(zoomFirstSceneTop, imageSceneRect.top());
    QCOMPARE(zoomFirstImageTop, zoomFirstViewportTop);
    QCOMPARE(fullScreenFirstSceneTop, fullScreenFirstImageRect.top());
    QCOMPARE(fullScreenFirstImageTop, fullScreenFirstViewportTop);
}

// TC-ZOOM-MANUAL-RESIZE
// Test purpose: verify that a genuine manual zoom remains manual when the viewport is resized.
// Preconditions: a visible non-fullscreen MainWindow can load a writable 1600x900 PNG fixture.
// Input data: one zoom-in step followed by a non-fullscreen window resize.
// Steps: load the fixture, establish ZoomToFit, zoom in once, resize the window, and inspect
// mode/level. Expected result: the calculated zoom mode stays unset and the manually selected level
// is preserved. Postcondition: the window closes and the application quit policy is restored.
void GraphicsViewTests::testManualZoomRemainsManualAcrossResize()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "manual-resize", Qt::darkRed, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    window.resize(640, 480);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit);
    QCoreApplication::processEvents();
    window.zoomIn();
    const qreal manualZoom = view->getZoomLevel();
    QVERIFY(!view->getCalculatedZoomMode().has_value());

    window.resize(1000, 800);
    QCoreApplication::processEvents();
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), manualZoom));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-IMG-SMALL-POLICY
// Test purpose: verify the small-image decision uses the real display area and
// is gated by both the checkbox and Window matches image size = Never.
// Preconditions: none beyond the pure policy helper being linked.
// Input data: a 100x80 image, boundary sizes, disabled setting, and a
// non-Never window resize mode.
// Steps: evaluate the helper for a fitting viewport, equal-width boundary,
// oversized image, disabled option, and WhenLaunching mode.
// Expected result: an image that fits exactly or with room to spare, with the option enabled and
// Never mode requests 1:1 display.
// Postcondition: no application or persistent setting state is changed.
void GraphicsViewTests::testSmallImageOneToOnePolicyUsesViewportAndWindowMode()
{
    const QSizeF smallImage(100, 80);
    const QSize fittingViewport(120, 100);

    QVERIFY(QVGraphicsView::shouldDisplaySmallImageAtOneToOne(smallImage, fittingViewport, true,
                                                              Qv::WindowResizeMode::Never));
    QVERIFY(QVGraphicsView::shouldDisplaySmallImageAtOneToOne(smallImage, QSize(100, 100), true,
                                                              Qv::WindowResizeMode::Never));
    QVERIFY(QVGraphicsView::shouldDisplaySmallImageAtOneToOne(smallImage, QSize(120, 80), true,
                                                              Qv::WindowResizeMode::Never));
    QVERIFY(!QVGraphicsView::shouldDisplaySmallImageAtOneToOne(smallImage, QSize(99, 100), true,
                                                               Qv::WindowResizeMode::Never));
    QVERIFY(!QVGraphicsView::shouldDisplaySmallImageAtOneToOne(QSizeF(121, 80), fittingViewport,
                                                               true, Qv::WindowResizeMode::Never));
    QVERIFY(!QVGraphicsView::shouldDisplaySmallImageAtOneToOne(smallImage, fittingViewport, false,
                                                               Qv::WindowResizeMode::Never));
    QVERIFY(!QVGraphicsView::shouldDisplaySmallImageAtOneToOne(
            smallImage, fittingViewport, true, Qv::WindowResizeMode::WhenLaunching));
}

// TC-IMG-SMALL-OPEN-BROWSE
// Test purpose: verify the enabled option produces 1:1 zoom both when a small
// image is opened directly and when the next image is browsed.
// Preconditions: Window matches image size is Never, the option is enabled,
// an automatic zoom mode and a visible 640x480 window are available.
// Input data: two deterministic small PNGs in one folder, opened in sequence.
// Steps: open the first file and observe zoom; navigate to the next file and
// observe the new file and zoom after asynchronous loading completes.
// Expected result: both images use zoom level 1.0; switching the automatic mode
// to FillWindow does not upscale an eligible small image either.
// Postcondition: the window closes and ScopedOptionValues restores settings.
void GraphicsViewTests::testSmallImageOneToOneAppliedWhenOpeningAndBrowsingImages()
{
    ScopedOptionValues options(
            { { "smallimageoneone", true },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString openedImagePath =
            createTestImage(dir, "01-open-small", Qt::darkYellow, QSize(32, 24));
    const QString browsedImagePath =
            createTestImage(dir, "02-browse-small", Qt::darkMagenta, QSize(48, 36));
    QVERIFY(!openedImagePath.isEmpty());
    QVERIFY(!browsedImagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    window.openFile(openedImagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->getCalculatedZoomMode().has_value()
                    && view->getCalculatedZoomMode().value() == Qv::CalculatedZoomMode::ZoomToFit
                    && QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0),
            5000);
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(openedImagePath).absoluteFilePath());

    view->goToFile(Qv::GoToFileMode::Next);
    QTRY_VERIFY_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath()
                                             == QFileInfo(browsedImagePath).absoluteFilePath()
                                     && window.getIsPixmapLoaded(),
                             5000);
    QTRY_VERIFY_WITH_TIMEOUT(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0), 5000);

    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::FillWindow);
    QTRY_VERIFY_WITH_TIMEOUT(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0), 5000);

    const QSize available =
            view->maximumViewportSize() - QSize(0, window.getViewportPosition().obscuredHeight);
    const QString equalWidthPath =
            createTestImage(dir, "03-equal-width", Qt::darkCyan, QSize(available.width(), 24));
    QVERIFY(!equalWidthPath.isEmpty());
    window.openFile(equalWidthPath);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), equalWidthPath);
    view->setCalculatedZoomMode(Qv::CalculatedZoomMode::FillWindow);
    QCOMPARE(view->getZoomLevel(), 1.0);
    QTRY_VERIFY(!view->horizontalScrollBar()->isVisible()
                && !view->verticalScrollBar()->isVisible());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testInitialPresentationWaitsForLayout()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false },
              { "smallimageoneone", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) } });
    const bool quitOnClose = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy =
            qScopeGuard([quitOnClose] { qvApp->setQuitOnLastWindowClosed(quitOnClose); });

    QTemporaryDir directory;
    const QString path = directory.filePath("progressive.jpg");
    const QSize pixels(4200, 3300);
    {
        QImage image(pixels, QImage::Format_RGB32);
        QVERIFY(!image.isNull());
        image.fill(Qt::red);
        QVERIFY(image.save(path, "JPEG"));
    }

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->setNavigationResetsZoom(true);
    const auto items = view->scene()->items();
    QCOMPARE(items.size(), 1);
    auto *imageItem = items.first()->toGraphicsObject();
    QVERIFY(imageItem);

    bool observedLoad = false;
    connect(view, &QVGraphicsView::fileChanged, &window, [&](bool) {
        if (window.getCurrentFileDetails().fileInfo.absoluteFilePath() != path)
            return;
        observedLoad = true;
        // Force a synchronous backing-store paint in the middle of the open,
        // including a resize like MainWindow's match-window-to-image policy.
        window.resize(790, 550);
        view->viewport()->repaint();
        QVERIFY(!imageItem->isVisible());
        QVERIFY(!view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented);
    });
    window.openFile(path);
    const auto renderState = [&] {
        return view->nativePresentation().nativeMetalRendererDiagnostics();
    };
    QTRY_VERIFY_WITH_TIMEOUT(observedLoad && renderState().firstFramePresented, 10000);
    QVERIFY(!imageItem->isVisible());
    const QRectF firstVisibleImage = renderState().firstPresentedImageBounds;
    QVERIFY(!firstVisibleImage.isEmpty());
    QRect firstVisibleViewport = view->viewport()->rect();
    firstVisibleViewport.setTop(window.getViewportPosition().obscuredHeight);
    QVERIFY(firstVisibleImage.width() >= firstVisibleViewport.width() - 3
            || firstVisibleImage.height() >= firstVisibleViewport.height() - 3);
    QVERIFY(QRectF(firstVisibleViewport).adjusted(-2, -2, 2, 2).contains(firstVisibleImage));
    QVERIFY(QLineF(firstVisibleImage.center(), QRectF(firstVisibleViewport).center()).length()
            <= 3);
    QCOMPARE(renderState().sdrAuthoritativePresentedFrameCount, renderState().presentedFrameCount);
}

// TC-GESTURE-NATIVE-ZOOM
// Test purpose: verify Apple native pinch zoom changes the zoom ratio and keeps
// the scene point under the two-finger gesture position stable.
// Preconditions: a visible 640x480 Cocoa window loads a 1600x900 image in
// OriginalSize mode, and the native gesture receiver is the viewport.
// Input data: BeginNativeGesture, ZoomNativeGesture(value=0.25) at the viewport
// center, and EndNativeGesture.
// Steps: record the zoom and scene point, dispatch the three native events, and
// compare the resulting zoom and scene point.
// Expected result: every event is accepted, zoom becomes 125%, and the scene
// point moves by no more than two scene pixels.
// Postcondition: the window and temporary image are released.
void GraphicsViewTests::testNativePinchZoomChangesScaleAtGesturePosition()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "native-pinch", Qt::darkCyan, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QCoreApplication::processEvents();

    const QPoint gesturePosition = view->viewport()->rect().center();
    const QPointF scenePointBefore = view->mapToScene(gesturePosition);
    const qreal zoomBefore = view->getZoomLevel();
    QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, gesturePosition));
    QVERIFY(sendNativeGesture(view, Qt::ZoomNativeGesture, gesturePosition, 0.25));
    QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, gesturePosition));

    QCOMPARE(view->getZoomLevel(), zoomBefore * QVGraphicsView::nativeGestureZoomFactor(0.25));
    const QPointF scenePointAfter = view->mapToScene(gesturePosition);
    QVERIFY(QLineF(scenePointBefore, scenePointAfter).length() <= 2.0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-GESTURE-NATIVE-PAN
// Test purpose: verify Apple native pan changes the visible viewport in both
// axes while preserving the image zoom ratio.
// Preconditions: a visible 640x480 Cocoa window loads a 1600x900 image at 1:1,
// so both scroll axes have a non-zero range.
// Input data: BeginNativeGesture, PanNativeGesture(delta=(80,60)), and
// EndNativeGesture.
// Steps: center both scrollbars, dispatch the native event stream, and inspect
// the scrollbar values and zoom level.
// Expected result: the event stream is accepted, both scrollbar values change
// within their ranges, and zoom remains unchanged.
// Postcondition: the window and temporary image are released.
void GraphicsViewTests::testNativePanChangesViewport()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "native-pan", Qt::darkYellow, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    view->horizontalScrollBar()->setValue(
            (view->horizontalScrollBar()->minimum() + view->horizontalScrollBar()->maximum()) / 2);
    view->verticalScrollBar()->setValue(
            (view->verticalScrollBar()->minimum() + view->verticalScrollBar()->maximum()) / 2);
    QCoreApplication::processEvents();

    const QPoint gesturePosition = view->viewport()->rect().center();
    const int horizontalBefore = view->horizontalScrollBar()->value();
    const int verticalBefore = view->verticalScrollBar()->value();
    const qreal zoomBefore = view->getZoomLevel();
    QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, gesturePosition));
    QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, gesturePosition, 0.0,
                              QPointF(80.0, 60.0)));
    QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, gesturePosition));

    QVERIFY(view->horizontalScrollBar()->value() != horizontalBefore);
    QVERIFY(view->verticalScrollBar()->value() != verticalBefore);
    QVERIFY(view->horizontalScrollBar()->value() >= view->horizontalScrollBar()->minimum());
    QVERIFY(view->horizontalScrollBar()->value() <= view->horizontalScrollBar()->maximum());
    QVERIFY(view->verticalScrollBar()->value() >= view->verticalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->value() <= view->verticalScrollBar()->maximum());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), zoomBefore));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testDefaultFitScrollBars_data()
{
    QTest::addColumn<int>("usableHeight");
    QTest::newRow("height-overflow") << 365;
    QTest::newRow("width-overflow") << 366;
}

void GraphicsViewTests::testDefaultFitScrollBars()
{
    QFETCH(int, usableHeight);
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "smallimageoneone", false },
              { "fitoverscan", 0 },
              { "fitzoomlimitenabled", false },
              { "titlebarhidden", false } });
    const bool originalQuitPolicy = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard(
            [originalQuitPolicy]() { qvApp->setQuitOnLastWindowClosed(originalQuitPolicy); });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QSize imageSize(3456, 1968);
    const QString imagePath = dir.filePath("fit-regression.jpg");
    const QString sample = qEnvironmentVariable("FOVELLE_FIT_REGRESSION_JPEG");
    if (sample.isEmpty()) {
        QImage image(imageSize, QImage::Format_RGB32);
        image.fill(Qt::darkBlue);
        image.setDotsPerMeterX(5669);
        image.setDotsPerMeterY(5669);
        QVERIFY(image.save(imagePath));
    } else {
        QVERIFY2(QFile::copy(sample, imagePath), qPrintable(sample));
    }

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(642, 450);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(window.getViewportPosition().obscuredHeight > 0, 2000);
    const int titlebar = window.getViewportPosition().obscuredHeight;
    const QSize fitViewport(642, usableHeight + titlebar);
    window.resize(window.size() + fitViewport - view->maximumViewportSize());
    QTRY_COMPARE(view->maximumViewportSize(), fitViewport);

    const auto checkFit = [&](const QSizeF &source) {
        const QSize viewportSize = view->maximumViewportSize();
        const QRectF sceneBounds = view->transform().mapRect(view->sceneRect());
        const QScrollBar *horizontal = view->horizontalScrollBar();
        const QScrollBar *vertical = view->verticalScrollBar();
        qInfo() << "Fit viewport:" << viewportSize << "titlebar:" << titlebar
                << "scene:" << sceneBounds << "ranges:" << horizontal->minimum()
                << horizontal->maximum() << vertical->minimum() << vertical->maximum();
        QCOMPARE(horizontal->maximum(), horizontal->minimum());
        QCOMPARE(vertical->maximum(), vertical->minimum());
        QVERIFY(!horizontal->isVisible());
        QVERIFY(!vertical->isVisible());
        QVERIFY(sceneBounds.width() <= viewportSize.width());
        QVERIFY(sceneBounds.height() <= viewportSize.height());
        const qreal expected = qMin(viewportSize.width() / source.width(),
                                    (viewportSize.height() - titlebar) / source.height());
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), expected));
        QVERIFY(view->isImageAtFit());
    };

    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QCOMPARE(window.getCurrentFileDetails().loadedPixmapSize, imageSize);
    QVERIFY(view->getCalculatedZoomMode().has_value());
    QCOMPARE(view->getCalculatedZoomMode().value(), Qv::CalculatedZoomMode::ZoomToFit);
    checkFit(imageSize);
    // Both dimensions have a distinct opening regression. The height row
    // also covers the shared toggle, resize and rotation paths.
    if (QTest::currentTestFailed() || usableHeight != 365)
        return;
    const qreal initialZoom = view->getZoomLevel();

    view->toggleFitAnd100();
    QCOMPARE(view->getZoomLevel(), 1.0);
    QTRY_VERIFY(view->horizontalScrollBar()->isVisible());
    QTRY_VERIFY(view->verticalScrollBar()->isVisible());
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());
    QCOMPARE(view->horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    QCOMPARE(view->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);

    view->toggleFitAnd100();
    QCOMPARE(view->getZoomLevel(), initialZoom);
    checkFit(imageSize);
    QTest::qWait(100);
    checkFit(imageSize);

    window.resize(window.size() + QSize(0, 1));
    QTRY_COMPARE(view->maximumViewportSize(), QSize(642, 366 + titlebar));
    checkFit(imageSize);
    view->rotateImage(90);
    view->fitOrConstrainImage();
    checkFit(imageSize.transposed());
}

void GraphicsViewTests::testDefaultFitScrollBarsAfterRefinement()
{
    ScopedWindowGeometry windowGeometry;
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "fitoverscan", 0 },
              { "titlebarhidden", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "smoothscalinglimitenabled", false } });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path =
            createQtRasterTestImage(dir, "fit-refinement", Qt::darkCyan, QSize(3456, 1968));
    QVERIFY(!path.isEmpty());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(643, 450);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(window.getViewportPosition().obscuredHeight > 0, 2000);
    const QSize fitViewport(643, 367 + window.getViewportPosition().obscuredHeight);
    window.resize(window.size() + fitViewport - view->maximumViewportSize());
    QTRY_COMPARE(view->maximumViewportSize(), fitViewport);

    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *item = dynamic_cast<QVGraphicsImageItem *>(view->scene()->items().constFirst());
    QVERIFY(item);
    view->removeExpensiveScaling();
    const QRectF originalBounds = view->transform().mapRect(view->sceneRect());
    QVERIFY(originalBounds.width() <= fitViewport.width());
    QVERIFY(originalBounds.height() <= fitViewport.height());
    const qint64 originalPixmap = item->pixmap().cacheKey();
    view->applyExpensiveScaling();
    QVERIFY(item->pixmap().cacheKey() != originalPixmap);
    const qreal unadjustedWidth = item->boundingRect().width() / view->devicePixelRatioF();
    if (qEnvironmentVariable("QT_SCALE_FACTOR") == QStringLiteral("1.3"))
        QVERIFY(unadjustedWidth > fitViewport.width());

    const QRectF sceneBounds = view->transform().mapRect(view->sceneRect());
    qInfo() << "Refined viewport:" << fitViewport << "DPR:" << view->devicePixelRatioF()
            << "unadjusted backing width:" << unadjustedWidth << "scene:" << sceneBounds;
    QVERIFY(sceneBounds.width() <= fitViewport.width());
    QVERIFY(sceneBounds.height() <= fitViewport.height());
    QCOMPARE(view->horizontalScrollBar()->maximum(), view->horizontalScrollBar()->minimum());
    QCOMPARE(view->verticalScrollBar()->maximum(), view->verticalScrollBar()->minimum());
    QVERIFY(!view->horizontalScrollBar()->isVisible());
    QVERIFY(!view->verticalScrollBar()->isVisible());
}

// TC-SCROLLBAR-AXES
// Test purpose: verify each scroll axis is visible exactly when the transformed
// image exceeds the corresponding viewport dimension, and is placed at the
// right/bottom edge by QAbstractScrollArea.
// Preconditions: WindowResizeMode is Never and OriginalSize is active so the
// fixture dimensions are not automatically fitted away.
// Input data: 100x100, 1600x100, 100x1600, and 1600x1600 PNG fixtures.
// Steps: open each fixture in a 640x480 window, wait for the view to settle, and
// inspect both policies, visibility flags, and edge geometry.
// Expected result: none, horizontal-only, vertical-only, and both axes are
// observed respectively; visible bars touch the required window edges.
// Postcondition: every window and fixture is released.
void GraphicsViewTests::testFillWindowScrollBars_data()
{
    QTest::addColumn<int>("shape");
    QTest::newRow("wide") << 1;
    QTest::newRow("tall") << -1;
    QTest::newRow("matching") << 0;
    QTest::newRow("nearly-matching") << 2;
}

void GraphicsViewTests::testFillWindowScrollBars()
{
    QFETCH(int, shape);
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false },
              { "smallimageoneone", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(window.windowHandle()));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    const QSize viewportSize =
            view->maximumViewportSize() - QSize(0, window.getViewportPosition().obscuredHeight);
    QTemporaryDir dir;
    QSize imageSize = viewportSize * 2;
    if (shape == 2)
        imageSize.rwidth() += 2;
    else if (shape != 0)
        imageSize = shape > 0 ? QSize(1920, 480) : QSize(480, 1920);
    const auto path = createTestImage(dir, "fill", Qt::darkGreen, imageSize);
    QVERIFY(!path.isEmpty());
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());

    const auto barsMatch = [&](int expected) {
        const auto axisMatches = [](const QScrollBar *bar, bool overflow) {
            return bar->isVisible() == overflow && (bar->maximum() > bar->minimum()) == overflow;
        };
        return axisMatches(view->horizontalScrollBar(), expected > 0)
                && axisMatches(view->verticalScrollBar(), expected < 0);
    };
    window.setFillWindow(true);
    QTRY_VERIFY(barsMatch(shape == 2 ? 0 : shape));
    if (qAbs(shape) == 1) {
        const auto drawnSize =
                view->viewportTransform().mapRect(view->scene()->itemsBoundingRect()).size();
        const QSize usable =
                view->viewport()->size() - QSize(0, window.getViewportPosition().obscuredHeight);
        QVERIFY(shape > 0 ? qAbs(drawnSize.height() - usable.height()) <= 1.0
                          : qAbs(drawnSize.width() - usable.width()) <= 1.0);
        window.rotateRight();
        QTRY_VERIFY(barsMatch(-shape));
        window.resize(710, 525);
        QTRY_VERIFY(barsMatch(-shape));
    }
    window.setFillWindow(false);
    QTRY_VERIFY(barsMatch(0));
    QVERIFY(view->isImageAtFit());
}

void GraphicsViewTests::testScrollBarsFollowImageOverflowAxes()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const auto checkCase = [&](const QString &name, const QSize imageSize, const bool horizontal,
                               const bool vertical) {
        const QString imagePath = createTestImage(dir, name, Qt::darkBlue, imageSize);
        QVERIFY(!imagePath.isEmpty());

        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.setWindowState(Qt::WindowNoState);
        window.resize(640, 480);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
        window.openFile(imagePath);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
        auto *view = window.findChild<QVGraphicsView *>();
        QVERIFY(view);
        view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
        QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible() == horizontal
                                         && view->verticalScrollBar()->isVisible() == vertical,
                                 2000);
        QCOMPARE(view->horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
        QCOMPARE(view->verticalScrollBarPolicy(), Qt::ScrollBarAsNeeded);

        if (horizontal) {
            const QPoint barBottomRight =
                    view->mapFromGlobal(view->horizontalScrollBar()->mapToGlobal(
                            view->horizontalScrollBar()->rect().bottomRight()));
            QCOMPARE(barBottomRight.y(), view->rect().bottom());
        } else
            QVERIFY(!view->horizontalScrollBar()->isVisible());
        if (vertical) {
            const QPoint barBottomRight =
                    view->mapFromGlobal(view->verticalScrollBar()->mapToGlobal(
                            view->verticalScrollBar()->rect().bottomRight()));
            QCOMPARE(barBottomRight.x(), view->rect().right());
        } else
            QVERIFY(!view->verticalScrollBar()->isVisible());

        window.close();
    };

    checkCase("scroll-none", QSize(100, 100), false, false);
    checkCase("scroll-horizontal", QSize(1600, 100), true, false);
    checkCase("scroll-vertical", QSize(100, 1600), false, true);
    checkCase("scroll-both", QSize(1600, 1600), true, true);

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-SCROLLBAR-IMAGE-EDGES
// Test purpose: verify that dragging either scrollbar to either endpoint makes
// the corresponding image edge coincide with the usable viewport edge.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize mode and
// displays a 1600x1600 image, so both AsNeeded scrollbars have a range.
// Input data: the native minimum and maximum values of both scrollbars.
// Steps: move both bars to their minimums, inspect the mapped image rectangle,
// then move both bars to their maximums and inspect it again.
// Expected result: left/top image edges reach the usable viewport's left/top
// edges at the minimums; right/bottom image edges reach its right/bottom edges
// at the maximums, within two device-independent pixels.
// Postcondition: the window, scrollbars, and temporary image are released.
void GraphicsViewTests::testScrollBarsReachImageEdges()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("scrollbar-image-edges"),
                                              Qt::darkCyan, QSize(1600, 1600));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);

    const QRectF imageSceneRect = view->scene()->itemsBoundingRect();
    QVERIFY(!imageSceneRect.isEmpty());
    auto usableViewport = [&]() {
        QRect result = view->viewport()->rect();
        result.setTop(window.getViewportPosition().obscuredHeight);
        return result;
    };
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->minimum());
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->minimum());
    QCoreApplication::processEvents();
    const QRect minMappedImageRect = view->mapFromScene(imageSceneRect).boundingRect();
    const QRect minViewportRect = usableViewport();
    constexpr int EdgeTolerance = 2;
    QVERIFY2(qAbs(minMappedImageRect.left() - minViewportRect.left()) <= EdgeTolerance,
             "The horizontal minimum did not expose the image's left edge");
    QVERIFY2(qAbs(minMappedImageRect.top() - minViewportRect.top()) <= EdgeTolerance,
             "The vertical minimum did not expose the image's top edge");

    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
    QCoreApplication::processEvents();
    const QRect maxMappedImageRect = view->mapFromScene(imageSceneRect).boundingRect();
    const QRect maxViewportRect = usableViewport();
    QVERIFY2(qAbs(maxMappedImageRect.right() - maxViewportRect.right()) <= EdgeTolerance,
             "The horizontal maximum did not expose the image's right edge");
    QVERIFY2(qAbs(maxMappedImageRect.bottom() - maxViewportRect.bottom()) <= EdgeTolerance,
             "The vertical maximum did not expose the image's bottom edge");

    QVERIFY(QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Light)
                    .contains(QStringLiteral(
                            "QScrollBar::handle:vertical { min-height: 24px; margin: 0px 1px; }")));
    QVERIFY(QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Light)
                    .contains(QStringLiteral("QScrollBar::handle:horizontal { min-width: 24px; "
                                             "margin: 1px 0px; }")));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testZoomScrollBarsLeaveImageUncovered_data()
{
    QTest::addColumn<bool>("verticalFirst");
    QTest::newRow("vertical-first") << true;
    QTest::newRow("horizontal-first") << false;
}

void GraphicsViewTests::testZoomScrollBarsLeaveImageUncovered()
{
    QFETCH(bool, verticalFirst);
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QSize full = view->maximumViewportSize();
    const int usableHeight = full.height() - window.getViewportPosition().obscuredHeight;
    const QSize imageSize(verticalFirst ? qRound(full.width() * 0.94) : full.width() * 3 / 2,
                          verticalFirst ? usableHeight * 3 / 2 : qRound(usableHeight * 0.94));
    const auto path = createTestImage(directory, "overflow", Qt::darkCyan, imageSize);
    QVERIFY(!path.isEmpty());
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    auto *horizontal = view->horizontalScrollBar();
    auto *vertical = view->verticalScrollBar();
    const auto *first = verticalFirst ? vertical : horizontal;
    const auto *second = verticalFirst ? horizontal : vertical;
    constexpr qreal tolerance = 2.0;
    const auto sample = [&]() -> QString {
        const QRect viewport(view->viewport()->mapTo(view, QPoint()), view->viewport()->size());
        const QRectF image = view->viewportTransform().mapRect(view->scene()->itemsBoundingRect());
        const int titlebar = window.getViewportPosition().obscuredHeight;
        const auto checkTrack = [&](const QScrollBar *bar, qreal overflow) -> QString {
            const auto axis = bar->orientation() == Qt::Vertical ? "vertical" : "horizontal";
            if (bar->isVisible() != (bar->minimum() < bar->maximum())
                || (overflow > tolerance && !bar->isVisible())
                || (overflow < -tolerance && bar->isVisible()))
                return QString("%1 range or visibility disagrees with overflow %2")
                        .arg(axis)
                        .arg(overflow);
            if (!bar->isVisible())
                return { };
            const QRect track(bar->mapTo(view, QPoint()), bar->size());
            if (viewport.intersects(track))
                return QString("viewport overlaps the %1 track").arg(axis);
            return { };
        };
        if (const auto error = checkTrack(horizontal, image.width() - viewport.width());
            !error.isEmpty())
            return error;
        if (const auto error = checkTrack(vertical, image.height() - viewport.height() + titlebar);
            !error.isEmpty())
            return error;
        if (first->isVisible() && !second->isVisible()) {
            if (verticalFirst
                && (image.left() < -tolerance || image.right() > viewport.width() + tolerance
                    || qAbs(image.center().x() - viewport.width() / 2.0) > tolerance))
                return QString("image X interval [%1,%2] is misplaced in width %3")
                        .arg(image.left())
                        .arg(image.right())
                        .arg(viewport.width());
            if (!verticalFirst
                && (image.top() < titlebar - tolerance
                    || image.bottom() > viewport.height() + tolerance
                    || qAbs(image.center().y() - (titlebar + viewport.height()) / 2.0) > tolerance))
                return QString("image Y interval [%1,%2] is misplaced in [%3,%4]")
                        .arg(image.top())
                        .arg(image.bottom())
                        .arg(titlebar)
                        .arg(viewport.height());
        }
        return { };
    };

    int singleBarSteps = 0;
    bool hadBoth = false;
    bool returnedToOne = false;
    const int start = 50;
    const int end = 125;
    for (int i = 0; i <= 2 * (end - start); ++i) {
        const int percent = end - qAbs(end - start - i);
        view->zoomAbsolute(percent / 100.0, Qv::CalculateViewportCenterPos);
        auto error = sample();
        QVERIFY2(error.isEmpty(),
                 qPrintable(QString("%1%, immediate: %2").arg(percent).arg(error)));
        QCoreApplication::processEvents();
        error = sample();
        QVERIFY2(error.isEmpty(), qPrintable(QString("%1%, settled: %2").arg(percent).arg(error)));
        if (first->isVisible() && !second->isVisible()) {
            ++singleBarSteps;
            returnedToOne |= hadBoth;
        }
        if (percent == end) {
            QVERIFY(horizontal->isVisible() && vertical->isVisible());
            hadBoth = true;
            horizontal->setValue(horizontal->maximum());
            vertical->setValue(vertical->maximum());
            QCoreApplication::processEvents();
            const QRectF image =
                    view->viewportTransform().mapRect(view->scene()->itemsBoundingRect());
            QVERIFY(qAbs(image.right() - view->viewport()->width()) <= tolerance);
            QVERIFY(qAbs(image.bottom() - view->viewport()->height()) <= tolerance);
        }
    }
    QVERIFY(singleBarSteps >= 10);
    QVERIFY(returnedToOne);
    QVERIFY(!horizontal->isVisible() && !vertical->isVisible());
}

void GraphicsViewTests::testRotatedVerticalScrollBarReachesTitlebar_data()
{
    QTest::addColumn<int>("angle");
    QTest::newRow("clockwise") << 90;
    QTest::newRow("counterclockwise") << -90;
}

void GraphicsViewTests::testRotatedVerticalScrollBarReachesTitlebar()
{
    QFETCH(int, angle);
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const int titlebar = window.getViewportPosition().obscuredHeight;
    auto *vertical = view->verticalScrollBar();
    const QSize full = view->maximumViewportSize();
    const int extent = vertical->sizeHint().width();
    constexpr int clearance = 4;
    QVERIFY(titlebar > clearance + 2);
    const QSize imageSize(full.height() + 90, full.width() - extent - clearance);
    const auto path = createTestImage(directory, "rotated-overflow", Qt::darkMagenta, imageSize);
    QVERIFY(!path.isEmpty());
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    view->rotateImage(angle);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY(vertical->isVisible());
    QVERIFY(!view->horizontalScrollBar()->isVisible());
    // A second, slightly larger zoom samples the vertical-only branch with the
    // vertical track already present and the rotated width close to the track.
    view->zoomAbsolute((imageSize.height() + 1.0) / imageSize.height(),
                       Qv::CalculateViewportCenterPos);
    auto imageRect = [view] {
        return view->viewportTransform().mapRect(view->scene()->itemsBoundingRect());
    };
    vertical->setValue(vertical->minimum());
    QCoreApplication::processEvents();
    QVERIFY2(qAbs(imageRect().top() - titlebar) <= 2.0,
             qPrintable(QString("rotated image top %1, usable top %2")
                                .arg(imageRect().top())
                                .arg(titlebar)));
    vertical->setValue(vertical->maximum());
    QCoreApplication::processEvents();
    QVERIFY(qAbs(imageRect().bottom() - view->viewport()->height()) <= 2.0);
    QVERIFY(!view->horizontalScrollBar()->isVisible());
}

// AC-SCROLLBAR-NATIVE-EXTENT
// AC-ZOOM-ENDPOINT-NO-REBOUND
// Test purpose: verify that the styled scrollbar geometry uses the same native
// extent as QGraphicsView and that a lower-right endpoint remains stable when
// a zoom-out uses the 200ms transition and delayed bounds constraint.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize mode and
// displays a 1200x1085 image with both scrollbars available.
// Input data: native scrollbar extent, both scrollbar maximums, a lower-right
// zoom target, and a 2.0x -> 1.6x zoom-out transition.
// Steps: compare each scrollbar thickness with PM_ScrollBarExtent, zoom in,
// move both bars to their maximums, zoom out at the lower-right target, wait
// for the transition endpoint, then inspect it again after the settle window.
// Expected result: the styled bars have the platform extent; the image edges
// coincide with the viewport at both checkpoints; scrollbar values and mapped
// edges do not change during the delayed constraint.
// Postcondition: the window, scrollbars, settings, and temporary image are released.
void GraphicsViewTests::testScrollBarGeometryMatchesViewMetricAndDoesNotRebound()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("scrollbar-native-extent"),
                                              Qt::darkRed, QSize(1200, 1085));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);

    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);

    const int nativeExtent = view->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, view);
    QCOMPARE(view->verticalScrollBar()->sizeHint().width(), nativeExtent);
    QCOMPARE(view->horizontalScrollBar()->sizeHint().height(), nativeExtent);

    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible()
                                     && view->verticalScrollBar()->isVisible(),
                             2000);
    const QPoint target(view->viewport()->rect().right(), view->viewport()->rect().bottom());
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
    QCoreApplication::processEvents();

    const auto mappedImageRect = [view]() {
        return view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    };
    const auto viewportRect = [view]() { return view->viewport()->rect(); };
    const auto edgesReachViewport = [&]() {
        const QRect image = mappedImageRect();
        const QRect viewport = viewportRect();
        constexpr int EdgeTolerance = 2;
        return qAbs(image.right() - viewport.right()) <= EdgeTolerance
                && qAbs(image.bottom() - viewport.bottom()) <= EdgeTolerance;
    };
    QVERIFY2(edgesReachViewport(), "The initial maximums did not expose both image edges");

    view->zoomAbsolute(1.6, target);
    QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1000);
    QCoreApplication::processEvents();
    const int immediateHorizontalValue = view->horizontalScrollBar()->value();
    const int immediateVerticalValue = view->verticalScrollBar()->value();
    const QRect immediateImageRect = mappedImageRect();
    const QRect immediateViewportRect = viewportRect();
    QVERIFY2(qAbs(immediateHorizontalValue - view->horizontalScrollBar()->maximum()) <= 1
                     && qAbs(immediateVerticalValue - view->verticalScrollBar()->maximum()) <= 1,
             "Zoom-out did not preserve the lower-right endpoint at transition end");
    QVERIFY2(edgesReachViewport(), "Zoom-out exposed a right or bottom blank region");

    QTest::qWait(700);
    QCoreApplication::processEvents();
    const QRect settledImageRect = mappedImageRect();
    const QRect settledViewportRect = viewportRect();
    QCOMPARE(view->horizontalScrollBar()->value(), immediateHorizontalValue);
    QCOMPARE(view->verticalScrollBar()->value(), immediateVerticalValue);
    QCOMPARE(settledImageRect, immediateImageRect);
    QCOMPARE(settledViewportRect, immediateViewportRect);
    QVERIFY2(edgesReachViewport(), "The delayed bounds constraint changed the endpoint geometry");

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-SCROLLBAR-VISUAL-ENDPOINT
// Test purpose: verify the handle style leaves no movement-direction inset at
// either scrollbar endpoint.
// Preconditions: the production light-theme scrollbar style is available.
// Input data: the vertical and horizontal style rules returned by the view.
// Steps: read both handle rules and inspect their directional margins.
// Expected result: vertical movement margins are zero while its side margin is
// one pixel; horizontal movement margins are zero while its side margin is
// one pixel.
// Postcondition: no widget or persistent setting is changed.
void GraphicsViewTests::testScrollBarHandleTrackEndpoints()
{
    const QString style = QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Light);
    QVERIFY(style.contains(
            QStringLiteral("QScrollBar::handle:vertical { min-height: 24px; margin: 0px 1px; }")));
    QVERIFY(style.contains(
            QStringLiteral("QScrollBar::handle:horizontal { min-width: 24px; margin: 1px 0px; }")));
    QVERIFY(!style.contains(QStringLiteral("margin: 2px 1px")));
    QVERIFY(!style.contains(QStringLiteral("margin: 1px 2px")));
}

// AC-ZOOM-BOTTOM-RIGHT-STABLE
// Test purpose: verify that zooming near the lower-right image area remains
// anchored when a horizontal AsNeeded scrollbar appears and after the delayed
// scaling/layout phase completes.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize mode and
// displays a 620x420 image; the image initially fits, while a 1.25x zoom
// introduces horizontal overflow and leaves enough vertical range for a
// lower-right scene anchor to remain attainable.
// Input data: target viewport point 40px inside the lower-right corner and a
// zoom level of 1.25.
// Steps: record the scene point under the target, zoom at that point, wait for
// the horizontal scrollbar to appear, record the mapped anchor immediately,
// then wait 150ms and record it again.
// Expected result: both bars are visible, and the mapped image origin is the
// nearest origin that keeps the usable viewport covered at both checkpoints;
// an exact scene-point placement is used when it is feasible, but it cannot
// create blank space beyond the image. No second position jump is observable.
// Postcondition: the window, scrollbars, and temporary image are released.
void GraphicsViewTests::testZoomAtBottomRightKeepsAnchorAcrossHorizontalScrollbar()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("zoom-bottom-right-scrollbar"),
                                              Qt::darkYellow, QSize(620, 420));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(!view->horizontalScrollBar()->isVisible()
                                     && !view->verticalScrollBar()->isVisible(),
                             2000);

    QRect usableViewport = view->viewport()->rect();
    usableViewport.setTop(window.getViewportPosition().obscuredHeight);
    const QPoint target(usableViewport.right() - 40, usableViewport.bottom() - 100);
    const QPointF anchorScene = view->mapToScene(target);
    qInfo() << "FOVELLE_BOTTOM_RIGHT_ANCHOR"
            << "before=" << view->mapFromScene(anchorScene)
            << "image=" << view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect()
            << "viewport=" << view->viewport()->rect();
    view->zoomAbsolute(1.25, target);

    const auto expectedNearestCoveredOrigin = [&]() {
        const QRectF imageScene = view->scene()->itemsBoundingRect();
        const QRect image = view->mapFromScene(imageScene).boundingRect();
        QRect usable = view->viewport()->rect();
        usable.setTop(window.getViewportPosition().obscuredHeight);
        const qreal anchorU = imageScene.width() > 0.0
                ? qBound<qreal>(0.0, (anchorScene.x() - imageScene.left()) / imageScene.width(),
                                1.0)
                : 0.5;
        const qreal anchorV = imageScene.height() > 0.0
                ? qBound<qreal>(0.0, (anchorScene.y() - imageScene.top()) / imageScene.height(),
                                1.0)
                : 0.5;
        const qreal preferredLeft = target.x() - anchorU * image.width();
        const qreal preferredTop = target.y() - anchorV * image.height();
        const qreal expectedLeft = image.width() > usable.width() + 1
                ? qBound<qreal>(usable.right() - image.width() + 1.0, preferredLeft, usable.left())
                : usable.left() + (usable.width() - image.width()) / 2.0;
        const qreal expectedTop = image.height() > usable.height() + 1
                ? qBound<qreal>(usable.bottom() - image.height() + 1.0, preferredTop, usable.top())
                : usable.top() + (usable.height() - image.height()) / 2.0;
        return QPointF(expectedLeft, expectedTop);
    };

    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible(), 2000);
    QVERIFY(view->verticalScrollBar()->isVisible());
    QCoreApplication::processEvents();
    const QRect imageAfterLayout =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPointF expectedAfterLayout = expectedNearestCoveredOrigin();
    qInfo() << "FOVELLE_BOTTOM_RIGHT_ANCHOR"
            << "target=" << target << "after_layout=" << view->mapFromScene(anchorScene)
            << "image=" << imageAfterLayout << "viewport=" << view->viewport()->rect()
            << "hbar=" << view->horizontalScrollBar()->geometry();
    QVERIFY2(qAbs(imageAfterLayout.left() - expectedAfterLayout.x()) <= 2.0
                     && qAbs(imageAfterLayout.top() - expectedAfterLayout.y()) <= 2.0,
             "The automatic scrollbars did not choose the nearest covered image origin");

    QTest::qWait(150);
    QCoreApplication::processEvents();
    const QRect imageAfterSettling =
            view->mapFromScene(view->scene()->itemsBoundingRect()).boundingRect();
    const QPointF expectedAfterSettling = expectedNearestCoveredOrigin();
    const QPointF anchorAfterSettling = view->mapFromScene(anchorScene);
    qInfo() << "FOVELLE_BOTTOM_RIGHT_ANCHOR"
            << "target=" << target << "after_settling=" << anchorAfterSettling
            << "image=" << imageAfterSettling << "hbar=" << view->horizontalScrollBar()->geometry();
    QVERIFY2(qAbs(imageAfterSettling.left() - expectedAfterSettling.x()) <= 2.0
                     && qAbs(imageAfterSettling.top() - expectedAfterSettling.y()) <= 2.0,
             "The delayed zoom/layout phase did not preserve the nearest covered image origin");

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-ZOOM-MANUAL-PAN-OVERRIDES-ANCHOR
// Test purpose: verify that an explicit scrollbar pan wins over the delayed
// anchor created by the preceding zoom operation.
// Preconditions: a visible 640x480 Cocoa window uses OriginalSize mode and
// displays a 2048x1536 image with vertical overflow at 2.0x.
// Input data: a 2.0x zoom, the vertical scrollbar maximum, and the 150ms
// pending-anchor delay used by the production zoom transaction.
// Steps: zoom the image, drag the vertical scrollbar to maximum before the
// delayed callback fires, wait past that callback, and map the image bottom.
// Expected result: the scrollbar remains at maximum and the image bottom stays
// within two pixels of the viewport bottom; the old zoom center is not replayed.
// Postcondition: the window, scrollbar, temporary image, and test settings are released.
void GraphicsViewTests::testManualScrollCancelsPendingZoomAnchor()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed]() {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("manual-pan-cancels-zoom-anchor"),
                                              Qt::darkMagenta, QSize(2048, 1536));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);

    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    auto *verticalScrollBar = view->verticalScrollBar();
    QVERIFY2(verticalScrollBar->maximum() > verticalScrollBar->minimum(),
             "The zoomed image did not expose a vertical scrollbar range synchronously");

    // Drive the same QAbstractSlider semantic signals as a thumb drag without
    // handing a native Cocoa mouse grab to the next test in this process. A
    // real drag emits sliderMoved/actionTriggered; this deterministic path
    // exercises both production cancellation hooks and is stable on hosted
    // macOS runners with different scrollbar implementations.
    verticalScrollBar->setSliderPosition(verticalScrollBar->maximum());
    verticalScrollBar->triggerAction(QAbstractSlider::SliderMove);
    QCoreApplication::processEvents();
    const int selectedMaximum = verticalScrollBar->maximum();
    QVERIFY2(qAbs(verticalScrollBar->value() - selectedMaximum) <= 1,
             "The vertical scrollbar did not reach its selected maximum");

    QTest::qWait(250);
    QCoreApplication::processEvents();
    const int settledMaximum = verticalScrollBar->maximum();
    QVERIFY2(qAbs(verticalScrollBar->value() - settledMaximum) <= 1,
             "The delayed zoom anchor moved the scrollbar away from the current maximum");

    const QRectF imageRect = view->scene()->itemsBoundingRect();
    const QPointF imageBottom =
            view->mapFromScene(QPointF(imageRect.center().x(), imageRect.bottom()));
    QVERIFY2(qAbs(imageBottom.y() - view->viewport()->rect().bottom()) <= 2.0,
             "The delayed zoom anchor moved the manually selected bottom edge");

    window.close();
}

// AC-SCROLLBAR-TITLEBAR-INSET
// Test purpose: verify the physical vertical scrollbar begins below the
// macOS full-size titlebar area instead of being covered by it.
// Preconditions: a Cocoa MainWindow is shown with full-size content enabled and
// the titlebar reports a positive obscured height.
// Input data: a 1600x1600 PNG, OriginalSize mode, and a 640x480 window.
// Steps: open the overflowing image, wait for the vertical scrollbar, map its
// top-left into QVGraphicsView coordinates, and compare it with obscuredHeight.
// Expected result: the mapped vertical scrollbar top is at or below the first
// unobscured row while its bottom/overflow behavior remains available.
// Postcondition: the window, scrollbar, and temporary image are released.
void GraphicsViewTests::testVerticalScrollBarAvoidsTitlebarOverlap()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, QStringLiteral("scrollbar-titlebar"),
                                              Qt::darkCyan, QSize(1600, 1600));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(window.getViewportPosition().obscuredHeight > 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(view->verticalScrollBar()->isVisible(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(view->verticalScrollBar()->mapTo(view, QPoint()).y()
                                     >= window.getViewportPosition().obscuredHeight,
                             2000);

    const int barTop = view->verticalScrollBar()->mapTo(view, QPoint()).y();
    const int obscuredHeight = window.getViewportPosition().obscuredHeight;
    qInfo("FOVELLE_SCROLLBAR_SAFE_AREA bar_top=%d obscured_height=%d", barTop, obscuredHeight);
    QVERIFY(barTop >= obscuredHeight);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SCROLLBAR-THEME
// Test purpose: verify the scrollbar handle and track stylesheet follows the
// persisted Light/Dark Theme and updates live without reopening the image.
// Preconditions: a visible window has a horizontally overflowing image.
// Input data: Light Theme followed by Dark Theme through SettingsManager.
// Steps: inspect both scrollbar styles under Light, write Dark to QSettings,
// reload settings, and inspect the same widgets again.
// Expected result: the Light and Dark styles are exact theme-specific contracts,
// including distinct track and handle colors, and the dynamic theme property
// changes on both bars.
// Postcondition: the original Theme setting and window are restored.
void GraphicsViewTests::testScrollBarsMatchTheme()
{
    ScopedOptionValues options(
            { { "theme", static_cast<int>(Qv::Theme::Light) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "scroll-theme", Qt::darkGreen, QSize(1600, 100));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->isVisible(), 2000);

    const auto *horizontal = view->horizontalScrollBar();
    const auto *vertical = view->verticalScrollBar();
    QCOMPARE(horizontal->styleSheet(), QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Light));
    QCOMPARE(vertical->styleSheet(), QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Light));
    QCOMPARE(horizontal->property("scrollBarTheme").toInt(), static_cast<int>(Qv::Theme::Light));
    QVERIFY(horizontal->styleSheet().contains("QScrollBar::handle"));
    QVERIFY(horizontal->styleSheet().contains("QScrollBar::add-page"));
    const auto verifyContrast = [](const QString &style) {
        auto colors = QRegularExpression(QStringLiteral("#[0-9a-f]{6}")).globalMatch(style);
        const auto luminance = [](const QColor &color) {
            const auto linear = [](const double component) {
                return component <= 0.04045 ? component / 12.92
                                            : std::pow((component + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF())
                    + 0.0722 * linear(color.blueF());
        };
        QVERIFY(colors.hasNext());
        const double track = luminance(QColor(colors.next().captured()));
        QVERIFY(colors.hasNext());
        const double handle = luminance(QColor(colors.next().captured()));
        QVERIFY((qMax(track, handle) + 0.05) / (qMin(track, handle) + 0.05) >= 3.0);
        QVERIFY(style.contains("QScrollBar::handle:focus"));
    };
    verifyContrast(horizontal->styleSheet());

    QSettings settings;
    settings.setValue("options/theme", static_cast<int>(Qv::Theme::Dark));
    settings.sync();
    qvApp->getSettingsManager().loadSettings();
    QTRY_COMPARE_WITH_TIMEOUT(horizontal->styleSheet(),
                              QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Dark), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(vertical->styleSheet(),
                              QVGraphicsView::scrollBarStyleSheet(Qv::Theme::Dark), 2000);
    QCOMPARE(horizontal->property("scrollBarTheme").toInt(), static_cast<int>(Qv::Theme::Dark));
    QVERIFY(horizontal->styleSheet().contains("#2f2f2f"));
    verifyContrast(horizontal->styleSheet());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-GESTURE-PERF
// Test purpose: verify native gesture delivery and record response metrics.
// Preconditions: a 1600x900 image is loaded at 1:1 with both scroll axes
// available; the test runs on the Cocoa event loop.
// Input data: 240 accepted PanNativeGesture events with 1-pixel alternating
// deltas, bracketed by Begin/End events.
// Steps: time each event dispatch and record average, P99, maximum, and stream
// throughput.
// Expected result: all events are accepted.
// Postcondition: the window, fixture, and temporary event state are released.
void GraphicsViewTests::testNativeGestureResponsePerformance()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "native-gesture-performance", Qt::darkMagenta, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
    QCoreApplication::processEvents();

    constexpr int eventCount = 240;
    const QPoint gesturePosition = view->viewport()->rect().center();
    QVector<double> samples;
    samples.reserve(eventCount);
    QVERIFY(sendNativeGesture(view, Qt::BeginNativeGesture, gesturePosition));
    QElapsedTimer streamTimer;
    streamTimer.start();
    for (int i = 0; i < eventCount; ++i) {
        QElapsedTimer eventTimer;
        eventTimer.start();
        QVERIFY(sendNativeGesture(view, Qt::PanNativeGesture, gesturePosition, 0.0,
                                  QPointF(i % 2 == 0 ? 1.0 : -1.0, i % 3 == 0 ? 1.0 : -1.0)));
        samples.append(eventTimer.nsecsElapsed() / 1000000.0);
    }
    const double streamMilliseconds = streamTimer.nsecsElapsed() / 1000000.0;
    QVERIFY(sendNativeGesture(view, Qt::EndNativeGesture, gesturePosition));

    std::sort(samples.begin(), samples.end());
    const double averageMilliseconds =
            std::accumulate(samples.cbegin(), samples.cend(), 0.0) / samples.size();
    const int p99Index = qMax(0, static_cast<int>(qCeil(samples.size() * 0.99)) - 1);
    const double p99Milliseconds = samples.at(p99Index);
    const double maximumMilliseconds = samples.constLast();
    const double throughput = eventCount / (streamMilliseconds / 1000.0);
    qInfo().noquote() << QStringLiteral("GESTURE_PERF average_ms=%1 p99_ms=%2 max_ms=%3 "
                                        "throughput_events_per_second=%4 count=%5")
                                 .arg(averageMilliseconds, 0, 'f', 3)
                                 .arg(p99Milliseconds, 0, 'f', 3)
                                 .arg(maximumMilliseconds, 0, 'f', 3)
                                 .arg(throughput, 0, 'f', 3)
                                 .arg(eventCount);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-PAN-MACOS-PRESENTATION
// Test purpose: verify raster-image panning bypasses Qt's Cocoa backing store
// once the persistent native SDR tile surface is visible.
// Preconditions: a visible 640x480 Cocoa window contains a 1600x900 raster
// image at 2:1 and both scroll axes have room to move.
// Input data: one six-pixel horizontal scrollbar change after all opening
// paints have settled.
// Steps: wait for the authoritative native surface, record Qt paint events,
// pan once, and inspect native compositor submissions.
// Expected result: the tile transform advances without any Qt viewport paint.
// Postcondition: the recorder, window, fixture, and settings are released.
void GraphicsViewTests::testRasterPanUsesCompleteRepaintOnMacOS()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "raster-pan-partial-repaint", Qt::darkCyan, QSize(1600, 900));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    // Force a non-sticky zoom well above the viewport size. This also makes
    // the test independent of the previous session's window geometry and the
    // timing of the initial calculated-zoom restoration.
    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!view->isZoomTransitionRunning(), 1500);
    view->horizontalScrollBar()->setValue(
            (view->horizontalScrollBar()->minimum() + view->horizontalScrollBar()->maximum()) / 2);
    QCoreApplication::processEvents();
    view->viewport()->repaint();
    QCoreApplication::processEvents();

    QScrollBar *bar = view->horizontalScrollBar();
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().usesNativeSDRMetalRenderer(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::NoViewportUpdate, 5000);
    const auto beforePan = view->nativePresentation().nativeMetalRendererDiagnostics();
    QVERIFY(beforePan.usesPersistentSDRTileSurface);
    QVERIFY(!view->viewport()->testAttribute(Qt::WA_NativeWindow));
    QVERIFY(!view->viewport()->windowHandle());
    QVERIFY(!view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));
    PaintRegionRecorder productionRecorder;
    view->viewport()->installEventFilter(&productionRecorder);
    bar->setValue(bar->value() + 6);
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation()
                                             .nativeMetalRendererDiagnostics()
                                             .compositorGeometryUpdateCount
                                     > beforePan.compositorGeometryUpdateCount,
                             1000);
    QTest::qWait(50);
    view->viewport()->removeEventFilter(&productionRecorder);
    qInfo().noquote() << QStringLiteral("SDR_PAN_PRESENTATION qt_paints=%1 compositor_updates=%2")
                                 .arg(productionRecorder.recordedAreas().size())
                                 .arg(view->nativePresentation()
                                              .nativeMetalRendererDiagnostics()
                                              .compositorGeometryUpdateCount
                                      - beforePan.compositorGeometryUpdateCount);
    QVERIFY(productionRecorder.recordedAreas().isEmpty());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-INT-SAMPLE-PAN
// Test purpose: exercise real, externally supplied SDR files through the full
// decoder -> native Metal layer path and verify the macOS presentation policy
// selected for each supplied format.
// Preconditions: FOVELLE_SDR_SAMPLE_DIR names a readable directory containing
// one or more supported SDR image documents.
// Input data: every regular file in the supplied directory.
// Steps: load each image, wait for raster Metal presentation, force an
// overflowing zoom, pan by six pixels, and inspect Qt paint plus Metal frame
// counters. Expected result: raster images present from the independent native
// layer with Qt viewport painting parked; vector documents retain Qt's bounded
// tile path (covered independently by TC-EPS-VECTOR-PAN-PARTIAL-REPAINT).
// Postcondition: the recorder, window, samples, and settings are released.
void SDRSampleInteractionTests::testProvidedSamplesUseMacOSPanPresentationPolicy()
{
    const QString sampleDirectory = QString::fromUtf8(qgetenv("FOVELLE_SDR_SAMPLE_DIR"));
    const QDir directory(sampleDirectory);
    QVERIFY2(!sampleDirectory.isEmpty() && directory.exists(), qPrintable(sampleDirectory));
    const QFileInfoList samples = directory.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
    QVERIFY2(!samples.isEmpty(), qPrintable(sampleDirectory));

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(1200, 800);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);

    for (const QFileInfo &sample : samples) {
        window.openFile(sample.absoluteFilePath());
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  sample.absoluteFilePath(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
        const auto &details = window.getCurrentFileDetails();
        QVERIFY2(!details.isNativeHDRLoaded, qPrintable(sample.fileName()));
        QVERIFY2(!details.loadedPixmapSize.isEmpty(), qPrintable(sample.fileName()));
        QCOMPARE(view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent), details.isVectorLoaded);
        if (!details.isVectorLoaded) {
            QVERIFY2(details.isNativeSDRLoaded, qPrintable(sample.fileName()));
            QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().usesNativeSDRMetalRenderer(),
                                     10000);
            QTRY_VERIFY_WITH_TIMEOUT(
                    view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented,
                    30000);
            QTRY_VERIFY_WITH_TIMEOUT(view->viewportUpdateMode() == QGraphicsView::NoViewportUpdate,
                                     3000);
        }

        // The supplied SVG logo and portrait EPS are much narrower than the
        // test viewport. 16:1 guarantees horizontal overflow for every sample
        // while remaining well below the common 64:1 zoom ceiling.
        view->zoomAbsolute(16.0, Qv::CalculateViewportCenterPos);
        QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->maximum()
                                         > view->horizontalScrollBar()->minimum(),
                                 2000);
        QScrollBar *bar = view->horizontalScrollBar();
        const int centerValue = (bar->minimum() + bar->maximum()) / 2;
        bar->setValue(centerValue);
        QCoreApplication::processEvents();
        if (details.isVectorLoaded)
            view->viewport()->repaint();
        QCoreApplication::processEvents();
        // Exclude one-time scrollbar/layout work from the measured pan.
        bar->setValue(centerValue + 6);
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        bar->setValue(centerValue);
        QCoreApplication::processEvents(QEventLoop::AllEvents);

        PaintRegionRecorder recorder;
        view->viewport()->installEventFilter(&recorder);
        const quint64 requestedBefore = view->nativePresentation()
                                                .nativeMetalRendererDiagnostics()
                                                .requestedRenderGeneration;
        QElapsedTimer timer;
        timer.start();
        bar->setValue(bar->value() + 6);
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        if (details.isVectorLoaded)
            QTRY_VERIFY_WITH_TIMEOUT(!recorder.recordedAreas().isEmpty(), 1000);
        else
            QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation()
                                                             .nativeMetalRendererDiagnostics()
                                                             .requestedRenderGeneration
                                                     > requestedBefore
                                             && view->nativePresentation()
                                                             .nativeMetalRendererDiagnostics()
                                                             .presentedRenderGeneration
                                                     >= view->nativePresentation()
                                                                .nativeMetalRendererDiagnostics()
                                                                .requestedRenderGeneration,
                                     3000);
        const double elapsedMilliseconds = timer.nsecsElapsed() / 1000000.0;
        view->viewport()->removeEventFilter(&recorder);

        const qint64 viewportArea =
                static_cast<qint64>(view->viewport()->width()) * view->viewport()->height();
        const qint64 maximumPaintArea = recorder.recordedAreas().isEmpty()
                ? 0
                : *std::max_element(recorder.recordedAreas().cbegin(),
                                    recorder.recordedAreas().cend());
        const qreal dirtyRatio = static_cast<qreal>(maximumPaintArea) / viewportArea;
        qInfo().noquote() << QStringLiteral(
                                     "SDR_SAMPLE_PAN file=%1 size=%2x%3 decode_ms=%4 "
                                     "pan_dispatch_and_present_ms=%5 dirty_ratio=%6 metal=%7")
                                     .arg(sample.fileName())
                                     .arg(details.loadedPixmapSize.width())
                                     .arg(details.loadedPixmapSize.height())
                                     .arg(details.decodeMilliseconds, 0, 'f', 3)
                                     .arg(elapsedMilliseconds, 0, 'f', 3)
                                     .arg(dirtyRatio, 0, 'f', 6)
                                     .arg(details.isNativeSDRLoaded ? QStringLiteral("true")
                                                                    : QStringLiteral("false"));
        if (!details.isVectorLoaded) {
            QCOMPARE(maximumPaintArea, 0);
            QVERIFY(view->nativePresentation().nativeMetalRendererDiagnostics().sdrImageActive);
        }
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-AVIF-ZOOM-FULLSCREEN-EXIT
// Test purpose: reproduce the reported AVIF -> zoom -> full-screen -> exit path
// and detect stale native-layer geometry, blank frames, image jumps, or a
// changed scene point under the usable viewport center after restoring the window.
// Preconditions: macOS screen capture is available and the supplied 1.avif is
// readable; the test runs with a visible Cocoa window.
// Input data: FOVELLE_FULLSCREEN_SDR_IMAGE, or the reported 1.avif path.
// Steps: activate the native SDR renderer, zoom to 2x, then sample the display
// while entering and leaving full screen for three round trips.
// Expected result: every sample retains visible image texture and chromatic
// content, image motion stays continuous, layer geometry matches, and the
// scene point at viewport center is restored after each exit.
// Postcondition: full-screen mode is exited and the test window is closed.
void SDRSampleInteractionTests::testProvidedRasterFullScreenTransitionKeepsImageVisible()
{
    const QString samplePath = qEnvironmentVariable(
            "FOVELLE_FULLSCREEN_SDR_IMAGE",
            QStringLiteral("/Volumes/CRYSTAL/仓库/Fovelle App/sdr_test/1.avif"));
    QVERIFY2(QFileInfo(samplePath).isFile(), qPrintable(samplePath));

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    QScreen *screen = QGuiApplication::primaryScreen();
    QVERIFY(screen);
    window.setGeometry(QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, QSize(1200, 800),
                                           screen->availableGeometry()));
    window.show();
    window.raise();
    window.activateWindow();
    auto cleanup = qScopeGuard([&]() {
        if (window.isFullScreen())
            window.toggleFullScreen();
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    window.openFile(samplePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
    QVERIFY(window.getCurrentFileDetails().isNativeSDRLoaded);
    QVERIFY(view->nativePresentation().usesNativeSDRMetalRenderer());
    view->zoomAbsolute(2.0, view->viewport()->rect().center());
    QTRY_VERIFY_WITH_TIMEOUT(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 2.0), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->nativePresentation().nativeMetalRendererDiagnostics().drawableGeometryMatches,
            3000);
    const auto usableViewportCenter = [&]() {
        QRect rect = view->viewport()->rect();
        rect.setTop(window.getViewportPosition().obscuredHeight);
        return rect.center();
    };
    screen = window.screen();
    QVERIFY(screen);
    const auto sampleDisplay = [&]() -> std::optional<QPointF> {
        const QImage capture = screen->grabWindow(0).toImage();
        if (capture.isNull())
            return std::nullopt;
        const QImage probe =
                capture.scaled(QSize(360, 240), Qt::KeepAspectRatio, Qt::FastTransformation)
                        .convertToFormat(QImage::Format_RGB32);
        const int centerX = probe.width() / 2;
        const int centerY = probe.height() / 2;
        long double brightnessSum = 0.0;
        long double brightnessSquaredSum = 0.0;
        int centerSampleCount = 0;
        for (int y = qMax(0, centerY - 8); y < qMin(probe.height(), centerY + 8); ++y) {
            const QRgb *line = reinterpret_cast<const QRgb *>(probe.constScanLine(y));
            for (int x = qMax(0, centerX - 8); x < qMin(probe.width(), centerX + 8); ++x) {
                const qreal brightness = Qv::getPerceivedBrightness(QColor::fromRgb(line[x]));
                brightnessSum += brightness;
                brightnessSquaredSum += brightness * brightness;
                ++centerSampleCount;
            }
        }
        const long double centerMean = brightnessSum / qMax(centerSampleCount, 1);
        const long double centerVariance =
                brightnessSquaredSum / qMax(centerSampleCount, 1) - centerMean * centerMean;
        if (centerVariance < 0.0004L)
            return std::nullopt;
        quint64 contentPixels = 0;
        long double weightedX = 0.0;
        long double weightedY = 0.0;
        for (int y = 0; y < probe.height(); y += 2) {
            const QRgb *line = reinterpret_cast<const QRgb *>(probe.constScanLine(y));
            for (int x = 0; x < probe.width(); x += 2) {
                const QColor color = QColor::fromRgb(line[x]);
                const int maximum = qMax(color.red(), qMax(color.green(), color.blue()));
                const int minimum = qMin(color.red(), qMin(color.green(), color.blue()));
                if (maximum - minimum < 42 || maximum < 48)
                    continue;
                ++contentPixels;
                weightedX += x;
                weightedY += y;
            }
        }
        const quint64 sampledPixels = static_cast<quint64>((probe.width() + 1) / 2)
                * static_cast<quint64>((probe.height() + 1) / 2);
        if (contentPixels < sampledPixels / 30)
            return std::nullopt;
        return QPointF(static_cast<qreal>(weightedX / contentPixels) / probe.width(),
                       static_cast<qreal>(weightedY / contentPixels) / probe.height());
    };
    const auto sampleTransition = [&](const bool entering) {
        QVector<QPointF> centers;
        QElapsedTimer timer;
        timer.start();
        window.toggleFullScreen();
        while (timer.elapsed() < 1200) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            if (view->nativePresentation().usesNativeSDRMetalRenderer()
                && !view->nativePresentation()
                            .nativeMetalRendererDiagnostics()
                            .drawableGeometryMatches)
                return QVector<QPointF>();
            const auto center = sampleDisplay();
            if (!center.has_value())
                return QVector<QPointF>();
            centers.append(*center);
            if (entering ? window.isFullScreen() : !window.isFullScreen()) {
                // Continue sampling through AppKit's native handoff, not just
                // until Qt publishes its requested window state.
                if (timer.elapsed() > 650)
                    break;
            }
            QTest::qWait(8);
        }
        if (centers.size() < 8)
            return QVector<QPointF>();
        const qreal maximumStep = 0.14;
        for (qsizetype index = 1; index < centers.size(); ++index)
            if (QLineF(centers[index - 1], centers[index]).length() > maximumStep)
                return QVector<QPointF>();
        return centers;
    };

    const bool initialImagePresented =
            waitForTestCondition([&]() { return sampleDisplay().has_value(); }, 5000);
    QVERIFY2(initialImagePresented,
             "The source image center did not reach the display before the test transition");
    const auto before = sampleDisplay();
    QVERIFY2(before.has_value(), "The supplied SDR image was not visible before full screen");
    for (int cycle = 0; cycle < 3; ++cycle) {
        const auto enterFrames = sampleTransition(true);
        QVERIFY2(!enterFrames.isEmpty(),
                 "The SDR image flashed or jumped during full-screen entry");
        QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 5000);
        const auto fullScreen = sampleDisplay();
        QVERIFY(fullScreen.has_value());
        const QPointF fullscreenCenterScenePoint = view->mapToScene(usableViewportCenter());
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 2.0));
        const auto exitFrames = sampleTransition(false);
        QVERIFY2(!exitFrames.isEmpty(), "The SDR image flashed or jumped during full-screen exit");
        QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
        const auto normal = sampleDisplay();
        QVERIFY(normal.has_value());
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 2.0));
        const QPointF restoredCenterScenePoint = view->mapToScene(usableViewportCenter());
        QVERIFY2(QLineF(fullscreenCenterScenePoint, restoredCenterScenePoint).length() <= 2.0,
                 "The viewport-center scene point jumped when full screen exited");
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    cleanup.dismiss();
}

// TC-SDR-INT-AUTHORITATIVE-PIXELS
// Test purpose: prove zoom never presents a bounded proxy followed by a later
// refinement. Every SDR Metal frame must use the authoritative decoded tiles.
void SDRSampleInteractionTests::testProvidedRasterStaysAuthoritativeDuringInteraction()
{
    const QDir directory(QString::fromUtf8(qgetenv("FOVELLE_SDR_SAMPLE_DIR")));
    const QString samplePath = directory.filePath(QStringLiteral("2.png"));
    QVERIFY2(QFileInfo::exists(samplePath), qPrintable(samplePath));

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "preloadingmode", Qv::AdjacentPreloadDistance },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1200, 800);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.openFile(samplePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().usesNativeSDRMetalRenderer(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 10000);

    const auto before = view->nativePresentation().nativeMetalRendererDiagnostics();
    QVERIFY(before.usesMaterializedSDRTiles);
    QVERIFY(before.sdrTileCount > 0);
    QCOMPARE(before.sdrAuthoritativePresentedFrameCount, before.presentedFrameCount);
    QElapsedTimer responseTimer;
    responseTimer.start();
    view->zoomAbsolute(16.0, Qv::CalculateViewportCenterPos);
    while (view->nativePresentation()
                           .nativeMetalRendererDiagnostics()
                           .sdrAuthoritativePresentedFrameCount
                   <= before.sdrAuthoritativePresentedFrameCount
           && responseTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        QTest::qWait(1);
    }
    QVERIFY(view->nativePresentation()
                    .nativeMetalRendererDiagnostics()
                    .sdrAuthoritativePresentedFrameCount
            > before.sdrAuthoritativePresentedFrameCount);
    const double responseMilliseconds = responseTimer.nsecsElapsed() / 1000000.0;
    const auto after = view->nativePresentation().nativeMetalRendererDiagnostics();
    QCOMPARE(after.sdrAuthoritativePresentedFrameCount, after.presentedFrameCount);
    QVERIFY(after.usesSDRFullSingleImage);
    qInfo().noquote() << QStringLiteral("SDR_AUTHORITATIVE_INTERACTION {\"response_ms\":%1,"
                                        "\"tiles_total\":%2,\"tiles_visible\":%3,"
                                        "\"authoritative_frames\":%4,\"full_single_image\":%5}")
                                 .arg(responseMilliseconds, 0, 'f', 3)
                                 .arg(after.sdrTileCount)
                                 .arg(after.sdrVisibleTileCount)
                                 .arg(after.sdrAuthoritativePresentedFrameCount)
                                 .arg(after.usesSDRFullSingleImage ? QStringLiteral("true")
                                                                   : QStringLiteral("false"));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-SYS-120HZ
// Test purpose: drive 48 production scrollbar updates at 8 ms cadence and
// verify that persistent full-resolution SDR tiles consume them as bounded
// Core Animation transform submissions rather than Qt/CI rerasterizations.
// FOVELLE_SDR_BUDGET_SAMPLE can replace the default supplied 2.png to measure
// the same interaction with an externally supplied oversized raster.
void SDRSampleInteractionTests::testProvidedRaster120HzInteractionProbe()
{
    ScopedEnvironmentValue interactionEnvironment("FOVELLE_HDR_TEST_120HZ_INTERACTION");
    qputenv("FOVELLE_HDR_TEST_120HZ_INTERACTION", "1");
    const QDir directory(QString::fromUtf8(qgetenv("FOVELLE_SDR_SAMPLE_DIR")));
    const QString requestedBudgetSample = QString::fromUtf8(qgetenv("FOVELLE_SDR_BUDGET_SAMPLE"));
    const QString samplePath = requestedBudgetSample.isEmpty()
            ? directory.filePath(QStringLiteral("2.png"))
            : requestedBudgetSample;
    QVERIFY2(QFileInfo::exists(samplePath), qPrintable(samplePath));

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "preloadingmode", Qv::AdjacentPreloadDistance },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1200, 800);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.openFile(samplePath);
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().usesNativeSDRMetalRenderer(), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation()
                                             .nativeMetalRendererDiagnostics()
                                             .compositorInteractiveSubmissionCount
                                     >= 30,
                             7000);
    const auto diagnostics = view->nativePresentation().nativeMetalRendererDiagnostics();
    qInfo().noquote() << QStringLiteral("SDR_GEOMETRY_BUDGET {\"interactive_submissions\":%1,"
                                        "\"presented_frames\":%2,\"last_interval_ms\":%3,"
                                        "\"missed_deadlines\":%4,\"callbacks\":%5,"
                                        "\"deferred_callbacks\":%6,\"gpu_ms\":%7,"
                                        "\"encode_ms\":%8,\"request_to_present_ms\":%9,"
                                        "\"max_interactive_gpu_ms\":%10,"
                                        "\"max_interactive_encode_ms\":%11,"
                                        "\"display_max_fps\":%12,\"requested_min_fps\":%13,"
                                        "\"requested_max_fps\":%14,\"display_can_present_240\":%15,"
                                        "\"persistent_tiles\":%16,\"file\":\"%17\"}")
                                 .arg(diagnostics.compositorInteractiveSubmissionCount)
                                 .arg(diagnostics.presentedFrameCount)
                                 .arg(diagnostics.lastPresentedIntervalMilliseconds, 0, 'f', 3)
                                 .arg(diagnostics.missedTargetDeadlineCount)
                                 .arg(diagnostics.displayLinkCallbackCount)
                                 .arg(diagnostics.deferredDisplayLinkCallbackCount)
                                 .arg(diagnostics.lastGPUExecutionMilliseconds, 0, 'f', 3)
                                 .arg(diagnostics.lastRenderMilliseconds, 0, 'f', 3)
                                 .arg(diagnostics.lastRequestToPresentationMilliseconds, 0, 'f', 3)
                                 .arg(diagnostics.maximumInteractiveGPUExecutionMilliseconds, 0,
                                      'f', 3)
                                 .arg(diagnostics.maximumInteractiveRenderMilliseconds, 0, 'f', 3)
                                 .arg(diagnostics.displayMaximumFramesPerSecond)
                                 .arg(diagnostics.requestedFrameRateMinimum, 0, 'f', 0)
                                 .arg(diagnostics.requestedFrameRateMaximum, 0, 'f', 0)
                                 .arg(diagnostics.displayCanPresent240FPS ? QStringLiteral("true")
                                                                          : QStringLiteral("false"))
                                 .arg(diagnostics.usesPersistentSDRTileSurface
                                              ? QStringLiteral("true")
                                              : QStringLiteral("false"))
                                 .arg(QFileInfo(samplePath).fileName());
    QVERIFY(diagnostics.usesCAMetalDisplayLink);
    QVERIFY(diagnostics.sdrImageActive);
    QVERIFY(diagnostics.usesPersistentSDRTileSurface);
    QCOMPARE(diagnostics.deferredDisplayLinkCallbackCount, 0);
    QCOMPARE(diagnostics.sdrAuthoritativePresentedFrameCount, diagnostics.presentedFrameCount);
    // The application submits no per-interaction Metal/CI work after the tile
    // surface is installed; WindowServer composites the retained layer tree.
    QCOMPARE(diagnostics.lastGPUExecutionMilliseconds, 0.0);
    QVERIFY(diagnostics.maximumInteractiveRenderMilliseconds > 0.0);
    QCOMPARE(diagnostics.maximumInteractiveGPUExecutionMilliseconds, 0.0);
    const auto frameRatePolicy =
            QVCocoaFunctions::displayFrameRatePolicy(diagnostics.displayMaximumFramesPerSecond);
    QCOMPARE(static_cast<qreal>(diagnostics.requestedFrameRateMinimum), frameRatePolicy.minimum);
    QCOMPARE(static_cast<qreal>(diagnostics.requestedFrameRateMaximum), frameRatePolicy.maximum);
    QCOMPARE(diagnostics.displayCanPresent240FPS, frameRatePolicy.displayCanPresent240FPS);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-SYS-PERFORMANCE
// Test purpose: record one backend-independent workload for comparing the Qt
// backing-store SDR path with the independent native Metal presentation path.
// Preconditions: FOVELLE_SDR_SAMPLE_DIR names the supplied SDR corpus; the
// optional FOVELLE_LARGE_SDR_SAMPLE names a readable large raster image.
// Input data: every supplied raster sample, followed by the optional large
// image, with the fixed adjacent policy applied consistently to every open.
// Steps: open one file, wait for its first settled viewport paint, zoom to 4x,
// then dispatch and settle 48 two-axis pan samples.
// Expected result: every supported sample loads and emits a single structured
// SDR_PERF record. Performance thresholds are evaluated by the comparison
// report rather than hard-coded across unlike Macs.
// Postcondition: the window, decoder cache, and temporary presentation state
// are released and all user settings are restored.
void SDRSampleInteractionTests::testProvidedSamplesPerformanceProbe()
{
    const QString sampleDirectory = QString::fromUtf8(qgetenv("FOVELLE_SDR_SAMPLE_DIR"));
    const QDir directory(sampleDirectory);
    QVERIFY2(!sampleDirectory.isEmpty() && directory.exists(), qPrintable(sampleDirectory));

    QFileInfoList samples = directory.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
    const QString largeSample = QString::fromUtf8(qgetenv("FOVELLE_LARGE_SDR_SAMPLE"));
    if (!largeSample.isEmpty())
        samples.append(QFileInfo(largeSample));
    QVERIFY(!samples.isEmpty());

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "preloadingmode", Qv::AdjacentPreloadDistance },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(1200, 800);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    const auto waitUntil = [](const auto &predicate, const int timeoutMilliseconds) {
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (!predicate() && waitTimer.elapsed() < timeoutMilliseconds) {
            QCoreApplication::processEvents(QEventLoop::AllEvents);
            QTest::qWait(1);
        }
        return predicate();
    };

    for (const QFileInfo &sample : std::as_const(samples)) {
        if (sample.fileName().startsWith("._"))
            continue;

        view->closeImage();
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        QElapsedTimer coldTimer;
        coldTimer.start();
        window.openFile(sample.absoluteFilePath());
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  sample.absoluteFilePath(), 180000);
        QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 180000);

        if (window.getCurrentFileDetails().isVectorLoaded)
            continue;
        QVERIFY2(window.getCurrentFileDetails().isNativeSDRLoaded,
                 qPrintable(sample.absoluteFilePath()));
        QVERIFY2(waitUntil(
                         [&]() {
                             return view->nativePresentation().usesNativeSDRMetalRenderer()
                                     && view->nativePresentation()
                                                .nativeMetalRendererDiagnostics()
                                                .firstFramePresented
                                     && view->viewportUpdateMode()
                                     == QGraphicsView::NoViewportUpdate;
                         },
                         180000),
                 qPrintable(sample.absoluteFilePath()));
        const double coldMilliseconds = coldTimer.nsecsElapsed() / 1000000.0;

        const quint64 zoomRequestedBefore = view->nativePresentation()
                                                    .nativeMetalRendererDiagnostics()
                                                    .requestedRenderGeneration;
        QElapsedTimer zoomTimer;
        zoomTimer.start();
        view->zoomAbsolute(4.0, Qv::CalculateViewportCenterPos);
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        const double zoomDispatchMilliseconds = zoomTimer.nsecsElapsed() / 1000000.0;
        QVERIFY2(waitUntil(
                         [&]() {
                             const auto diagnostics =
                                     view->nativePresentation().nativeMetalRendererDiagnostics();
                             return diagnostics.requestedRenderGeneration > zoomRequestedBefore
                                     && diagnostics.presentedRenderGeneration
                                     >= diagnostics.requestedRenderGeneration;
                         },
                         30000),
                 qPrintable(sample.absoluteFilePath()));
        const double zoomMilliseconds = zoomTimer.nsecsElapsed() / 1000000.0;

        QScrollBar *horizontal = view->horizontalScrollBar();
        QScrollBar *vertical = view->verticalScrollBar();
        horizontal->setValue((horizontal->minimum() + horizontal->maximum()) / 2);
        vertical->setValue((vertical->minimum() + vertical->maximum()) / 2);
        QCoreApplication::processEvents(QEventLoop::AllEvents);
        QTest::qWait(50);

        const quint64 panRequestedBefore = view->nativePresentation()
                                                   .nativeMetalRendererDiagnostics()
                                                   .requestedRenderGeneration;
        QElapsedTimer panTimer;
        panTimer.start();
        for (int step = 0; step < 48; ++step) {
            horizontal->setValue(horizontal->value() + (step % 2 == 0 ? 7 : -5));
            vertical->setValue(vertical->value() + (step % 2 == 0 ? 5 : -3));
            QCoreApplication::processEvents(QEventLoop::AllEvents);
        }
        const double panDispatchMilliseconds = panTimer.nsecsElapsed() / 1000000.0;
        QTest::qWait(40);
        QVERIFY2(waitUntil(
                         [&]() {
                             const auto diagnostics =
                                     view->nativePresentation().nativeMetalRendererDiagnostics();
                             return diagnostics.requestedRenderGeneration > panRequestedBefore
                                     && diagnostics.presentedRenderGeneration
                                     >= diagnostics.requestedRenderGeneration;
                         },
                         30000),
                 qPrintable(sample.absoluteFilePath()));
        const double panMilliseconds = panTimer.nsecsElapsed() / 1000000.0;

        const auto &details = window.getCurrentFileDetails();
        const auto renderer = view->nativePresentation().nativeMetalRendererDiagnostics();
        qInfo().noquote() << QStringLiteral(
                                     "SDR_PERF {\"file\":\"%1\",\"width\":%2,\"height\":%3,"
                                     "\"cold_ms\":%4,\"zoom_ms\":%5,\"zoom_dispatch_ms\":%6,"
                                     "\"pan_48_ms\":%7,\"pan_dispatch_ms\":%8,\"decode_ms\":%9,"
                                     "\"native_metal\":true,\"gpu_ms\":%10,\"encode_ms\":%11,"
                                     "\"present_interval_ms\":%12,\"request_to_present_ms\":%13,"
                                     "\"presented_frames\":%14}")
                                     .arg(sample.fileName())
                                     .arg(details.loadedPixmapSize.width())
                                     .arg(details.loadedPixmapSize.height())
                                     .arg(coldMilliseconds, 0, 'f', 3)
                                     .arg(zoomMilliseconds, 0, 'f', 3)
                                     .arg(zoomDispatchMilliseconds, 0, 'f', 3)
                                     .arg(panMilliseconds, 0, 'f', 3)
                                     .arg(panDispatchMilliseconds, 0, 'f', 3)
                                     .arg(details.decodeMilliseconds, 0, 'f', 3)
                                     .arg(renderer.lastGPUExecutionMilliseconds, 0, 'f', 3)
                                     .arg(renderer.lastRenderMilliseconds, 0, 'f', 3)
                                     .arg(renderer.lastPresentedIntervalMilliseconds, 0, 'f', 3)
                                     .arg(renderer.lastRequestToPresentationMilliseconds, 0, 'f', 3)
                                     .arg(renderer.presentedFrameCount);
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-PRELOAD-SYS-LARGE-NEIGHBOR-SHUTDOWN
// Test purpose: measure the shutdown tail left by an adjacent large-image
// preload without conflating it with the foreground image's decode.
// Preconditions: FOVELLE_LARGE_SDR_SAMPLE names the supplied readable PNG.
// Input data: a tiny current PNG followed by a link to the large PNG.
// Steps: inspect admission metadata, open the tiny image with adjacent
// preloading enabled, let the metadata-only worker finish, destroy the
// window/loader, then wait for the global pool. Expected result: the supplied
// neighbor can prepare a proxy within the budget before full-image decoding. Shutdown latency is
// logged. Postcondition: all pool callbacks are drained and the temporary link is gone.
void SDRSampleInteractionTests::testLargeNeighborPreloadShutdownProbe()
{
    const QString largeSample = QString::fromUtf8(qgetenv("FOVELLE_LARGE_SDR_SAMPLE"));
    QVERIFY2(QFileInfo::exists(largeSample), qPrintable(largeSample));
    const auto admission = QVImageLoader::preloadAdmissionForFile(largeSample);
    QVERIFY(admission.allowed);
    QVERIFY(admission.peakBytes > QvImage::speculativeHeadroom());

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString currentPath = createTestImage(directory, "01-current", Qt::red, QSize(64, 64));
    const QString neighborPath = directory.filePath("02-large.png");
    QVERIFY(!currentPath.isEmpty());
    QVERIFY2(QFile::link(largeSample, neighborPath), qPrintable(neighborPath));

    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "preloadingmode", Qv::AdjacentPreloadDistance } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    auto window = std::make_unique<MainWindow>();
    window->setAttribute(Qt::WA_DeleteOnClose, false);
    window->resize(800, 600);
    window->show();
    QTRY_VERIFY_WITH_TIMEOUT(window->isVisible(), 1000);
    window->openFile(currentPath);
    QTRY_COMPARE_WITH_TIMEOUT(window->getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              currentPath, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window->getIsPixmapLoaded(), 5000);
    QTest::qWait(750);
    QTRY_COMPARE_WITH_TIMEOUT(QThreadPool::globalInstance()->activeThreadCount(), 0, 3000);

    QElapsedTimer shutdownTimer;
    shutdownTimer.start();
    window->close();
    window.reset();
    QVERIFY(QvAsync::drain(QvAsync::ShutdownGraceMs));
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    const double shutdownMilliseconds = shutdownTimer.nsecsElapsed() / 1000000.0;
    qInfo().noquote() << QStringLiteral("PRELOAD_EXIT {\"file_bytes\":%1,\"shutdown_ms\":%2,"
                                        "\"admission\":\"%3\"}")
                                 .arg(QFileInfo(largeSample).size())
                                 .arg(shutdownMilliseconds, 0, 'f', 3)
                                 .arg(admission.reason);

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SDR-SYS-LARGE-BLACK-TILES
// Test purpose: reproduce the user-visible solid-black block caused by
// evaluating a source larger than one Metal texture as a monolithic CI graph.
void SDRSampleInteractionTests::testLargeRasterWindowCaptureHasNoBlackTileBlock()
{
    const QString samplePath = QString::fromUtf8(qgetenv("FOVELLE_SDR_BLACK_BLOCK_SAMPLE"));
    QVERIFY2(QFileInfo::exists(samplePath), qPrintable(samplePath));
    const bool smooth = qEnvironmentVariableIsSet("FOVELLE_TEST_SDR_SMOOTH");
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "smoothscalingmode",
                static_cast<int>(smooth ? Qv::SmoothScalingMode::Bilinear
                                        : Qv::SmoothScalingMode::Disabled) },
              { "preloadingmode", Qv::AdjacentPreloadDistance },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(1200, 800);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QElapsedTimer openTimer;
    openTimer.start();
    window.openFile(samplePath);
    QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation().usesNativeSDRMetalRenderer(), 120000);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented,
            120000);
    const double openMilliseconds = openTimer.nsecsElapsed() / 1000000.0;
    const auto beforeZoom = view->nativePresentation().nativeMetalRendererDiagnostics();
    QVERIFY(beforeZoom.usesMaterializedSDRTiles);
    QVERIFY(beforeZoom.sdrTileCount > 1);

    // Compare the real WindowServer presentation at fit zoom with the complete
    // bounded Qt proxy created from the same decoded CGImage. Grayscale Pearson
    // correlation tolerates ColorSync/display conversion but fails decisively
    // when 2048-row source bands are placed in reverse vertical order.
    QTest::qWait(150);
    const QPixmap fittedWindowPixmap = window.screen()->grabWindow(window.winId());
    const QImage fittedWindow = fittedWindowPixmap.toImage();
    QVERIFY(!fittedWindow.isNull());
    QRect fittedContentRect =
            view->mapFromScene(
                        QRectF(QPointF(), QSizeF(window.getCurrentFileDetails().loadedPixmapSize)))
                    .boundingRect()
                    .intersected(view->viewport()->rect());
    const QPoint fittedInWindow = view->viewport()->mapTo(&window, fittedContentRect.topLeft());
    const qreal fittedDpr = fittedWindowPixmap.devicePixelRatio();
    QRect fittedPixelRect(qRound(fittedInWindow.x() * fittedDpr),
                          qRound(fittedInWindow.y() * fittedDpr),
                          qRound(fittedContentRect.width() * fittedDpr),
                          qRound(fittedContentRect.height() * fittedDpr));
    fittedPixelRect = fittedPixelRect.intersected(fittedWindow.rect()).adjusted(4, 4, -4, -4);
    QVERIFY(fittedPixelRect.width() > 400 && fittedPixelRect.height() > 300);
    const QImage fittedPresentation = fittedWindow.copy(fittedPixelRect);
    const auto captureDir = qEnvironmentVariable("FOVELLE_SDR_CAPTURE_DIR");
    if (!captureDir.isEmpty()) {
        QVERIFY(fittedPresentation.save(captureDir + "/fit.png"));
        for (double scale : { .0625, .125, .18, .25, .5, 2.0 }) {
            view->zoomAbsolute(scale, Qv::CalculateViewportCenterPos);
            QTest::qWait(350);
            const auto grab = window.screen()->grabWindow(window.winId()).toImage();
            QVERIFY(grab.copy(grab.width() / 2 - 880, grab.height() / 2 - 540, 1760, 1080)
                            .save(captureDir + "/" + QString::number(scale) + ".png"));
        }
    }
    QVGraphicsImageItem *proxyItem = nullptr;
    for (QGraphicsItem *item : view->scene()->items()) {
        if (auto *candidate = dynamic_cast<QVGraphicsImageItem *>(item)) {
            proxyItem = candidate;
            break;
        }
    }
    QVERIFY(proxyItem);
    QVERIFY(!proxyItem->pixmap().isNull());
    const QSize correlationSize(256, 192);
    const QImage actualGray =
            fittedPresentation
                    .scaled(correlationSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                    .convertToFormat(QImage::Format_Grayscale8);
    // The capture excludes a four-device-pixel border and can be clipped
    // by the viewport. Compare the same normalized image area on both sides.
    // Comparing that inset with the entire proxy shifts high-frequency detail.
    const QImage proxy = proxyItem->pixmap().toImage();
    const QRectF bounds = beforeZoom.submittedImageBounds;
    QVERIFY(!bounds.isEmpty());
    const QPointF capturedOrigin = QPointF(fittedPixelRect.topLeft()) / fittedDpr
            - view->viewport()->mapTo(&window, QPoint()) - bounds.topLeft();
    const QSizeF capturedSize = QSizeF(fittedPixelRect.size()) / fittedDpr;
    const double sx = proxy.width() / bounds.width(), sy = proxy.height() / bounds.height();
    const QRect region = QRectF(capturedOrigin.x() * sx, capturedOrigin.y() * sy,
                                capturedSize.width() * sx, capturedSize.height() * sy)
                                 .toRect()
                                 .intersected(proxy.rect());
    QVERIFY(!region.isEmpty());
    const QImage expectedGray =
            proxy.copy(region)
                    .scaled(correlationSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                    .convertToFormat(QImage::Format_Grayscale8);
    double actualMean = 0.0;
    double expectedMean = 0.0;
    const int correlationPixels = correlationSize.width() * correlationSize.height();
    for (int y = 0; y < correlationSize.height(); ++y) {
        const uchar *actualRow = actualGray.constScanLine(y);
        const uchar *expectedRow = expectedGray.constScanLine(y);
        for (int x = 0; x < correlationSize.width(); ++x) {
            actualMean += actualRow[x];
            expectedMean += expectedRow[x];
        }
    }
    actualMean /= correlationPixels;
    expectedMean /= correlationPixels;
    double covariance = 0.0;
    double actualVariance = 0.0;
    double expectedVariance = 0.0;
    for (int y = 0; y < correlationSize.height(); ++y) {
        const uchar *actualRow = actualGray.constScanLine(y);
        const uchar *expectedRow = expectedGray.constScanLine(y);
        for (int x = 0; x < correlationSize.width(); ++x) {
            const double actualDelta = actualRow[x] - actualMean;
            const double expectedDelta = expectedRow[x] - expectedMean;
            covariance += actualDelta * expectedDelta;
            actualVariance += actualDelta * actualDelta;
            expectedVariance += expectedDelta * expectedDelta;
        }
    }
    const double fittedCorrelation = covariance / std::sqrt(actualVariance * expectedVariance);
    qInfo().noquote() << QStringLiteral(
                                 "SDR_LARGE_FIT_FIDELITY {\"correlation\":%1,"
                                 "\"tiles_total\":%2,\"display_width\":%3,\"display_height\":%4}")
                                 .arg(fittedCorrelation, 0, 'f', 6)
                                 .arg(beforeZoom.sdrTileCount)
                                 .arg(fittedPresentation.width())
                                 .arg(fittedPresentation.height());
    QVERIFY2(fittedCorrelation > 0.90, qPrintable(QString::number(fittedCorrelation)));

    const auto state = [&] { return view->nativePresentation().nativeMetalRendererDiagnostics(); };
    qInfo() << "SDR_SURFACES" << beforeZoom.sdrSurfaceTileCount;
    if (qEnvironmentVariableIsSet("FOVELLE_REQUIRE_SDR_SURFACES"))
        QCOMPARE(beforeZoom.sdrSurfaceTileCount, beforeZoom.sdrTileCount);
    const quint64 fullBeforeZoom = beforeZoom.compositorGeometryUpdateCount;
    QElapsedTimer zoomTimer;
    zoomTimer.start();
    view->zoomAbsolute(4.0, Qv::CalculateViewportCenterPos);
    // A persistent layer commit has no drawable presentation timestamp.
    // Check submission here, then verify the actual window pixels below.
    QTRY_VERIFY_WITH_TIMEOUT(state().compositorGeometryUpdateCount > fullBeforeZoom, 5000);
    QCOMPARE(state().sdrSurfaceTileCount, beforeZoom.sdrSurfaceTileCount);
    const double zoomMilliseconds = zoomTimer.nsecsElapsed() / 1000000.0;
    QTest::qWait(150);

    const QPixmap capturedPixmap = window.screen()->grabWindow(window.winId());
    const QImage capture = capturedPixmap.toImage().convertToFormat(QImage::Format_RGBA8888);
    QVERIFY(!capture.isNull());
    const qreal dpr = capturedPixmap.devicePixelRatio();
    const QSize sourceSize = window.getCurrentFileDetails().loadedPixmapSize;
    QRect contentRect = view->mapFromScene(QRectF(QPointF(), QSizeF(sourceSize)))
                                .boundingRect()
                                .intersected(view->viewport()->rect());
    const QPoint inWindow = view->viewport()->mapTo(&window, contentRect.topLeft());
    QRect pixelRect(qRound(inWindow.x() * dpr), qRound(inWindow.y() * dpr),
                    qRound(contentRect.width() * dpr), qRound(contentRect.height() * dpr));
    pixelRect = pixelRect.intersected(capture.rect());
    QVERIFY(pixelRect.width() > 100 && pixelRect.height() > 100);

    constexpr int CellSize = 32;
    int blackCells = 0;
    int sampledCells = 0;
    for (int y = pixelRect.top(); y + CellSize <= pixelRect.bottom(); y += CellSize) {
        for (int x = pixelRect.left(); x + CellSize <= pixelRect.right(); x += CellSize) {
            int nearlyBlack = 0;
            for (int py = y; py < y + CellSize; ++py) {
                const QRgb *row = reinterpret_cast<const QRgb *>(capture.constScanLine(py));
                for (int px = x; px < x + CellSize; ++px) {
                    const QColor color = QColor::fromRgba(row[px]);
                    if (color.red() <= 2 && color.green() <= 2 && color.blue() <= 2)
                        ++nearlyBlack;
                }
            }
            ++sampledCells;
            if (nearlyBlack >= CellSize * CellSize * 99 / 100)
                ++blackCells;
        }
    }
    const double blackCellRatio =
            sampledCells > 0 ? static_cast<double>(blackCells) / sampledCells : 1.0;
    qInfo().noquote() << QStringLiteral("SDR_BLACK_TILE_CAPTURE {\"black_cell_ratio\":%1,"
                                        "\"black_cells\":%2,\"sampled_cells\":%3,"
                                        "\"capture_width\":%4,\"capture_height\":%5,"
                                        "\"open_ms\":%6,\"first_zoom_ms\":%7,"
                                        "\"tiles_total\":%8,\"tiles_visible\":%9,"
                                        "\"materialized_bytes\":%10}")
                                 .arg(blackCellRatio, 0, 'f', 6)
                                 .arg(blackCells)
                                 .arg(sampledCells)
                                 .arg(capture.width())
                                 .arg(capture.height())
                                 .arg(openMilliseconds, 0, 'f', 3)
                                 .arg(zoomMilliseconds, 0, 'f', 3)
                                 .arg(view->nativePresentation()
                                              .nativeMetalRendererDiagnostics()
                                              .sdrTileCount)
                                 .arg(view->nativePresentation()
                                              .nativeMetalRendererDiagnostics()
                                              .sdrVisibleTileCount)
                                 .arg(view->nativePresentation()
                                              .nativeMetalRendererDiagnostics()
                                              .sdrMaterializedBytes);
    QVERIFY2(blackCellRatio < 0.01, qPrintable(QString::number(blackCellRatio)));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testZoomIsBoundedAt6400Percent()
{
    QCOMPARE(QVGraphicsView::boundedZoomLevel(1.0), 1.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(32.0), 32.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(64.0), 64.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(64.0001), 64.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(100.0), 64.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(std::numeric_limits<qreal>::infinity()), 64.0);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(-1.0), 0.01);
    QCOMPARE(QVGraphicsView::boundedZoomLevel(std::numeric_limits<qreal>::quiet_NaN()), 0.01);
}

void GraphicsViewTests::testVectorPanRepaintsOnlyExposedStrip()
{
    // Keep the historical test name because older CI parsers use it. The
    // contract is now the opposite of the old assertion: vector interaction
    // must disable backing-store scroll reuse before the first drag frame.
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = svgSamplePath(dir);
    QVERIFY(!path.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(view->usesVectorRendering(), 2000);
    view->zoomAbsolute(64.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(
            view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum(), 2000);
    QTest::qWait(100);
    view->viewport()->repaint();
    QCoreApplication::processEvents();

    QVERIFY(view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));
    QScrollBar *bar = view->horizontalScrollBar();
    bar->setValue((bar->minimum() + bar->maximum()) / 2);
    QCoreApplication::processEvents();
    view->viewport()->repaint();
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(view->vectorRenderCount() > 0, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::MinimalViewportUpdate,
                              1000);
    view->viewport()->repaint();
    QCoreApplication::processEvents();

    PaintRegionRecorder recorder;
    view->viewport()->installEventFilter(&recorder);
    bar->setValue(bar->value() + 6);
    QCOMPARE(view->viewportUpdateMode(), QGraphicsView::FullViewportUpdate);
    QTRY_VERIFY_WITH_TIMEOUT(!recorder.recordedAreas().isEmpty(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
    QCoreApplication::processEvents();
    view->viewport()->removeEventFilter(&recorder);

    const qint64 viewportArea =
            static_cast<qint64>(view->viewport()->width()) * view->viewport()->height();
    // FullViewportUpdate must be selected before QGraphicsView can reuse the
    // platform backing store for the scrollbar move. A later worker update is
    // allowed, but the first frame itself must cover the complete viewport.
    const qint64 scrollPaintArea = recorder.recordedAreas().constFirst();
    const qreal dirtyRatio = static_cast<qreal>(scrollPaintArea) / viewportArea;
    const qint64 maximumObservedPaintArea =
            *std::max_element(recorder.recordedAreas().cbegin(), recorder.recordedAreas().cend());
    const qreal maximumObservedDirtyRatio =
            static_cast<qreal>(maximumObservedPaintArea) / viewportArea;
    qInfo().noquote() << QStringLiteral(
                                 "VECTOR_PAN_REPAINT update_mode=full dirty_ratio=%1 "
                                 "max_observed_dirty_ratio=%2 paint_events=%3 viewport_area=%4")
                                 .arg(dirtyRatio, 0, 'f', 6)
                                 .arg(maximumObservedDirtyRatio, 0, 'f', 6)
                                 .arg(recorder.recordedAreas().size())
                                 .arg(viewportArea);
    QVERIFY2(dirtyRatio >= 0.90,
             qPrintable(QStringLiteral("vector pan did not request a full repaint ratio %1")
                                .arg(dirtyRatio, 0, 'f', 6)));

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-VECTOR-GHOSTING-DRAG
// Test purpose: verify the actual QGraphicsView scroll path disables backing
// store reuse for both vector formats before the first drag frame.
// Preconditions: deterministic EPS/SVG documents and a visible Cocoa view.
// Input data: an actual left-button pan, including a pause longer than the
// vector refinement timeout while the button remains pressed.
// Operation steps: drag the image, record the first resulting paint, wait
// beyond the old timeout, continue the drag, and then release the button.
// Expected result: full viewport updates remain enabled until release; the
// view then returns to minimal updates.
// Postconditions: the window and temporary documents are released.
void GraphicsViewTests::testVectorDragFrameBudgetForEPSAndSVG()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { "checkerboardbackground", false },
              { "onetoonepixelsizing", false } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QList<QPair<QString, QString>> documents{
        { QStringLiteral("eps"),
          qEnvironmentVariableIsSet("FOVELLE_EPS_SAMPLE")
                  ? qEnvironmentVariable("FOVELLE_EPS_SAMPLE")
                  : createLargeEPSVectorImage(dir, QStringLiteral("drag-eps")) },
        { QStringLiteral("svg"), svgSamplePath(dir) }
    };
    for (const auto &document : documents)
        QVERIFY2(!document.second.isEmpty(), qPrintable(document.first));

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);

    for (const auto &document : documents) {
        window.openFile(document.second);
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  QFileInfo(document.second).absoluteFilePath(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(view->usesVectorRendering(), 5000);
        view->zoomAbsolute(64.0, Qv::CalculateViewportCenterPos);
        QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->maximum()
                                         > view->horizontalScrollBar()->minimum(),
                                 2000);

        QElapsedTimer tileTimer;
        tileTimer.start();
        while (view->vectorRenderCount() == 0 && tileTimer.elapsed() < 5000) {
            view->viewport()->repaint();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QTest::qWait(5);
        }
        QVERIFY(view->vectorRenderCount() > 0);
        QVERIFY(view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));

        QScrollBar *bar = view->horizontalScrollBar();
        bar->setValue((bar->minimum() + bar->maximum()) / 2);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);

        const int initialScrollValue = bar->value();
        const QPoint dragStart(view->viewport()->width() / 2, view->viewport()->height() / 2);
        const QPoint firstDragPosition = dragStart - QPoint(18, 0);
        PaintRegionRecorder recorder;
        view->viewport()->installEventFilter(&recorder);
        bool dragButtonPressed = false;
        const auto releaseDragButton = qScopeGuard([&]() {
            if (dragButtonPressed)
                QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier,
                                    firstDragPosition);
            view->viewport()->removeEventFilter(&recorder);
        });
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, dragStart);
        dragButtonPressed = true;
        sendMouseMove(view->viewport(), firstDragPosition, Qt::LeftButton);
        const bool fullUpdateOnFirstDragFrame =
                view->viewportUpdateMode() == QGraphicsView::FullViewportUpdate;
        QTRY_VERIFY_WITH_TIMEOUT(bar->value() != initialScrollValue, 1000);
        QTRY_VERIFY_WITH_TIMEOUT(!recorder.recordedAreas().isEmpty(), 1000);
        const qint64 viewportArea =
                static_cast<qint64>(view->viewport()->width()) * view->viewport()->height();
        QVERIFY(viewportArea > 0);
        const qreal firstFrameDirtyRatio =
                static_cast<qreal>(recorder.recordedAreas().constFirst()) / viewportArea;
        const quint64 vectorPaintCountBeforeDrag = view->vectorRenderCount();

        // The old code returned to MinimalViewportUpdate after this quiet
        // interval even though the left mouse button remained held.
        QTest::qWait(120);
        const bool fullUpdateAfterPause =
                view->viewportUpdateMode() == QGraphicsView::FullViewportUpdate;
        QPoint lastDragPosition = firstDragPosition;
        QVector<qint64> firstPaintAreaForEachDragStep;
        // Cross the bounded interaction-tile overscan so the test exercises
        // tile replacement as well as the initial cached portion of the drag.
        for (int step = 1; step <= 40; ++step) {
            lastDragPosition -= QPoint(4, 0);
            recorder.clear();
            sendMouseMove(view->viewport(), lastDragPosition, Qt::LeftButton);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QTRY_VERIFY_WITH_TIMEOUT(!recorder.recordedAreas().isEmpty(), 1000);
            firstPaintAreaForEachDragStep.append(recorder.recordedAreas().constFirst());
            // Repaint the real viewport after each drag event. The graphics
            // item increments this counter only after drawing a vector tile;
            // unlike an offscreen widget capture, this observes the viewport
            // paint path used by the interaction.
            view->viewport()->repaint();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        const bool fullUpdateAfterContinuedDrag =
                view->viewportUpdateMode() == QGraphicsView::FullViewportUpdate;
        bool everyDragScrollPaintCoveredViewport = true;
        for (const qint64 paintArea : firstPaintAreaForEachDragStep) {
            if (static_cast<qreal>(paintArea) / viewportArea < 0.90) {
                everyDragScrollPaintCoveredViewport = false;
                break;
            }
        }
        const bool vectorTilePaintedDuringDrag =
                view->vectorRenderCount() > vectorPaintCountBeforeDrag;
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, lastDragPosition);
        dragButtonPressed = false;
        QTRY_COMPARE_WITH_TIMEOUT(view->viewportUpdateMode(), QGraphicsView::MinimalViewportUpdate,
                                  1000);
        QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
        QCoreApplication::processEvents();
        view->viewport()->removeEventFilter(&recorder);

        const bool dragPresentationContractPassed = fullUpdateOnFirstDragFrame
                && fullUpdateAfterPause && fullUpdateAfterContinuedDrag
                && firstFrameDirtyRatio >= 0.90 && everyDragScrollPaintCoveredViewport
                && vectorTilePaintedDuringDrag;
        if (!dragPresentationContractPassed) {
            qInfo().noquote()
                    << QStringLiteral("VECTOR_DRAG_FAILURE format=%1 first_full=%2 pause_full=%3 "
                                      "continued_full=%4 first_dirty=%5 all_scroll_paints_full=%6 "
                                      "vector_tile_painted=%7 vector_paints_before=%8 "
                                      "vector_paints_after=%9")
                               .arg(document.first)
                               .arg(fullUpdateOnFirstDragFrame)
                               .arg(fullUpdateAfterPause)
                               .arg(fullUpdateAfterContinuedDrag)
                               .arg(firstFrameDirtyRatio, 0, 'f', 3)
                               .arg(everyDragScrollPaintCoveredViewport)
                               .arg(vectorTilePaintedDuringDrag)
                               .arg(vectorPaintCountBeforeDrag)
                               .arg(view->vectorRenderCount());
            window.close();
            qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
            QVERIFY2(dragPresentationContractPassed,
                     qPrintable(document.first
                                + QStringLiteral(" drag lost full viewport repainting")));
        }

        qInfo().noquote()
                << QStringLiteral(
                           "VECTOR_DRAG_PRESENTATION format=%1 first_frame_dirty_ratio=%2 "
                           "vector_tile_painted=%3 vector_paints_before=%4 vector_paints_after=%5 "
                           "pause_ms=120 release_update_mode=minimal viewport_area=%6")
                           .arg(document.first)
                           .arg(firstFrameDirtyRatio, 0, 'f', 6)
                           .arg(vectorTilePaintedDuringDrag)
                           .arg(vectorPaintCountBeforeDrag)
                           .arg(view->vectorRenderCount())
                           .arg(viewportArea);
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testVectorPaintClearsStalePixelsBeforeTileReady()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QList<QPair<QString, QString>> documents{
        { QStringLiteral("eps"),
          createTransparentEPSVectorImage(dir, QStringLiteral("ghost-eps")) },
        { QStringLiteral("svg"), createTransparentSVGVectorImage(dir, QStringLiteral("ghost-svg")) }
    };

    constexpr QRgb sentinel = qRgb(255, 0, 255);
    for (const auto &document : documents) {
        QVERIFY2(!document.second.isEmpty(), qPrintable(document.first));
        const auto result = loadImage(document.second);
        QVERIFY2(result.has_value(), qPrintable(document.first));
        QVERIFY2(result->vectorImage.isValid(), qPrintable(document.first));

        QVGraphicsImageItem item;
        QImage transparentFallback(result->vectorImage.logicalSize.toSize(),
                                   QImage::Format_ARGB32_Premultiplied);
        QVERIFY(!transparentFallback.isNull());
        transparentFallback.fill(Qt::transparent);
        item.setPixmap(QPixmap::fromImage(transparentFallback));
        QVERIFY(item.setVectorImage(result->vectorImage));
        item.setVectorBackgroundBrush(QBrush(Qt::white));

        QImage canvas(transparentFallback.size(), QImage::Format_ARGB32_Premultiplied);
        canvas.fill(sentinel);
        QPainter painter(&canvas);
        QStyleOptionGraphicsItem option;
        option.exposedRect = item.boundingRect();
        item.paint(&painter, &option);
        painter.end();

        qint64 stalePixels = 0;
        for (int y = 0; y < canvas.height(); ++y) {
            const QRgb *row = reinterpret_cast<const QRgb *>(canvas.constScanLine(y));
            for (int x = 0; x < canvas.width(); ++x)
                stalePixels += row[x] == sentinel;
        }
        const qint64 totalPixels = static_cast<qint64>(canvas.width()) * canvas.height();
        qInfo().noquote()
                << QStringLiteral("VECTOR_GHOST_PIXELS format=%1 stale_pixels=%2 total_pixels=%3")
                           .arg(document.first)
                           .arg(stalePixels)
                           .arg(totalPixels);
        QCOMPARE(stalePixels, qint64(0));
    }
}

void GraphicsViewTests::testVectorFormatsUseDocumentSceneItem()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString epsPath = epsSamplePath(dir);
    const QString svgPath = svgSamplePath(dir);
    QVERIFY(!epsPath.isEmpty());
    QVERIFY(!svgPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);

    // The interaction timer only describes the gesture state.  A vector tile
    // is produced by QFutureWatcher on a worker and becomes observable only
    // after the scene paints the completed result.  Poll that observable
    // output while processing events so slower GitHub runners do not inspect
    // an empty/stale diagnostic tile.
    const auto waitForRenderedVectorTile = [view]() {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 5000) {
            view->viewport()->repaint();
            if (view->vectorRenderCount() > 0 && !view->lastVectorRasterSize().isEmpty())
                return true;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QTest::qWait(5);
        }
        view->viewport()->repaint();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        return view->vectorRenderCount() > 0 && !view->lastVectorRasterSize().isEmpty();
    };

    window.openFile(epsPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(view->usesVectorRendering(), 2000);
    QVERIFY(view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));
    QCOMPARE(view->vectorImageFormat(), Qv::VectorImageFormat::Pdf);
    view->removeExpensiveScaling();
    QVERIFY(view->usesVectorRendering());
    view->zoomAbsolute(100.0, Qv::CalculateViewportCenterPos);
    QCOMPARE(view->getZoomLevel(), Qv::MaximumZoomLevel);
    QVERIFY(view->hasPendingVectorRefinement());
    view->viewport()->repaint();
    QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
    if (!waitForRenderedVectorTile()) {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        QFAIL("PDF vector refinement did not produce a painted tile within 5 seconds");
    }
    qInfo() << "VECTOR_TILE_READY format=pdf renders=" << view->vectorRenderCount()
            << "pixels=" << view->lastVectorRasterSize();
    QVERIFY(view->vectorRenderCount() > 0);
    // A scrollbar can appear after the first high-zoom request and shrink the
    // viewport while that exact tile is already in flight. Allow the bounded
    // pre-scroll tile plus a small exposure-rounding margin.
    const QSize maximumVisibleTile =
            view->viewport()->size() * view->viewport()->devicePixelRatioF() + QSize(296, 296);
    QVERIFY(view->lastVectorRasterSize().width() <= maximumVisibleTile.width());
    QVERIFY(view->lastVectorRasterSize().height() <= maximumVisibleTile.height());

    window.openFile(svgPath);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              QFileInfo(svgPath).absoluteFilePath(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(view->usesVectorRendering(), 2000);
    QVERIFY(view->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));
    QCOMPARE(view->vectorImageFormat(), Qv::VectorImageFormat::Svg);
    view->removeExpensiveScaling();
    QVERIFY(view->usesVectorRendering());
    view->zoomAbsolute(100.0, Qv::CalculateViewportCenterPos);
    QCOMPARE(view->getZoomLevel(), Qv::MaximumZoomLevel);
    QVERIFY(view->hasPendingVectorRefinement());
    view->viewport()->repaint();
    QTRY_VERIFY_WITH_TIMEOUT(!view->hasPendingVectorRefinement(), 5000);
    if (!waitForRenderedVectorTile()) {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
        QFAIL("SVG vector refinement did not produce a painted tile within 5 seconds");
    }
    qInfo() << "VECTOR_TILE_READY format=svg renders=" << view->vectorRenderCount()
            << "pixels=" << view->lastVectorRasterSize();
    QVERIFY(view->vectorRenderCount() > 0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void GraphicsViewTests::testVectorInteractionPaintCpuBudgetFor120Hz()
{
    // This is deliberately an application-side CPU paint budget probe. A
    // synchronous QWidget::repaint() cannot observe WindowServer submission,
    // VSync pacing, or photons on the panel, so no presented-FPS claim is made.
    ScopedSettingPreserver geometrySetting(QStringLiteral("geometry"));
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QList<QPair<QString, QString>> documents{ { QStringLiteral("eps"), epsSamplePath(dir) },
                                                    { QStringLiteral("svg"), svgSamplePath(dir) } };
    for (const auto &document : documents)
        QVERIFY2(!document.second.isEmpty(), qPrintable(document.first));

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(QGuiApplication::primaryScreen()->availableGeometry().size());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    qInfo().noquote() << QStringLiteral("VECTOR_120HZ_DISPLAY refresh_hz=%1 viewport=%2x%3 dpr=%4")
                                 .arg(window.screen() ? window.screen()->refreshRate() : 0.0, 0,
                                      'f', 1)
                                 .arg(view->viewport()->width())
                                 .arg(view->viewport()->height())
                                 .arg(view->viewport()->devicePixelRatioF(), 0, 'f', 1);

    constexpr int FrameCount = 120;
    constexpr double FrameBudgetMilliseconds = 1000.0 / 120.0;
    QVERIFY(currentThreadCpuTimeNanoseconds().has_value());
    const auto verifySamples = [&](QVector<double> samples, const QString &format,
                                   const QString &interaction) {
        std::sort(samples.begin(), samples.end());
        const double average =
                std::accumulate(samples.cbegin(), samples.cend(), 0.0) / samples.size();
        const int p99Index = qMax(0, static_cast<int>(qCeil(samples.size() * 0.99)) - 1);
        const double p99 = samples.at(p99Index);
        const double maximum = samples.constLast();
        const double cpuCapacity = 1000.0 / p99;
        qInfo().noquote() << QStringLiteral(
                                     "VECTOR_120HZ_CPU_BUDGET measurement=thread_cpu "
                                     "format=%1 interaction=%2 average_cpu_ms=%3 "
                                     "p99_cpu_ms=%4 max_cpu_ms=%5 cpu_capacity_fps=%6 count=%7")
                                     .arg(format, interaction)
                                     .arg(average, 0, 'f', 3)
                                     .arg(p99, 0, 'f', 3)
                                     .arg(maximum, 0, 'f', 3)
                                     .arg(cpuCapacity, 0, 'f', 3)
                                     .arg(samples.size());
        QVERIFY2(average <= FrameBudgetMilliseconds,
                 qPrintable(format + " " + interaction + " average"));
        QVERIFY2(p99 <= FrameBudgetMilliseconds, qPrintable(format + " " + interaction + " p99"));
        // A synchronous repaint includes scheduler and WindowServer jitter;
        // retain the single-sample maximum as evidence without treating one
        // unrelated scheduling spike as a renderer regression.
        QVERIFY2(cpuCapacity >= 120.0, qPrintable(format + " " + interaction + " CPU capacity"));
    };

    for (const auto &document : documents) {
        window.openFile(document.second);
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                  QFileInfo(document.second).absoluteFilePath(), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(view->usesVectorRendering(), 2000);

        for (int i = 0; i < 12; ++i) {
            view->zoomAbsolute(i % 2 == 0 ? 48.0 : 64.0, Qv::CalculateViewportCenterPos);
            view->viewport()->repaint();
        }
        QVector<double> zoomSamples;
        zoomSamples.reserve(FrameCount);
        for (int i = 0; i < FrameCount; ++i) {
            const auto cpuStart = currentThreadCpuTimeNanoseconds();
            QVERIFY(cpuStart.has_value());
            const int triangularStep = i < FrameCount / 2 ? i : FrameCount - 1 - i;
            const qreal continuousZoom = 48.0 + triangularStep * 16.0 / (FrameCount / 2 - 1);
            view->zoomAbsolute(continuousZoom, Qv::CalculateViewportCenterPos);
            view->viewport()->repaint();
            const auto cpuEnd = currentThreadCpuTimeNanoseconds();
            QVERIFY(cpuEnd.has_value());
            QVERIFY(*cpuEnd >= *cpuStart);
            zoomSamples.append(static_cast<double>(*cpuEnd - *cpuStart) / 1000000.0);
        }
        verifySamples(zoomSamples, document.first, QStringLiteral("zoom"));

        view->zoomAbsolute(64.0, Qv::CalculateViewportCenterPos);
        view->horizontalScrollBar()->setValue(
                (view->horizontalScrollBar()->minimum() + view->horizontalScrollBar()->maximum())
                / 2);
        view->verticalScrollBar()->setValue(
                (view->verticalScrollBar()->minimum() + view->verticalScrollBar()->maximum()) / 2);
        view->viewport()->repaint();
        QVector<double> panSamples;
        panSamples.reserve(FrameCount);
        for (int i = 0; i < FrameCount; ++i) {
            const auto cpuStart = currentThreadCpuTimeNanoseconds();
            QVERIFY(cpuStart.has_value());
            view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->value()
                                                  + (i % 2 == 0 ? 2 : -2));
            view->verticalScrollBar()->setValue(view->verticalScrollBar()->value()
                                                + (i % 3 == 0 ? 1 : -1));
            view->viewport()->repaint();
            const auto cpuEnd = currentThreadCpuTimeNanoseconds();
            QVERIFY(cpuEnd.has_value());
            QVERIFY(*cpuEnd >= *cpuStart);
            panSamples.append(static_cast<double>(*cpuEnd - *cpuStart) / 1000000.0);
        }
        verifySamples(panSamples, document.first, QStringLiteral("pan"));
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ActionManagerTests::testAboutDialogIdentity_data()
{
    QTest::addColumn<bool>("dark");
    QTest::newRow("light") << false;
    QTest::newRow("dark") << true;
}

void ActionManagerTests::testAboutDialogIdentity()
{
    QFETCH(bool, dark);
    const auto theme = dark ? Qv::Theme::Dark : Qv::Theme::Light;
    ScopedOptionValues options({ { "theme", static_cast<int>(theme) } });
    QVAboutDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.show();
    const auto *icon = dialog.findChild<QLabel *>("appIconLabel");
    const auto *logoLabel = dialog.findChild<QLabel *>("logoLabel");
    const auto *subtitleLabel = dialog.findChild<QLabel *>("subtitleLabel");
    const auto *infoLabel = dialog.findChild<QLabel *>("infoLabel2");

    QVERIFY(icon && !icon->pixmap().isNull());
    QCOMPARE(icon->pixmap().deviceIndependentSize(), QSizeF(56, 56));
    QVERIFY(logoLabel && logoLabel->font().pointSize() <= 30);
    QVERIFY(subtitleLabel);
    QVERIFY(infoLabel);
    QVERIFY(infoLabel->wordWrap());
    QCOMPARE(infoLabel->textFormat(), Qt::RichText);
    QVERIFY(!infoLabel->openExternalLinks());
    QVERIFY(infoLabel->alignment().testFlag(Qt::AlignHCenter));
    QCOMPARE(infoLabel->textInteractionFlags(),
             Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    for (const auto *label : { icon, logoLabel, subtitleLabel, infoLabel })
        QVERIFY(qAbs(label->geometry().center().x() - dialog.rect().center().x()) <= 1);
    const int creditsWidth = infoLabel->width();
    QVERIFY(infoLabel->height() >= infoLabel->heightForWidth(infoLabel->width()));
    QVERIFY(dialog.findChildren<QPushButton *>().isEmpty());
    QCOMPARE(dialog.windowTitle(), QString("About Fovelle"));
    QCOMPARE(logoLabel->text(), QString("Fovelle"));
    QCOMPARE(subtitleLabel->text(), QStringLiteral("Version ") + QStringLiteral(VERSION_STRING));

    const QString visibleText = QTextDocumentFragment::fromHtml(infoLabel->text()).toPlainText();
    const QString expectedText = "Copyright © 2018–2025 jurplel and qView contributors\n"
                                 "Fovelle changes © 2026 Fovelle contributors\n"
                                 "Includes parts of commits from jdpurcell’s qView fork.\n"
                                 "GNU General Public License, version 3 (GPLv3)";
    QCOMPARE(visibleText, expectedText);
    QVERIFY(!infoLabel->text().contains("href"));
    QVERIFY(!infoLabel->text().contains("underline"));
    QVERIFY(!infoLabel->text().contains("interversehq.com"));
    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    if (!evidence.isEmpty())
        QVERIFY(dialog.grab().save(
                QDir(evidence).filePath(dark ? "about.png" : "about-light.png")));
#ifdef FOVELLE_TRANSLATIONS_DIR
    for (const auto language : { "es", "ja", "zh_Hans", "zh_Hant" }) {
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm")
                                        .arg(QString::fromLatin1(language))));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto removeTranslator =
                qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        QEvent change(QEvent::LanguageChange);
        QCoreApplication::sendEvent(&dialog, &change);
        dialog.layout()->activate();
        QCOMPARE(infoLabel->width(), creditsWidth);
        QVERIFY(!infoLabel->text().contains("href"));
        QVERIFY(infoLabel->height() >= infoLabel->heightForWidth(creditsWidth));
        QVERIFY(subtitleLabel->text()
                != QStringLiteral("Version ") + QStringLiteral(VERSION_STRING));
    }
#endif
}

void ActionManagerTests::testAboutDialogLocaleLayout()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QSKIP("Translation catalogs were disabled for this build");
#else
    QTranslator chinese;
    QVERIFY(chinese.load(QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_zh_Hans.qm")));
    AboutSampleTranslator german;
    german.credits = QStringLiteral(
            "Urheberrecht © 2018–2025 bei jurplel und allen Mitwirkenden des ursprünglichen "
            "qView-Projekts<br>"
            R"(Urheberrecht der Änderungen an Fovelle © 2026 bei den Mitwirkenden des Fovelle-Projekts.<br><br>)"
            R"(Enthält Teile von Änderungen aus dem von jdpurcell gepflegten qView-Fork.<br><br>)"
            "Veröffentlicht unter der GNU General Public License, Version 3 (GPLv3).");
    AboutSampleTranslator arabic;
    arabic.direction = Qt::RightToLeft;
    arabic.credits = QStringLiteral(
            "حقوق النشر © 2018–2025 لـ jurplel والمساهمين في qView<br>"
            R"(حقوق نشر تعديلات Fovelle © 2026 للمساهمين في Fovelle<br><br>)"
            R"(يتضمن أجزاءً من تعديلات نسخة qView المتفرعة التي يديرها jdpurcell.<br><br>)"
            "مرخّص بموجب رخصة جنو العمومية، الإصدار الثالث (GPLv3).");

    const auto savedDirection = QApplication::layoutDirection();
    const auto restoreDirection =
            qScopeGuard([savedDirection] { QApplication::setLayoutDirection(savedDirection); });
    QVAboutDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.show();
    auto *body = dialog.findChild<QLabel *>("infoLabel2");
    QVERIFY(body);
    const int dialogWidth = dialog.width();
    const int fontSize = body->font().pointSize();
    const auto evidence = qEnvironmentVariable("FOVELLE_UI_EVIDENCE_DIR");
    const QList<QPair<QString, QTranslator *>> samples{
        { "zh-Hans", &chinese }, { "de", &german }, { "ar", &arabic }, { "zh-Hans", &chinese }
    };
    int chineseHeight = 0;
    for (const auto &sample : samples) {
        const QString &language = sample.first;
        auto *translator = sample.second;
        QVERIFY(QCoreApplication::installTranslator(translator));
        const auto removeTranslator =
                qScopeGuard([translator] { QCoreApplication::removeTranslator(translator); });
        QEvent change(QEvent::LanguageChange);
        QCoreApplication::sendEvent(&dialog, &change);
        dialog.layout()->activate();
        const auto direction = language == "ar" ? Qt::RightToLeft : Qt::LeftToRight;
        QCOMPARE(dialog.layoutDirection(), direction);
        QCOMPARE(dialog.width(), dialogWidth);
        QCOMPARE(body->font().pointSize(), fontSize);
        QCOMPARE(body->width(), dialog.layout()->contentsRect().width());
        QCOMPARE(body->x(), 26);
        QCOMPARE(dialog.width() - body->geometry().right() - 1, 26);
        QCOMPARE(dialog.height() - body->geometry().bottom() - 1, 28);
        QVERIFY(body->height() >= body->heightForWidth(body->width()));

        QTextDocument document;
        document.setHtml(body->text());
        const auto visible = document.toPlainText();
        const auto opening = language == "zh-Hans" ? QStringLiteral("版权所有 © 2018")
                : language == "de"                 ? QStringLiteral("Urheberrecht © 2018")
                                                   : QStringLiteral("حقوق النشر © 2018");
        QVERIFY2(visible.startsWith(opening), qPrintable(visible));
        for (const auto &credit : { "jurplel", "qView", "Fovelle", "jdpurcell", "GPLv3" })
            QVERIFY(visible.contains(QString::fromLatin1(credit)));
        QCOMPARE(document.blockCount(), 3);
        for (auto block = document.begin(); block.isValid(); block = block.next()) {
            QCOMPARE(block.blockFormat().layoutDirection(), direction);
            QVERIFY(block.blockFormat().alignment().testFlag(Qt::AlignHCenter));
            for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
                const auto format = fragment.fragment().charFormat();
                QVERIFY(!format.isAnchor() && format.anchorHref().isEmpty());
                QVERIFY(!format.fontUnderline());
            }
        }

        if (language == "zh-Hans") {
            if (chineseHeight != 0)
                QCOMPARE(dialog.height(), chineseHeight);
            chineseHeight = dialog.height();
        } else if (language == "de") {
            QVERIFY(dialog.height() > chineseHeight);
        }
        if (!evidence.isEmpty())
            QVERIFY(dialog.grab().save(QDir(evidence).filePath("about-" + language + ".png")));
    }
#endif
}

void ActionManagerTests::testWindowTitleIdentity()
{
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.buildWindowTitle();
    QCOMPARE(window.windowTitle(), QString("Fovelle"));
    window.close();
}

void ActionManagerTests::testLastWindowClosedPolicy()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.close();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 1000);

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    QVERIFY(qvApp->quitOnLastWindowClosed());
}

// TC-FS-01
// Test purpose: verify that the Return/Enter key enters full screen from a loaded image.
// Preconditions: an active, visible non-full-screen MainWindow with a loaded PNG.
// Input data: Qt::Key_Return.
// Steps: send Return to the window and wait for the native state transition.
// Expected result: the window becomes full screen within the bounded timeout.
// Postcondition: the test closes the window and restores the application quit policy.
void ActionManagerTests::testReturnKeyEntersFullscreen()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "return-fullscreen", Qt::darkBlue);
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QVERIFY(!window.isFullScreen());

    QElapsedTimer transitionTimer;
    transitionTimer.start();
    QTest::keyClick(&window, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    reportFullscreenMetric("enter", transitionTimer.elapsed());
    QTest::qWait(2000);

    transitionTimer.restart();
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 2000);
    reportFullscreenMetric("exit", transitionTimer.elapsed());
    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-FS-02
// Test purpose: verify that the numeric keypad Enter key has the same entry behavior.
// Preconditions: an active, visible non-full-screen MainWindow with a loaded PNG.
// Input data: Qt::Key_Enter.
// Steps: send keypad Enter to the window and wait for the native state transition.
// Expected result: the window becomes full screen within the bounded timeout.
// Postcondition: the test closes the window and restores the application quit policy.
void ActionManagerTests::testKeypadEnterEntersFullscreen()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "keypad-fullscreen", Qt::darkCyan);
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QVERIFY(!window.isFullScreen());

    QElapsedTimer transitionTimer;
    transitionTimer.start();
    QTest::keyClick(&window, Qt::Key_Enter);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    reportFullscreenMetric("enter", transitionTimer.elapsed());
    QTest::qWait(2000);

    transitionTimer.restart();
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 2000);
    reportFullscreenMetric("exit", transitionTimer.elapsed());
    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-FS-03
// Test purpose: verify that Enter is an entry-only shortcut and is idempotent in full screen.
// Preconditions: an active, visible MainWindow already in full screen.
// Input data: Qt::Key_Return followed by Qt::Key_Enter.
// Steps: send both Enter variants while full screen and process the event loop.
// Expected result: the window remains full screen and is not toggled out.
// Postcondition: the test closes the window and restores the application quit policy.
void ActionManagerTests::testEnterDoesNotExitFullscreen()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);
    window.showFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    QTest::qWait(2000);

    QTest::keyClick(&window, Qt::Key_Return);
    QTest::keyClick(&window, Qt::Key_Enter);
    QTest::qWait(100);
    QVERIFY(window.isFullScreen());

    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 2000);
    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ActionManagerTests::testEscapeExitsFullscreen()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);
    window.showFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    QTest::qWait(2000);

    auto *escapeShortcut = window.findChild<QShortcut *>();
    QVERIFY(escapeShortcut);
    QCOMPARE(escapeShortcut->key(), QKeySequence(Qt::Key_Escape));
    QElapsedTimer transitionTimer;
    transitionTimer.start();
    QVERIFY(QMetaObject::invokeMethod(escapeShortcut, "activated", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 2000);
    reportFullscreenMetric("exit", transitionTimer.elapsed());
    QVERIFY(window.isVisible());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-FS-04
// Test purpose: verify the Esc regression path restores the loaded image and normal geometry.
// Preconditions: a visible non-full-screen MainWindow displaying a PNG.
// Input data: Return to enter full screen, then Escape to leave it.
// Steps: capture the normal geometry, enter full screen, send Escape, and wait for completion.
// Expected result: the image remains loaded, the window is visible and normal, and its
// geometry returns to the captured normal geometry without an extra state request.
// Postcondition: the test closes the window and restores the application quit policy.
void ActionManagerTests::testEscapeRestoresLoadedImageWithoutGeometryJump()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = createTestImage(dir, "escape-restore", Qt::darkGreen);
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    window.setGeometry(QRect(200, 200, 640, 480));
    QCoreApplication::processEvents();
    const QRect normalGeometry = window.geometry();
    const QString loadedPath = window.getCurrentFileDetails().fileInfo.absoluteFilePath();

    QElapsedTimer transitionTimer;
    transitionTimer.start();
    QTest::keyClick(&window, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    reportFullscreenMetric("enter", transitionTimer.elapsed());
    QTest::qWait(2000);

    auto *escapeShortcut = window.findChild<QShortcut *>();
    QVERIFY(escapeShortcut);
    QCOMPARE(escapeShortcut->key(), QKeySequence(Qt::Key_Escape));
    transitionTimer.restart();
    QVERIFY(QMetaObject::invokeMethod(escapeShortcut, "activated", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 2000);
    reportFullscreenMetric("exit", transitionTimer.elapsed());
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen() && window.geometry() == normalGeometry, 3000);
    QVERIFY(window.isVisible());
    QCOMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), loadedPath);
    QCOMPARE(window.geometry(), normalGeometry);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ActionManagerTests::testEscapeClosesWindow()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.show();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    auto *escapeShortcut = window.findChild<QShortcut *>();
    QVERIFY(escapeShortcut);
    QCOMPARE(escapeShortcut->key(), QKeySequence(Qt::Key_Escape));
    QVERIFY(QMetaObject::invokeMethod(escapeShortcut, "activated", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 1000);

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ApplicationEventTests::testFileOpenEventIsDeferredAndLoadsImage()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = createTestImage(dir, "launch-services", Qt::darkGreen);
    QVERIFY(!path.isEmpty());

    QSettings settings;
    const bool hadFirstLaunch = settings.contains("firstlaunch");
    const QVariant oldFirstLaunch = settings.value("firstlaunch");
    settings.setValue("firstlaunch", true);

    auto *window = QVApplication::newWindow();
    QCoreApplication::processEvents();

    QFileOpenEvent openEvent(QUrl::fromLocalFile(path));
    QVERIFY(qvApp->event(&openEvent));
    QVERIFY(qvApp->hasPendingFileOpenEvents());
    QVERIFY(!window->hasFileOrPendingLoad());

    QTRY_VERIFY_WITH_TIMEOUT(!qvApp->hasPendingFileOpenEvents(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(window->getIsPixmapLoaded(), 5000);
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(),
             QFileInfo(path).absoluteFilePath());

    window->close();
    if (hadFirstLaunch)
        settings.setValue("firstlaunch", oldFirstLaunch);
    else
        settings.remove("firstlaunch");
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void ApplicationEventTests::testFileOpenEventsRespectWindowReuse_data()
{
    QTest::addColumn<bool>("reuse");
    QTest::newRow("separate-windows") << false;
    QTest::newRow("reuse-current-window") << true;
}

void ApplicationEventTests::testFileOpenEventsRespectWindowReuse()
{
    QFETCH(bool, reuse);
    const bool quitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard(
            [quitOnLastWindowClosed] { qvApp->setQuitOnLastWindowClosed(quitOnLastWindowClosed); });
    ScopedOptionValues options({ { "reusewindow", reuse } });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto original = createTestImage(dir, "original", Qt::red);
    const auto first = createTestImage(dir, "first", Qt::green);
    const auto second = createTestImage(dir, "second", Qt::blue);
    QVERIFY(!original.isEmpty() && !first.isEmpty() && !second.isEmpty());

    const auto preexisting = QApplication::topLevelWidgets();
    const auto closeWindows = qScopeGuard([preexisting] {
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (qobject_cast<MainWindow *>(widget) && !preexisting.contains(widget))
                widget->close();
        }
    });
    auto *window = QVApplication::newWindow();
    window->openFile(original);
    QTRY_VERIFY(window->getIsPixmapLoaded());
    QFileOpenEvent firstOpen(QUrl::fromLocalFile(first));
    QFileOpenEvent secondOpen(QUrl::fromLocalFile(second));
    QVERIFY(qvApp->event(&firstOpen));
    QVERIFY(qvApp->event(&secondOpen));

    const auto loadedPaths = [] {
        QSet<QString> paths;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (auto *viewer = qobject_cast<MainWindow *>(widget);
                viewer && viewer->isVisible() && viewer->getIsPixmapLoaded())
                paths.insert(viewer->getCurrentFileDetails().fileInfo.absoluteFilePath());
        }
        return paths;
    };
    QTRY_VERIFY(loadedPaths().contains(first) && loadedPaths().contains(second));
    QCOMPARE(window->getCurrentFileDetails().fileInfo.absoluteFilePath(), reuse ? first : original);
}

void ApplicationEventTests::testFileOpenEventWithoutPathIsIgnored()
{
    QVERIFY(!qvApp->hasPendingFileOpenEvents());

    QFileOpenEvent openEvent(QString{ });
    QVERIFY(qvApp->event(&openEvent));
    QVERIFY(!qvApp->hasPendingFileOpenEvents());
}

void ApplicationEventTests::testSettingsRefreshKeepsQuitPolicy()
{
    const bool previous = qvApp->quitOnLastWindowClosed();
    const auto restore = qScopeGuard([previous] { qvApp->setQuitOnLastWindowClosed(previous); });
    qvApp->setQuitOnLastWindowClosed(false);
    qvApp->settingsUpdated();
    QVERIFY(!qvApp->quitOnLastWindowClosed());
}

void ImageCoreAndMovieTests::testColorSpaceConversion()
{
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    image.setColorSpace(QColorSpace::SRgb);

    TestableImageCore::handleColorSpaceConversion(image, QColorSpace::DisplayP3);

    QCOMPARE(image.colorSpace(), QColorSpace::DisplayP3);
}

void ImageCoreAndMovieTests::testMovieSpeedAndSingleFrameRead()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = createTestImage(dir, "single-frame", Qt::yellow);
    QVERIFY(!path.isEmpty());

    QVMovie movie(path);
    QVERIFY(movie.isValid());
    QCOMPARE(movie.frameCount(), 1);
    movie.setSpeed(50);
    QCOMPARE(movie.speed(), 50);
}

// TC-APNG-PLAY
// Test purpose: verify that the supplied APNG is decoded as an animation and
// that playback can advance beyond the first composited frame.
// Preconditions: macOS Image I/O animation decoding is available; an explicit
// FOVELLE_APNG_FIXTURE may optionally be provided.
// Input data: the configured external APNG, otherwise the embedded two-frame
// fixture used to keep CI independent from developer-machine paths.
// Steps: choose the deterministic fixture, construct QVMovie, inspect its
// frame/loop metadata, jump to frame 0 and the first later frame that differs,
// and compare image/delay metadata.
// Expected result: at least two frames are reported, the loop is infinite, a
// later frame is reachable and differs from frame 0, and its finite delay is
// retained; a supplied real sample is checked through the same multi-frame path.
// Postcondition: the movie and fallback temporary directory are destroyed
// without leaving an active timer.
void ImageCoreAndMovieTests::testAnimatedPngPlaysBeyondFirstFrame()
{
    const QString configuredPath = qEnvironmentVariable("FOVELLE_APNG_FIXTURE");
    QTemporaryDir fallbackDirectory;
    QString path = configuredPath;
    const bool usingEmbeddedFixture = path.isEmpty();
    if (path.isEmpty()) {
        QVERIFY(fallbackDirectory.isValid());
        path = createBase64Image(fallbackDirectory, "embedded-animated", "png",
                                 tinyAnimatedPngBase64);
    }
    QVERIFY2(QFileInfo::exists(path),
             qPrintable(QStringLiteral("APNG fixture is missing: %1").arg(path)));
    const bool isReferenceSample = QFileInfo(path).fileName()
            == QStringLiteral("587991672-4ed6af9e-f29e-44d2-ba55-07423ba5b91b.png");

    QVMovie movie(path);
    movie.setCacheMode(QVMovie::CacheAll);
    QVERIFY(movie.isValid());
    QVERIFY(movie.frameCount() >= 2);
    if (isReferenceSample)
        QCOMPARE(movie.frameCount(), 686);
    else if (usingEmbeddedFixture)
        QCOMPARE(movie.frameCount(), 2);
    QCOMPARE(movie.loopCount(), -1);

    QVERIFY(movie.jumpToFrame(0));
    const QImage firstFrame = movie.currentImage();
    QVERIFY(!firstFrame.isNull());
    if (isReferenceSample)
        QCOMPARE(firstFrame.size(), QSize(240, 160));
    else if (usingEmbeddedFixture)
        QCOMPARE(firstFrame.size(), QSize(2, 2));

    int differingFrame = -1;
    QImage secondFrame;
    for (int frameNumber = 1; frameNumber < movie.frameCount(); ++frameNumber) {
        QVERIFY(movie.jumpToFrame(frameNumber));
        secondFrame = movie.currentImage();
        if (firstFrame != secondFrame) {
            differingFrame = frameNumber;
            break;
        }
    }
    QVERIFY(differingFrame > 0);
    QVERIFY(!secondFrame.isNull());
    if (isReferenceSample)
        QCOMPARE(secondFrame.size(), QSize(240, 160));
    else if (usingEmbeddedFixture)
        QCOMPARE(secondFrame.size(), QSize(2, 2));
    QCOMPARE(movie.currentFrameNumber(), differingFrame);
    QVERIFY(movie.nextFrameDelay() > 0);

    QVMovie playbackMovie(path);
    playbackMovie.setCacheMode(QVMovie::CacheAll);
    playbackMovie.setSpeed(1000);
    QSignalSpy frameChangedSpy(&playbackMovie, &QVMovie::frameChanged);
    playbackMovie.start();
    QTRY_VERIFY_WITH_TIMEOUT(frameChangedSpy.count() >= 2, 1000);
    bool observedLaterFrame = false;
    for (const auto &arguments : frameChangedSpy) {
        if (!arguments.isEmpty() && arguments.at(0).toInt() > 0) {
            observedLaterFrame = true;
            break;
        }
    }
    QVERIFY(observedLaterFrame);
    playbackMovie.stop();
}

// TC-TITLE-DEFAULT
// Test purpose: verify the default Settings → Window → Titlebar text value.
// Preconditions: SettingsManager has initialized its default-value library.
// Input data: the titlebarmode setting requested with defaults=true.
// Steps: read the default enum without mutating the user's stored setting.
// Expected result: the default is Qv::TitleBarText::Practical.
// Postcondition: no setting or window state is changed.
void WindowBehaviorTests::testDefaultTitlebarTextIsPractical()
{
    QCOMPARE(qvApp->getSettingsManager().getEnum<Qv::TitleBarText>("titlebarmode", true),
             Qv::TitleBarText::Practical);
}

// TC-FS-DEFAULT
// Test purpose: verify that the Full Screen action owns Enter as its default
// shortcut and that the value is exposed through the normal shortcut settings.
// Preconditions: the Qt application and ShortcutManager are initialized.
// Input data: the Full Screen action key and a Return key sequence.
// Steps: set the stored Full Screen shortcut to Return, refresh the manager,
// then inspect both the shortcut record and the QAction.
// Expected result: the default and active shortcut are Return, with no hidden
// second binding added by MainWindow.
// Postcondition: the original shortcut setting and action state are restored.
void WindowBehaviorTests::testFullscreenDefaultShortcutIsEnterAndConfigurable()
{
    const QString returnKey = QKeySequence(Qt::Key_Return).toString();
    ScopedShortcutValues shortcuts({ { "fullscreen", QStringList{ returnKey } } });

    bool foundFullscreenShortcut = false;
    for (const auto &shortcut : qvApp->getShortcutManager().getShortcutsList()) {
        if (shortcut.name == QStringLiteral("fullscreen")) {
            foundFullscreenShortcut = true;
            QCOMPARE(shortcut.defaultShortcuts, QStringList{ returnKey });
            QCOMPARE(shortcut.shortcuts, QStringList{ returnKey });
            break;
        }
    }
    QVERIFY(foundFullscreenShortcut);

    const QAction *fullscreenAction = qvApp->getActionManager().getAction("fullscreen");
    QVERIFY(fullscreenAction);
    const QList<QKeySequence> expectedShortcuts{ QKeySequence(Qt::Key_Return) };
    QCOMPARE(fullscreenAction->shortcuts(), expectedShortcuts);
}

// TC-FS-NO-BYPASS
// Test purpose: prove that removing Enter from Settings removes fullscreen
// entry behavior, including the keypad Enter variant.
// Preconditions: a visible non-fullscreen MainWindow; the Full Screen shortcut
// is explicitly saved as an empty list.
// Input data: Qt::Key_Return and Qt::Key_Enter.
// Steps: refresh shortcuts, send both key events, and inspect child shortcuts.
// Expected result: the window remains non-fullscreen and no QShortcut bypass
// remains for either Enter key.
// Postcondition: the window and shortcut setting are restored.
void WindowBehaviorTests::testEnterDoesNotBypassClearedFullscreenShortcut()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    ScopedShortcutValues shortcuts({ { "fullscreen", QStringList{ } } });

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    // QTest delivers the synthetic key directly to this widget. Do not make
    // the deterministic shortcut contract depend on whether macOS lets the
    // test process steal foreground ownership from the test runner.
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    for (const auto *shortcut : window.findChildren<QShortcut *>()) {
        QVERIFY(shortcut->key() != QKeySequence(Qt::Key_Return));
        QVERIFY(shortcut->key() != QKeySequence(Qt::Key_Enter));
    }

    QTest::keyClick(&window, Qt::Key_Return);
    QTest::keyClick(&window, Qt::Key_Enter);
    QTest::qWait(100);
    QVERIFY(!window.isFullScreen());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-FS-CONFIGURED
// Test purpose: verify that a user-specified Full Screen shortcut remains the
// only source of entry behavior after the hardcoded Enter shortcut is removed.
// Preconditions: a visible non-fullscreen MainWindow and a saved Space binding.
// Input data: a configured Space shortcut action followed by the Escape
// shortcut.
// Steps: dispatch the configured action, wait for fullscreen, then invoke the
// Escape shortcut through the same QShortcut object used by the window.
// Expected result: Space enters fullscreen and Escape exits it.
// Postcondition: the window and shortcut setting are restored.
void WindowBehaviorTests::testConfiguredFullscreenShortcutStillWorks()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    ScopedShortcutValues shortcuts(
            { { "fullscreen", QStringList{ QKeySequence(Qt::Key_Space).toString() } } });

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    window.raise();
    window.activateWindow();
    // QWidget shortcuts require an active top-level. The public test hook is
    // deprecated in favor of activateWindow(), but the latter is deliberately
    // subject to macOS foreground-stealing policy and is nondeterministic in a
    // desktop test runner. Confine the compatibility hook to this test.
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    QApplication::setActiveWindow(&window);
    QT_WARNING_POP
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 1000);

    const auto fullscreenActions =
            qvApp->getActionManager().getAllClonesOfAction("fullscreen", &window);
    QVERIFY(!fullscreenActions.isEmpty());
    QAction *fullscreenAction = fullscreenActions.constFirst();
    QVERIFY(fullscreenAction);
    QCOMPARE(fullscreenAction->shortcuts(), QList<QKeySequence>{ QKeySequence(Qt::Key_Space) });
    // Trigger the configured QAction directly. Qt's macOS test backend can
    // deliver synthetic Space key events to the application-wide menu rather
    // than the active QWidget, even after QApplication::setActiveWindow().
    ActionManager::actionTriggered(fullscreenAction, &window);
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    QShortcut *escapeShortcut = nullptr;
    for (auto *shortcut : window.findChildren<QShortcut *>()) {
        if (shortcut->key() == QKeySequence(Qt::Key_Escape)) {
            escapeShortcut = shortcut;
            break;
        }
    }
    QVERIFY(escapeShortcut);
    QVERIFY(QMetaObject::invokeMethod(escapeShortcut, "activated", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-ESC-RESERVED
// Test purpose: prove a persisted image-action binding cannot compete with the
// window's bare Escape command.
// Preconditions: Toggle Fit and 100% was previously saved as Escape; a zoomed image is
// visible in a normal window.
// Input data: the persisted Escape binding and one physical Escape key event.
// Steps: reload shortcuts, inspect the effective QAction map, zoom the image,
// then send Escape to the viewport.
// Expected result: the invalid binding is migrated away, no configurable action
// owns an Escape prefix, and Escape closes the window without changing zoom.
// Postcondition: the window and the user's original shortcut value are restored.
void WindowBehaviorTests::testEscapeIsReservedForWindowLifecycle()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const QString escape = QKeySequence(Qt::Key_Escape).toString();
    ScopedShortcutValues shortcuts({ { "togglefitand100", QStringList{ escape } } });

    QVERIFY(ShortcutManager::beginsWithReservedEscape(QKeySequence(Qt::Key_Escape)));
    for (const auto &shortcut : qvApp->getShortcutManager().getShortcutsList()) {
        for (const QKeySequence &sequence :
             ShortcutManager::stringListToKeySequenceList(shortcut.shortcuts))
            QVERIFY(!ShortcutManager::beginsWithReservedEscape(sequence));
    }
    const QAction *toggleFitAnd100Action = qvApp->getActionManager().getAction("togglefitand100");
    QVERIFY(toggleFitAnd100Action);
    for (const QKeySequence &sequence : toggleFitAnd100Action->shortcuts())
        QVERIFY(!ShortcutManager::beginsWithReservedEscape(sequence));
    QSettings settings;
    QCOMPARE(settings.value(QStringLiteral("shortcuts/togglefitand100")).toStringList(),
             QStringList{ });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, "reserved-escape", Qt::darkMagenta, QSize(1600, 1000));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(720, 500);
    window.show();
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    QApplication::setActiveWindow(&window);
    QT_WARNING_POP
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    view->zoomIn();
    const qreal zoomedLevel = view->getZoomLevel();
    QVERIFY(!view->getCalculatedZoomMode().has_value());

    view->viewport()->setFocus();
    QTest::keyClick(view->viewport(), Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 1000);
    QVERIFY(qFuzzyCompare(view->getZoomLevel(), zoomedLevel));

    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-TITLE-PRACTICAL
// Test purpose: verify Practical title text order and content.
// Preconditions: Titlebar text is Practical and a folder contains two images.
// Input data: 01-practical.png and 02-other.png, 64x48.
// Steps: open the first image and rebuild the title.
// Expected result: the title is "filename - index/count" with no leading zoom.
// Postcondition: the window and temporary image files are released.
void WindowBehaviorTests::testPracticalTitlebarTextUsesFilenameAndSequence()
{
    ScopedOptionValues options(
            { { "titlebarmode", static_cast<int>(Qv::TitleBarText::Practical) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "sortmode", static_cast<int>(Qv::SortMode::Name) },
              { "sortdescending", false } });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString targetPath = createTestImage(dir, "01-practical", Qt::darkRed, QSize(64, 48));
    QVERIFY(!targetPath.isEmpty());
    QVERIFY(!createTestImage(dir, "02-other", Qt::darkBlue, QSize(64, 48)).isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(targetPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    window.buildWindowTitle();
    QCOMPARE(window.windowTitle(), QStringLiteral("01-practical.png - 1/2"));
    window.close();
}

// TC-TITLE-VERBOSE
// Test purpose: verify Verbose title text contains the requested fields in the
// specified order: filename, resolution, file size, zoom, sequence.
// Preconditions: Titlebar text is Verbose and a 64x48 image is loaded.
// Input data: two PNGs and an explicit 125% zoom.
// Steps: open the first image, set zoom to 125%, and rebuild the title.
// Expected result: all five fields appear exactly once and Fovelle is not
// appended as an unrelated suffix.
// Postcondition: the window and temporary image files are released.
void WindowBehaviorTests::testVerboseTitlebarTextUsesAllRequestedFields()
{
    ScopedOptionValues options(
            { { "titlebarmode", static_cast<int>(Qv::TitleBarText::Verbose) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "sortmode", static_cast<int>(Qv::SortMode::Name) },
              { "sortdescending", false } });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString targetPath = createTestImage(dir, "01-verbose", Qt::darkGreen, QSize(64, 48));
    QVERIFY(!targetPath.isEmpty());
    QVERIFY(!createTestImage(dir, "02-other", Qt::darkBlue, QSize(64, 48)).isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(targetPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    view->zoomAbsolute(1.25, Qv::CalculateViewportCenterPos);
    const QLocale originalLocale;
    const auto restoreLocale = qScopeGuard([&] { QLocale::setDefault(originalLocale); });
    for (const auto &locale : { QLocale("en_US"), QLocale("es_ES") }) {
        QLocale::setDefault(locale);
        window.buildWindowTitle();
        const QString expected = QStringLiteral("01-verbose.png - 64x48 - ")
                + QVInfoDialog::formatBytes(QFileInfo(targetPath).size()) + QStringLiteral(" - ")
                + locale.toString(125.0, 'f', 1) + locale.percent() + QStringLiteral(" - 1/2");
        QCOMPARE(window.windowTitle(), expected);
    }
    window.close();
}

// AC-SHORTCUT-ACTION-SURFACE
// Test purpose: verify that the Shortcuts tab and the ActionManager expose one
// combined fit/100% action instead of the removed zoom actions.
// Preconditions: the application action library and a prepared Settings
// dialog are available.
// Input data: the shortcut inventory, the action-library keys, and the
// visible Shortcuts table.
// Steps: inspect the inventory, canonical actions, and table row mapping.
// Expected result: Toggle Fit and 100% exists with the new key; Original Size,
// Zoom to Fit, and Navigation Resets Zoom exist nowhere in the configurable
// action surface.
// Postcondition: the Settings dialog is closed without changing settings.
void ShortcutSettingsTests::testToggleFitAnd100IsTheOnlyFitShortcutAction()
{
    const auto &shortcuts = qvApp->getShortcutManager().getShortcutsList();
    const ShortcutManager::SShortcut *toggle = nullptr;
    for (const auto &shortcut : shortcuts) {
        QVERIFY(shortcut.name != QStringLiteral("originalsize"));
        QVERIFY(shortcut.name != QStringLiteral("zoomtofit"));
        QVERIFY(shortcut.name != QStringLiteral("navresetszoom"));
        if (shortcut.name == QStringLiteral("togglefitand100"))
            toggle = &shortcut;
    }
    QVERIFY(toggle);
    QCOMPARE(toggle->readableName,
             QCoreApplication::translate("ShortcutManager", "Toggle Fit and 100%"));
    QCOMPARE(toggle->defaultShortcuts, QStringList{ QKeySequence(Qt::Key_Z).toString() });

    QVERIFY(qvApp->getActionManager().getAction("togglefitand100"));
    QVERIFY(!qvApp->getActionManager().getAction("originalsize"));
    QVERIFY(!qvApp->getActionManager().getAction("zoomtofit"));
    QVERIFY(!qvApp->getActionManager().getAction("navresetszoom"));

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.prepareForDisplay();
    dialog.show();
    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
    QVERIFY(tabs);
    QVERIFY(table);
    tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(table->isVisible(), 1000);

    bool foundTableRow = false;
    for (int row = 0; row < table->rowCount(); ++row) {
        auto *item = table->item(row, 0);
        if (item && item->text() == toggle->readableName) {
            foundTableRow = true;
            QCOMPARE(table->item(row, 1)->text(),
                     ShortcutManager::stringListToReadableString(toggle->shortcuts));
        }
    }
    QVERIFY(foundTableRow);
    dialog.close();
}

// AC-SHORTCUT-DEFAULT-Z
// Test purpose: verify that the combined action's default and effective
// shortcut are both the unmodified Z key.
// Preconditions: the shortcut manager is initialized and the new setting can
// be scoped for the test.
// Input data: the production default key and a persisted Z value.
// Steps: apply the scoped value, reload shortcuts, then inspect the inventory
// and canonical QAction.
// Expected result: the row and QAction each contain exactly one shortcut,
// QKeySequence(Qt::Key_Z), with no modifier.
// Postcondition: the prior persisted value is restored and the shortcut map is
// refreshed.
void ShortcutSettingsTests::testToggleFitAnd100DefaultsToZ()
{
    ScopedShortcutValues shortcuts({ { QStringLiteral("togglefitand100"),
                                       QStringList{ QKeySequence(Qt::Key_Z).toString() } } });

    const ShortcutManager::SShortcut *toggle = nullptr;
    for (const auto &shortcut : qvApp->getShortcutManager().getShortcutsList()) {
        if (shortcut.name == QStringLiteral("togglefitand100")) {
            toggle = &shortcut;
            break;
        }
    }
    QVERIFY(toggle);
    QCOMPARE(toggle->defaultShortcuts, QStringList{ QKeySequence(Qt::Key_Z).toString() });
    QCOMPARE(toggle->shortcuts, QStringList{ QKeySequence(Qt::Key_Z).toString() });

    QAction *action = qvApp->getActionManager().getAction("togglefitand100");
    QVERIFY(action);
    QCOMPARE(action->shortcuts(), QList<QKeySequence>{ QKeySequence(Qt::Key_Z) });
}

// AC-SHORTCUT-TOGGLE-BEHAVIOR
// Test purpose: verify the Z action's synchronous state machine: any non-fit
// state enters fit-to-window, and a fit state enters exact 100%.
// Preconditions: a visible normal image window has loaded a large PNG; the
// legacy Original Size toggle preference is enabled to prove it is bypassed.
// Input data: a 1600x1000 image, a manual 200% zoom, and two action triggers.
// Steps: trigger the combined action from the manual zoom, inspect the
// immediately committed fit state, trigger again for 100%, then return to fit.
// Expected result: the first trigger selects ZoomToFit; the second clears the
// calculated mode and selects zoom level 1.0; a third trigger returns to fit.
// Postcondition: the image window and temporary settings are restored.
void ShortcutSettingsTests::testToggleFitAnd100ChangesBetweenFitAnd100Percent()
{
    ScopedOptionValues options(
            { { QStringLiteral("windowresizemode"), static_cast<int>(Qv::WindowResizeMode::Never) },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { QStringLiteral("smoothscalingmode"),
                static_cast<int>(Qv::SmoothScalingMode::Disabled) },
              { QStringLiteral("onetoonepixelsizing"), false },
              { QStringLiteral("originalsizeastoggle"), true } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath =
            createTestImage(dir, QStringLiteral("toggle-fit-100"), Qt::darkBlue, QSize(1600, 1000));
    QVERIFY(!imagePath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.resize(720, 500);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QAction *action = qvApp->getActionManager().getAction("togglefitand100");
    QVERIFY(action);

    view->zoomAbsolute(2.0, Qv::CalculateViewportCenterPos);
    QTRY_VERIFY_WITH_TIMEOUT(!view->getCalculatedZoomMode().has_value(), 2000);
    QVERIFY(view->getZoomLevel() > 1.5);

    ActionManager::actionTriggered(action, &window);
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             2000);
    QVERIFY(!view->isZoomTransitionRunning());
    QVERIFY(view->isImageAtFit());
    QVERIFY(view->getZoomLevel() < 1.0);

    // The committed Fit geometry is available in the same event turn, so the
    // second trigger enters 100% instead of observing a stale displayed frame.
    ActionManager::actionTriggered(action, &window);
    QVERIFY(!view->isImageAtFit());
    QVERIFY(waitForZoomTerminal(view));
    QVERIFY(!view->getCalculatedZoomMode().has_value());
    QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 1.0));

    ActionManager::actionTriggered(action, &window);
    QVERIFY(waitForZoomTerminal(view));
    QTRY_VERIFY_WITH_TIMEOUT(view->getCalculatedZoomMode().has_value()
                                     && view->getCalculatedZoomMode().value()
                                             == Qv::CalculatedZoomMode::ZoomToFit,
                             2000);
    QVERIFY(view->isImageAtFit());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// AC-SHORTCUT-TRANSLATIONS
// Test purpose: verify the exact requested translation for the new action in
// both the Settings shortcut context and the ActionManager menu context.
// Preconditions: the four built QM catalogs are available.
// Input data: en, zh_Hans, zh_Hant, es, and ja catalogs.
// Steps: install each catalog in turn and translate the exact source string in
// both production contexts.
// Expected result: each language returns the requested spelling, punctuation,
// spacing, and slash form.
// Postcondition: each temporary translator is removed.
void ShortcutSettingsTests::testToggleFitAnd100Translations()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QSKIP("Translation catalogs were disabled for this build");
#else
    const QList<QPair<QString, QString>> languages{
        { QStringLiteral("en"), QStringLiteral("Toggle Fit and 100%") },
        { QStringLiteral("zh_Hans"), QStringLiteral("切换适合窗口/100%") },
        { QStringLiteral("zh_Hant"), QStringLiteral("切換符合視窗/100%") },
        { QStringLiteral("es"), QStringLiteral("Alternar Ajustar/100 %") },
        { QStringLiteral("ja"), QStringLiteral("合わせる/100%切り替え") }
    };

    for (const auto &language : languages) {
        SourceLanguageTranslator sourceTranslator;
        QTranslator catalogTranslator;
        QTranslator *translator = &sourceTranslator;
        if (language.first != QStringLiteral("en")) {
            const QString path =
                    QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language.first);
            QVERIFY2(catalogTranslator.load(path), qPrintable(path));
            translator = &catalogTranslator;
        }

        QVERIFY(QCoreApplication::installTranslator(translator));
        QCOMPARE(QCoreApplication::translate("ShortcutManager", "Toggle Fit and 100%"),
                 language.second);
        QCOMPARE(QCoreApplication::translate("ActionManager", "Toggle Fit and 100%"),
                 language.second);
        QVERIFY(QCoreApplication::removeTranslator(translator));
    }
#endif
}

// AC-SHORTCUT-DISPLAY
// Test purpose: verify that a standard action exposes only its primary
// shortcut in the settings representation, not Qt's symbolic fallback name.
// Preconditions: the Qt GUI key-binding table is available on the current
// platform.
// Input data: QKeySequence::Open and its platform-provided bindings.
// Steps: convert the standard binding to the persisted list and then to the
// native display string.
// Expected result: exactly one binding is retained, it is the primary native
// shortcut (⌘O on macOS), and the display contains no "Open" alias.
// Postcondition: no settings, action, or widget state is changed.
void ShortcutSettingsTests::testPrimaryStandardShortcutDoesNotExposeActionName()
{
    const auto platformBindings = QKeySequence::keyBindings(QKeySequence::Open);
    QVERIFY(!platformBindings.isEmpty());

    const QStringList storedBindings = ShortcutManager::keyBindingsToStringList(QKeySequence::Open);
    QCOMPARE(storedBindings.size(), 1);
    QCOMPARE(storedBindings.constFirst(),
             platformBindings.constFirst().toString(QKeySequence::PortableText));

    const QString displayed = ShortcutManager::stringListToReadableString(storedBindings);
    QCOMPARE(displayed, platformBindings.constFirst().toString(QKeySequence::NativeText));
    QVERIFY(!displayed.contains(QStringLiteral("Open")));
}

// AC-SETTINGS-SHORTCUT-COLUMNS
// Test purpose: verify that the Action and Shortcuts columns use the same
// adaptive width (or differ by at most one integer pixel) and fill the
// Shortcuts page without horizontal overflow.
// Preconditions: a visible Cocoa QVOptionsDialog has a populated Shortcuts
// table and its initial page metrics have been prepared.
// Input data: the two table columns and the current table viewport geometry.
// Steps: select Shortcuts and inspect header modes, section lengths, and
// horizontal scrolling.
// Expected result: both sections are stretched, the header exactly covers the
// viewport, both sections fit without a horizontal scrollbar, and integer
// rounding leaves no more than one pixel of difference between the columns.
// Postcondition: the dialog is closed without changing settings.
void ShortcutSettingsTests::testShortcutsColumnFillsRemainingWidth()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.prepareForDisplay();
    dialog.show();

    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
    QVERIFY(tabs);
    QVERIFY(table);
    tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(table->isVisible(), 1000);

    auto *header = table->horizontalHeader();
    QVERIFY(!header->stretchLastSection());
    QCOMPARE(header->sectionResizeMode(0), QHeaderView::Stretch);
    QCOMPARE(header->sectionResizeMode(1), QHeaderView::Stretch);
    QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(header->length(), table->viewport()->width());
    QCOMPARE(header->sectionSize(0) + header->sectionSize(1), header->length());
    QVERIFY(qAbs(header->sectionSize(0) - header->sectionSize(1)) <= 1);
    QVERIFY(header->sectionSize(1) > 0);

    dialog.close();
}

static void sendShortcutCellDoubleClick(QTableWidget *table)
{
    const QRect cell = table->visualItemRect(table->item(1, 1));
    QVERIFY(cell.isValid());
    const QModelIndex index = table->indexAt(cell.center());
    QVERIFY(index.isValid());

    QSignalSpy doubleClickSpy(table, &QTableWidget::cellDoubleClicked);
    QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
    if (doubleClickSpy.isEmpty()) {
        // Cocoa's headless QTest backend can fail to deliver the native mouse
        // double-click to a visible table viewport. Invoke the signal produced
        // by that gesture so the test remains deterministic while exercising
        // the production signal-to-dialog connection.
        QVERIFY(QMetaObject::invokeMethod(table, "cellDoubleClicked", Qt::DirectConnection,
                                          Q_ARG(int, index.row()), Q_ARG(int, index.column())));
    }
}

// AC-SHORTCUT-DOUBLE-CLICK
// Test purpose: verify that double-clicking a shortcut cell opens its
// configuration dialog.
// Preconditions: a visible QVOptionsDialog is showing the populated
// Shortcuts table.
// Input data: first action row, column 1, delivered through QTest mouse double-click (with
// a deterministic signal fallback for the headless Cocoa backend).
// Steps: double-click the first cell in the Shortcuts column and observe the
// child QVShortcutDialog.
// Expected result: one visible configuration dialog is created for the row.
// Postcondition: the configuration dialog and settings dialog are closed
// without accepting a shortcut change.
void ShortcutSettingsTests::testDoubleClickOpensShortcutEditor()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    ScopedShortcutValues shortcuts(
            { { QStringLiteral("open"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_O).toString() } } });

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.prepareForDisplay();
    dialog.show();
    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
    QVERIFY(tabs);
    QVERIFY(table);
    tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(table->isVisible(), 1000);
    sendShortcutCellDoubleClick(table);

    QTRY_VERIFY_WITH_TIMEOUT(!dialog.findChildren<QVShortcutDialog *>().isEmpty(), 1000);
    auto *editor = dialog.findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    QTRY_VERIFY_WITH_TIMEOUT(editor->isVisible(), 1000);

    editor->reject();
    QTRY_VERIFY_WITH_TIMEOUT(dialog.findChildren<QVShortcutDialog *>().isEmpty(), 1000);
    dialog.close();
}

// AC-SHORTCUT-WIDTH-STABILITY
// Test purpose: verify that accepting a shortcut update does not change the
// already presented Settings window width.
// Preconditions: a visible Shortcuts tab with a prepared fixed page width and
// a writable shortcut setting.
// Input data: one replacement shortcut, Ctrl+Alt+Shift+F12.
// Steps: double-click a shortcut cell, set the replacement, click OK, and
// compare the dialog frame and fixed-width contract before and after.
// Expected result: the new shortcut is displayed and persisted, while the
// Settings dialog width and fixed-width property remain identical.
// Postcondition: the dialog closes and ScopedShortcutValues restores the
// original shortcut setting.
void ShortcutSettingsTests::testShortcutUpdateKeepsSettingsWidth()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    ScopedShortcutValues shortcuts(
            { { QStringLiteral("open"),
                QStringList{ QKeySequence(Qt::CTRL | Qt::Key_O).toString() } } });

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.prepareForDisplay();
    dialog.show();
    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
    QVERIFY(tabs);
    QVERIFY(table);
    tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(table->isVisible(), 1000);

    // Switching categories animates the Settings frame. Measure the presented
    // Shortcuts endpoint after the initial Cocoa metrics pass, not a frame
    // inherited from whichever category a preceding test happened to leave.
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(), 1000);
    QCOMPARE(dialog.width(), dialog.property("settingsFixedWidth").toInt());
    const int widthBefore = dialog.width();
    const int fixedWidthBefore = dialog.property("settingsFixedWidth").toInt();
    const QKeySequence replacement(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F12);

    sendShortcutCellDoubleClick(table);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.findChildren<QVShortcutDialog *>().isEmpty(), 1000);
    QPointer<QVShortcutDialog> editor = dialog.findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    auto *keySequenceEdit =
            editor->findChild<QKeySequenceEdit *>(QStringLiteral("keySequenceEdit"));
    auto *buttonBox = editor->findChild<QDialogButtonBox *>(QStringLiteral("buttonBox"));
    QVERIFY(keySequenceEdit);
    QVERIFY(buttonBox);
    keySequenceEdit->setKeySequence(replacement);
    auto *okButton = buttonBox->button(QDialogButtonBox::Ok);
    QVERIFY(okButton);
    QTest::mouseClick(okButton, Qt::LeftButton);

    QTRY_VERIFY_WITH_TIMEOUT(editor.isNull(), 1000);
    QCOMPARE(dialog.width(), widthBefore);
    QCOMPARE(dialog.property("settingsFixedWidth").toInt(), fixedWidthBefore);
    QCOMPARE(table->item(1, 1)->text(), replacement.toString(QKeySequence::NativeText));
    QCOMPARE(QSettings().value(QStringLiteral("shortcuts/open")).toStringList(),
             QStringList{ replacement.toString(QKeySequence::PortableText) });

    dialog.close();
}

// AC-SHORTCUT-ESC-CANCEL
// Test purpose: verify that Esc in the shortcut editor has exactly the Cancel
// behavior and does not commit the edited value.
// Preconditions: a visible Shortcuts tab has opened the editor by double-click
// and the current shortcut is persisted.
// Input data: a replacement shortcut followed by a bare Escape key event.
// Steps: set the replacement, focus QKeySequenceEdit, send Esc, and observe
// the dialog result, rejection signal, shortcut signal, table, and settings.
// Expected result: the editor is rejected like Cancel, emits no accepted
// shortcut update, and leaves the table and persisted value unchanged.
// Postcondition: all dialogs close and ScopedShortcutValues restores state.
void ShortcutSettingsTests::testEscapeRejectsShortcutEditorLikeCancel()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    const QString originalShortcut = QKeySequence(Qt::CTRL | Qt::Key_O).toString();
    ScopedShortcutValues shortcuts({ { QStringLiteral("open"), QStringList{ originalShortcut } } });

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.prepareForDisplay();
    dialog.show();
    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
    QVERIFY(tabs);
    QVERIFY(table);
    tabs->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(table->isVisible(), 1000);
    const QString originalCell = table->item(1, 1)->text();

    sendShortcutCellDoubleClick(table);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.findChildren<QVShortcutDialog *>().isEmpty(), 1000);
    QPointer<QVShortcutDialog> editor = dialog.findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    auto *keySequenceEdit =
            editor->findChild<QKeySequenceEdit *>(QStringLiteral("keySequenceEdit"));
    QVERIFY(keySequenceEdit);
    QSignalSpy changedSpy(editor, &QVShortcutDialog::shortcutsListChanged);
    QSignalSpy rejectedSpy(editor, &QDialog::rejected);

    keySequenceEdit->setKeySequence(QKeySequence(Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F12));
    keySequenceEdit->setFocus();
    QTest::keyClick(keySequenceEdit, Qt::Key_Escape);

    QTRY_VERIFY_WITH_TIMEOUT(editor.isNull(), 1000);
    QCOMPARE(rejectedSpy.count(), 1);
    QCOMPARE(changedSpy.count(), 0);
    QCOMPARE(table->item(1, 1)->text(), originalCell);
    QCOMPARE(QSettings().value(QStringLiteral("shortcuts/open")).toStringList(),
             QStringList{ originalShortcut });

    dialog.close();
}

void ShortcutSettingsTests::testShortcutCategoriesConflictAndRestore()
{
    const QKeySequence changed(Qt::ALT | Qt::Key_F12);
    const QKeySequence occupied(Qt::CTRL | Qt::Key_C);
    ScopedShortcutValues shortcuts(
            { { "open", { changed.toString() } }, { "copy", { occupied.toString() } } });
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *table = dialog.findChild<QTableWidget *>("shortcutsTable");
    auto *edit = dialog.findChild<QPushButton *>("editShortcutButton");
    QVERIFY(tabs && table && edit);
    tabs->setCurrentIndex(1);
    dialog.show();
    QTRY_VERIFY(table->isVisible());

    QCOMPARE(table->columnCount(), 2);
    QVERIFY(table->alternatingRowColors());
    QCOMPARE(table->frameShape(), QFrame::NoFrame);
    int categories = 0;
    int actions = 0;
    for (int row = 0; row < table->rowCount(); ++row) {
        const auto *item = table->item(row, 0);
        QVERIFY(item);
        if (table->columnSpan(row, 0) == 2) {
            QVERIFY(!(item->flags() & Qt::ItemIsSelectable));
            QVERIFY(!item->data(Qt::UserRole).isValid());
            ++categories;
        } else {
            QCOMPARE(item->data(Qt::UserRole).toInt(), actions++);
        }
    }
    QCOMPARE(categories, 5);
    QCOMPARE(actions, qvApp->getShortcutManager().getShortcutsList().size());
    auto *search = dialog.findChild<QLineEdit *>("shortcutSearch");
    QVERIFY(search);
    QSet<QString> thumbnailActions;
    const auto &bindings = qvApp->getShortcutManager().getShortcutsList();
    for (int row = 0; row < table->rowCount(); ++row) {
        const auto *item = table->item(row, 0);
        if (!item->data(Qt::UserRole).isValid())
            continue;
        const auto &binding = bindings.at(item->data(Qt::UserRole).toInt());
        const auto *keys = table->item(row, 1);
        QVERIFY(keys);
        QCOMPARE(keys->text(), ShortcutManager::stringListToReadableString(binding.shortcuts));
        if (binding.name != "focusthumbnails" && binding.name != "focusframethumbnails")
            continue;
        QVERIFY(!thumbnailActions.contains(binding.name));
        thumbnailActions.insert(binding.name);
        QVERIFY(binding.defaultShortcuts.isEmpty());
        QVERIFY(keys->text().isEmpty());
        const auto expected =
                binding.name == "focusthumbnails" ? "Open Thumbnails" : "Open Frame Thumbnails";
        QCOMPARE(item->text(), QString::fromLatin1(expected));
        QCOMPARE(item->text(), qvApp->getActionManager().getAction(binding.name)->text());
        search->setText(item->text());
        QVERIFY(!table->isRowHidden(row));
        table->setCurrentCell(row, 0);
        QVERIFY(edit->isEnabled());
        search->clear();
    }
    QCOMPARE(thumbnailActions.size(), 2);
    table->setCurrentCell(1, 0);
    search->setText(QStringLiteral("Copy"));
    QVERIFY(table->isRowHidden(1));
    QVERIFY(!edit->isEnabled());
    search->setText(changed.toString(QKeySequence::NativeText));
    QVERIFY(!table->isRowHidden(1));
    search->clear();
    QCOMPARE(table->item(1, 1)->text(), changed.toString(QKeySequence::NativeText));
    table->setCurrentCell(1, 0);
    QVERIFY(edit->isEnabled());
    edit->click();

    QPointer<QVShortcutDialog> editor = dialog.findChild<QVShortcutDialog *>();
    QVERIFY(editor);
    QVERIFY(editor->windowTitle().contains(
            qvApp->getShortcutManager().getShortcutsList().first().readableName));
    auto *feedback = editor->findChild<QLabel *>("shortcutConflict");
    auto *sequence = editor->findChild<QKeySequenceEdit *>("keySequenceEdit");
    auto *buttons = editor->findChild<QDialogButtonBox *>("buttonBox");
    QVERIFY(feedback && sequence && buttons);
    auto *ok = buttons->button(QDialogButtonBox::Ok);
    sequence->setKeySequence(occupied);
    QVERIFY(!ok->isEnabled());
    QVERIFY(feedback->text().contains(occupied.toString(QKeySequence::NativeText)));
    QVERIFY(feedback->isVisible());
    QCOMPARE(QSettings().value("shortcuts/open").toStringList(), QStringList{ changed.toString() });

    auto *restore = buttons->button(QDialogButtonBox::RestoreDefaults);
    QVERIFY(restore);
    restore->click();
    QVERIFY(ok->isEnabled());
    QVERIFY(feedback->isHidden());
    const auto defaults = ShortcutManager::keyBindingsToStringList(QKeySequence::Open);
    QCOMPARE(sequence->keySequence().toString(QKeySequence::PortableText), defaults.join(", "));
    ok->click();
    QTRY_VERIFY(editor.isNull());
    QCOMPARE(QSettings().value("shortcuts/open").toStringList(), defaults);
    QCOMPARE(table->item(1, 1)->text(), ShortcutManager::stringListToReadableString(defaults));
    QVERIFY(!table->item(1, 1)->data(Qt::ToolTipRole).isValid());
    dialog.close();
}

// TC-THEME-SETTINGS
// Test purpose: verify Theme replaces both removed color controls and persists.
// Preconditions: Settings dialog can be constructed with a controlled Light
// Theme value.
// Input data: Light Theme and Dark Theme combo-box entries.
// Steps: inspect the combo, confirm removed controls are absent, and select
// Dark without using a dialog action button.
// Expected result: Light, Dark, and System entries exist in that order, the
// controlled Light value is shown, and Dark is saved immediately under the
// theme setting.
// Postcondition: the original theme setting is restored.
void WindowBehaviorTests::testThemeSettingsReplaceRemovedColorControls()
{
    ScopedOptionValues options({ { "theme", static_cast<int>(Qv::Theme::Light) } });

    QVOptionsDialog dialog;
    auto *themeComboBox = dialog.findChild<QComboBox *>("themeComboBox");
    QVERIFY(themeComboBox);
    QCOMPARE(themeComboBox->count(), 3);
    QCOMPARE(themeComboBox->itemText(0), QStringLiteral("Light"));
    QCOMPARE(themeComboBox->itemText(1), QStringLiteral("Dark"));
    QCOMPARE(themeComboBox->itemData(0).toInt(), static_cast<int>(Qv::Theme::Light));
    QCOMPARE(themeComboBox->itemData(1).toInt(), static_cast<int>(Qv::Theme::Dark));
    QCOMPARE(themeComboBox->itemText(2), QStringLiteral("System"));
    QCOMPARE(themeComboBox->itemData(2).toInt(), static_cast<int>(Qv::Theme::System));
    QCOMPARE(themeComboBox->currentData().toInt(), static_cast<int>(Qv::Theme::Light));
    QVERIFY(!dialog.findChild<QCheckBox *>("bgColorCheckbox"));
    QVERIFY(!dialog.findChild<QPushButton *>("bgColorButton"));
    QVERIFY(!dialog.findChild<QCheckBox *>("darkTitlebarCheckbox"));

    themeComboBox->setCurrentIndex(1);
    QCOMPARE(qvApp->getSettingsManager().getEnum<Qv::Theme>("theme"), Qv::Theme::Dark);
}

// TC-SETTINGS-NATIVE-TABS
// Test purpose: verify that Settings uses the Preview-style horizontal tab
// contract and persists non-restart settings in the same event turn.
// Preconditions: SettingsManager is initialized and Theme is Light.
// Input data: the Settings dialog and the Theme combo-box selection Dark.
// Steps: inspect the tab bar and removed controls, then change Theme.
// Expected result: General replaces Display/Miscellaneous, tabs are horizontal, Settings has no
// global action button box or Titlebar text controls, and the manager immediately reports Dark.
// Postcondition: ScopedOptionValues restores the original Theme.
void WindowBehaviorTests::testSettingsDialogUsesNativeTabContractAndImmediatePersistence()
{
    ScopedOptionValues options({ { "theme", static_cast<int>(Qv::Theme::Light) } });

    QVOptionsDialog dialog;
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 3);
    QCOMPARE(tabs->tabText(0), QStringLiteral("General"));
    QVERIFY(tabs->shape() == QTabBar::RoundedNorth || tabs->shape() == QTabBar::TriangularNorth);
    QVERIFY(tabs->isHidden());
    QVERIFY(!dialog.findChild<QDialogButtonBox *>("buttonBox"));
    QVERIFY(!dialog.findChild<QComboBox *>("titlebarComboBox"));
    QVERIFY(!dialog.findChild<QLineEdit *>("customTitlebarLineEdit"));

    auto *themeComboBox = dialog.findChild<QComboBox *>("themeComboBox");
    QVERIFY(themeComboBox);
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));
    QTRY_VERIFY_WITH_TIMEOUT(QVCocoaFunctions::hasNativeSettingsToolbar(dialog.windowHandle()),
                             2000);
    QCOMPARE(nativeSettingsPaneLabels(dialog.windowHandle()),
             (QStringList{ "General", "Shortcuts", "Mouse" }));
    QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), 2));
    QCOMPARE(tabs->currentIndex(), 2);
    QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), 0));
    QCOMPARE(tabs->currentIndex(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(dialog.windowTitle(), tabs->tabText(tabs->currentIndex()), 2000);
    QTRY_COMPARE_WITH_TIMEOUT(QVCocoaFunctions::getWindowAppearanceName(dialog.windowHandle()),
                              QStringLiteral("Aqua"), 2000);
    themeComboBox->setCurrentIndex(themeComboBox->findData(static_cast<int>(Qv::Theme::Dark)));
    QCOMPARE(qvApp->getSettingsManager().getEnum<Qv::Theme>("theme"), Qv::Theme::Dark);
    QTRY_COMPARE_WITH_TIMEOUT(QVCocoaFunctions::getWindowAppearanceName(dialog.windowHandle()),
                              QStringLiteral("DarkAqua"), 2000);
    QCOMPARE(nativeSelectedSettingsPane(dialog.windowHandle()), 0);
    dialog.close();
}

// TC-SETTINGS-CONTENT-GEOMETRY
// Test purpose: verify that each Settings tab gets its own content-derived
// width and minimum height, including the 16-row Shortcuts viewport.
// Preconditions: the production QVOptionsDialog and its populated shortcut
// table are available.
// Input data: category indexes 0 (General), 1 (Shortcuts), and 2 (Mouse).
// Steps: show the dialog, switch through all categories, and inspect window
// constraints, scroll ranges, natural content sizes, and the last visible row.
// Expected result: each tab uses its recorded natural width, all pages avoid
// horizontal scrolling, General and Mouse have exact no-vertical-scroll
// heights, and Shortcuts shows exactly 16 complete data rows with row 16 as
// Random File.
// Postcondition: the dialog is closed and no settings are modified.
void WindowBehaviorTests::testSettingsDialogUsesFixedWidthAndTabHeights()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *stack = dialog.findChild<QStackedWidget *>("stackedWidget");
    QVERIFY(tabs);
    QVERIFY(stack);
    tabs->setCurrentIndex(0);
    dialog.show();
    QTRY_VERIFY(dialog.isVisible());

    QSet<int> contentHeights;
    for (int index = 0; index < tabs->count(); ++index) {
        tabs->setCurrentIndex(index);
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        QCOMPARE(dialog.width(), 500);
        QCOMPARE(dialog.minimumWidth(), dialog.maximumWidth());
        QCOMPARE(stack->currentIndex(), index);
        const int height = dialog.property("settingsCategoryContentHeight").toInt();
        QVERIFY(height > 0);
        contentHeights.insert(height);
        if (const auto *area = qobject_cast<QScrollArea *>(stack->currentWidget()))
            QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
    }
    QCOMPARE(contentHeights.size(), 3);
    dialog.close();
}

namespace {
class ScrollbarShowRecorder final : public QObject
{
public:
    int showCount = 0;

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Show)
            ++showCount;
        return false;
    }
};

void selectGeneralOnSettingsOpen()
{
    QSettings settings;
    settings.setValue(QStringLiteral("optionstab"), 0);
    settings.setValue(QStringLiteral("optionstabversion"), 2);
    settings.sync();
}
} // namespace

void WindowBehaviorTests::testSettingsGeneralScrollbarOnOpen_data()
{
    QTest::addColumn<bool>("prepareBeforeShow");
    QTest::newRow("prepared") << true;
    QTest::newRow("direct") << false;
}

void WindowBehaviorTests::testSettingsGeneralScrollbarOnOpen()
{
    QFETCH(bool, prepareBeforeShow);
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometry(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();

    QSize initialSize;
    for (int opening = 0; opening < 2; ++opening) {
        QVOptionsDialog dialog;
        dialog.setAttribute(Qt::WA_DeleteOnClose, false);
        auto *area = dialog.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
        QVERIFY(area);
        auto *bar = area->verticalScrollBar();
        ScrollbarShowRecorder recorder;
        bar->installEventFilter(&recorder);
        if (prepareBeforeShow)
            dialog.prepareForDisplay();
        dialog.show();
        QVERIFY(area->isVisible());
        QVERIFY(!bar->isVisible());
        QCOMPARE(bar->maximum(), 0);
        QVERIFY(area->viewport()->height() >= area->widget()->layout()->minimumSize().height());

        QTest::qWait(60);
        QCOMPARE(recorder.showCount, 0);
        QCOMPARE(bar->maximum(), 0);
        if (opening == 0)
            initialSize = area->viewport()->size();
        else
            QCOMPARE(area->viewport()->size(), initialSize);
        dialog.close();
    }
}

void WindowBehaviorTests::testSettingsGeneralScrollbarOnTabReturn()
{
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometry(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *area = dialog.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
    auto *animation =
            dialog.findChild<QPropertyAnimation *>(QStringLiteral("settingsCategorySizeAnimation"));
    QVERIFY(area && animation);
    dialog.show();
    auto *bar = area->verticalScrollBar();
    QCoreApplication::processEvents();
    QTRY_COMPARE(bar->maximum(), 0);
    const QSize initialSize = area->viewport()->size();
    const QSize generalWindowSize = dialog.size();
    const bool reduceMotion = QVCocoaFunctions::reduceThumbnailMotion();
    ScrollbarShowRecorder recorder;
    bar->installEventFilter(&recorder);

    for (int category : { 1, 2 }) {
        QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), category));
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        const QSize startSize = dialog.size();
        QSignalSpy finished(animation, &QPropertyAnimation::finished);
        QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), 0));
        if (!reduceMotion && startSize.height() != generalWindowSize.height()) {
            QCOMPARE(animation->state(), QAbstractAnimation::Running);
            QCOMPARE(animation->duration(), 180);
            QCOMPARE(animation->startValue().toSize(), startSize);
            QCOMPARE(animation->endValue().toSize(), generalWindowSize);
            animation->pause();
            animation->setCurrentTime(animation->duration() / 2);
            const int intermediateHeight = dialog.height();
            QVERIFY(intermediateHeight > qMin(startSize.height(), generalWindowSize.height()));
            QVERIFY(intermediateHeight < qMax(startSize.height(), generalWindowSize.height()));
            QVERIFY(!bar->isVisible());
            animation->resume();
            QTRY_COMPARE(finished.size(), 1);
        } else {
            QCOMPARE(animation->state(), QAbstractAnimation::Stopped);
            QCOMPARE(dialog.size(), generalWindowSize);
        }
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        QTRY_COMPARE(bar->maximum(), 0);
        QCOMPARE(dialog.size(), generalWindowSize);
        QCOMPARE(area->viewport()->size(), initialSize);
        QCOMPARE(recorder.showCount, 0);
        QVERIFY(!bar->isVisible());
    }
    dialog.close();
}

void WindowBehaviorTests::testSettingsGeneralScrollbarWithOverflow()
{
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometry(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *area = dialog.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
    QVERIFY(area);
    auto *content = area->widget();
    auto *gap = new QWidget(content);
    gap->setFixedHeight(dialog.screen()->availableGeometry().height());
    auto *last = new QLabel(QStringLiteral("Bottom of the General form"), content);
    content->layout()->addWidget(gap);
    content->layout()->addWidget(last);
    dialog.prepareForDisplay();
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));

    auto *bar = area->verticalScrollBar();
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(bar->maximum() > 0);
    QCOMPARE(bar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, bar), 0);
    QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), 2));
    QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
    QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), 0));
    QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(bar->maximum() > 0);
    // Sample the native thumb after the window and scrollbar have been idle.
    QTest::qWait(1000);
    QStyleOptionSlider slider;
    slider.initFrom(bar);
    slider.orientation = Qt::Vertical;
    slider.minimum = bar->minimum();
    slider.maximum = bar->maximum();
    slider.pageStep = bar->pageStep();
    slider.sliderPosition = bar->sliderPosition();
    slider.sliderValue = bar->value();
    const QRect thumb = bar->style()->subControlRect(QStyle::CC_ScrollBar, &slider,
                                                     QStyle::SC_ScrollBarSlider, bar);
    QVERIFY(bar->rect().contains(thumb));
    const QPoint track(thumb.center().x(), (thumb.bottom() + bar->rect().bottom()) / 2);
    QVERIFY(track.y() > thumb.bottom());
    const QImage painted = bar->grab().toImage();
    QVERIFY(!painted.isNull());
    const qreal scale = painted.devicePixelRatio();
    QVERIFY(painted.pixelColor(thumb.center() * scale) != painted.pixelColor(track * scale));
    QCOMPARE(content->layout()->spacing(), 16);
    QCOMPARE(dialog.layout()->contentsMargins(), QMargins(22, 12, 22, 14));
    QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
    bar->setValue(bar->maximum());
    const QRect lastRect(last->mapTo(area->viewport(), QPoint()), last->size());
    QVERIFY(area->viewport()->rect().contains(lastRect));

    gap->hide();
    last->hide();
    QEvent metricsChanged(QEvent::FontChange);
    QApplication::sendEvent(&dialog, &metricsChanged);
    QTRY_COMPARE(bar->maximum(), 0);
    QTRY_VERIFY(!bar->isVisible());
    QCOMPARE(bar->value(), 0);
    QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
    QCOMPARE(content->layout()->spacing(), 16);
    dialog.close();
}

void WindowBehaviorTests::testSettingsGeneralOpensInsideWorkArea_data()
{
    QTest::addColumn<Qt::AlignmentFlag>("anchorPosition");
    QTest::newRow("center") << Qt::AlignVCenter;
    QTest::newRow("top") << Qt::AlignTop;
    QTest::newRow("bottom") << Qt::AlignBottom;
}

void WindowBehaviorTests::testSettingsGeneralOpensInsideWorkArea()
{
    QFETCH(Qt::AlignmentFlag, anchorPosition);
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometry(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();
    MainWindow mainWindow;
    mainWindow.setAttribute(Qt::WA_DeleteOnClose, false);
    const QRect workArea = mainWindow.screen()->availableGeometry();
    mainWindow.resize(760, 350);
    QRect anchor(QPoint(), mainWindow.size());
    anchor.moveCenter(workArea.center());
    if (anchorPosition == Qt::AlignTop)
        anchor.moveTop(workArea.top() + 40);
    if (anchorPosition == Qt::AlignBottom)
        anchor.moveBottom(workArea.bottom());
    mainWindow.setGeometry(anchor);
    mainWindow.show();
    QVERIFY(mainWindow.isVisible());

    OptionsDialogPresentationRecorder recorder;
    qvApp->installEventFilter(&recorder);
    qvApp->openOptionsDialog(&mainWindow);
    QVOptionsDialog *dialog = nullptr;
    for (auto *window : QApplication::topLevelWidgets()) {
        if (auto *options = qobject_cast<QVOptionsDialog *>(window);
            options && options->isVisible())
            dialog = options;
    }
    QVERIFY(dialog);
    const auto closeDialog = qScopeGuard([dialog] { dialog->close(); });
    auto *area = dialog->findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
    auto *last = dialog->findChild<QWidget *>(QStringLiteral("defaultImageViewerSwitch"));
    QVERIFY(area && last && recorder.wasShown());
    const QRect firstFrame = recorder.firstShownFrame();
    QVERIFY(workArea.contains(firstFrame));
    QCOMPARE(area->verticalScrollBar()->maximum(), 0);
    QVERIFY(!area->verticalScrollBar()->isVisible());
    QVERIFY(area->viewport()->rect().contains(
            QRect(last->mapTo(area->viewport(), QPoint()), last->size())));
    QTest::qWait(60);
    QCOMPARE(firstFrame.size(), dialog->frameGeometry().size());
    QVERIFY(workArea.contains(dialog->frameGeometry()));
}

void WindowBehaviorTests::testSettingsGeneralFitsHeight_data()
{
    QTest::addColumn<int>("heightDifference");
    QTest::newRow("one-point-below") << -1;
    QTest::newRow("exact") << 0;
    QTest::newRow("one-point-over") << 1;
    QTest::newRow("overflow") << 36;
}

void WindowBehaviorTests::testSettingsGeneralFitsHeight()
{
    QFETCH(int, heightDifference);
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometry(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();
    QVOptionsDialog reference;
    reference.setAttribute(Qt::WA_DeleteOnClose, false);
    reference.show();
    auto *referenceArea = reference.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
    auto *referenceSwitch =
            reference.findChild<QWidget *>(QStringLiteral("defaultImageViewerSwitch"));
    QVERIFY(referenceArea && referenceSwitch);
    QTRY_COMPARE(referenceArea->verticalScrollBar()->maximum(), 0);
    const int regularSpacing = referenceArea->widget()->layout()->spacing();
    const int availableHeight = reference.screen()->availableGeometry().height();
    const int offset = availableHeight - reference.frameGeometry().height() - regularSpacing
            + heightDifference;
    QVERIFY(regularSpacing == 16 && offset > 0);
    const QSize switchSize = referenceSwitch->size();
    const QFont switchFont = referenceSwitch->font();
    reference.close();

    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *area = dialog.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
    auto *toggle = dialog.findChild<QWidget *>(QStringLiteral("defaultImageViewerSwitch"));
    auto *section = dialog.findChild<QLayout *>(QStringLiteral("languageAppearanceSection"));
    QVERIFY(area && toggle && section);
    auto *last = new QWidget(area->widget());
    last->setFixedHeight(offset);
    area->widget()->layout()->addWidget(last);
    dialog.prepareForDisplay();
    dialog.show();
    QCOMPARE(dialog.frameGeometry().height(), availableHeight + qMin(heightDifference, 0));
    QCOMPARE(area->widget()->layout()->spacing(), regularSpacing);
    QCOMPARE(section->spacing(), 5);
    QCOMPARE(dialog.layout()->contentsMargins(), QMargins(22, 12, 22, 14));
    QCOMPARE(toggle->size(), switchSize);
    QCOMPARE(toggle->font(), switchFont);
    auto *bar = area->verticalScrollBar();
    if (heightDifference > 0) {
        QTRY_VERIFY(bar->isVisible());
        QVERIFY(bar->maximum() > 0);
        bar->setValue(bar->maximum());
    } else {
        QCOMPARE(bar->maximum(), 0);
        QVERIFY(!bar->isVisible());
    }
    QVERIFY(area->viewport()->rect().contains(
            QRect(last->mapTo(area->viewport(), QPoint()), last->size())));
    dialog.close();
}

// TC-SETTINGS-TAB-TRANSITION
// Test purpose: verify that changing a Settings category animates the
// different fixed window heights instead of jumping directly between frames.
// Preconditions: a visible production Settings dialog with General,
// Shortcuts, and Mouse categories.
// Input data: category indexes 0 and 2, plus the production animation object.
// Steps: show General, switch to Mouse, observe the transition state, and
// wait for the animation to settle.
// Expected result: the 180 ms animation runs when the sizes differ and the OS
// allows motion. Reopening uses the Mouse category's settled size.
// Postcondition: the dialog is closed and tab/geometry settings are restored.
void WindowBehaviorTests::testSettingsTabTransitionAndMouseReopen()
{
    ScopedSettingPreserver tabSetting(QStringLiteral("optionstab"));
    ScopedSettingPreserver tabVersionSetting(QStringLiteral("optionstabversion"));
    ScopedSettingPreserver geometrySetting(QStringLiteral("optionsgeometry"));
    selectGeneralOnSettingsOpen();

    QSize mouseSize;
    {
        QVOptionsDialog dialog;
        dialog.setAttribute(Qt::WA_DeleteOnClose, false);
        auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
        auto *animation = dialog.findChild<QPropertyAnimation *>(
                QStringLiteral("settingsCategorySizeAnimation"));
        QVERIFY(tabs);
        QVERIFY(animation);
        QCOMPARE(animation->duration(), 180);

        dialog.show();
        QTRY_VERIFY_WITH_TIMEOUT(dialog.isVisible(), 1000);
        QCoreApplication::processEvents();
        QCOMPARE(tabs->currentIndex(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(),
                                 1000);
        const int generalHeight = dialog.height();

        tabs->setCurrentIndex(2);
        const auto stateAfterSelection = animation->state();
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(),
                                 1000);
        mouseSize = dialog.size();
        QVERIFY(mouseSize.height() > 0);
        const bool shouldAnimate =
                generalHeight != mouseSize.height() && !QVCocoaFunctions::reduceThumbnailMotion();
        QCOMPARE(stateAfterSelection,
                 shouldAnimate ? QAbstractAnimation::Running : QAbstractAnimation::Stopped);
        QCOMPARE(dialog.property("settingsCategoryIndex").toInt(), 2);
        dialog.close();
        QVERIFY(!dialog.isVisible());
    }

    // QVApplication creates a fresh WA_DeleteOnClose dialog on every open.
    // A deliberately unrelated legacy geometry must not compete with the
    // content-derived size of the persisted Mouse category.
    QDialog unrelatedGeometry;
    unrelatedGeometry.setGeometry(40, 80, 420, 420);
    QSettings settings;
    settings.setValue(QStringLiteral("optionsgeometry"), unrelatedGeometry.saveGeometry());
    settings.sync();

    QVOptionsDialog reopened;
    reopened.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *reopenedTabs = reopened.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    QVERIFY(reopenedTabs);
    QCOMPARE(reopenedTabs->currentIndex(), 2);
    reopened.show();
    QTRY_VERIFY_WITH_TIMEOUT(reopened.isVisible(), 1000);
    QCoreApplication::processEvents();
    QCOMPARE(reopened.size(), mouseSize);
    QTRY_COMPARE(nativeSelectedSettingsPane(reopened.windowHandle()), 2);
    QVERIFY(!reopened.property("settingsCategoryTransitionActive").toBool());
    reopened.close();
    QVERIFY(!QSettings().contains(QStringLiteral("optionsgeometry")));
}

// TC-SETTINGS-TAB-FOCUS
// Test purpose: verify returning to General never transfers keyboard focus to
// the Appearance combo box as a side effect of native toolbar navigation.
// Preconditions: a visible production Settings dialog and the General theme
// combo box.
// Input data: a focus request on the Appearance combo followed by Mouse →
// General category changes.
// Steps: focus Appearance, leave General, return to General, and process the
// native/Qt event turn that settles first-responder state.
// Expected result: Appearance is not focused after the return transition.
// Postcondition: the dialog is closed without changing the theme value.
void WindowBehaviorTests::testSettingsTabSwitchDoesNotFocusAppearance()
{
    ScopedSettingPreserver tabSetting(QStringLiteral("optionstab"));
    ScopedSettingPreserver tabVersionSetting(QStringLiteral("optionstabversion"));
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
    auto *appearance = dialog.findChild<QComboBox *>(QStringLiteral("themeComboBox"));
    QVERIFY(tabs);
    QVERIFY(appearance);

    dialog.show();
    dialog.raise();
    dialog.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(dialog.isVisible(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(dialog.isActiveWindow(), 1000);
    tabs->setCurrentIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(), 1000);
    appearance->setFocus(Qt::OtherFocusReason);
    QTRY_VERIFY_WITH_TIMEOUT(appearance->hasFocus(), 1000);

    tabs->setCurrentIndex(2);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(), 1000);
    tabs->setCurrentIndex(0);
    QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(), 1000);
    QTRY_VERIFY_WITH_TIMEOUT(!appearance->hasFocus(), 500);

    dialog.close();
}

void WindowBehaviorTests::testLocalizedSettingsFormsUseSharedLabelColumns()
{
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    QVERIFY(tabs);
    dialog.show();
    for (const auto &[index, name] :
         { std::pair{ 0, "generalScrollArea" }, std::pair{ 2, "mouseScrollArea" } }) {
        tabs->setCurrentIndex(index);
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        auto *page = dialog.findChild<QScrollArea *>(name);
        QVERIFY(page);
        const QString failure = settingsFormGeometryFailure(page->widget());
        QVERIFY2(failure.isEmpty(), qPrintable(failure));
    }
    dialog.close();
}

void WindowBehaviorTests::testSettingsSpacingUsesNativeStyle()
{
    QVOptionsDialog dialog;
    auto *general = dialog.findChild<QScrollArea *>("generalScrollArea");
    auto *mouse = dialog.findChild<QScrollArea *>("mouseScrollArea");
    QVERIFY(general);
    QVERIFY(mouse);
    QCOMPARE(general->widget()->layout()->count(), 6);
    QCOMPARE(mouse->widget()->layout()->count(), 3);
    QCOMPARE(general->widget()->layout()->spacing(), mouse->widget()->layout()->spacing());
    for (auto *page : { general, mouse }) {
        const auto forms = page->widget()->findChildren<QGridLayout *>();
        QVERIFY(!forms.isEmpty());
        for (auto *form : forms) {
            QVERIFY(form->verticalSpacing() <= 4);
            for (int row = 0; row < form->rowCount(); ++row)
                if (form->itemAtPosition(row, 0) != form->itemAtPosition(row, 1))
                    QCOMPARE(form->rowMinimumHeight(row), 32);
        }
    }
}

void WindowBehaviorTests::testSettingsDefaultViewerSwitchLayout()
{
    QVOptionsDialog dialog;
    auto *section = dialog.findChild<QWidget *>("fileAssociations");
    QVERIFY(section);
    const auto labels = section->findChildren<QLabel *>();
    QCOMPARE(labels.size(), 2);
    auto *form = section->findChild<QGridLayout *>("fileAssociationsForm");
    QVERIFY(form);
    QCOMPARE(form->rowCount(), 1);
    QCOMPARE(form->count(), 2);
    auto *label = qobject_cast<QLabel *>(form->itemAtPosition(0, 0)->widget());
    auto *viewer = dynamic_cast<QVSettingsSwitch *>(form->itemAtPosition(0, 1)->widget());
    QVERIFY(label && viewer);
    QCOMPARE(label->text(), QStringLiteral("Default Image Viewer"));
    QCOMPARE(label->buddy(), viewer);
    QCOMPARE(viewer->accessibleName(), label->text());
    QCOMPARE(form->itemAtPosition(0, 1)->alignment(), Qt::AlignRight | Qt::AlignVCenter);
    QVERIFY(section->findChildren<QPushButton *>().isEmpty());
}

void WindowBehaviorTests::testSettingsDefaultViewerSwitchActivation()
{
    QVFileAssociationSwitch viewer;
    QSignalSpy clicked(&viewer, &QAbstractButton::clicked);
    QSignalSpy toggled(&viewer, &QAbstractButton::toggled);
    QTest::mouseClick(&viewer, Qt::LeftButton, Qt::NoModifier, viewer.rect().center());
    QTest::keyClick(&viewer, Qt::Key_Space);
    QCOMPARE(clicked.size(), 2);
    QVERIFY(!viewer.isChecked());
    QCOMPARE(toggled.size(), 0);

    viewer.setChecked(true);
    QVERIFY(viewer.isChecked());
    QCOMPARE(clicked.size(), 2);
    QCOMPARE(toggled.size(), 1);
}

// TC-SETTINGS-ALL-LANGUAGES-TABS
// Test purpose: verify every visible option on every Settings tab remains
// inside its viewport for every supported application language.
// Preconditions: the Cocoa Qt test application, all five supported catalogs,
// and a writable isolated settings store are available.
// Input data: en, es, ja, zh_Hans, zh_Hant; General, Shortcuts, and Mouse;
// the fixed Click middle-button behavior.
// Steps: install one language catalog, construct and show Settings, switch to
// every tab, and inspect each visible control's natural width and mapped
// geometry.
// Expected result: the renamed same-window option and every other visible
// control fit without horizontal scrolling, insufficient height, or clipped
// geometry in every language and tab.
// Postcondition: every dialog, translator, and temporary setting is restored.
void WindowBehaviorTests::testSettingsEveryTabFitsEveryLanguage()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QSKIP("Translation catalogs were disabled for this build");
#else
    ScopedSettingPreserver tabSetting(QStringLiteral("optionstab"));
    ScopedSettingPreserver tabVersionSetting(QStringLiteral("optionstabversion"));
    const QList<QString> languages{ QStringLiteral("en"), QStringLiteral("es"),
                                    QStringLiteral("ja"), QStringLiteral("zh_Hans"),
                                    QStringLiteral("zh_Hant") };

    const auto isInspectable = [](QWidget *widget) {
        return qobject_cast<QLabel *>(widget) || qobject_cast<QAbstractButton *>(widget)
                || qobject_cast<QComboBox *>(widget) || qobject_cast<QAbstractSpinBox *>(widget);
    };
    const auto findLayoutItemForWidget = [](QLayout *layout, QWidget *target,
                                            const auto &self) -> QLayoutItem * {
        if (!layout)
            return nullptr;
        for (int index = 0; index < layout->count(); ++index) {
            auto *item = layout->itemAt(index);
            if (!item)
                continue;
            if (item->widget() == target)
                return item;
            if (auto *nestedLayout = item->layout()) {
                if (auto *nestedItem = self(nestedLayout, target, self))
                    return nestedItem;
            }
            if (auto *nestedWidget = item->widget()) {
                if (auto *nestedLayout = nestedWidget->layout()) {
                    if (auto *nestedItem = self(nestedLayout, target, self))
                        return nestedItem;
                }
            }
        }
        return nullptr;
    };
    const auto verifyScrollPage = [&](QScrollArea *scrollArea, const QString &language) {
        QVERIFY2(scrollArea, qPrintable(language));
        QCOMPARE(scrollArea->horizontalScrollBar()->maximum(), 0);
        auto *pageLayout = scrollArea->widget()->layout();
        QVERIFY2(pageLayout, qPrintable(language + QStringLiteral(": page layout")));
        for (auto *widget : scrollArea->widget()->findChildren<QWidget *>()) {
            if (widget->objectName().isEmpty() || widget->isHidden() || !isInspectable(widget))
                continue;

            const auto withinPage = [widget, scrollArea] {
                const auto *page = scrollArea->widget();
                return page->rect().contains(QRect(widget->mapTo(page, QPoint()), widget->size()));
            };
            QTRY_VERIFY_WITH_TIMEOUT(withinPage(), 1000);
            if (auto *number = dynamic_cast<QVSettingsNumber *>(widget->parentWidget())) {
                QVERIFY(number->rect().contains(widget->geometry()));
                continue;
            }
            auto *item = findLayoutItemForWidget(pageLayout, widget, findLayoutItemForWidget);
            QVERIFY2(
                    item,
                    qPrintable(language + QStringLiteral(": layout item ") + widget->objectName()));
            if (!qobject_cast<QLabel *>(widget))
                QVERIFY2(item->geometry().width() >= item->minimumSize().width(),
                         qPrintable(language + QStringLiteral(": control width ")
                                    + widget->objectName()));
            QVERIFY2(widget->size().expandedTo(widget->minimumSizeHint()) == widget->size(),
                     qPrintable(language + QStringLiteral(": minimum size ") + widget->objectName()
                                + QStringLiteral(" actual=") + QString::number(widget->width())
                                + QLatin1Char('x') + QString::number(widget->height())
                                + QStringLiteral(" hint=")
                                + QString::number(widget->minimumSizeHint().width())
                                + QLatin1Char('x')
                                + QString::number(widget->minimumSizeHint().height())));
        }
    };

    for (const QString &language : languages) {
        SourceLanguageTranslator sourceTranslator;
        QTranslator catalogTranslator;
        QTranslator *translator = &sourceTranslator;
        if (language != QStringLiteral("en")) {
            const QString path =
                    QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language);
            QVERIFY2(catalogTranslator.load(path), qPrintable(path));
            translator = &catalogTranslator;
        }
        QVERIFY(QCoreApplication::installTranslator(translator));

        {
            ScopedOptionValues options(
                    { { QStringLiteral("language"), language },
                      { QStringLiteral("theme"), static_cast<int>(Qv::Theme::Dark) },
                      { QStringLiteral("checkerboardbackground"), false },
                      { QStringLiteral("viewportmiddlebuttonmode"),
                        static_cast<int>(Qv::ClickOrDrag::Click) } });
            QSettings settings;
            settings.setValue(QStringLiteral("optionstab"), 0);
            settings.setValue(QStringLiteral("optionstabversion"), 2);
            settings.sync();

            QVOptionsDialog dialog;
            dialog.setAttribute(Qt::WA_DeleteOnClose, false);
            auto *tabs = dialog.findChild<QTabBar *>(QStringLiteral("categoryTabs"));
            auto *general = dialog.findChild<QScrollArea *>(QStringLiteral("generalScrollArea"));
            auto *mouse = dialog.findChild<QScrollArea *>(QStringLiteral("mouseScrollArea"));
            auto *table = dialog.findChild<QTableWidget *>(QStringLiteral("shortcutsTable"));
            QVERIFY(tabs);
            QVERIFY(general);
            QVERIFY(mouse);
            QVERIFY(table);
            QVERIFY(!dialog.findChild<QCheckBox *>(QStringLiteral("navigationRegionsCheckbox")));
            QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("middleButtonModeLabel")));
            QVERIFY(!dialog.findChild<QRadioButton *>(
                    QStringLiteral("middleButtonModeClickRadioButton")));
            QVERIFY(!dialog.findChild<QRadioButton *>(
                    QStringLiteral("middleButtonModeDragRadioButton")));

            dialog.prepareForDisplay();
            dialog.show();
            QTRY_VERIFY_WITH_TIMEOUT(dialog.isVisible(), 1000);
            QTRY_COMPARE(nativeSettingsPaneLabels(dialog.windowHandle()),
                         (QStringList{ QCoreApplication::translate("QVOptionsDialog", "General"),
                                       QCoreApplication::translate("QVOptionsDialog", "Shortcuts"),
                                       QCoreApplication::translate("QVOptionsDialog", "Mouse") }));
            tabs->setCurrentIndex(0);
            QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(),
                                     2500);
            QCOMPARE(dialog.width(), 500);
            QCoreApplication::processEvents();
            verifyScrollPage(general, language);
            const QString generalFailure = settingsFormGeometryFailure(general->widget());
            QVERIFY2(generalFailure.isEmpty(), qPrintable(language + ": " + generalFailure));
            auto *reuse = dialog.findChild<QCheckBox *>(QStringLiteral("reuseWindowCheckbox"));
            QVERIFY(reuse);
            QVERIFY(reuse->accessibleName().contains(QStringLiteral("Open images"))
                    || language != QStringLiteral("en"));
            auto *reuseItem = findLayoutItemForWidget(general->widget()->layout(), reuse,
                                                      findLayoutItemForWidget);
            QVERIFY(reuseItem);
            QVERIFY(reuse->size().expandedTo(reuse->minimumSizeHint()) == reuse->size());

            tabs->setCurrentIndex(1);
            QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(),
                                     2500);
            QCOMPARE(dialog.width(), 500);
            QCOMPARE(table->horizontalScrollBar()->maximum(), 0);
            QVERIFY(!table->horizontalHeader()->stretchLastSection());
            QCOMPARE(table->horizontalHeader()->sectionResizeMode(0), QHeaderView::Stretch);
            QCOMPARE(table->horizontalHeader()->sectionResizeMode(1), QHeaderView::Stretch);
            QVERIFY(qAbs(table->horizontalHeader()->sectionSize(0)
                         - table->horizontalHeader()->sectionSize(1))
                    <= 1);
            for (int row = 0; row < table->rowCount(); ++row) {
                for (int column = 0; column < table->columnCount(); ++column) {
                    auto *item = table->item(row, column);
                    if (column == 1 && table->columnSpan(row, 0) == 2)
                        continue;
                    QVERIFY(item);
                    const QRect itemRect = table->visualItemRect(item);
                    if (itemRect.isValid() && itemRect.top() >= 0
                        && itemRect.bottom() < table->viewport()->height())
                        QVERIFY2(table->viewport()->rect().contains(itemRect),
                                 qPrintable(language + QStringLiteral(": shortcut cell")));
                }
            }

            tabs->setCurrentIndex(2);
            QTRY_VERIFY_WITH_TIMEOUT(!dialog.property("settingsCategoryTransitionActive").toBool(),
                                     2500);
            QCOMPARE(dialog.width(), 500);
            verifyScrollPage(mouse, language);
            const QString mouseFailure = settingsFormGeometryFailure(mouse->widget());
            QVERIFY2(mouseFailure.isEmpty(), qPrintable(language + ": " + mouseFailure));

            dialog.close();
        }
        QVERIFY(QCoreApplication::removeTranslator(translator));
    }
#endif
}

void WindowBehaviorTests::testSettingsShortcutsThemeChange()
{
    const ScopedOptionValues options({ { "theme", int(Qv::Theme::Dark) } });
    const QByteArray previousSystem = qgetenv("FOVELLE_SYSTEM_THEME");
    const auto restoreEnvironment = qScopeGuard([&] {
        if (previousSystem.isNull())
            qunsetenv("FOVELLE_SYSTEM_THEME");
        else
            qputenv("FOVELLE_SYSTEM_THEME", previousSystem);
    });
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *appearance = dialog.findChild<QComboBox *>("themeComboBox");
    auto *table = dialog.findChild<QTableWidget *>("shortcutsTable");
    auto *search = dialog.findChild<QLineEdit *>("shortcutSearch");
    auto *edit = dialog.findChild<QPushButton *>("editShortcutButton");
    QVERIFY(tabs && appearance && table && search && edit);
    const auto sample = [](QWidget *widget, QPoint point) {
        const auto image = widget->grab().toImage();
        return image.pixelColor(qRound(point.x() * image.devicePixelRatio()),
                                qRound(point.y() * image.devicePixelRatio()));
    };
    const auto verifyColors = [&](bool dark) {
        auto *header = table->horizontalHeader();
        const auto renderedAs = [dark](const QColor &color) {
            return color.isValid() && color.alpha() == 255 && (color.lightness() < 128) == dark;
        };
        const auto tableFill = [&](int row) {
            const int y = table->rowViewportPosition(row) + table->rowHeight(row) / 2;
            return sample(table->viewport(), QPoint(table->viewport()->width() / 3, y));
        };
        QTRY_VERIFY2(renderedAs(sample(search, QPoint(search->width() - 14, search->height() / 2))),
                     "The shortcut search field uses the previous appearance");
        QTRY_VERIFY2(renderedAs(sample(header, QPoint(header->width() / 3, header->height() / 2))),
                     "The shortcut header uses the previous appearance");
        QTRY_VERIFY2(renderedAs(tableFill(1)) && renderedAs(tableFill(2)),
                     "The shortcut viewport uses the previous appearance");
    };
    const auto setPage = [&](int index) {
        tabs->setCurrentIndex(index);
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
    };
    tabs->setCurrentIndex(0);
    dialog.show();
    for (const auto theme :
         { Qv::Theme::Dark, Qv::Theme::Light, Qv::Theme::Dark, Qv::Theme::System }) {
        setPage(0);
        if (theme == Qv::Theme::System)
            qputenv("FOVELLE_SYSTEM_THEME", "light");
        appearance->setCurrentIndex(appearance->findData(int(theme)));
        const bool dark = theme == Qv::Theme::Dark;
        QTRY_COMPARE(QVCocoaFunctions::getWindowAppearanceName(dialog.windowHandle()),
                     dark ? QString("DarkAqua") : QString("Aqua"));
        setPage(1);
        verifyColors(dark);
        const auto evidence = qEnvironmentVariable("FOVELLE_THEME_EVIDENCE_DIR");
        if (!evidence.isEmpty())
            QVERIFY(dialog.grab().save(
                    QDir(evidence).filePath(dark ? "shortcuts-dark.png" : "shortcuts-light.png")));
        setPage(2);
        QTRY_COMPARE(dialog.palette().color(QPalette::Window).lightness() < 128, dark);
    }

    setPage(1);
    search->setText(table->item(1, 0)->text());
    QTRY_VERIFY(!table->isRowHidden(1));
    table->setCurrentCell(1, 0);
    QVERIFY(edit->isEnabled());
    const QString query = search->text();
    const auto *selected = table->currentItem();
    const QRect geometry = dialog.frameGeometry();
    const auto changeTheme = [](Qv::Theme theme) {
        QSettings settings;
        settings.setValue("options/theme", int(theme));
        settings.sync();
        qvApp->getSettingsManager().loadSettings();
    };
    changeTheme(Qv::Theme::Dark);
    QTRY_VERIFY(table->viewport()->palette().color(QPalette::Base).lightness() < 128);
    QCOMPARE(search->text(), query);
    QCOMPARE(table->currentItem(), selected);
    QCOMPARE(dialog.frameGeometry(), geometry);
    QVERIFY(edit->isEnabled());

    search->clear();
    auto *scrollbar = table->verticalScrollBar();
    QTRY_VERIFY(scrollbar->maximum() > 1);
    scrollbar->setValue(scrollbar->maximum() / 2);
    const int scroll = scrollbar->value();
    QVERIFY(scroll > 0);
    changeTheme(Qv::Theme::Light);
    QTRY_VERIFY(table->viewport()->palette().color(QPalette::Base).lightness() >= 128);
    QCOMPARE(scrollbar->value(), scroll);
}

void WindowBehaviorTests::testSettingsNativeAppearance_data()
{
    QTest::addColumn<QString>("language");
    QTest::newRow("en") << QStringLiteral("en");
#ifdef FOVELLE_TRANSLATIONS_DIR
    for (const char *language : { "es", "ja", "zh_Hans", "zh_Hant" })
        QTest::newRow(language) << QString::fromLatin1(language);
#endif
}

void WindowBehaviorTests::testSettingsNativeAppearance()
{
    QFETCH(QString, language);
    SourceLanguageTranslator english;
    QTranslator catalog;
    QTranslator *translator = &english;
#ifdef FOVELLE_TRANSLATIONS_DIR
    if (language != "en") {
        QVERIFY(catalog.load(
                QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language)));
        translator = &catalog;
    }
#endif
    QVERIFY(QCoreApplication::installTranslator(translator));
    const auto restore = qScopeGuard([&] { QCoreApplication::removeTranslator(translator); });
    const QString output = qEnvironmentVariable("FOVELLE_SETTINGS_SCREENSHOT_DIR");
    for (const auto &[theme, appearance, suffix] :
         { std::tuple{ Qv::Theme::Light, "Aqua", "light" },
           std::tuple{ Qv::Theme::Dark, "DarkAqua", "dark" } }) {
        ScopedOptionValues options(
                { { "language", language }, { "theme", static_cast<int>(theme) } });
        QVOptionsDialog dialog;
        dialog.setAttribute(Qt::WA_DeleteOnClose, false);
        auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
        auto *appearancePopup = dialog.findChild<QComboBox *>("themeComboBox");
        auto *stack = dialog.findChild<QStackedWidget *>("stackedWidget");
        QVERIFY(tabs && appearancePopup && stack);
        QCOMPARE(tabs->count(), 3);
        // Exercise the normal theme-setting path even when a previous test
        // left the application's palette in the other appearance.
        appearancePopup->setCurrentIndex(
                appearancePopup->findData(static_cast<int>(Qv::Theme::System)));
        appearancePopup->setCurrentIndex(appearancePopup->findData(static_cast<int>(theme)));
        dialog.prepareForDisplay();
        dialog.show();
        dialog.raise();
        dialog.activateWindow();
        // AppKit can still route actions to the previous modal panel until activation.
        QVERIFY(QTest::qWaitForWindowActive(&dialog));
        QTRY_VERIFY(QVCocoaFunctions::hasNativeSettingsToolbar(dialog.windowHandle()));
        QTRY_COMPARE(QVCocoaFunctions::getWindowAppearanceName(dialog.windowHandle()),
                     QString::fromLatin1(appearance));

        const auto off =
                QVCocoaFunctions::settingsSwitchImage(dialog.windowHandle(), false, true, 2);
        const auto on = QVCocoaFunctions::settingsSwitchImage(dialog.windowHandle(), true, true, 2);
        QVERIFY(!off.isNull());
        QVERIFY(!on.isNull());
        QVERIFY(off != on);
        QTRY_COMPARE(nativeSettingsPaneLabels(dialog.windowHandle()),
                     (QStringList{ tabs->tabText(0), tabs->tabText(1), tabs->tabText(2) }));
        QTRY_COMPARE(nativeSelectedSettingsPane(dialog.windowHandle()), tabs->currentIndex());
        constexpr const char *panes[] = { "general", "shortcuts", "mouse" };
        for (int index = 0; index < tabs->count(); ++index) {
            tabs->setCurrentIndex(index);
            // Traverse every directed pair via AppKit and return via the Qt model.
            for (int target = 0; target < tabs->count(); ++target) {
                QVERIFY(nativeSelectSettingsPane(dialog.windowHandle(), target));
                QCOMPARE(tabs->currentIndex(), target);
                QCOMPARE(stack->currentIndex(), target);
                QCOMPARE(nativeSelectedSettingsPane(dialog.windowHandle()), target);
                tabs->setCurrentIndex(index);
                QCOMPARE(stack->currentIndex(), index);
                QCOMPARE(nativeSelectedSettingsPane(dialog.windowHandle()), index);
            }
            QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
            QCOMPARE(dialog.width(), 500);
            QVERIFY(!dialog.grab().isNull());
            if (!output.isEmpty()) {
                QTest::qWait(180);
                const QRect frame = dialog.frameGeometry();
                const auto capture = dialog.screen()->grabWindow(0, frame.x(), frame.y(),
                                                                 frame.width(), frame.height());
                const QString prefix = language == "en" ? QString() : language + "-";
                const QString file = prefix + QStringLiteral("%1-%2.png").arg(panes[index], suffix);
                QVERIFY2(capture.save(QDir(output).filePath(file)), qPrintable(output));
            }
        }
        dialog.close();
    }
}

void WindowBehaviorTests::testSettingsHoverDoesNotShowTooltips()
{
    QVOptionsDialog dialog;
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *label = dialog.findChild<QLabel *>("smallImagesOneToOneLabel");
    auto *toggle = dialog.findChild<QCheckBox *>("smallImagesOneToOneCheckbox");
    auto *table = dialog.findChild<QTableWidget *>("shortcutsTable");
    auto *editHint = dialog.findChild<QLabel *>("shortcutEditHint");
    QVERIFY(tabs && label && toggle && table && editHint);

    tabs->setCurrentIndex(0);
    dialog.show();
    QTRY_VERIFY(label->isVisible() && toggle->isVisible());
    QCOMPARE(label->buddy(), toggle);
    QCOMPARE(toggle->accessibleName(), label->text());

    const auto sendHoverHelp = [](QWidget *widget, const QPoint &point) {
        QHelpEvent event(QEvent::ToolTip, point, widget->mapToGlobal(point));
        QApplication::sendEvent(widget, &event);
    };
    QToolTip::hideText();
    QTRY_VERIFY(!QToolTip::isVisible());
    const auto hideToolTip = qScopeGuard([] { QToolTip::hideText(); });
    const QList<QWidget *> formControls{ label, toggle };
    for (auto *control : formControls) {
        sendHoverHelp(control, control->rect().center());
        QVERIFY2(!QToolTip::isVisible(), qPrintable(control->objectName()));
    }
    for (auto *control : dialog.findChildren<QWidget *>())
        QVERIFY2(control->toolTip().isEmpty(), qPrintable(control->objectName()));

    tabs->setCurrentIndex(1);
    QTRY_VERIFY(table->isVisible() && editHint->isVisible());
    QVERIFY(!editHint->text().isEmpty());
    QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
    const int firstActionRow = 1;
    for (int column = 0; column < table->columnCount(); ++column) {
        const auto *item = table->item(firstActionRow, column);
        QVERIFY(item);
        const QPoint center = table->visualItemRect(item).center();
        QVERIFY(table->viewport()->rect().contains(center));
        sendHoverHelp(table->viewport(), center);
        QVERIFY2(!QToolTip::isVisible(), qPrintable(item->text()));
    }
    for (int row = 0; row < table->rowCount(); ++row) {
        for (int column = 0; column < table->columnCount(); ++column) {
            if (const auto *item = table->item(row, column))
                QVERIFY2(!item->data(Qt::ToolTipRole).isValid(), qPrintable(item->text()));
        }
    }
}

void WindowBehaviorTests::testSettingsControlsKeepBindingsAndKeyboard()
{
    ScopedOptionValues options({ { "checkerboardbackground", false },
                                 { "slideshowtimer", 5.0 },
                                 { "theme", qvApp->getSettingsManager().getInteger("theme") } });
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *toggle = dialog.findChild<QCheckBox *>("checkerboardBackgroundCheckbox");
    auto *spin = dialog.findChild<QDoubleSpinBox *>("slideshowTimerSpinBox");
    auto *unit = dialog.findChild<QLabel *>("slideshowIntervalUnit");
    auto *viewer = dialog.findChild<QCheckBox *>("defaultImageViewerSwitch");
    QVERIFY(tabs && toggle && spin && unit && viewer);
    QVERIFY(dynamic_cast<QVSettingsSwitch *>(toggle));
    QCOMPARE(spin->minimum(), 0.1);
    QCOMPARE(spin->maximum(), 999.9);
    QCOMPARE(spin->singleStep(), 0.1);
    QCOMPARE(spin->decimals(), 1);
    QVERIFY(spin->suffix().isEmpty());
    QVERIFY(!unit->text().isEmpty());
    QVERIFY(spin->isAncestorOf(unit));
    QVERIFY(spin->styleSheet().isEmpty());
    tabs->setCurrentIndex(0);
    dialog.show();
    dialog.activateWindow();
    QTRY_VERIFY(dialog.isActiveWindow());
    const auto extensions = qvApp->getAllFileExtensionList().values();
    const auto isDefaultViewer = [&extensions] {
        using State = QVCocoaFunctions::FileAssociationState;
        return QVCocoaFunctions::readFileAssociations(extensions).state() == State::All;
    };
    const bool initiallyDefault = isDefaultViewer();
    QCOMPARE(viewer->isChecked(), initiallyDefault);
    QCOMPARE(viewer->isEnabled(), !initiallyDefault);

    toggle->setFocus();
    QTest::keyClick(toggle, Qt::Key_Space);
    QVERIFY(qvApp->getSettingsManager().getBoolean("checkerboardbackground"));
    QStyleOptionSpinBox step;
    step.initFrom(spin);
    step.frame = spin->hasFrame();
    step.buttonSymbols = spin->buttonSymbols();
    step.subControls = QStyle::SC_SpinBoxUp | QStyle::SC_SpinBoxDown;
    const QRect up =
            spin->style()->subControlRect(QStyle::CC_SpinBox, &step, QStyle::SC_SpinBoxUp, spin);
    QVERIFY(up.isValid());
    QTest::mouseClick(spin, Qt::LeftButton, Qt::NoModifier, up.center());
    QCOMPARE(spin->value(), 5.1);
    spin->setValue(8.4);
    QCOMPARE(QSettings().value("options/slideshowtimer").toDouble(), 8.4);

    auto *appearance = dialog.findChild<QComboBox *>("themeComboBox");
    auto *editor = spin->findChild<QLineEdit *>();
    QVERIFY(appearance && editor);
    const auto evidence = qEnvironmentVariable("FOVELLE_INSPECTOR_EVIDENCE_DIR");
    for (const auto theme : { Qv::Theme::Dark, Qv::Theme::Light, Qv::Theme::Dark }) {
        appearance->setCurrentIndex(appearance->findData(int(theme)));
        const bool dark = theme == Qv::Theme::Dark;
        QTRY_COMPARE(editor->palette().color(QPalette::Text).lightness() > 128, dark);
        const auto fieldFill = [spin] {
            const QImage pixels = spin->grab().toImage();
            return pixels.pixelColor(qRound(5 * pixels.devicePixelRatio()), pixels.height() / 2);
        };
        QTRY_VERIFY2(fieldFill().alpha() > 0 && (fieldFill().lightness() < 128) == dark,
                     qPrintable(QString("fill=%1 editor=%2 dialog=%3")
                                        .arg(fieldFill().name(),
                                             editor->palette().color(QPalette::Base).name(),
                                             dialog.palette().color(QPalette::Window).name())));
        if (!evidence.isEmpty())
            QVERIFY(dialog.grab().save(
                    QDir(evidence).filePath(dark ? "settings-dark.png" : "settings-light.png")));
        tabs->setCurrentIndex(1);
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        tabs->setCurrentIndex(0);
        QTRY_VERIFY(!dialog.property("settingsCategoryTransitionActive").toBool());
        QCOMPARE(fieldFill().lightness() < 128, dark);
        QCOMPARE(spin->value(), 8.4);
    }

    constexpr auto progress = "fovelleFileAssociationInProgress";
    const QVariant previous = qApp->property(progress);
    const auto restore = qScopeGuard([previous] { qApp->setProperty(progress, previous); });
    QSignalSpy clicked(viewer, &QAbstractButton::clicked);
    qApp->setProperty(progress, true);
    QVERIFY(!viewer->isEnabled());
    QCOMPARE(viewer->isChecked(), initiallyDefault);
    viewer->click();
    QCOMPARE(clicked.size(), 0);
    qApp->setProperty(progress, false);
    const bool currentlyDefault = isDefaultViewer();
    QCOMPARE(viewer->isChecked(), currentlyDefault);
    QCOMPARE(viewer->isEnabled(), !currentlyDefault);
    QCOMPARE(clicked.size(), 0);

    QTest::keyClick(&dialog, Qt::Key_W, Qt::ControlModifier);
    QTRY_VERIFY(!dialog.isVisible());
}

void WindowBehaviorTests::testSettingsPopupEscapeClearsHighlight()
{
    class WidgetPopupStyle : public QProxyStyle
    {
        int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                      QStyleHintReturn *data) const override
        {
            if (hint == SH_ComboBox_UseNativePopup)
                return 0;
            return QProxyStyle::styleHint(hint, option, widget, data);
        }
    };

    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));
    QVOptionsDialog dialog;
    dialog.setAttribute(Qt::WA_DeleteOnClose, false);
    auto *tabs = dialog.findChild<QTabBar *>("categoryTabs");
    auto *combo = dialog.findChild<QComboBox *>("themeComboBox");
    QVERIFY(tabs && combo);
    auto *style = new WidgetPopupStyle;
    style->setParent(combo);
    combo->setStyle(style);
    tabs->setCurrentIndex(0);
    dialog.show();
    dialog.activateWindow();
    QTRY_VERIFY(dialog.isActiveWindow());

    const QPoint originalCursor = QCursor::pos();
    const auto restoreCursor = qScopeGuard([originalCursor] { QCursor::setPos(originalCursor); });
    const QPoint outside = dialog.mapToGlobal(QPoint(4, 4));
    QCursor::setPos(outside);
    combo->clearFocus();
    const QImage idle = combo->grab().toImage();
    QVERIFY(!idle.isNull());
    const int initialIndex = combo->currentIndex();
    QSignalSpy changed(combo, &QComboBox::currentIndexChanged);

    QTest::mouseClick(combo, Qt::LeftButton, Qt::NoModifier, combo->rect().center());
    QTRY_VERIFY(combo->view()->isVisible());
    QVERIFY(combo->grab().toImage() != idle);
    QCursor::setPos(outside);
    QTest::keyClick(combo->view(), Qt::Key_Escape);
    QTRY_VERIFY(!combo->view()->isVisible());
    QVERIFY(dialog.isVisible());
    QCOMPARE(combo->currentIndex(), initialIndex);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(combo->grab().toImage(), idle);

    combo->clearFocus();
    combo->setFocus(Qt::TabFocusReason);
    QTRY_VERIFY(combo->hasFocus());
    QVERIFY(combo->grab().toImage() != idle);
}

// TC-MAC-MENU-LOCALIZATION
// Test purpose: verify every supported non-English catalog contains Qt's
// native application-menu contract and the AppKit Window-menu fallback.
void WindowBehaviorTests::testMacMenuTranslationCatalogsAreComplete()
{
#ifndef FOVELLE_TRANSLATIONS_DIR
    QSKIP("Translation catalogs were disabled for this build");
#else
    const QList<QByteArray> applicationSources{ "About %1", "Preferences...", "Services",
                                                "Hide %1",  "Hide Others",    "Show All",
                                                "Quit %1" };
    const QList<QByteArray> windowSources{ "Minimize",
                                           "Minimize All",
                                           "Zoom",
                                           "Zoom All",
                                           "Fill",
                                           "Center",
                                           "Move & Resize",
                                           "Full Screen Tile",
                                           "Remove Window from Set",
                                           "Halves",
                                           "Left",
                                           "Right",
                                           "Top",
                                           "Bottom",
                                           "Quarters",
                                           "Top Left",
                                           "Top Right",
                                           "Bottom Left",
                                           "Bottom Right",
                                           "Arrange",
                                           "Left & Right",
                                           "Left & Quarters",
                                           "Right & Left",
                                           "Right & Quarters",
                                           "Top & Bottom",
                                           "Top & Quarters",
                                           "Bottom & Top",
                                           "Bottom & Quarters",
                                           "Return to Previous Size",
                                           "Left of Screen",
                                           "Right of Screen",
                                           "Bring All to Front",
                                           "Arrange in Front",
                                           "Enter Full Screen",
                                           "Exit Full Screen",
                                           "Make Window Full Screen",
                                           "Tile Window to Left of Screen",
                                           "Tile Window to Right of Screen",
                                           "Move Window to Left Side of Screen",
                                           "Move Window to Right Side of Screen",
                                           "Cycle Through Windows" };
    const QList<QString> languages{ QStringLiteral("es"), QStringLiteral("ja"),
                                    QStringLiteral("zh_Hans"), QStringLiteral("zh_Hant") };

    for (const QString &language : languages) {
        QTranslator translator;
        const QString path = QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(language);
        QVERIFY2(translator.load(path), qPrintable(path));
        for (const QByteArray &source : applicationSources) {
            QVERIFY2(!translator.translate("MAC_APPLICATION_MENU", source.constData()).isNull(),
                     qPrintable(language + QStringLiteral(": ") + QString::fromUtf8(source)));
        }
        for (const QByteArray &source : windowSources) {
            QVERIFY2(!translator.translate("MAC_WINDOW_MENU", source.constData()).isNull(),
                     qPrintable(language + QStringLiteral(": ") + QString::fromUtf8(source)));
        }

        QVERIFY(QCoreApplication::installTranslator(&translator));
        {
            ScopedOptionValues options({ { "language", language } });
            QCOMPARE(QCoreApplication::translate("MAC_APPLICATION_MENU", "Services"),
                     translator.translate("MAC_APPLICATION_MENU", "Services"));
            QCOMPARE(QCoreApplication::translate("MAC_APPLICATION_MENU", "Quit %1"),
                     translator.translate("MAC_APPLICATION_MENU", "Quit %1"));
            QCOMPARE(QVCocoaFunctions::localizedWindowMenuTitle(
                             QStringLiteral("A Dynamic Window Title")),
                     QStringLiteral("A Dynamic Window Title"));
        }
        QVERIFY(QCoreApplication::removeTranslator(&translator));
    }
#endif
}

// TC-VIEW-FULLSCREEN-MAIN-ICON
// Test purpose: verify both full-screen labels never acquire an icon in the
// main View menu when main-menu icons are disabled.
// Preconditions: a visible MainWindow and the production View menu clones.
// Input data: the Full Screen action before entering and after leaving full
// screen.
// Steps: enter and leave full screen through the window state path, then read
// the main-menu Full Screen action icon after each state transition.
// Expected result: the action text changes state, but its icon remains null in
// both Enter and Exit states.
// Postcondition: the test window is closed and the quit policy is restored.
void WindowBehaviorTests::testFullscreenMenuIconsRespectMainMenuPolicy()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    const auto findMainFullscreenAction = [&]() -> QAction * {
        const auto viewMenus = qvApp->getActionManager().getAllClonesOfMenu("view");
        for (auto *viewMenu : viewMenus) {
            if (viewMenu->property("isContextMenu").toBool())
                continue;
            for (auto *action : viewMenu->actions()) {
                if (action->data().toStringList().value(0) == QStringLiteral("fullscreen"))
                    return action;
            }
        }
        return nullptr;
    };

    QAction *fullscreenAction = findMainFullscreenAction();
    QVERIFY(fullscreenAction);
    QVERIFY(fullscreenAction->icon().isNull());

    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    fullscreenAction = findMainFullscreenAction();
    QVERIFY(fullscreenAction);
    QVERIFY(fullscreenAction->text().contains(QStringLiteral("Exit")));
    QVERIFY(fullscreenAction->icon().isNull());

    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    fullscreenAction = findMainFullscreenAction();
    QVERIFY(fullscreenAction);
    QVERIFY(fullscreenAction->text().contains(QStringLiteral("Enter")));
    QVERIFY(fullscreenAction->icon().isNull());

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-VIEW-EXIT-FULLSCREEN
// Test purpose: verify the View → Exit Full Screen action uses the same restore
// request as the Escape shortcut.
// Preconditions: a visible normal MainWindow with a stable normal geometry.
// Input data: the production Full Screen QAction clone while the window is in
// full screen.
// Steps: enter full screen, dispatch the Exit action directly, inspect the
// immediate Qt state, and wait for the native transition to finish.
// Expected result: the Qt state stays full screen until AppKit reports native
// completion; the restored geometry is then stable without a second write.
// Postcondition: the test window is closed and the quit policy is restored.
void WindowBehaviorTests::testExitFullscreenActionUsesEscapePath()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(QRect(220, 180, 720, 500));
    QSettings settings;
    const QVariant originalTitlebarPreference =
            settings.value(QStringLiteral("options/titlebarhidden"));
    settings.setValue(QStringLiteral("options/titlebarhidden"), false);
    settings.sync();
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    // Let the deferred full-size-content-view setup establish the steady
    // platform-normalized client geometry before capturing the pre-full-screen
    // frame. Do not reapply the requested client rect here: AppKit restores the
    // native normal frame, whose client geometry can differ by titlebar inset
    // between macOS versions.
    QTest::qWait(250);
    QCoreApplication::processEvents();
    const QRect normalGeometry = window.geometry();
    FullScreenExitGeometryRecorder geometryRecorder;
    window.installEventFilter(&geometryRecorder);

    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);

    QAction *exitAction = nullptr;
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("fullscreen", &window)) {
        if (action->text().contains(QStringLiteral("Exit"))) {
            exitAction = action;
            break;
        }
    }
    QVERIFY(exitAction);
    ActionManager::actionTriggered(exitAction, &window);

    // A native Escape exit does not publish the requested Qt state before the
    // asynchronous AppKit transition has completed. The View action must use
    // that same native boundary instead of calling QWidget::setWindowState().
    QCOMPARE(window.windowHandle()->windowState(), Qt::WindowFullScreen);

    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.geometry(), normalGeometry, 3000);
    const QRect settledGeometry = window.geometry();
    QTest::qWait(250);
    QCOMPARE(window.geometry(), settledGeometry);
    QCOMPARE(geometryRecorder.geometryEventsAfterExit(), 0);

    // Exercise the physical Escape binding as a second cycle. Both inputs
    // must retain the native asynchronous state boundary and produce no
    // post-exit resize/move.
    geometryRecorder.reset();
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
    QTest::keyClick(&window, Qt::Key_Escape);
    QCOMPARE(window.windowHandle()->windowState(), Qt::WindowFullScreen);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.geometry(), normalGeometry, 3000);
    QTest::qWait(250);
    QCOMPARE(geometryRecorder.geometryEventsAfterExit(), 0);

    window.removeEventFilter(&geometryRecorder);
    window.close();
    if (originalTitlebarPreference.isValid())
        settings.setValue(QStringLiteral("options/titlebarhidden"), originalTitlebarPreference);
    else
        settings.remove(QStringLiteral("options/titlebarhidden"));
    settings.sync();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-SETTINGS-CENTER
// Test purpose: verify Preferences opens centered on the invoking main window.
// Preconditions: a visible main window and no stale Preferences dialog.
// Input data: an off-center saved Preferences geometry, explicit main-window
// geometry, and QVApplication::openOptionsDialog.
// Steps: record the first Show frame and wait for the native modal session.
// Expected result: the requested frame is centered and stays horizontally
// centered and stable after the settings window becomes active.
// Postcondition: Preferences and the test main window are closed.
void WindowBehaviorTests::testOptionsDialogCentersOnMainWindow()
{
    ScopedSettingPreserver geometrySetting(QStringLiteral("optionsgeometry"));
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([originalQuitOnLastWindowClosed] {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });

    // Reproduce the reported precondition: the previous Settings window was
    // closed at a visibly different location.
    QVOptionsDialog rememberedDialog;
    rememberedDialog.setGeometry(QRect(40, 80, 650, 550));
    QSettings settings;
    settings.setValue(QStringLiteral("optionsgeometry"), rememberedDialog.saveGeometry());
    settings.sync();

    MainWindow mainWindow;
    mainWindow.setAttribute(Qt::WA_DeleteOnClose, false);
    mainWindow.setWindowState(Qt::WindowNoState);
    mainWindow.setGeometry(QRect(180, 160, 760, 520));
    mainWindow.show();
    QTRY_VERIFY_WITH_TIMEOUT(mainWindow.isVisible(), 1000);

    OptionsDialogPresentationRecorder presentationRecorder;
    qvApp->installEventFilter(&presentationRecorder);
    qvApp->openOptionsDialog(&mainWindow);
    const QPointer<QVOptionsDialog> dialog(
            qobject_cast<QVOptionsDialog *>(QApplication::activeModalWidget()));
    QVERIFY(dialog);
    const auto closeDialog = qScopeGuard([dialog] {
        if (dialog)
            dialog->close();
    });
    QTRY_VERIFY_WITH_TIMEOUT(presentationRecorder.wasShown(), 1000);
    QCOMPARE(presentationRecorder.firstShownFrame().center(), mainWindow.frameGeometry().center());
    // Cocoa can report temporary placement during modal-session startup.
    QVERIFY(QTest::qWaitForWindowActive(dialog));
    QCOMPARE(dialog->frameGeometry().center().x(), mainWindow.frameGeometry().center().x());
    const int moveCount = presentationRecorder.moveEventsAfterShow();
    QTest::qWait(250);
    QCOMPARE(presentationRecorder.moveEventsAfterShow(), moveCount);
}

void WindowBehaviorTests::testSettingsBlocksMainWindowInput_data()
{
    QTest::addColumn<bool>("alwaysOnTop");
    QTest::newRow("normal-main-window") << false;
    QTest::newRow("pinned-main-window") << true;
}

void WindowBehaviorTests::testSettingsBlocksMainWindowInput()
{
    QFETCH(bool, alwaysOnTop);
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([originalQuitOnLastWindowClosed] {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    ScopedSettingPreserver tab(QStringLiteral("optionstab"));
    ScopedSettingPreserver version(QStringLiteral("optionstabversion"));

    MainWindow mainWindow;
    mainWindow.setAttribute(Qt::WA_DeleteOnClose, false);
    mainWindow.setWindowState(Qt::WindowNoState);
    mainWindow.setGeometry(QRect(220, 180, 760, 520));
    mainWindow.show();
    mainWindow.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&mainWindow));
    if (alwaysOnTop)
        mainWindow.toggleWindowOnTop();
    QCOMPARE(mainWindow.getWindowOnTop(), alwaysOnTop);

    qvApp->openOptionsDialog(&mainWindow);
    const QPointer<QVOptionsDialog> dialog(
            qobject_cast<QVOptionsDialog *>(QApplication::activeModalWidget()));
    QVERIFY(dialog);
    const auto closeDialog = qScopeGuard([dialog] {
        if (dialog)
            dialog->close();
    });
    QCOMPARE(dialog->windowModality(), Qt::ApplicationModal);
    QVERIFY(QTest::qWaitForWindowActive(dialog));

    const QPoint exposedPoint(30, 110);
    QVERIFY(!dialog->frameGeometry().contains(mainWindow.mapToGlobal(exposedPoint)));
    QTest::mouseClick(mainWindow.windowHandle(), Qt::LeftButton, Qt::NoModifier, exposedPoint);
    QTest::keyClick(mainWindow.windowHandle(), Qt::Key_Escape);
    QVERIFY(mainWindow.isVisible());
    QVERIFY(dialog->isActiveWindow());

    qvApp->openOptionsDialog(&mainWindow);
    QCOMPARE(QApplication::activeModalWidget(), dialog.data());
    QTest::keyClick(dialog->windowHandle(), Qt::Key_Escape);
    QTRY_VERIFY(!dialog || !dialog->isVisible());
    QVERIFY(mainWindow.isVisible());
    QVERIFY(QTest::qWaitForWindowActive(&mainWindow));
}

// TC-TITLEBAR-PERSISTENCE
// Test purpose: verify a manually hidden titlebar becomes the default for a
// newly opened window.
// Preconditions: a visible main window and writable QSettings.
// Input data: the titlebarhidden preference and QVApplication::newWindow().
// Steps: set the first window's titlebar hidden, create a second production
// window, and inspect its native titlebar state.
// Expected result: the second window is also titlebar-hidden.
// Postcondition: both windows close and the original persistent value returns.
void WindowBehaviorTests::testTitlebarHiddenPersistsToNewWindow()
{
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);

    QSettings settings;
    const bool originalPreference =
            settings.value(QStringLiteral("options/titlebarhidden"), false).toBool();
    settings.setValue(QStringLiteral("options/titlebarhidden"), false);
    settings.sync();

    MainWindow firstWindow;
    firstWindow.setAttribute(Qt::WA_DeleteOnClose, false);
    firstWindow.show();
    QTRY_VERIFY_WITH_TIMEOUT(firstWindow.isVisible(), 1000);
    firstWindow.setTitlebarHidden(true);
    QVERIFY(firstWindow.getTitlebarHidden());

    MainWindow *secondWindow = qvApp->newWindow();
    QVERIFY(secondWindow);
    QTRY_VERIFY_WITH_TIMEOUT(secondWindow->isVisible(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(secondWindow->getTitlebarHidden(), 2000);

    secondWindow->close();
    firstWindow.close();
    settings.setValue(QStringLiteral("options/titlebarhidden"), originalPreference);
    settings.sync();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// Observe the request itself as well as the asynchronous native handoff.
// Endpoint-only assertions cannot detect titlebar restoration before entry.
void WindowBehaviorTests::testTitlebarPresentationDuringFullScreen_data()
{
    QTest::addColumn<bool>("hidden");
    QTest::addColumn<bool>("vectorImage");
    QTest::newRow("hidden-raster") << true << false;
    QTest::newRow("hidden-vector") << true << true;
    QTest::newRow("visible-raster") << false << false;
    QTest::newRow("visible-vector") << false << true;
}

void WindowBehaviorTests::testTitlebarPresentationDuringFullScreen()
{
    QFETCH(bool, hidden);
    QFETCH(bool, vectorImage);
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("cocoa"));
    ScopedOptionValues options(
            { { "titlebarhidden", hidden },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false } });
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(vectorImage ? "portrait.svg" : "portrait.png");
    if (vectorImage) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"800\" height=\"1600\"><rect "
                   "width=\"800\" height=\"1600\" fill=\"red\"/></svg>");
    } else {
        QImage image(800, 1600, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
    }
    window.setWindowState(Qt::WindowNoState);
    window.resize(640, 480);
    window.show();
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.setTitlebarHidden(hidden, false);
    QTest::qWait(200);
    QCOMPARE(nativeTitlebarSnapshot(window.windowHandle()).hidden, hidden);
    if (!hidden)
        QVERIFY(window.getViewportPosition().obscuredHeight > 0);

    for (int cycle = 0; cycle < 2; ++cycle) {
        const auto initialNativeState = nativeTitlebarSnapshot(window.windowHandle());
        const qreal initialZoom = view->getZoomLevel();
        bool exposedTitlebar = false;
        int maximumInset = 0;
        qreal minimumZoom = initialZoom;
        int samples = 0;
        const auto sample = [&] {
            ++samples;
            exposedTitlebar |= !nativeTitlebarSnapshot(window.windowHandle()).hidden;
            maximumInset = qMax(maximumInset, window.getViewportPosition().obscuredHeight);
            minimumZoom = qMin(minimumZoom, view->getZoomLevel());
        };
        class Recorder final : public QObject
        {
        public:
            std::function<void()> sample;
            bool eventFilter(QObject *, QEvent *event) override
            {
                if (event->type() == QEvent::Resize || event->type() == QEvent::Paint
                    || event->type() == QEvent::WindowStateChange)
                    sample();
                return false;
            }
        } recorder;
        recorder.sample = sample;
        window.installEventFilter(&recorder);
        view->viewport()->installEventFilter(&recorder);
        QTimer timer;
        connect(&timer, &QTimer::timeout, &window, sample);
        timer.start(1);
        sample();
        window.toggleFullScreen();
        sample();
        // Qt may publish fullscreen before the native animation completes.
        const bool nativeEntryCompleted = waitForTestCondition(
                [&] {
                    return nativeTitlebarSnapshot(window.windowHandle()).entries
                            > initialNativeState.entries;
                },
                5000);
        QTest::qWait(200);
        sample();
        timer.stop();
        window.removeEventFilter(&recorder);
        view->viewport()->removeEventFilter(&recorder);
        QVERIFY2(nativeEntryCompleted, "AppKit did-enter notification was not observed");
        QVERIFY(window.isFullScreen());
        QVERIFY(samples > 20);
        qInfo() << "TITLEBAR_ENTRY" << cycle << "samples" << samples << "exposed" << exposedTitlebar
                << "maximumInset" << maximumInset << "minimumZoom" << minimumZoom << "initialZoom"
                << initialZoom;
        if (hidden) {
            QVERIFY2(!exposedTitlebar, "Hidden native titlebar became visible during entry");
            QCOMPARE(maximumInset, 0);
            QVERIFY2(minimumZoom >= initialZoom - 0.0001,
                     "Titlebar restoration compressed the fitted image during entry");
        }
        window.toggleFullScreen();
        QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).exits
                                         > initialNativeState.exits,
                                 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
        QTest::qWait(200);
        QCOMPARE(nativeTitlebarSnapshot(window.windowHandle()).hidden, hidden);
        QCOMPARE(window.getTitlebarHidden(), hidden);
        QCOMPARE(QSettings().value("options/titlebarhidden").toBool(), hidden);
    }
}

// TC-FS-REFINEMENT: use XPM to reach the Qt raster branch excluded by PNG's
// native SDR renderer. Observe actual pixmap replacement, not elapsed time.
void WindowBehaviorTests::testFullScreenDefersExpensiveRefinement_data()
{
    QTest::addColumn<bool>("entering");
    QTest::newRow("enter") << true;
    QTest::newRow("exit") << false;
}

void WindowBehaviorTests::testFullScreenDefersExpensiveRefinement()
{
    QFETCH(bool, entering);
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Expensive) },
              { "smoothscalinglimitenabled", false },
              { "scalingtwoenabled", true } });
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        window.endNativeFullScreenTransition();
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    });
    QTemporaryDir directory;
    const QString path = createQtRasterTestImage(directory, "fullscreen-refinement", Qt::darkCyan,
                                                 QSize(2401, 1799));
    QVERIFY(!path.isEmpty());
    window.resize(640, 480);
    window.show();
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QVERIFY(!view->getCurrentFileDetails().isNativeSDRLoaded);
    QVERIFY(!view->getCurrentFileDetails().isNativeHDRLoaded);
    QVERIFY(!view->getCurrentFileDetails().isVectorLoaded);
    auto *timer = view->findChild<QTimer *>("expensiveScaleTimer");
    QVERIFY(timer);
    QVGraphicsImageItem *item = nullptr;
    for (auto *candidate : view->scene()->items())
        if (auto *image = dynamic_cast<QVGraphicsImageItem *>(candidate))
            item = image;
    QVERIFY(item);
    QTest::qWait(250);
    QStringList failures;
    for (int cycle = 0; cycle < 3; ++cycle) {
        view->removeExpensiveScaling();
        timer->stop();
        const qint64 originalKey = item->pixmap().cacheKey();
        // Cover a timer already queued at the request boundary.
        timer->start();
        if (entering)
            view->beginFullScreenPanPreservation();
        else
            view->refreshFullScreenPanPreservation();
        // Exercise repeated native begin and resize-triggered timeout delivery.
        window.beginNativeFullScreenTransition();
        window.resize(entering ? QSize(900, 700) : QSize(640, 480));
        timer->start(1);
        QSignalSpy timeout(timer, &QTimer::timeout);
        QVERIFY(timeout.wait(2000));
        if (item->pixmap().cacheKey() != originalKey)
            failures << QString("cycle %1: timeout scaled during transaction").arg(cycle);
        // Animated-frame callbacks use the same synchronous scaling entry.
        view->removeExpensiveScaling();
        const qint64 directKey = item->pixmap().cacheKey();
        view->applyExpensiveScaling();
        if (item->pixmap().cacheKey() != directKey)
            failures << QString("cycle %1: direct callback scaled during transaction").arg(cycle);
        // A later layout wins: the resumed callback must use current geometry.
        window.resize(entering ? QSize(1000, 750) : QSize(620, 460));
        view->removeExpensiveScaling();
        const qint64 finalKey = item->pixmap().cacheKey();
        window.endNativeFullScreenTransition();
        window.endNativeFullScreenTransition();
        QSignalSpy resumed(timer, &QTimer::timeout);
        QTRY_VERIFY_WITH_TIMEOUT(item->pixmap().cacheKey() != finalKey, 2000);
        QCOMPARE(resumed.count(), 1);
        const QSize expected = (QSizeF(view->getCurrentFileDetails().loadedPixmapSize)
                                * view->getZoomLevel() * view->devicePixelRatioF())
                                       .toSize();
        QCOMPARE(item->pixmap().size(), expected);
        QTest::qWait(100);
        QCOMPARE(resumed.count(), 1);
        qInfo() << "FULLSCREEN_REFINEMENT" << entering << cycle << "final_size"
                << item->pixmap().size();
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(';')));
}

// Inspect the native image/background tree at actual native resize delivery.
// Endpoint-only comparisons cannot detect stale committed intermediate frames.
void WindowBehaviorTests::testFullScreenVisualContinuity_data()
{
    QTest::addColumn<bool>("entering");
    QTest::addColumn<QString>("metric");
    QTest::addColumn<bool>("hidden");
    for (bool hidden : { false, true }) {
        const QByteArray suffix = hidden ? "-hidden" : "-visible";
        QTest::newRow(("exit-bottom" + suffix).constData()) << false << QString("bottom") << hidden;
        QTest::newRow(("enter-size" + suffix).constData()) << true << QString("size") << hidden;
        QTest::newRow(("enter-position" + suffix).constData())
                << true << QString("position") << hidden;
        QTest::newRow(("exit-size" + suffix).constData()) << false << QString("size") << hidden;
        QTest::newRow(("exit-position" + suffix).constData())
                << false << QString("position") << hidden;
    }
}

void WindowBehaviorTests::testFullScreenVisualContinuity()
{
    QFETCH(bool, entering);
    QFETCH(QString, metric);
    QFETCH(bool, hidden);
    ScopedOptionValues options(
            { { "titlebarhidden", hidden },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "checkerboardbackground", false } });
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        nativeSetResizeProbe(window.windowHandle(), { });
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    });
    QTemporaryDir directory;
    const QString path = createTestImage(directory, "continuity", Qt::red, QSize(800, 1600));
    QVERIFY(!path.isEmpty());
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(210, 160, 720, 500);
    window.show();
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QTRY_VERIFY_WITH_TIMEOUT(nativeSDRLayerGeometry(window.windowHandle()).active, 5000);
    QTest::qWait(200);
    if (!entering) {
        const int entries = nativeTitlebarSnapshot(window.windowHandle()).entries;
        window.toggleFullScreen();
        QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).entries > entries,
                                 5000);
        QTest::qWait(200);
    }
    int samples = 0;
    qreal sizeError = 0, positionError = 0, bottomError = 0;
    int bottomPixelErrors = 0;
    const auto bottomMismatch = [](const NativeSDRLayerGeometry &native,
                                   const QRectF &expectedViewport, const QRectF &expectedImage) {
        int mismatches = 0;
        for (int y = 1; y < native.bottomBand.height() - 1; ++y)
            for (int x = 1; x < native.bottomBand.width() - 1; ++x) {
                const QPointF qtPoint(expectedViewport.left() + x + 0.5,
                                      expectedViewport.bottom() - y - 0.5);
                const QColor pixel = native.bottomBand.pixelColor(x, y);
                const bool actualRed =
                        pixel.red() > 150 && pixel.green() < 100 && pixel.blue() < 100;
                const bool expectedRed = expectedImage.contains(qtPoint);
                if (actualRed != expectedRed)
                    ++mismatches;
            }
        return mismatches;
    };
    const auto stableControl = [&] {
        const auto native = nativeSDRLayerGeometry(window.windowHandle());
        const QPoint origin = view->viewport()->mapTo(&window, QPoint());
        const QRectF expectedViewport(origin, view->viewport()->size());
        const QRectF expectedImage =
                view->viewportTransform().mapRect(QRectF(0, 0, 800, 1600)).translated(origin);
        return native.active && bottomMismatch(native, expectedViewport, expectedImage) <= 2
                && qAbs(native.image.width() - expectedImage.width()) <= 2
                && qAbs(native.image.height() - expectedImage.height()) <= 2
                && QLineF(native.image.center(), expectedImage.center()).length() <= 2;
    };
    QTRY_VERIFY2_WITH_TIMEOUT(
            stableControl(),
            "Steady source controls failed: probe/fixture cannot classify this transition", 3000);
    nativeSetResizeProbe(window.windowHandle(), [&] {
        const auto native = nativeSDRLayerGeometry(window.windowHandle());
        if (!native.active)
            return;
        const QPoint origin = view->viewport()->mapTo(&window, QPoint());
        const QRectF expectedViewport(origin, view->viewport()->size());
        const QRectF expectedImage =
                view->viewportTransform().mapRect(QRectF(0, 0, 800, 1600)).translated(origin);
        ++samples;
        sizeError = qMax(sizeError,
                         qMax(qAbs(native.image.width() - expectedImage.width()),
                              qAbs(native.image.height() - expectedImage.height())));
        positionError =
                qMax(positionError, QLineF(native.image.center(), expectedImage.center()).length());
        bottomError = qMax(bottomError,
                           qMax(qAbs(native.viewport.bottom() - expectedViewport.bottom()),
                                qAbs(native.background.bottom() - expectedViewport.bottom())));
        const int mismatches = bottomMismatch(native, expectedViewport, expectedImage);
        bottomPixelErrors = qMax(bottomPixelErrors, mismatches);
        qInfo() << "CONTINUITY_SAMPLE" << QTest::currentDataTag() << native.image << expectedImage
                << native.viewport << expectedViewport;
    });
    const auto before = nativeTitlebarSnapshot(window.windowHandle());
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(
            entering ? nativeTitlebarSnapshot(window.windowHandle()).entries > before.entries
                     : nativeTitlebarSnapshot(window.windowHandle()).exits > before.exits,
            5000);
    QTest::qWait(150);
    nativeSetResizeProbe(window.windowHandle(), { });
    qInfo().noquote()
            << "FULLSCREEN_CONTINUITY"
            << QJsonDocument(QJsonObject{ { "row", QString::fromLatin1(QTest::currentDataTag()) },
                                          { "samples", samples },
                                          { "size_error", sizeError },
                                          { "position_error", positionError },
                                          { "bottom_error", bottomError },
                                          { "bottom_pixel_errors", bottomPixelErrors } })
                       .toJson(QJsonDocument::Compact);
    QTRY_VERIFY2_WITH_TIMEOUT(stableControl(), "Steady endpoint controls failed", 3000);
    QVERIFY(samples > 0);
    if (metric == "bottom") {
        QVERIFY2(bottomError <= 2.0 && bottomPixelErrors <= 2,
                 qPrintable(QString("Bottom strip: geometry error=%1 points, wrong pixels=%2")
                                    .arg(bottomError)
                                    .arg(bottomPixelErrors)));
    } else {
        const qreal error = metric == "size" ? sizeError : positionError;
        QVERIFY2(error <= 2.0,
                 qPrintable(QString("%1 transient native geometry error: %2 points")
                                    .arg(metric)
                                    .arg(error)));
    }
}

void WindowBehaviorTests::testHDRFullScreenVisualContinuity_data()
{
    QTest::addColumn<bool>("entering");
    QTest::addColumn<QString>("metric");
    QTest::addColumn<bool>("hidden");
    for (bool hidden : { false, true }) {
        const QByteArray suffix = hidden ? "-hidden" : "-visible";
        QTest::newRow(("exit-bottom" + suffix).constData()) << false << QString("bottom") << hidden;
        QTest::newRow(("enter-size" + suffix).constData()) << true << QString("size") << hidden;
        QTest::newRow(("enter-position" + suffix).constData())
                << true << QString("position") << hidden;
        QTest::newRow(("exit-size" + suffix).constData()) << false << QString("size") << hidden;
        QTest::newRow(("exit-position" + suffix).constData())
                << false << QString("position") << hidden;
    }
}

void WindowBehaviorTests::testHDRFullScreenVisualContinuity()
{
    QFETCH(bool, entering);
    QFETCH(QString, metric);
    QFETCH(bool, hidden);
    ScopedOptionValues options(
            { { "titlebarhidden", hidden },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "onetoonepixelsizing", false },
              { "checkerboardbackground", false } });
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    ScopedHDRTestDisplay display;
    QTemporaryDir isolatedFixture;
    QVERIFY(isolatedFixture.isValid());
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        nativeSetResizeProbe(window.windowHandle(), { });
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    });
    const QString path = qEnvironmentVariable(
            "FOVELLE_HDR_FULLSCREEN_IMAGE",
            QStringLiteral("/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test/3.dng"));
    if (qEnvironmentVariableIsEmpty("FOVELLE_HDR_FULLSCREEN_IMAGE") && !QFileInfo(path).isFile())
        QSKIP("Set FOVELLE_HDR_FULLSCREEN_IMAGE to a readable HDR DNG");
    QVERIFY2(QFileInfo(path).isFile() && QFileInfo(path).isReadable(), qPrintable(path));
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(210, 160, 720, 500);
    window.show();
    window.raise();
    window.activateWindow();
    QVERIFY2(QTest::qWaitForWindowActive(&window, 5000),
             "HDR continuity requires an active native window");
    // This case measures one HDR surface, not folder navigation. In particular,
    // a gain-map fixture must not preload its neighboring RAW while closing.
    const QString isolatedPath = isolatedFixture.filePath(QFileInfo(path).fileName());
    QVERIFY(QFile::copy(path, isolatedPath));
    window.openFile(isolatedPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    QVERIFY(view->getCurrentFileDetails().isNativeHDRLoaded);
    QVERIFY(view->getCurrentFileDetails().hdrMetadata.contentHeadroom > 1.0F);
    qInfo() << "HDR_CONTINUITY_CAPABILITY"
            << view->nativePresentation().nativeMetalRendererDiagnostics().displayCurrentHeadroom
            << view->nativePresentation().nativeMetalRendererDiagnostics().displayPotentialHeadroom
            << view->nativePresentation()
                       .nativeMetalRendererDiagnostics()
                       .displayHeadroomOverridden;
    const auto presentation = [&] {
        return view->nativePresentation().nativeMetalRendererDiagnostics();
    };
    QTRY_VERIFY_WITH_TIMEOUT(presentation().firstFramePresented, 15000);
    QVERIFY(presentation().displayHeadroomOverridden);
    const QSize sourceSize = view->getCurrentFileDetails().loadedPixmapSize;
    const auto settledGeometry = [&] {
        const auto state = presentation();
        if (state.presentedRenderGeneration != state.requestedRenderGeneration)
            return false;
        const auto expected = view->viewportTransform().mapRect(QRectF(QPointF(), sourceSize));
        if (metric == "bottom")
            return state.drawableGeometryMatches
                    && qAbs(state.nativeViewportFrame.height() - view->viewport()->height()) <= 2
                    && qAbs(state.submittedImageBounds.bottom() - expected.bottom()) <= 2;
        if (metric == "size")
            return qAbs(state.submittedImageBounds.width() - expected.width()) <= 2
                    && qAbs(state.submittedImageBounds.height() - expected.height()) <= 2;
        return QLineF(state.submittedImageBounds.center(), expected.center()).length() <= 2;
    };
    const auto geometryDiagnostics = [&] {
        const auto state = presentation();
        const auto expected = view->viewportTransform().mapRect(QRectF(QPointF(), sourceSize));
        QString detail;
        QDebug(&detail) << "requested/submitted/presented" << state.requestedRenderGeneration
                        << state.submittedRenderGeneration << state.presentedRenderGeneration
                        << "persistent layer ready" << state.persistentHDRSurfaceReady
                        << "drawable geometry matches" << state.drawableGeometryMatches
                        << "native viewport" << state.nativeViewportFrame << "Qt viewport"
                        << view->viewport()->size() << "submitted bounds"
                        << state.submittedImageBounds << "expected bounds" << expected;
        return detail;
    };
    if (!entering) {
        const int entries = nativeTitlebarSnapshot(window.windowHandle()).entries;
        window.toggleFullScreen();
        QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).entries > entries,
                                 5000);
    }
    QTRY_VERIFY2_WITH_TIMEOUT(settledGeometry(), qPrintable(geometryDiagnostics()), 5000);

    const auto imageGeneration = presentation().geometryGeneration;
    int samples = 0;
    int interrupted = 0;
    nativeSetResizeProbe(window.windowHandle(), [&] {
        const auto state = presentation();
        ++samples;
        if (!state.firstFramePresented || state.layerOpacity < 0.999F
            || state.geometryGeneration != imageGeneration)
            ++interrupted;
    });
    const auto before = nativeTitlebarSnapshot(window.windowHandle());
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(
            entering ? nativeTitlebarSnapshot(window.windowHandle()).entries > before.entries
                     : nativeTitlebarSnapshot(window.windowHandle()).exits > before.exits,
            5000);
    QTRY_VERIFY2_WITH_TIMEOUT(settledGeometry(), qPrintable(geometryDiagnostics()), 5000);
    nativeSetResizeProbe(window.windowHandle(), { });
    QVERIFY(samples > 0);
    QCOMPARE(interrupted, 0);
}

void WindowBehaviorTests::testFullScreenBottomBackgroundHandoff_data()
{
    QTest::addColumn<bool>("hdr");
    QTest::addColumn<bool>("maximized");
    for (bool hdr : { false, true })
        for (bool maximized : { false, true }) {
            const QByteArray row =
                    QByteArray(hdr ? "hdr-" : "sdr-") + (maximized ? "maximized" : "normal");
            QTest::newRow(row.constData()) << hdr << maximized;
        }
}
void WindowBehaviorTests::testFullScreenBottomBackgroundHandoff()
{
    QFETCH(bool, hdr);
    QFETCH(bool, maximized);
    ScopedOptionValues options(
            { { "theme", static_cast<int>(Qv::Theme::Dark) },
              { "titlebarhidden", false },
              { "checkerboardbackground", false },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir directory;
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto cleanup = qScopeGuard([&] {
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(quit);
    });
    window.setGeometry(210, 160, 720, 500);
    window.show();
    window.raise();
    window.activateWindow();
    const QString hdrPath = qEnvironmentVariable(
            "FOVELLE_HDR_FULLSCREEN_IMAGE",
            QStringLiteral("/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test/3.dng"));
    if (hdr && !QFileInfo::exists(hdrPath))
        QSKIP("Set FOVELLE_HDR_FULLSCREEN_IMAGE to a readable HDR DNG");
    window.openFile(hdr ? hdrPath
                        : createTestImage(directory, "bottom", Qt::red, QSize(800, 1600)));
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 10000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    if (hdr) {
        QVERIFY(view->getCurrentFileDetails().isNativeHDRLoaded);
        QTRY_VERIFY_WITH_TIMEOUT(
                view->nativePresentation().nativeMetalRendererDiagnostics().firstFramePresented,
                15000);
    }
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(210, 160, 720, 500);
    if (maximized)
        window.showMaximized();
    // A display capture also sees the Dock and its shadow. Keep the pointer
    // inside the window so an auto-hidden Dock cannot be revealed at exit.
    const QPoint originalCursorPosition = QCursor::pos();
    const auto restoreCursor = qScopeGuard([&] { QCursor::setPos(originalCursorPosition); });
    QCursor::setPos(view->viewport()->mapToGlobal(QPoint(40, 80)));
    QTest::qWait(200);
    view->zoomAbsolute(0.05);
    const int entries = nativeTitlebarSnapshot(window.windowHandle()).entries;
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).entries > entries, 5000);
    QTest::qWait(300);
    const QColor expected = Qv::viewportBackgroundColor(Qv::Theme::Dark);
    const QString evidenceRoot = qEnvironmentVariable("FOVELLE_FULLSCREEN_BOTTOM_EVIDENCE");
    const QString folder = evidenceRoot.isEmpty()
            ? QString()
            : QDir(evidenceRoot).filePath(QString::fromLatin1(QTest::currentDataTag()));
    if (!folder.isEmpty())
        QVERIFY(QDir().mkpath(folder));
    QElapsedTimer clock;
    clock.start();
    int sample = 0;
    QVector<QImage> images;
    const auto capture = [&] {
        const QPoint origin = view->viewport()->mapToGlobal(QPoint());
        QScreen *screen = window.screen();
        // Cocoa's grabWindow(0, ...) accepts virtual desktop coordinates.
        const QPoint bottom = origin + QPoint(0, view->viewport()->height() - 24);
        QImage image = screen->grabWindow(0, bottom.x(), bottom.y(), view->viewport()->width(), 20)
                               .toImage();
        images.append(image);
        ++sample;
        if (!folder.isEmpty())
            qInfo() << "BOTTOM_DISPLAY" << sample - 1 << clock.elapsed() << origin
                    << view->viewport()->size() << expected
                    << nativeWindowBackground(window.windowHandle());
    };
    capture();
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &window, capture);
    timer.start(16);
    const int exits = nativeTitlebarSnapshot(window.windowHandle()).exits;
    window.toggleFullScreen();
    QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).exits > exits, 5000);
    QTest::qWait(500);
    timer.stop();
    capture();
    if (!folder.isEmpty())
        for (int i = 0; i < images.size(); ++i)
            QVERIFY(images[i].save(folder
                                   + QString("/band-%1.png").arg(i, 3, 10, QLatin1Char('0'))));
    QVERIFY(sample >= 5);
    const QImage settled = images.constLast();
    QVERIFY(!settled.isNull());
    if (!folder.isEmpty()) {
        QVERIFY(window.screen()->grabWindow(0).save(folder + "/desktop.png"));
        QVERIFY(view->viewport()->grab().save(folder + "/qt-viewport.png"));
        qInfo() << "BOTTOM_SETTLED_CONTROL" << QCursor::pos() << window.isActiveWindow()
                << window.geometry() << window.screen()->geometry()
                << window.screen()->availableGeometry();
    }
    // Only judge the settled app interior. Qt's target rectangle is not the
    // animated AppKit snapshot; red content crossing it during exit is valid.
    for (int y = 0; y < settled.height(); ++y)
        for (int x = settled.width() / 3; x < 2 * settled.width() / 3; ++x) {
            const QColor pixel = settled.pixelColor(x, y);
            QVERIFY2(qAbs(pixel.red() - expected.red()) <= 2
                             && qAbs(pixel.green() - expected.green()) <= 2
                             && qAbs(pixel.blue() - expected.blue()) <= 2,
                     qPrintable(QString("Settled bottom pixel (%1,%2)=%3 expected=%4; "
                                        "viewport=%5x%6 origin=(%7,%8)")
                                        .arg(x)
                                        .arg(y)
                                        .arg(pixel.name())
                                        .arg(expected.name())
                                        .arg(view->viewport()->width())
                                        .arg(view->viewport()->height())
                                        .arg(view->viewport()->mapToGlobal(QPoint()).x())
                                        .arg(view->viewport()->mapToGlobal(QPoint()).y())));
        }

    // Deliberately expose the independent AppKit fallback after the real exit.
    // This is a controlled content handoff, NOT a claim that a natural flash
    // occurred. Capture actual display pixels; layer-model rendering misses it.
    nativeSetContentHidden(window.windowHandle(), true);
    const auto restoreContent =
            qScopeGuard([&] { nativeSetContentHidden(window.windowHandle(), false); });
    QTest::qWait(150);
    const QPoint bottom = view->viewport()->mapToGlobal(
            QPoint(view->viewport()->width() / 2 - 40, view->viewport()->height() - 24));
    QScreen *screen = window.screen();
    const QImage fallback = screen->grabWindow(0, bottom.x(), bottom.y(), 80, 12).toImage();
    QVERIFY2(!fallback.isNull(), "Actual display capture unavailable");
    if (!folder.isEmpty())
        QVERIFY(fallback.save(folder + "/fallback.png"));
    int wrongPixels = 0;
    for (int y = 0; y < fallback.height(); ++y)
        for (int x = 0; x < fallback.width(); ++x) {
            const QColor pixel = fallback.pixelColor(x, y);
            if (qAbs(pixel.red() - expected.red()) > 2 || qAbs(pixel.green() - expected.green()) > 2
                || qAbs(pixel.blue() - expected.blue()) > 2)
                ++wrongPixels;
        }
    QVERIFY2(wrongPixels == 0,
             qPrintable(QString("Exposed native bottom background differs from canvas: %1/%2 "
                                "pixels; native=%3 expected=%4")
                                .arg(wrongPixels)
                                .arg(fallback.width() * fallback.height())
                                .arg(nativeWindowBackground(window.windowHandle()).name())
                                .arg(expected.name())));
    QCOMPARE(nativeWindowBackground(window.windowHandle()), expected);
}

// Native notifications, not Qt's requested state, delimit each transition.
void WindowBehaviorTests::testNativeFullScreenRoundTrip_data()
{
    QTest::addColumn<bool>("hidden");
    QTest::addColumn<bool>("maximized");
    QTest::addColumn<bool>("vectorImage");
    for (bool hidden : { false, true })
        for (bool maximized : { false, true })
            for (bool vectorImage : { false, true }) {
                const QByteArray row = QByteArray(hidden ? "hidden-" : "visible-")
                        + (maximized ? "maximized-" : "normal-")
                        + (vectorImage ? "vector" : "raster");
                QTest::newRow(row.constData()) << hidden << maximized << vectorImage;
            }
}

void WindowBehaviorTests::testNativeFullScreenRoundTrip()
{
    QFETCH(bool, hidden);
    QFETCH(bool, maximized);
    QFETCH(bool, vectorImage);
    ScopedOptionValues options(
            { { "titlebarhidden", hidden },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "onetoonepixelsizing", false } });
    const bool originalQuit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    auto cleanup = qScopeGuard([&] {
        if (window.isFullScreen()) {
            window.toggleFullScreen();
            waitForTestCondition([&] { return !window.isFullScreen(); }, 5000);
        }
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuit);
    });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(vectorImage ? "native.svg" : "native.png");
    if (vectorImage) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2400\" height=\"1800\"><rect "
                   "width=\"2400\" height=\"1800\" fill=\"red\"/></svg>");
    } else {
        QImage image(2400, 1800, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(path));
    }
    // A preceding test may have persisted maximized geometry on close.
    // Reset the restored state before selecting this data row's start state.
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(220, 180, 720, 500);
    if (maximized)
        window.showMaximized();
    else
        window.showNormal();
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.setTitlebarHidden(hidden, false);
    QTest::qWait(300);
    const QRect originalGeometry = window.geometry();
    const bool originalMaximized = window.isMaximized();
    QCOMPARE(originalMaximized, maximized);
    QVERIFY(nativeFullScreenUsesSystemAnimation(window.windowHandle()));
    for (int cycle = 0; cycle < 2; ++cycle) {
        const auto before = nativeTitlebarSnapshot(window.windowHandle());
        // Hiding all titlebar buttons makes Qt mark the normal window
        // FullScreenAuxiliary, so direct native entry is unavailable there.
        // The app's Qt request handles that case; native exit remains valid.
        if (cycle == 0 || hidden)
            window.toggleFullScreen();
        else
            nativeToggleFullScreen(window.windowHandle());
        QTRY_VERIFY_WITH_TIMEOUT(
                nativeTitlebarSnapshot(window.windowHandle()).entries > before.entries, 5000);
        QVERIFY(window.isFullScreen());
        QVERIFY(!nativeFullScreenPresentation(window.windowHandle(), false).active);
        // Zoom AFTER actual entry, then pan to both trailing edges.
        view->zoomAbsolute(2.0, view->viewport()->rect().center());
        QTRY_VERIFY_WITH_TIMEOUT(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 2.0),
                                 3000);
        QTRY_VERIFY_WITH_TIMEOUT(view->horizontalScrollBar()->maximum() > 0
                                         && view->verticalScrollBar()->maximum() > 0,
                                 3000);
        view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
        if (cycle == 0)
            QTest::keyClick(&window, Qt::Key_Escape);
        else
            nativeToggleFullScreen(window.windowHandle());
        QTRY_VERIFY_WITH_TIMEOUT(nativeTitlebarSnapshot(window.windowHandle()).exits > before.exits,
                                 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(window.geometry(), originalGeometry, 3000);
        QCOMPARE(window.isMaximized(), originalMaximized);
        QCOMPARE(window.getTitlebarHidden(), hidden);
        QVERIFY(window.updatesEnabled());
        QVERIFY(view->viewport()->updatesEnabled());
        QVERIFY(QVGraphicsView::zoomLevelsEquivalent(view->getZoomLevel(), 2.0));
        QTRY_COMPARE_WITH_TIMEOUT(view->horizontalScrollBar()->value(),
                                  view->horizontalScrollBar()->maximum(), 2000);
        QTRY_COMPARE_WITH_TIMEOUT(view->verticalScrollBar()->value(),
                                  view->verticalScrollBar()->maximum(), 2000);
        QVERIFY(nativeFullScreenUsesSystemAnimation(window.windowHandle()));
    }
}

// TC-SETTINGS-SMOOTH-DEFAULT
// Test purpose: verify the Image → Smooth scaling default.
// Preconditions: SettingsManager has initialized its default-value library.
// Input data: the smoothscalingmode setting read with defaults=true.
// Steps: read the default without changing a stored user value.
// Expected result: the default is Bilinear.
// Postcondition: no persistent setting is changed.
void WindowBehaviorTests::testSmoothScalingDefaultIsBilinear()
{
    QCOMPARE(qvApp->getSettingsManager().getEnum<Qv::SmoothScalingMode>("smoothscalingmode", true),
             Qv::SmoothScalingMode::Bilinear);
}

void WindowBehaviorTests::testMaximizeRestoreAndResize()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const QRect workArea = window.screen()->availableGeometry();
    window.setWindowState(Qt::WindowNoState);
    window.setGeometry(QRect(workArea.topLeft() + QPoint(100, 90), QSize(680, 480)));
    window.showNormal();
    QVERIFY(QTest::qWaitForWindowExposed(window.windowHandle()));
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    const QRect original = window.geometry();
    const QSize originalViewport = view->viewport()->size();
    for (int i = 0; i < 2; ++i) {
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized() && view->viewport()->width() > originalViewport.width());
        QVERIFY(!window.isFullScreen());
        window.showNormal();
        QTRY_VERIFY(!window.isMaximized() && !window.isFullScreen());
        QTRY_COMPARE(window.geometry(), original);
        QTRY_COMPARE(view->viewport()->size(), originalViewport);
    }
    for (const QSize change : { QSize(55, 36), QSize(10, 8), QSize(90, 60) }) {
        window.resize(original.size() + change);
        QTRY_COMPARE(view->viewport()->size(), originalViewport + change);
        QVERIFY(!window.isMaximized() && !window.isFullScreen());
    }
    window.close();
}

// TC-WINDOW-MAXIMIZED
// Check the requested state before native show and the actual frame when
// the first show returns, before the window factory can change either one.
void WindowBehaviorTests::testNewWindowStartsMaximized_data()
{
    QTest::addColumn<bool>("restoreMaximizedGeometry");
    QTest::newRow("fresh-settings") << false;
    QTest::newRow("saved-maximized-geometry") << true;
}

void WindowBehaviorTests::testNewWindowStartsMaximized()
{
    class FirstShowRecorder : public QObject
    {
    public:
        QSet<MainWindow *> requestedMaximized;
        QHash<MainWindow *, QRect> frames;

    private:
        bool eventFilter(QObject *object, QEvent *event) override
        {
            if (event->type() == QEvent::Show) {
                if (auto *window = qobject_cast<MainWindow *>(object);
                    window && window->isMaximized())
                    requestedMaximized.insert(window);
            } else if (event->type() == QEvent::ShowToParent) {
                if (auto *window = qobject_cast<MainWindow *>(object);
                    window && window->windowHandle() && !frames.contains(window))
                    frames.insert(window, nativeWindowFrame(window->windowHandle()));
            }
            return false;
        }
    } firstShow;

    QFETCH(bool, restoreMaximizedGeometry);
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuitPolicy = qScopeGuard([originalQuitOnLastWindowClosed] {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    const ScopedWindowGeometry scopedGeometry;
    const auto preexisting = QApplication::topLevelWidgets();
    const auto closeWindows = qScopeGuard([preexisting] {
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (qobject_cast<MainWindow *>(widget) && !preexisting.contains(widget))
                widget->close();
        }
    });

    if (restoreMaximizedGeometry) {
        const QScreen *screen = QGuiApplication::primaryScreen();
        const QRect maximized = screen->availableGeometry();
        const QRect normal = maximized.adjusted(1, 33, -1, -1);
        // QWidget::saveGeometry() v3, with the near-maximized normal frame
        // that reproduces Cocoa clearing the second window's zoom state.
        QByteArray geometry;
        QDataStream stream(&geometry, QIODevice::WriteOnly);
        stream.setVersion(QDataStream::Qt_4_0);
        stream << quint32(0x1D9D0CB) << quint16(3) << quint16(0) << maximized << normal
               << qint32(QGuiApplication::screens().indexOf(screen)) << quint8(Qt::WindowMaximized)
               << quint8(0) << qint32(screen->geometry().width()) << maximized;
        QSettings().setValue(QStringLiteral("geometry"), geometry);
    }

    qvApp->installEventFilter(&firstShow);
    MainWindow *first = QVApplication::newWindow();
    QVERIFY(firstShow.requestedMaximized.contains(first));
    QCOMPARE(firstShow.frames.value(first), first->screen()->availableGeometry());
    QVERIFY(QTest::qWaitForWindowExposed(first));
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowFrame(first->windowHandle()),
                              first->screen()->availableGeometry(), 1000);
    QVERIFY(first->isMaximized());

    const auto actions = qvApp->getActionManager().getAllClonesOfAction("newwindow", first);
    QCOMPARE(actions.size(), 1);
    actions.constFirst()->trigger();

    MainWindow *second = nullptr;
    for (auto *widget : QApplication::topLevelWidgets()) {
        if (widget != first && !preexisting.contains(widget)) {
            if (auto *window = qobject_cast<MainWindow *>(widget)) {
                second = window;
                break;
            }
        }
    }
    QVERIFY(second);
    QVERIFY(firstShow.requestedMaximized.contains(second));
    QCOMPARE(firstShow.frames.value(second), second->screen()->availableGeometry());
    QVERIFY(QTest::qWaitForWindowExposed(second));
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowFrame(second->windowHandle()),
                              second->screen()->availableGeometry(), 1000);
    QVERIFY(second->isMaximized());
}

// TC-SETTINGS-SYSTEM-THEME
// Test purpose: verify System is the terminal Theme option and resolves to the
// system appearance deterministically for both appearance branches.
// Preconditions: the native appearance resolver is available.
// Input data: FOVELLE_SYSTEM_THEME=light and =dark test overrides.
// Steps: resolve Qv::Theme::System under each controlled override.
// Expected result: light maps to Light and dark maps to Dark.
// Postcondition: the process environment is restored.
void WindowBehaviorTests::testSystemThemeResolvesFromControlledAppearance()
{
    ScopedEnvironmentValue environment("FOVELLE_SYSTEM_THEME");
    qputenv("FOVELLE_SYSTEM_THEME", "light");
    QCOMPARE(QVCocoaFunctions::resolvedTheme(Qv::Theme::System), Qv::Theme::Light);
    qputenv("FOVELLE_SYSTEM_THEME", "dark");
    QCOMPARE(QVCocoaFunctions::resolvedTheme(Qv::Theme::System), Qv::Theme::Dark);
}

// TC-HELP-MENU
// Test purpose: verify Help removes Welcome and exposes Project Homepage,
// Official Website, and Check for Updates in the requested order.
// Preconditions: the application ActionManager has built the application menu.
// Input data: the Help menu action library.
// Steps: inspect the menu's action texts and action-library keys.
// Expected result: Project Homepage, Official Website, and Check for Updates exist in
// that order; Welcome does not exist.
// Postcondition: the temporary menu is released with its parent.
void WindowBehaviorTests::testHelpMenuContract()
{
    QMenu *helpMenu = nullptr;
    for (QAction *menuAction : qvApp->getMenuBar()->actions()) {
        if (menuAction->text().contains(QStringLiteral("Help"), Qt::CaseInsensitive)) {
            helpMenu = menuAction->menu();
            break;
        }
    }
    QVERIFY(helpMenu);
    QVERIFY(qvApp->getActionManager().getAction("projecthomepage"));
    QVERIFY(qvApp->getActionManager().getAction("website"));
    QVERIFY(qvApp->getActionManager().getAction("checkupdates"));
    QVERIFY(!qvApp->getActionManager().getAction("welcome"));

    const QStringList actionTexts =
            std::accumulate(helpMenu->actions().cbegin(), helpMenu->actions().cend(),
                            QStringList{ }, [](QStringList texts, QAction *action) {
                                texts.append(action->text());
                                return texts;
                            });
    QVERIFY(actionTexts.join(QStringLiteral("\n")).contains(QStringLiteral("Project Homepage")));
    QVERIFY(actionTexts.join(QStringLiteral("\n")).contains(QStringLiteral("Official Website")));
    QVERIFY(actionTexts.join(QStringLiteral("\n")).contains(QStringLiteral("Check for Updates")));
    QVERIFY(!actionTexts.join(QStringLiteral("\n")).contains(QStringLiteral("Welcome")));

    const int projectIndex = actionTexts.indexOf(QStringLiteral("Project Homepage"));
    const int websiteIndex = actionTexts.indexOf(QStringLiteral("Official Website"));
    const int updatesIndex = actionTexts.indexOf(QStringLiteral("Check for Updates"));
    QVERIFY(projectIndex >= 0);
    QVERIFY(websiteIndex == projectIndex + 1);
    QVERIFY(updatesIndex == websiteIndex + 1);
}

// AC-HELP-WEBSITE
// TC-HELP-WEBSITE-URL-CONTEXT-TRANSLATION
// Test purpose: verify Official Website is present in the native Help menu and the
// right-click Help submenu, opens the exact URL, and has synchronized
// translations in all supported non-English catalogs.
// Preconditions: ActionManager and a MainWindow context menu can be built;
// translation QM files are available in a translation-enabled build.
// Input data: the website Action, the context Help submenu, the URL
// https://fovelle-viewer.onrender.com/, and four catalog language codes.
// Steps: inspect both menus, intercept QDesktopServices URL dispatch, and
// query each catalog's ActionManager translation.
// Expected result: both menus contain Official Website in the same position between
// Project Homepage and Check for Updates; the exact URL is dispatched; zh_Hans
// returns 官方网站 and every supported catalog has a non-empty translation.
// Postcondition: the URL handler, window, menus, and translators are released.
void WindowBehaviorTests::testWebsiteHelpActionAndContextMenuContract()
{
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

    QMenu *contextMenu = window.getContextMenuForTesting();
    QVERIFY(contextMenu);
    const auto contextPosition = window.rect().center();
    QContextMenuEvent contextEvent(QContextMenuEvent::Mouse, contextPosition,
                                   window.mapToGlobal(contextPosition));
    QVERIFY(nativeTracksContextMenu(contextMenu,
                                    [&] { QCoreApplication::sendEvent(&window, &contextEvent); }));
    QVERIFY(contextEvent.isAccepted());
    QVERIFY(QGuiApplication::mouseButtons() == Qt::NoButton);
    QMenu *contextHelp = nullptr;
    for (QAction *action : contextMenu->actions()) {
        if (action->data().toString() == QStringLiteral("help")) {
            contextHelp = action->menu();
            break;
        }
    }
    QVERIFY(contextHelp);

    const auto websiteIndexInMenu = [](QMenu *menu) {
        const QStringList texts =
                std::accumulate(menu->actions().cbegin(), menu->actions().cend(), QStringList{ },
                                [](QStringList values, QAction *action) {
                                    values.append(action->text());
                                    return values;
                                });
        return texts;
    };
    const QStringList contextTexts = websiteIndexInMenu(contextHelp);
    const int contextProjectIndex = contextTexts.indexOf(QStringLiteral("Project Homepage"));
    const int contextWebsiteIndex = contextTexts.indexOf(QStringLiteral("Official Website"));
    const int contextUpdatesIndex = contextTexts.indexOf(QStringLiteral("Check for Updates"));
    QVERIFY(contextProjectIndex >= 0);
    QVERIFY(contextWebsiteIndex == contextProjectIndex + 1);
    QVERIFY(contextUpdatesIndex == contextWebsiteIndex + 1);

    UrlHandlerProbe probe;
    QDesktopServices::setUrlHandler(QStringLiteral("https"), &probe, "capture");
    const auto unregisterUrlHandler =
            qScopeGuard([]() { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); });
    QAction *websiteAction = qvApp->getActionManager().getAction(QStringLiteral("website"));
    QVERIFY(websiteAction);
    ActionManager::actionTriggered(websiteAction, nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(probe.receivedUrl,
                              QUrl(QStringLiteral("https://fovelle-viewer.onrender.com/")), 1000);

#ifdef FOVELLE_TRANSLATIONS_DIR
    const QHash<QString, QString> expectedTranslations{
        { QStringLiteral("es"), QStringLiteral("Sitio web oficial") },
        { QStringLiteral("ja"), QStringLiteral("公式サイト") },
        { QStringLiteral("zh_Hans"), QStringLiteral("官方网站") },
        { QStringLiteral("zh_Hant"), QStringLiteral("官方網站") }
    };
    for (auto it = expectedTranslations.cbegin(); it != expectedTranslations.cend(); ++it) {
        QTranslator translator;
        const QString path = QStringLiteral(FOVELLE_TRANSLATIONS_DIR "/qview_%1.qm").arg(it.key());
        QVERIFY2(translator.load(path), qPrintable(path));
        const QString translation = translator.translate("ActionManager", "Official Website");
        QCOMPARE(translation, it.value());
    }
#endif

    window.close();
}

// AC-SORT-FIXED-DEFAULT
// TC-SORT-CONFIG-IGNORED-CONTEXT-REMOVED
// Test purpose: verify file ordering is permanently Name/Ascending, legacy
// sort settings are not registered or read, and the context menu has no Sort
// Files By branch or sort actions.
// Preconditions: SettingsManager, QVFileEnumerator, and MainWindow are
// initialized; a context menu can be materialized without opening a file.
// Input data: hostile legacy sortmode=Random and sortdescending=true values,
// plus the generated context menu tree.
// Steps: write the legacy values, reload settings, inspect the fixed file
// enumerator policy, attempt the old setters, and walk every context action.
// Expected result: settings do not contain the removed keys; Name and
// Ascending remain fixed; no Sort Files By, sortmenu, sortmode, or
// sortdirection action is present.
// Postcondition: the temporary settings, window, and menu are released.
void WindowBehaviorTests::testSortConfigurationIsIgnoredAndContextMenuHasNoSortMenu()
{
    ScopedOptionValues options(
            { { QStringLiteral("sortmode"), static_cast<int>(Qv::SortMode::Random) },
              { QStringLiteral("sortdescending"), true } });
    QVERIFY(!qvApp->getSettingsManager().getSettings().contains(QStringLiteral("sortmode")));
    QVERIFY(!qvApp->getSettingsManager().getSettings().contains(QStringLiteral("sortdescending")));

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    QMenu *contextMenu = window.getContextMenuForTesting();
    QVERIFY(contextMenu);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    QCOMPARE(view->getSortMode(), Qv::SortMode::Name);
    QCOMPARE(view->getSortDescending(), false);
    view->setSortMode(Qv::SortMode::Random);
    view->setSortDescending(true);
    QCOMPARE(view->getSortMode(), Qv::SortMode::Name);
    QCOMPARE(view->getSortDescending(), false);

    const auto actions = ActionManager::getAllNestedActions(contextMenu->actions());
    for (const QAction *action : actions) {
        QVERIFY2(action->text().compare(QStringLiteral("Sort Files By"), Qt::CaseInsensitive) != 0,
                 qPrintable(action->text()));
        const QString key = action->data().toStringList().value(0);
        QVERIFY(key != QStringLiteral("sortmenu"));
        QVERIFY(!key.startsWith(QStringLiteral("sortmode")));
        QVERIFY(!key.startsWith(QStringLiteral("sortdirection")));
    }

    window.close();
}

// TC-EDIT-MACOS-SERVICES
// Test purpose: verify the Edit menu does not expose macOS text-service items
// requested for removal.
// Preconditions: the application menu bar has been initialized.
// Input data: all nested Edit-menu actions.
// Steps: inspect action text case-insensitively.
// Expected result: AutoFill, Start Dictation, Emoji & Symbols, and Emoji and
// Symbols are absent.
// Postcondition: no menu state is changed.
void WindowBehaviorTests::testEditMenuRemovesMacOSServiceItems()
{
    const auto allActions = ActionManager::getAllNestedActions(qvApp->getMenuBar()->actions());
    const QStringList forbidden{ QStringLiteral("AutoFill"), QStringLiteral("Start Dictation"),
                                 QStringLiteral("Emoji & Symbols"),
                                 QStringLiteral("Emoji and Symbols") };
    for (const QAction *action : allActions) {
        for (const QString &text : forbidden)
            QVERIFY2(action->text().compare(text, Qt::CaseInsensitive) != 0,
                     qPrintable(action->text()));
    }
}

// TC-DIALOGS-THEME
// Test purpose: verify the shared native-dialog adapter applies both selected
// appearances to Settings, About, image information, and message boxes.
// Preconditions: the Cocoa test application is running.
// Input data: Light Theme and Dark Theme settings.
// Steps: create and show each production dialog under each theme, then read
// its AppKit window appearance.
// Expected result: Light uses Aqua and Dark uses DarkAqua for every dialog.
// Postcondition: dialogs are closed and the original theme is restored.
void WindowBehaviorTests::testNativeDialogsFollowSelectedTheme()
{
    for (const auto theme : { Qv::Theme::Light, Qv::Theme::Dark }) {
        ScopedOptionValues options({ { "theme", static_cast<int>(theme) } });
        const QString expectedAppearance =
                theme == Qv::Theme::Dark ? QStringLiteral("DarkAqua") : QStringLiteral("Aqua");
        const bool expectsDarkPalette = theme == Qv::Theme::Dark;

        const auto assertAppearance = [&expectedAppearance, expectsDarkPalette](QWidget *dialog) {
            dialog->setAttribute(Qt::WA_DeleteOnClose, false);
            dialog->show();
            QTRY_COMPARE_WITH_TIMEOUT(
                    QVCocoaFunctions::getWindowAppearanceName(dialog->windowHandle()),
                    expectedAppearance, 2000);
            QTRY_VERIFY_WITH_TIMEOUT((dialog->palette().color(QPalette::Window).lightness() < 128)
                                             == expectsDarkPalette,
                                     2000);
            QTRY_VERIFY_WITH_TIMEOUT((dialog->palette().color(QPalette::WindowText).lightness()
                                      > 128) == expectsDarkPalette,
                                     2000);
            dialog->close();
            delete dialog;
        };

        assertAppearance(new QVOptionsDialog());
        assertAppearance(new QVAboutDialog());
        assertAppearance(new QVInfoDialog());

        QMessageBox *messageBox = NativeDialogs::createMessageBox(
                QMessageBox::Information, QStringLiteral("Theme test"),
                QStringLiteral("Native dialog"), QMessageBox::Ok);
        QCOMPARE(messageBox->windowModality(), Qt::ApplicationModal);
        QCOMPARE(messageBox->text(), QStringLiteral("Theme test"));
        QCOMPARE(messageBox->informativeText(), QStringLiteral("Native dialog"));
        QCOMPARE(messageBox->icon(), QMessageBox::Information);
        delete messageBox;
    }
}

// TC-ALERT-NATIVE-APPEARANCE-DYNAMIC
// Purpose: prove that long, localized alert content and every severity are
// presented by Qt's Cocoa NSAlert helper under the selected AppKit appearance.
// Preconditions: this QtTest target runs with QT_QPA_PLATFORM=cocoa.
// Input: Information, Warning, Critical, Question; Light and Dark appearance;
// long Japanese informative text and HTML-like input that must become plain.
// Steps: build through NativeDialogs, assert semantic properties, call exec(),
// click the standard response, and capture qt.qpa.dialogs' NSAlert trace.
// Expected: every case logs "Showing <NSAlert", retains content/severity and
// standard buttons, and the live AppKit modal has Aqua or DarkAqua appearance.
// Postcondition: each alert closes, objects are deleted, and theme is restored.
void WindowBehaviorTests::testNativeMessageBoxesUseCocoaAlertsAcrossAppearanceAndSeverity()
{
    const QString longLocalizedText =
            QStringLiteral(
                    "画像を開けませんでした。詳細を確認してから、もう一度お試しください。 "
                    "La imagen no se pudo abrir. Comprueba los detalles e inténtalo de nuevo. ")
                    .repeated(8);

    for (const auto theme : { Qv::Theme::Light, Qv::Theme::Dark }) {
        ScopedOptionValues options({ { "theme", static_cast<int>(theme) } });
        const QString expectedAppearance =
                theme == Qv::Theme::Dark ? QStringLiteral("DarkAqua") : QStringLiteral("Aqua");

        for (const auto severity : { QMessageBox::Information, QMessageBox::Warning,
                                     QMessageBox::Critical, QMessageBox::Question }) {
            QStringList nativeMessages;
            QString appearanceAtPresentation;
            ScopedNativeDialogLogCapture capture(&nativeMessages);
            auto *messageBox = NativeDialogs::createMessageBox(
                    severity, QStringLiteral("Localized alert"),
                    QStringLiteral("<b>") + longLocalizedText + QStringLiteral("</b>"),
                    QMessageBox::Ok);
            messageBox->setAttribute(Qt::WA_DeleteOnClose, false);
            QCOMPARE(messageBox->windowModality(), Qt::ApplicationModal);
            QCOMPARE(messageBox->text(), QStringLiteral("Localized alert"));
            QCOMPARE(messageBox->informativeText(), longLocalizedText);
            QCOMPARE(messageBox->icon(), severity);
            QCOMPARE(messageBox->standardButtons(), QMessageBox::StandardButtons(QMessageBox::Ok));
            QCOMPARE(messageBox->textFormat(), Qt::PlainText);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
            QVERIFY(!messageBox->testOption(QMessageBox::Option::DontUseNativeDialog));
#endif

            auto *okButton = messageBox->button(QMessageBox::Ok);
            QVERIFY(okButton);
            QTimer::singleShot(250, messageBox, [messageBox, okButton, &appearanceAtPresentation] {
                appearanceAtPresentation = QVCocoaFunctions::getActiveModalWindowAppearanceName();
                okButton->click();
            });
            QCOMPARE(messageBox->exec(), int(QMessageBox::Ok));
            QVERIFY2(nativeMessages.join('\n').contains(QStringLiteral("Showing <NSAlert")),
                     qPrintable(nativeMessages.join('\n')));
            QCOMPARE(appearanceAtPresentation, expectedAppearance);
            delete messageBox;
        }
    }

    // System appearance resolves through NSApp and is inherited by NSAlert.
    for (const auto systemTheme : { QByteArray("light"), QByteArray("dark") }) {
        ScopedOptionValues options({ { "theme", static_cast<int>(Qv::Theme::System) } });
        ScopedEnvironmentValue environment("FOVELLE_SYSTEM_THEME");
        qputenv("FOVELLE_SYSTEM_THEME", systemTheme);
        QCOMPARE(NativeDialogs::currentTheme(), Qv::Theme::System);
        QVCocoaFunctions::setApplicationTheme(Qv::Theme::System);
        const QString expectedAppearance =
                systemTheme == "dark" ? QStringLiteral("DarkAqua") : QStringLiteral("Aqua");
        QStringList nativeMessages;
        QString appearanceAtPresentation;
        ScopedNativeDialogLogCapture capture(&nativeMessages);
        auto *messageBox = NativeDialogs::createMessageBox(
                QMessageBox::Information, QStringLiteral("System appearance"),
                QStringLiteral("The native alert follows the current system appearance."),
                QMessageBox::Ok);
        messageBox->setAttribute(Qt::WA_DeleteOnClose, false);
        auto *okButton = messageBox->button(QMessageBox::Ok);
        QTimer::singleShot(250, messageBox, [messageBox, okButton, &appearanceAtPresentation] {
            appearanceAtPresentation = QVCocoaFunctions::getActiveModalWindowAppearanceName();
            okButton->click();
        });
        QCOMPARE(messageBox->exec(), int(QMessageBox::Ok));
        QVERIFY(nativeMessages.join('\n').contains(QStringLiteral("Showing <NSAlert")));
        QCOMPARE(appearanceAtPresentation, expectedAppearance);
        delete messageBox;
    }
}

// TC-ALERT-STANDARD-RESPONSES-DYNAMIC
// Purpose: verify business actions use only platform-standard QMessageBox
// buttons and preserve their result identifiers through Cocoa presentation.
// Preconditions: a native Cocoa QtTest executable is running.
// Input: Save/Discard/Cancel, each clicked in turn.
// Steps: display each native alert, click the named standard button, capture
// the native trace, and inspect the returned QMessageBox standard identifier.
// Expected: standard button membership is exact, NSAlert was used, and each
// response is mapped back to the same standard identifier.
// Postcondition: each QMessageBox is closed and deleted.
void WindowBehaviorTests::testNativeMessageBoxStandardButtonResponses()
{
    for (const auto expectedButton :
         { QMessageBox::Save, QMessageBox::Discard, QMessageBox::Cancel }) {
        QStringList nativeMessages;
        ScopedNativeDialogLogCapture capture(&nativeMessages);
        auto *messageBox = NativeDialogs::createMessageBox(
                QMessageBox::Question, QStringLiteral("Remember Session?"),
                QStringLiteral("Would you like to remember the opened images for next time?"),
                QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        messageBox->setAttribute(Qt::WA_DeleteOnClose, false);
        QCOMPARE(messageBox->buttons().size(), 3);
        auto *button = messageBox->button(expectedButton);
        QVERIFY(button);
        QTimer::singleShot(250, messageBox, [button] { button->click(); });
        QCOMPARE(messageBox->exec(), int(expectedButton));
        QCOMPARE(messageBox->standardButton(messageBox->clickedButton()), expectedButton);
        QVERIFY2(nativeMessages.join('\n').contains(QStringLiteral("Showing <NSAlert")),
                 qPrintable(nativeMessages.join('\n')));
        delete messageBox;
    }
}

void WindowBehaviorTests::testLanguageRestartAlertCentersOnSettings()
{
    ScopedOptionValues options({ { "language", QStringLiteral("en") } });
    QVOptionsDialog settings;
    settings.setAttribute(Qt::WA_DeleteOnClose, false);
    settings.prepareForDisplay();
    const auto workArea = settings.screen()->availableGeometry();
    settings.move(workArea.topLeft() + QPoint(36, 36));
    settings.show();
    QVERIFY(QTest::qWaitForWindowExposed(settings.windowHandle()));

    auto *language = settings.findChild<QComboBox *>("langComboBox");
    QVERIFY(language);
    const QString pendingLocale = qvApp->getSettingsManager().activeLanguage() == "ja"
            ? QStringLiteral("zh_Hans")
            : QStringLiteral("ja");
    const int pendingIndex = language->findData(pendingLocale);
    QVERIFY(pendingIndex >= 0 && pendingIndex != language->currentIndex());
    const QString command = QStringLiteral("Minimize");
    const auto previousTitle = QVCocoaFunctions::localizedWindowMenuTitle(command);
    // A regression to an app-modal alert must still leave the test able to exit.
    QTimer::singleShot(2500, &settings,
                       [&settings] { nativeAcceptAlert(settings.windowHandle()); });
    const auto dismissAlert =
            qScopeGuard([&settings] { nativeAcceptAlert(settings.windowHandle()); });
    language->setCurrentIndex(pendingIndex);

    const auto sheetFrame = [&settings] {
        return nativeAttachedSheetFrame(settings.windowHandle());
    };
    QTRY_VERIFY_WITH_TIMEOUT(!sheetFrame().isEmpty(), 1500);
    const int centerX = nativeWindowFrame(settings.windowHandle()).center().x();
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(sheetFrame().center().x() - centerX) <= 1, 1500);
    QVERIFY(nativeAcceptAlert(settings.windowHandle()));
    QTRY_VERIFY_WITH_TIMEOUT(sheetFrame().isEmpty(), 1500);
    QCOMPARE(QSettings().value("options/language").toString(), pendingLocale);
    QCOMPARE(QVCocoaFunctions::localizedWindowMenuTitle(command), previousTitle);
}

// TC-OPEN-URL-THEME
// Test purpose: verify that File -> Open URL changes both its native Cocoa
// appearance and its Qt widget palette under Light and Dark Theme.
// Preconditions: a visible MainWindow and the production pickUrl path.
// Input data: Light Theme followed by Dark Theme.
// Steps: open the production QInputDialog, inspect its window, label/edit
// palette, then reject it without starting a network request.
// Expected result: Aqua uses a light Window/Base with dark text; DarkAqua uses
// a dark Window/Base with light text, and the two rendered palettes differ.
// Postcondition: dialogs/windows close and the original Theme is restored.
void WindowBehaviorTests::testOpenUrlDialogFollowsSelectedTheme()
{
    QColor lightWindow;
    QColor lightBase;
    QColor darkWindow;
    QColor darkBase;

    for (const auto theme : { Qv::Theme::Light, Qv::Theme::Dark }) {
        ScopedOptionValues options({ { "theme", static_cast<int>(theme) } });
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.resize(640, 480);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);

        window.pickUrl();
        auto *dialog = window.findChild<QInputDialog *>();
        QTRY_VERIFY_WITH_TIMEOUT(dialog && dialog->isVisible(), 2000);
        auto *lineEdit = dialog->findChild<QLineEdit *>();
        QVERIFY(lineEdit);

        const bool isDark = theme == Qv::Theme::Dark;
        const QString expectedAppearance =
                isDark ? QStringLiteral("DarkAqua") : QStringLiteral("Aqua");
        QTRY_COMPARE_WITH_TIMEOUT(QVCocoaFunctions::getWindowAppearanceName(dialog->windowHandle()),
                                  expectedAppearance, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(
                (dialog->palette().color(QPalette::Window).lightness() < 128) == isDark, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(
                (lineEdit->palette().color(QPalette::Base).lightness() < 128) == isDark, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(
                (lineEdit->palette().color(QPalette::Text).lightness() > 128) == isDark, 2000);

        if (isDark) {
            darkWindow = dialog->palette().color(QPalette::Window);
            darkBase = lineEdit->palette().color(QPalette::Base);
        } else {
            lightWindow = dialog->palette().color(QPalette::Window);
            lightBase = lineEdit->palette().color(QPalette::Base);
        }

        dialog->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        window.close();
    }

    QVERIFY(lightWindow != darkWindow);
    QVERIFY(lightBase != darkBase);
    QVERIFY(lightWindow.lightness() > darkWindow.lightness());
    QVERIFY(lightBase.lightness() > darkBase.lightness());
}

// TC-ZOOM-CUSTOM-CURRENT-VALUE
// Test purpose: verify the Set Zoom Level action presents the active view zoom
// as its initial input, including values above QInputDialog's default maximum.
// Preconditions: a visible MainWindow with a loaded vector image.
// Input data: 6400 percent zoom (64x).
// Steps: invoke the production zoomCustom path and inspect the modal dialog's
// actual QDoubleSpinBox value before rejecting it. Keep File Info open while
// changing zoom so its final Rendering row can be checked against the input.
// Expected result: both displays use the same localized percentage.
// Postcondition: the modal dialog and window are closed.
void WindowBehaviorTests::testZoomCustomDialogStartsAtCurrentLevel()
{
    ScopedOptionValues options(
            { { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "smoothscalingmode", static_cast<int>(Qv::SmoothScalingMode::Disabled) } });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString svgPath = createSVGVectorImage(dir, "zoom-dialog-current-value");
    QVERIFY(!svgPath.isEmpty());
    const QLocale previousLocale;
    QLocale::setDefault(QLocale(QLocale::Spanish, QLocale::Spain));
    const auto restoreLocale = qScopeGuard([&] { QLocale::setDefault(previousLocale); });

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(svgPath);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              QFileInfo(svgPath).absoluteFilePath(), 5000);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    QVERIFY(view);
    window.showFileInfo();
    auto *fileInfo = window.findChild<QVInfoDialog *>();
    QVERIFY(fileInfo);
    auto *zoomLabel = fileInfo->findChild<QLabel *>("zoomLevelLabel");
    auto *layout = fileInfo->findChild<QFormLayout *>("formLayout");
    QVERIFY(zoomLabel && layout);
    int zoomRow = -1;
    QFormLayout::ItemRole zoomRole;
    layout->getWidgetPosition(zoomLabel, &zoomRow, &zoomRole);
    QCOMPARE(zoomRow, layout->rowCount() - 1);
    QCOMPARE(zoomRole, QFormLayout::FieldRole);
    view->zoomAbsolute(1.256, Qv::CalculateViewportCenterPos);
    QTRY_COMPARE(zoomLabel->text(), QStringLiteral("125,6") + window.locale().percent());
    view->zoomAbsolute(64.0, Qv::CalculateViewportCenterPos);
    const double expectedPercent = qRound(view->getZoomLevel() * 1000.0) / 10.0;
    QVERIFY(expectedPercent > 100.0);
    QTRY_COMPARE(zoomLabel->text(), QStringLiteral("6400,0") + window.locale().percent());

    double dialogValue = -1.0;
    double visibleInputValue = -1.0;
    QString inputText;
    QTimer::singleShot(0, &window, [&]() {
        auto *dialog = window.findChild<QInputDialog *>();
        if (!dialog)
            return;
        dialogValue = dialog->doubleValue();
        if (auto *spinBox = dialog->findChild<QDoubleSpinBox *>()) {
            inputText = spinBox->text();
            visibleInputValue = spinBox->locale().toDouble(inputText);
        }
        dialog->reject();
    });
    window.zoomCustom();
    QCOMPARE(zoomLabel->text(), inputText + window.locale().percent());
    window.close();

    QVERIFY2(dialogValue >= 0.0, "Set Zoom Level did not open a double input dialog");
    QCOMPARE(dialogValue, expectedPercent);
    QCOMPARE(visibleInputValue, expectedPercent);
}

// TC-THEME-COLORS
// Test purpose: verify Light/Dark Theme map to native Aqua/DarkAqua and to the
// Preview reference gray / former dark body colors.
// Preconditions: a visible MainWindow with no image loaded.
// Input data: Light Theme followed by Dark Theme.
// Steps: observe native appearance and a center viewport pixel for each theme.
// Expected result: Light is Aqua + #969696; Dark is DarkAqua + #212121.
// Postcondition: the original theme setting and window are restored.
void WindowBehaviorTests::testThemeAppliesNativeAppearanceAndViewportBackground()
{
    ScopedOptionValues options({ { "theme", static_cast<int>(Qv::Theme::Light) },
                                 { "checkerboardbackground", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto cleanup = qScopeGuard([&] {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);

    const auto viewportArea = [&window, view]() {
        return QRect(view->mapTo(&window, QPoint(0, 0)), view->size());
    };
    const auto viewportSnapshot = [&window]() { return window.grab().toImage(); };

    QTRY_COMPARE_WITH_TIMEOUT(QVCocoaFunctions::getWindowAppearanceName(window.windowHandle()),
                              QStringLiteral("Aqua"), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(containsColor(viewportSnapshot(), viewportArea(), QColor("#969696")),
                             2000);
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowBackground(window.windowHandle()),
                              Qv::viewportBackgroundColor(Qv::Theme::Light), 2000);

    window.showFileInfo();
    auto *info = window.findChild<QVInfoDialog *>();
    QVERIFY(info && info->isVisible());
    QTRY_COMPARE(QVCocoaFunctions::getWindowAppearanceName(info->windowHandle()),
                 QStringLiteral("Aqua"));
    QTRY_VERIFY(info->palette().color(QPalette::Window).lightness() >= 128);

    QSettings settings;
    settings.setValue("options/theme", static_cast<int>(Qv::Theme::Dark));
    settings.sync();
    qvApp->getSettingsManager().loadSettings();
    QTRY_COMPARE_WITH_TIMEOUT(QVCocoaFunctions::getWindowAppearanceName(window.windowHandle()),
                              QStringLiteral("DarkAqua"), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(containsColor(viewportSnapshot(), viewportArea(), QColor("#212121")),
                             2000);
    QTRY_COMPARE_WITH_TIMEOUT(nativeWindowBackground(window.windowHandle()),
                              Qv::viewportBackgroundColor(Qv::Theme::Dark), 2000);
    QTRY_COMPARE(QVCocoaFunctions::getWindowAppearanceName(info->windowHandle()),
                 QStringLiteral("DarkAqua"));
    QTRY_VERIFY(info->palette().color(QPalette::Window).lightness() < 128);
    info->close();
}

// TC-THEME-CHECKERBOARD
// Test purpose: verify checkerboard takes precedence over either theme and
// disabling it restores the selected theme background.
// Preconditions: Dark Theme, checkerboard enabled, Original Size zoom, and a
// transparent 1x1 image are available.
// Input data: one transparent PNG, then checkerboard=false.
// Steps: load the transparent image, scan the viewport for both checker colors,
// disable the option, and scan again.
// Expected result: #ffffff and #cccccc are present while enabled; #212121 is
// present after disabling it.
// Postcondition: the window, fixture, and settings are restored.
void WindowBehaviorTests::testCheckerboardOverridesThemeAndRestoresBackground()
{
    ScopedOptionValues options(
            { { "theme", static_cast<int>(Qv::Theme::Dark) },
              { "checkerboardbackground", true },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::OriginalSize) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString transparentPath = createTransparentImage(dir, "transparent");
    QVERIFY(!transparentPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(640, 480);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(transparentPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>();
    QVERIFY(view);
    const QRect viewportArea(view->mapTo(&window, QPoint(0, 0)), view->size());

    QTRY_VERIFY_WITH_TIMEOUT(
            containsColor(window.grab().toImage(), viewportArea, QColorConstants::White)
                    && containsColor(window.grab().toImage(), viewportArea, QColor("#cccccc")),
            2000);

    QSettings settings;
    settings.setValue("options/checkerboardbackground", false);
    settings.sync();
    qvApp->getSettingsManager().loadSettings();
    QTRY_VERIFY_WITH_TIMEOUT(
            containsColor(window.grab().toImage(), viewportArea, QColor("#212121")), 2000);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-NAV-EDGE
// Test purpose: verify that navigation activation is limited to the left and
// right content edges and excludes the titlebar area.
// Preconditions: a valid main-window content rectangle and the configured
// activation width.
// Input data: points on both edge boundaries, the central area, and one point
// above the content rectangle.
// Steps: evaluate the pure edge predicate for each point.
// Expected result: only content-edge points activate navigation; the titlebar
// point and center point do not.
// Postcondition: no GUI or persistent state is changed.
void WindowBehaviorTests::testNavigationEdgeActivationExcludesTitlebar()
{
    const QRect contentRect(0, 100, 400, 300);
    const int activationWidth = MainWindow::navigationEdgeWidth(contentRect.width());
    QCOMPARE(activationWidth, 72);
    QVERIFY(MainWindow::isNavigationEdgeActive(QPoint(0, 200), contentRect));
    QVERIFY(MainWindow::isNavigationEdgeActive(QPoint(activationWidth - 1, 200), contentRect,
                                               activationWidth));
    QVERIFY(MainWindow::isNavigationEdgeActive(QPoint(399, 200), contentRect));
    QVERIFY(!MainWindow::isNavigationEdgeActive(QPoint(activationWidth, 200), contentRect,
                                                activationWidth));
    QVERIFY(MainWindow::isNavigationEdgeActive(QPoint(400 - activationWidth, 200), contentRect,
                                               activationWidth));
    QVERIFY(!MainWindow::isNavigationEdgeActive(QPoint(400 - activationWidth - 1, 200), contentRect,
                                                activationWidth));
    QVERIFY(!MainWindow::isNavigationEdgeActive(QPoint(200, 200), contentRect));
    QVERIFY(!MainWindow::isNavigationEdgeActive(QPoint(20, 99), contentRect));
}

// TC-NAV-SIZE
// Test purpose: verify the sensing-strip formula, the narrow-window cutoff,
// the absence of visibility-delay machinery, and the absence of tooltips.
// Preconditions: the navigation constants and MainWindow construction path.
// Input data: boundary widths 215/216 pt and representative widths around the
// 8% crossover, followed by a newly constructed main window.
// Steps: evaluate the pure width helpers and inspect the button/animation
// metadata and QObject tree.
// Expected result: widths below 216 pt are unsupported; the strip is the
// maximum of 72 pt and 8% (rounded upward to device points); no tooltip or
// visibility timer/delay property exists, and the opacity transition is 180 ms.
// Postcondition: the temporary window is closed; no settings are changed.
void WindowBehaviorTests::testNavigationButtonSizingAndNoDelay()
{
    QVERIFY(!MainWindow::areNavigationButtonsSupported(215));
    QVERIFY(MainWindow::areNavigationButtonsSupported(216));
    QCOMPARE(MainWindow::navigationEdgeWidth(800), 72);
    QCOMPARE(MainWindow::navigationEdgeWidth(899), 72);
    QCOMPARE(MainWindow::navigationEdgeWidth(900), 72);
    QCOMPARE(MainWindow::navigationEdgeWidth(901), 73);
    QCOMPARE(MainWindow::navigationEdgeWidth(1000), 80);

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    QVERIFY(!window.findChild<QPushButton *>("previousImageButton"));
    QTemporaryDir dir;
    const auto path = createTestImage(dir, "navigation-controls", Qt::red);
    QVERIFY(!path.isEmpty());
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    auto *previousButton = window.findChild<QPushButton *>("previousImageButton");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    QVERIFY(previousButton->toolTip().isEmpty());
    QVERIFY(nextButton->toolTip().isEmpty());
    QVERIFY(!previousButton->property("showDelayMs").isValid());
    QVERIFY(!previousButton->property("hideDelayMs").isValid());
    QVERIFY(!nextButton->property("showDelayMs").isValid());
    QVERIFY(!nextButton->property("hideDelayMs").isValid());
    QVERIFY(!window.findChild<QObject *>("previousImageButtonVisibilityTimer"));
    QVERIFY(!window.findChild<QObject *>("nextImageButtonVisibilityTimer"));
    QCOMPARE(previousButton->property("transitionDurationMs").toInt(),
             MainWindow::NavigationButtonAnimationDuration);
    QCOMPARE(nextButton->property("transitionDurationMs").toInt(),
             MainWindow::NavigationButtonAnimationDuration);
    window.close();
}

void WindowBehaviorTests::testNativeNavigationGroupOpacity_data()
{
    QTest::addColumn<bool>("enabled");
    QTest::newRow("disabled") << false;
    QTest::newRow("enabled") << true;
}

void WindowBehaviorTests::testNativeNavigationGroupOpacity()
{
    QFETCH(bool, enabled);
    QWindow window;
    const auto artwork = sampleNavigationGroupOpacity(&window, enabled);
    QVERIFY(artwork.visible);
    QCOMPARE(artwork.groupOpacity, enabled);
}

void WindowBehaviorTests::testNavigationButtonsUseDarkArtwork_data()
{
    QTest::addColumn<bool>("native");
    QTest::addColumn<bool>("whiteLeft");
    QTest::newRow("widget-white-left") << false << true;
    QTest::newRow("widget-white-right") << false << false;
    QTest::newRow("native-white-left") << true << true;
    QTest::newRow("native-white-right") << true << false;
}

void WindowBehaviorTests::testNavigationButtonsUseDarkArtwork()
{
    QFETCH(bool, native);
    QFETCH(bool, whiteLeft);
    ScopedOptionValues options(
            { { "theme", static_cast<int>(whiteLeft ? Qv::Theme::Dark : Qv::Theme::Light) },
              { "checkerboardbackground", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "loopfoldersenabled", false },
              { "sortmode", static_cast<int>(Qv::SortMode::Name) },
              { "sortdescending", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restoreQuit = qScopeGuard([originalQuitOnLastWindowClosed] {
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString suffix =
            native ? QStringLiteral("-navigation.png") : QStringLiteral("-navigation.svg");
    const QString imagePath = dir.filePath(QStringLiteral("02") + suffix);
    if (native) {
        QImage image(1600, 1200, QImage::Format_RGB32);
        image.fill(whiteLeft ? Qt::black : Qt::white);
        QPainter painter(&image);
        painter.fillRect(0, 0, 800, 1200, whiteLeft ? Qt::white : Qt::black);
        painter.end();
        QVERIFY(image.save(imagePath));
    } else {
        QByteArray svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1600\" height=\"1200\">"
                         "<rect width=\"800\" height=\"1200\" fill=\"%LEFT%\"/>"
                         "<rect x=\"800\" width=\"800\" height=\"1200\" fill=\"%RIGHT%\"/></svg>";
        svg.replace("%LEFT%", whiteLeft ? "white" : "black");
        svg.replace("%RIGHT%", whiteLeft ? "black" : "white");
        QFile file(imagePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(svg), svg.size());
    }
    QVERIFY(QFile::copy(imagePath, dir.filePath(QStringLiteral("01") + suffix)));
    QVERIFY(QFile::copy(imagePath, dir.filePath(QStringLiteral("03") + suffix)));

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&window] { window.close(); });
    window.resize(800, 600);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window, 5000));
    window.openFile(imagePath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size(), 3, 5000);

    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    auto *previousButton = window.findChild<QPushButton *>("previousImageButton");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    QVERIFY(view);
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    QCOMPARE(view->nativePresentation().usesNativeHDRNavigationOverlay(), native);
    QTRY_VERIFY_WITH_TIMEOUT(view->hasPreviousFile() && view->hasNextFile(), 5000);

    for (QPushButton *button : { previousButton, nextButton }) {
        const bool previous = button == previousButton;
        const QPoint center = view->viewport()->mapFrom(view, button->geometry().center());
        const QPointF imagePoint = view->mapToScene(center);
        QVERIFY(QRectF(0, 0, 1600, 1200).contains(imagePoint));
        QCOMPARE(imagePoint.x() < 800, previous);

        const QPoint edge(previous ? 1 : view->viewport()->width() - 1, center.y());
        sendMouseMove(view->viewport(), edge);
        QVERIFY(button->property("navigationRequestedVisible").toBool());
        const auto hasFinishedFadingIn = [&] {
            // A queued Cocoa enter/leave event can recheck the physical cursor
            // during the wait. Keep the synthetic pointer on the tested edge.
            if (!button->property("navigationRequestedVisible").toBool())
                sendMouseMove(view->viewport(), edge);
            return qFuzzyCompare(button->property("paintOpacity").toReal(), 1.0);
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasFinishedFadingIn(), 5000);
        QColor tile;
        QColor chevron;
        if (native) {
            QVERIFY(!button->isVisible());
            const auto artwork = nativeNavigationArtwork(window.windowHandle(), previous);
            QVERIFY(artwork.visible);
            QVERIFY(artwork.groupOpacity);
            QCOMPARE(artwork.opacity, 1.0F);
            QCOMPARE(artwork.pointsLeft, previous);
            tile = artwork.tile;
            chevron = artwork.chevron;
        } else {
            QVERIFY(button->isVisible());
            QImage image(button->size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            button->render(&image);
            const int x = image.width() / 2;
            const int y = image.height() / 2;
            tile = image.pixelColor(x, y + 18);
            chevron = image.pixelColor(x + (previous ? -6 : 6), y);
            QCOMPARE(image.pixelColor(x + (previous ? 6 : -6), y), tile);
        }
        QVERIFY(tile.isValid());
        QVERIFY(tile.alpha() == 220 || tile.alpha() == 235);
        QVERIFY(qAbs(tile.red() - 128) <= 1);
        QCOMPARE(tile.green(), tile.red());
        QCOMPARE(tile.blue(), tile.red());
        QCOMPARE(chevron, QColor(48, 48, 48));
    }
}

// TC-NAV-ARTWORK-STYLES
void WindowBehaviorTests::testNavigationArtworkStylesAreSingleCompositedButtons()
{
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&window] { window.close(); });
    auto *previousButton = window.findChild<QPushButton *>("previousImageButton");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    for (QPushButton *button : { previousButton, nextButton }) {
        QCOMPARE(button->property("artworkComposition").toString(),
                 QStringLiteral("single-composited-button"));
        QVERIFY(button->graphicsEffect() == nullptr);
        QVERIFY(button->findChildren<QWidget *>().isEmpty());
    }
}

// TC-HDR-UNIT-NAV-TRANSPARENT-FADE
// Test purpose: verify navigation fades only its composited artwork pixels and
// never allocates the rectangular QGraphicsOpacityEffect surface seen over HDR.
// Preconditions: MainWindow has created both navigation buttons/animations.
// Input data: both buttons at full and 50% paintOpacity rendered onto transparent ARGB.
// Steps: inspect attributes/effects/animation targets and compare every artwork
// pixel between the full and half-opacity renderings.
// Expected result: effects are null, transparent/no-system-background flags are
// set, animations target paintOpacity, corners stay transparent, and every
// already-composited bottom/chevron pixel receives the same 50% multiplier.
// Postcondition: temporary widgets/images are destroyed without settings writes.
void WindowBehaviorTests::testNavigationButtonUsesTransparentPaintOnlyFade()
{
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    QVERIFY(!window.findChild<QPushButton *>("previousImageButton"));
    QTemporaryDir dir;
    const auto path = createTestImage(dir, "navigation-controls", Qt::red);
    QVERIFY(!path.isEmpty());
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    auto *previousButton = window.findChild<QPushButton *>("previousImageButton");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    auto *previousAnimation =
            window.findChild<QPropertyAnimation *>("previousImageButtonOpacityAnimation");
    auto *nextAnimation = window.findChild<QPropertyAnimation *>("nextImageButtonOpacityAnimation");
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    QVERIFY(previousAnimation);
    QVERIFY(nextAnimation);

    for (QPushButton *button : { previousButton, nextButton }) {
        QVERIFY(button->graphicsEffect() == nullptr);
        QVERIFY(button->testAttribute(Qt::WA_TranslucentBackground));
        QVERIFY(button->testAttribute(Qt::WA_NoSystemBackground));
        QVERIFY(!button->autoFillBackground());
        button->setDown(true);
        const auto renderAtOpacity = [button](const qreal opacity) {
            button->setProperty("paintOpacity", opacity);
            QImage rendered(button->size(), QImage::Format_ARGB32_Premultiplied);
            rendered.fill(Qt::transparent);
            button->render(&rendered);
            return rendered;
        };
        const QImage full = renderAtOpacity(1.0);
        const QImage half = renderAtOpacity(0.5);
        QCOMPARE(half.pixelColor(0, 0).alpha(), 0);
        QCOMPARE(half.pixelColor(half.width() - 1, 0).alpha(), 0);
        QCOMPARE(half.pixelColor(0, half.height() - 1).alpha(), 0);
        QCOMPARE(half.pixelColor(half.width() - 1, half.height() - 1).alpha(), 0);

        int artworkPixelCount = 0;
        int opaqueChevronPixelCount = 0;
        for (int y = 0; y < full.height(); ++y) {
            for (int x = 0; x < full.width(); ++x) {
                const int fullAlpha = full.pixelColor(x, y).alpha();
                const int halfAlpha = half.pixelColor(x, y).alpha();
                artworkPixelCount += fullAlpha > 0;
                opaqueChevronPixelCount += fullAlpha == 255;
                QVERIFY2(qAbs(halfAlpha * 2 - fullAlpha) <= 3,
                         qPrintable(QStringLiteral("pixel=(%1,%2) full=%3 half=%4")
                                            .arg(x)
                                            .arg(y)
                                            .arg(fullAlpha)
                                            .arg(halfAlpha)));
            }
        }
        QVERIFY(artworkPixelCount > 0);
        QCOMPARE(full.pixelColor(2, full.height() / 2).alpha(), 235);
        QVERIFY(opaqueChevronPixelCount > 0);
        button->setDown(false);
    }
    QCOMPARE(previousAnimation->propertyName(), QByteArray("paintOpacity"));
    QCOMPARE(nextAnimation->propertyName(), QByteArray("paintOpacity"));
    window.close();
}

// TC-NAV-TRANSITION
// Test purpose: verify immediate navigation-button state changes with fade
// transitions and no appearance/disappearance delay.
// Preconditions: a visible two-file folder and a loaded image.
// Input data: two white 1600x1000 PNGs and mouse positions at the left edge,
// center, and right edge.
// Steps: move to the left edge and inspect the immediate show state and
// animation; move to the center and inspect the immediate hide animation;
// then move to the right edge and inspect the immediate show state.
// Expected result: entering/leaving the edge starts the corresponding 180 ms
// opacity animation in the same event turn; the button stays present while
// fading out, and both sides can be revealed.
// Postcondition: the window and temporary files are released; settings restore.
void WindowBehaviorTests::testNavigationButtonsFadeTransition()
{
    ScopedOptionValues options(
            { { "theme", static_cast<int>(Qv::Theme::Light) },
              { "checkerboardbackground", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "loopfoldersenabled", true },
              { "sortmode", static_cast<int>(Qv::SortMode::Name) },
              { "sortdescending", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, "01-transition", Qt::white, QSize(1600, 1000));
    const QString secondPath = createTestImage(dir, "02-transition", Qt::white, QSize(1600, 1000));
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!secondPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size() == 2, 5000);
    QTest::qWait(100);

    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    auto *previousButton = window.findChild<QPushButton *>("previousImageButton");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    auto *previousAnimation =
            window.findChild<QPropertyAnimation *>("previousImageButtonOpacityAnimation");
    auto *nextAnimation = window.findChild<QPropertyAnimation *>("nextImageButtonOpacityAnimation");
    QVERIFY(view);
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    QVERIFY(previousAnimation);
    QVERIFY(nextAnimation);
    QCOMPARE(previousAnimation->duration(), MainWindow::NavigationButtonAnimationDuration);
    QCOMPARE(nextAnimation->duration(), MainWindow::NavigationButtonAnimationDuration);
    const bool nativeOverlay = view->nativePresentation().usesNativeHDRNavigationOverlay();

    const int middleY = view->viewport()->height() / 2;
    sendMouseMove(view->viewport(), QPoint(1, middleY));
    QCOMPARE(previousButton->isVisible(), !nativeOverlay);
    QCOMPARE(previousAnimation->state(), QAbstractAnimation::Running);
    QCOMPARE(previousAnimation->endValue().toReal(), 1.0);

    sendMouseMove(view->viewport(), QPoint(view->viewport()->width() / 2, middleY));
    QCOMPARE(previousButton->isVisible(), !nativeOverlay);
    QCOMPARE(previousAnimation->state(), QAbstractAnimation::Running);
    QCOMPARE(previousAnimation->endValue().toReal(), 0.0);
    // The immediate visibility assertion above is the deterministic
    // mid-transition contract. Do not assume that a wall-clock 100 ms wait
    // is shorter than the animation on every hosted macOS display backend.
    QTRY_VERIFY_WITH_TIMEOUT(previousButton->property("paintOpacity").toReal() <= 0.001, 1000);

    sendMouseMove(view->viewport(), QPoint(view->viewport()->width() - 1, middleY));
    QCOMPARE(nextButton->isVisible(), !nativeOverlay);
    QCOMPARE(nextAnimation->state(), QAbstractAnimation::Running);
    QCOMPARE(nextAnimation->endValue().toReal(), 1.0);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// TC-NAV-CLICK
// Test purpose: verify that clicking the visible Next button switches the
// current image to the adjacent file.
// Preconditions: a visible two-file folder, a loaded first image, and a Next
// button revealed by moving to the content area's right edge.
// Input data: two white 1600x1000 PNGs sorted by name.
// Steps: open the first file, send a deterministic right-edge mouse move, wait
// for the Next button, click it, and observe the loaded absolute path.
// Expected result: the second file becomes the current file within 5 seconds.
// Postcondition: the window and temporary files are released; settings restore.
void WindowBehaviorTests::testNavigationButtonsClickSwitchesFiles()
{
    ScopedOptionValues options(
            { { "theme", static_cast<int>(Qv::Theme::Light) },
              { "checkerboardbackground", false },
              { "calculatedzoommode", static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { "windowresizemode", static_cast<int>(Qv::WindowResizeMode::Never) },
              { "sortmode", static_cast<int>(Qv::SortMode::Name) },
              { "sortdescending", false } });

    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, "01-click", Qt::white, QSize(1600, 1000));
    const QString secondPath = createTestImage(dir, "02-click", Qt::white, QSize(1600, 1000));
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!secondPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size() == 2, 5000);
    QTest::qWait(100);

    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    auto *nextButton = window.findChild<QPushButton *>("nextImageButton");
    QVERIFY(view);
    QVERIFY(nextButton);

    sendMouseMove(view->viewport(),
                  QPoint(view->viewport()->width() - 1, view->viewport()->height() / 2));
    if (view->nativePresentation().usesNativeHDRNavigationOverlay()) {
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation()
                                                 .nativeMetalRendererDiagnostics()
                                                 .nativeNavigationVisibleCount
                                         > 0,
                                 1000);
        const QPoint nativeButtonCenter =
                view->viewport()->mapFrom(view, nextButton->geometry().center());
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, nativeButtonCenter);
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(nextButton->isVisible(), 1000);
        QTest::mouseClick(nextButton, Qt::LeftButton);
    }
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().fileInfo.absoluteFilePath(),
                              QFileInfo(secondPath).absoluteFilePath(), 5000);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

void WindowBehaviorTests::testNavigationClickIsolation_data()
{
    QTest::addColumn<bool>("native");
    QTest::addColumn<bool>("previous");
    QTest::newRow("layer-next") << true << false;
    QTest::newRow("layer-previous") << true << true;
    QTest::newRow("widget-next") << false << false;
    QTest::newRow("widget-previous") << false << true;
}

void WindowBehaviorTests::testNavigationClickIsolation()
{
    QFETCH(bool, native);
    QFETCH(bool, previous);
    using Action = Qv::ViewportClickAction;
    ScopedOptionValues options({ { "sortmode", int(Qv::SortMode::Name) },
                                 { "sortdescending", false },
                                 { "viewportdoubleclickaction", int(Action::ToggleFullScreen) },
                                 { "viewportaltdoubleclickaction", int(Action::ZoomToFit) },
                                 { "viewportmiddleclickaction", int(Action::ZoomToFit) },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    QTemporaryDir dir;
    QStringList paths;
    for (int i = 0; i < 3; ++i) {
        const auto name = QString::number(i);
        paths.append(native ? createTestImage(dir, name, Qt::red, QSize(1200, 800))
                            : createSVGVectorImage(dir, name));
        QVERIFY(!paths.last().isEmpty());
    }
    const auto restore = qScopeGuard(
            [quit = qvApp->quitOnLastWindowClosed()] { qvApp->setQuitOnLastWindowClosed(quit); });
    qvApp->setQuitOnLastWindowClosed(false);
    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto close = qScopeGuard([&] { window.close(); });
    window.resize(800, 600);
    window.showNormal();
    nativeActivateTestWindow(window.windowHandle());
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(!window.isFullScreen());
    window.openFile(paths.first());
    const auto &details = window.getCurrentFileDetails();
    QTRY_COMPARE(details.loadedIndexInFolder, 0);
    auto *view = window.graphicsView;
    auto *viewport = view->viewport();
    auto *button = previous ? window.previousImageButton : window.nextImageButton;
    QVERIFY(button);
    QCOMPARE(view->nativePresentation().usesNativeHDRNavigationOverlay(), native);
    const auto center = [&] { return viewport->mapFrom(view, button->geometry().center()); };
    const auto reveal = [&] { sendMouseMove(viewport, center()); };
    auto *target = native ? viewport : static_cast<QWidget *>(button);
    const auto send = [&](QWidget *receiver, QEvent::Type type, Qt::MouseButton key, QPoint point,
                          Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QMouseEvent event(type, point, receiver->mapToGlobal(point), key,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : key, mods);
        QCoreApplication::sendEvent(receiver, &event);
    };
    const auto onButton = [&](QEvent::Type type, Qt::MouseButton key = Qt::LeftButton) {
        send(target, type, key, native ? center() : button->rect().center());
    };
    reveal();
    QTRY_VERIFY(button->property("paintOpacity").toReal() > .99);
    QSignalSpy requests(&view->thumbnailImageCore(), &QVImageCore::imageRequestStarted);
    // Qt replaces the second press with MouseButtonDblClick.
    onButton(QEvent::MouseButtonPress);
    onButton(QEvent::MouseButtonRelease);
    onButton(QEvent::MouseButtonDblClick);
    onButton(QEvent::MouseButtonRelease);
    QVERIFY(!window.isFullScreen());
    QCOMPARE(requests.count(), 2);
    QTRY_COMPARE(details.loadedIndexInFolder, previous ? 1 : 2);
    QCOMPARE(window.pressedNavigationButton, -1);
    QVERIFY(!button->isDown());
    QTRY_VERIFY(!view->thumbnailImageCore().thumbnailNavigationBusy());
    view->zoomAbsolute(1.75);
    reveal();
    QTRY_VERIFY(button->property("paintOpacity").toReal() > .99);
    for (auto key : { Qt::MiddleButton, Qt::BackButton, Qt::ForwardButton, Qt::RightButton }) {
        onButton(QEvent::MouseButtonPress, key);
        onButton(QEvent::MouseButtonRelease, key);
    }
    // Qt sends this independently of whether the right press was accepted.
    const QPoint local = native ? center() : button->rect().center();
    QContextMenuEvent menu(QContextMenuEvent::Mouse, local, target->mapToGlobal(local));
    menu.ignore();
    QVERIFY(window.eventFilter(target, &menu));
    QVERIFY(menu.isAccepted());
    QContextMenuEvent keyboard(QContextMenuEvent::Keyboard, local, target->mapToGlobal(local));
    QVERIFY(!window.eventFilter(target, &keyboard));
    QVERIFY(!window.filteredNavigationPresses);
    QCOMPARE(requests.count(), 2);
    QCOMPARE(view->getZoomLevel(), 1.75);
    // A release outside the pressed button cancels even a double-click press.
    send(target, QEvent::MouseButtonDblClick, Qt::LeftButton,
         native ? center() : button->rect().center(), Qt::ControlModifier);
    send(target, QEvent::MouseButtonRelease, Qt::LeftButton,
         target->mapFromGlobal(viewport->mapToGlobal(viewport->rect().center())));
    QCOMPARE(window.pressedNavigationButton, -1);
    QCOMPARE(requests.count(), 2);
    QCOMPARE(view->getZoomLevel(), 1.75);
    // A file change can temporarily hide either type of overlay between clicks.
    reveal();
    onButton(QEvent::MouseButtonPress);
    onButton(QEvent::MouseButtonRelease);
    window.hideNavigationButtonsImmediately();
    send(viewport, QEvent::MouseButtonDblClick, Qt::LeftButton, center());
    send(viewport, QEvent::MouseButtonRelease, Qt::LeftButton, center());
    QVERIFY(!window.isFullScreen());
    QVERIFY(!window.filteredNavigationPresses);
    QCOMPARE(requests.count(), 3);
    QTRY_COMPARE(details.loadedIndexInFolder, 0);
    // A double-click away from the controls still reaches the viewport.
    view->zoomAbsolute(1.75);
    send(viewport, QEvent::MouseButtonDblClick, Qt::LeftButton, viewport->rect().center(),
         Qt::ControlModifier);
    QVERIFY(view->getCalculatedZoomMode() == Qv::CalculatedZoomMode::ZoomToFit);
    QCOMPARE(requests.count(), 3);
    if (native && !previous) {
        send(viewport, QEvent::MouseButtonDblClick, Qt::LeftButton, viewport->rect().center());
        send(viewport, QEvent::MouseButtonRelease, Qt::LeftButton, viewport->rect().center());
        QTRY_VERIFY_WITH_TIMEOUT(window.isFullScreen(), 2000);
        window.exitFullScreen();
        QTRY_VERIFY_WITH_TIMEOUT(!window.isFullScreen(), 5000);
    }
}

// The first image has a previous target even with an old disabled preference.
void WindowBehaviorTests::testPreviousNavigationButtonAtFirst()
{
    ScopedOptionValues options(
            { { QStringLiteral("loopfoldersenabled"), false },
              { QStringLiteral("sortmode"), static_cast<int>(Qv::SortMode::Name) },
              { QStringLiteral("sortdescending"), false },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("windowresizemode"),
                static_cast<int>(Qv::WindowResizeMode::Never) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, QStringLiteral("01-boundary"), Qt::red);
    const QString middlePath = createTestImage(dir, QStringLiteral("02-boundary"), Qt::green);
    const QString lastPath = createTestImage(dir, QStringLiteral("03-boundary"), Qt::blue);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!middlePath.isEmpty());
    QVERIFY(!lastPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size(), 3, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 0, 2000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    auto *previousButton = window.findChild<QPushButton *>(QStringLiteral("previousImageButton"));
    auto *nextButton = window.findChild<QPushButton *>(QStringLiteral("nextImageButton"));
    QVERIFY(view);
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    const int middleY = view->viewport()->height() / 2;
    sendMouseMove(view->viewport(), QPoint(1, middleY));
    QTRY_VERIFY_WITH_TIMEOUT(previousButton->property("navigationRequestedVisible").toBool(), 1000);

    sendMouseMove(view->viewport(), QPoint(view->viewport()->width() - 1, middleY));
    QTRY_VERIFY_WITH_TIMEOUT(nextButton->property("navigationRequestedVisible").toBool(), 1000);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// The last image has a next target even with an old disabled preference.
void WindowBehaviorTests::testNextNavigationButtonAtLast()
{
    ScopedOptionValues options(
            { { QStringLiteral("loopfoldersenabled"), false },
              { QStringLiteral("sortmode"), static_cast<int>(Qv::SortMode::Name) },
              { QStringLiteral("sortdescending"), false },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("windowresizemode"),
                static_cast<int>(Qv::WindowResizeMode::Never) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, QStringLiteral("01-boundary"), Qt::red);
    const QString middlePath = createTestImage(dir, QStringLiteral("02-boundary"), Qt::green);
    const QString lastPath = createTestImage(dir, QStringLiteral("03-boundary"), Qt::blue);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!middlePath.isEmpty());
    QVERIFY(!lastPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(lastPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().folderFileInfoList.size(), 3, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 2, 2000);

    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    auto *previousButton = window.findChild<QPushButton *>(QStringLiteral("previousImageButton"));
    auto *nextButton = window.findChild<QPushButton *>(QStringLiteral("nextImageButton"));
    QVERIFY(view);
    QVERIFY(previousButton);
    QVERIFY(nextButton);
    const int middleY = view->viewport()->height() / 2;
    sendMouseMove(view->viewport(), QPoint(view->viewport()->width() - 1, middleY));
    QTRY_VERIFY_WITH_TIMEOUT(nextButton->property("navigationRequestedVisible").toBool(), 1000);

    sendMouseMove(view->viewport(), QPoint(1, middleY));
    QTRY_VERIFY_WITH_TIMEOUT(previousButton->property("navigationRequestedVisible").toBool(), 1000);

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// Only explicit requests in a single-image listing produce feedback.
void WindowBehaviorTests::testNavigationBoundaryHintFeedbackAndAppearance()
{
    ScopedOptionValues options(
            { { QStringLiteral("loopfoldersenabled"), false },
              { QStringLiteral("theme"), static_cast<int>(Qv::Theme::Light) },
              { QStringLiteral("sortmode"), static_cast<int>(Qv::SortMode::Name) },
              { QStringLiteral("sortdescending"), false },
              { QStringLiteral("calculatedzoommode"),
                static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
              { QStringLiteral("windowresizemode"),
                static_cast<int>(Qv::WindowResizeMode::Never) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = createTestImage(dir, QStringLiteral("01-hint"), Qt::red);
    const QString middlePath = createTestImage(dir, QStringLiteral("02-hint"), Qt::green);
    const QString lastPath = createTestImage(dir, QStringLiteral("03-hint"), Qt::blue);
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!middlePath.isEmpty());
    QVERIFY(!lastPath.isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    window.resize(800, 600);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    window.openFile(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 0, 2000);

    auto *hint = window.findChild<QWidget *>(QStringLiteral("navigationBoundaryHint"));
    auto *fade = window.findChild<QPropertyAnimation *>(
            QStringLiteral("navigationBoundaryHintOpacityAnimation"));
    auto *displayTimer =
            window.findChild<QTimer *>(QStringLiteral("navigationBoundaryHintDisplayTimer"));
    QVERIFY(hint);
    QVERIFY(fade);
    QVERIFY(displayTimer);
    QVERIFY(!hint->isVisible());
    QCOMPARE(hint->property("transitionDurationMs").toInt(),
             MainWindow::NavigationBoundaryHintAnimationDuration);
    QCOMPARE(hint->property("displayDurationMs").toInt(),
             MainWindow::NavigationBoundaryHintDisplayDuration);
    QCOMPARE(displayTimer->interval(), MainWindow::NavigationBoundaryHintDisplayDuration);

    window.nextFile();
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 1, 5000);
    QCOMPARE(hint->property("hintMessageId").toString(), QString());
    window.previousFile();
    QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 0, 5000);
    QCOMPARE(hint->property("hintMessageId").toString(), QString());

    window.previousFile();
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 2);
    window.nextFile();
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 0);
    QCOMPARE(hint->property("hintMessageId").toString(), QString());

    QTemporaryDir single;
    const auto only = createTestImage(single, "only", Qt::blue);
    window.openFile(only);
    QTRY_COMPARE(window.getCurrentFileDetails().fileInfo.absoluteFilePath(), only);
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 0);
    auto *view = window.graphicsView;
    QVERIFY(!view->hasPreviousFile() && !view->hasNextFile());
    QSignalSpy requests(&view->thumbnailImageCore(), &QVImageCore::imageRequestStarted);
    QSignalSpy changed(view, &QVGraphicsView::fileChanged);
    QTRY_VERIFY(view->thumbnailImageCore().thumbnailListingReady());
    QSignalSpy transitions(fade, &QPropertyAnimation::stateChanged);
    for (int i = 0; i < 3; ++i) {
        window.previousFile();
        window.nextFile();
    }
    QCoreApplication::processEvents();
    QCOMPARE(transitions.count(), 0);
    QVERIFY(!displayTimer->isActive());
    QVERIFY(!hint->isVisible());
    QVERIFY(hint->accessibleName().isEmpty());
    QCOMPARE(window.property("boundaryHintOpacity").toReal(), 0.0);
    QVERIFY(!view->nativePresentation().nativeMetalRendererDiagnostics().nativeBoundaryHintVisible);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(requests.size(), 0);

    // Thumbnail feedback still uses the shared overlay and must survive silent navigation.
    nativeActivateTestWindow(window.windowHandle());
    QVERIFY(QTest::qWaitForWindowActive(&window));
    const auto message = QStringLiteral("Thumbnail unavailable");
    window.showThumbnailMessage(message);
    fade->setCurrentTime(90);
    window.nextFile();
    QCOMPARE(fade->currentTime(), 90);
    QCOMPARE(hint->accessibleName(), message);
    QCOMPARE(fade->duration(), MainWindow::NavigationBoundaryHintAnimationDuration);
    QTRY_VERIFY_WITH_TIMEOUT(window.property("boundaryHintOpacity").toReal() > 0.99, 1000);
    QCOMPARE(hint->property("hintAppearance").toString(), QStringLiteral("light"));
    QCOMPARE(hint->property("hintBackground").value<QColor>(), QColor(34, 34, 34, 232));
    QVERIFY(!hint->accessibleName().isEmpty());
    // Opacity can reach its terminal value just before QPropertyAnimation emits
    // finished() and starts the dwell timer. Wait for that event-loop turn
    // instead of sampling timer state at the animation boundary.
    QTRY_VERIFY_WITH_TIMEOUT(displayTimer->isActive(), 1000);

    {
        ScopedOptionValues darkTheme(
                { { QStringLiteral("theme"), static_cast<int>(Qv::Theme::Dark) } });
        window.showThumbnailMessage(message);
        QCOMPARE(hint->property("hintAppearance").toString(), QStringLiteral("dark"));
        QCOMPARE(hint->property("hintBackground").value<QColor>(), QColor(242, 242, 242, 238));
        QCOMPARE(hint->property("hintForeground").value<QColor>(), QColor(28, 28, 28));
    }

    window.previousFile();
    QCOMPARE(hint->accessibleName(), message);
    QCOMPARE(changed.size(), 0);
    QCOMPARE(requests.size(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(window.property("boundaryHintOpacity").toReal() > 0.99, 1000);

    if (auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
        view && view->nativePresentation().usesNativeHDRNavigationOverlay()) {
        QTRY_VERIFY_WITH_TIMEOUT(view->nativePresentation()
                                         .nativeMetalRendererDiagnostics()
                                         .nativeBoundaryHintVisible,
                                 1000);
    }

    {
        window.openFile(lastPath);
        QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, 2);
        window.nextFile();
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 0, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(window.property("boundaryHintOpacity").toReal(), 0.0, 1000);
        window.previousFile();
        QTRY_COMPARE_WITH_TIMEOUT(window.getCurrentFileDetails().loadedIndexInFolder, 2, 5000);
        QCOMPARE(window.property("boundaryHintOpacity").toReal(), 0.0);
    }

    window.close();
    qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
}

// Exercise the real AsNeeded zoom path and isolate each axis during the dwell.
void WindowBehaviorTests::testNavigationBoundaryHintTracksViewport_data()
{
    QTest::addColumn<bool>("native");
    QTest::newRow("QWidget") << false;
    QTest::newRow("CALayer") << true;
}

void WindowBehaviorTests::testNavigationBoundaryHintTracksViewport()
{
    QFETCH(bool, native);
    ScopedOptionValues options({ { "loopfoldersenabled", false },
                                 { "sortmode", int(Qv::SortMode::Name) },
                                 { "sortdescending", false },
                                 { "thumbnailhoverenabled", false },
                                 { "windowresizemode", int(Qv::WindowResizeMode::Never) } });
    const bool quit = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    const auto restore = qScopeGuard([quit] { qvApp->setQuitOnLastWindowClosed(quit); });
    QTemporaryDir dir;
    const auto path = native ? createTestImage(dir, "01", Qt::red, QSize(640, 480))
                             : createSVGVectorImage(dir, "03");
    const qreal zoomed = native ? 4.0 : 40.0;
    QVERIFY(!path.isEmpty());
    QVERIFY(!createTestImage(dir, "02", Qt::blue).isEmpty());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto closeWindow = qScopeGuard([&] { window.close(); });
    window.resize(800, 600);
    window.show();
    nativeActivateTestWindow(window.windowHandle());
    QVERIFY(QTest::qWaitForWindowActive(&window));
    window.openFile(path);
    QTRY_VERIFY(window.getIsPixmapLoaded());
    QTRY_COMPARE(window.getCurrentFileDetails().loadedIndexInFolder, native ? 0 : 1);
    auto *view = window.findChild<QVGraphicsView *>("graphicsView");
    auto *hint = window.findChild<QWidget *>("navigationBoundaryHint");
    auto *fade = window.findChild<QPropertyAnimation *>("navigationBoundaryHintOpacityAnimation");
    auto *timer = window.findChild<QTimer *>("navigationBoundaryHintDisplayTimer");
    auto *strip = window.findChild<QVThumbnailStrip *>("thumbnailStrip");
    QVERIFY(view && hint && fade && timer && strip);
    auto &presentation = view->nativePresentation();
    QCOMPARE(presentation.usesNativeHDRNavigationOverlay(), native);
    auto *viewport = view->viewport();
    view->zoomAbsolute(0.5);
    QTRY_VERIFY(!view->horizontalScrollBar()->isVisible()
                && !view->verticalScrollBar()->isVisible());
    const QSize full = viewport->size();
    const QSize outer = window.size();
    const auto checkHint = [&](bool horizontal, bool vertical) {
        // Drain queued layout work without advancing the animation clock.
        QCoreApplication::sendPostedEvents(&window, QEvent::MetaCall);
        QCOMPARE(window.size(), outer);
        QCOMPARE(view->horizontalScrollBar()->isVisible(), horizontal);
        QCOMPARE(view->verticalScrollBar()->isVisible(), vertical);
        QCOMPARE(viewport->width() < full.width(), vertical);
        QCOMPARE(viewport->height() < full.height(), horizontal);
        const auto panel = strip->panelRect();
        const int bottom = panel.isEmpty() ? viewport->height() - 24 : panel.top() - 8;
        const int spare = viewport->width() - hint->width();
        const QPoint origin = viewport->mapFromGlobal(hint->mapToGlobal(QPoint()));
        QCOMPARE(origin.y() + hint->height(), bottom);
        QCOMPARE(origin.x(), spare / 2);
        QCOMPARE(hint->isVisible(), !native);
        if (native) {
            const auto state = presentation.nativeMetalRendererDiagnostics();
            QVERIFY(state.nativeBoundaryHintVisible);
            QCOMPARE(state.nativeViewportFrame.size(), QSizeF(viewport->size()));
            QCOMPARE(state.nativeBoundaryHintFrame,
                     QRectF(spare / 2, viewport->height() - bottom, hint->width(), hint->height()));
        }
    };

    QSignalSpy transitions(fade, &QPropertyAnimation::stateChanged);
    QSignalSpy finished(fade, &QPropertyAnimation::finished);
    QSignalSpy expired(timer, &QTimer::timeout);
    // Exercise the shared overlay with a live multi-image strip.
    window.showThumbnailMessage(QStringLiteral("Thumbnail unavailable"));
    QCOMPARE(hint->property("hintMessageId").toString(), QStringLiteral("thumbnail"));
    QCOMPARE(fade->duration(), 180);
    QCOMPARE(timer->interval(), 4000);
    view->zoomAbsolute(zoomed);
    const auto pending = presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount;
    fade->setCurrentTime(90);
    QCOMPARE(presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount, pending);
    checkHint(true, true);
    QCOMPARE(fade->currentTime(), 90);
    QCOMPARE(window.property("boundaryHintOpacity").toReal(), 0.5);

    QTRY_VERIFY(timer->isActive());
    const auto dwell = timer->timerId();
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
    checkHint(true, true);
    view->zoomAbsolute(0.5);
    checkHint(false, false);
    // Repeated synchronous layouts should submit just one native image/opacity pair.
    const auto before = presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount;
    for (int i = 0; i < 15; ++i)
        view->setHorizontalScrollBarPolicy(i % 2 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOn);
    checkHint(true, false);
    if (native)
        QCOMPARE(presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount, before + 2);
    view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    checkHint(true, true);
    view->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    checkHint(false, true);
    view->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    checkHint(false, false);

    strip->focusStrip();
    QTRY_VERIFY(!strip->panelRect().isEmpty());
    checkHint(false, false);
    const int oldTop = strip->panelRect().top();
    view->zoomAbsolute(zoomed);
    QTRY_VERIFY(!strip->panelRect().isEmpty() && strip->panelRect().top() < oldTop);
    checkHint(true, true);
    strip->suppress(true);
    QTRY_VERIFY(strip->panelRect().isEmpty());
    checkHint(true, true);
    QCOMPARE(timer->timerId(), dwell);
    QCOMPARE(finished.count(), 1);
    QVERIFY(expired.wait(5500));
    QCOMPARE(fade->endValue().toReal(), 0.0);
    fade->setCurrentTime(90);
    view->zoomAbsolute(0.5);
    checkHint(false, false);
    QCOMPARE(window.property("boundaryHintOpacity").toReal(), 0.5);

    // A pending resize must not re-submit a cleared layer or show a hidden hint.
    view->zoomAbsolute(zoomed);
    fade->setCurrentTime(fade->duration());
    const auto cleared = presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount;
    QCoreApplication::sendPostedEvents(&window, QEvent::MetaCall);
    QCOMPARE(presentation.nativeMetalRendererDiagnostics().boundaryHintUpdateCount, cleared);
    QVERIFY(!presentation.nativeMetalRendererDiagnostics().nativeBoundaryHintVisible);
    QVERIFY(!hint->isVisible());
    QCOMPARE(transitions.count(), 4); // One start and stop for each fade.
    QCOMPARE(finished.count(), 2);
    QCOMPARE(expired.count(), 1);
    QVERIFY(!timer->isActive());
}

// AC-VIEWPORT-FOCUS-SHARP / AC-TRANSPARENT-RASTER-BACKGROUND
// Test purpose: verify WindowServer output stays sharp and transparent pixels
// keep compositing over the app's viewport background after real deactivation.
// Preconditions: Cocoa screen capture and a transparent native-SDR PNG fixture.
// Input data: the transparent Yahoo Auctions logo PNG in tests/data.
// Steps: capture the real viewport, activate another non-overlapping window,
// then capture the same viewport again while the main window is inactive.
// Expected result: native SDR remains presented and both screen captures match.
// Postcondition: close both windows and restore application state.
void WindowBehaviorTests::testViewportImageRemainsSharpAfterFocusLoss()
{
    ScopedOptionValues options({ { QStringLiteral("checkerboardbackground"), false },
                                 { QStringLiteral("theme"), static_cast<int>(Qv::Theme::Dark) },
                                 { QStringLiteral("calculatedzoommode"),
                                   static_cast<int>(Qv::CalculatedZoomMode::ZoomToFit) },
                                 { QStringLiteral("windowresizemode"),
                                   static_cast<int>(Qv::WindowResizeMode::Never) } });
    const bool originalQuitOnLastWindowClosed = qvApp->quitOnLastWindowClosed();
    qvApp->setQuitOnLastWindowClosed(false);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path =
            QStringLiteral(FOVELLE_TEST_FIXTURE_DIR) + QStringLiteral("/focus_transparency.png");
    const QImage fixture(path);
    QVERIFY(!fixture.isNull());
    QVERIFY(fixture.hasAlphaChannel());

    MainWindow window;
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const auto cleanup = qScopeGuard([&] {
        window.close();
        qvApp->setQuitOnLastWindowClosed(originalQuitOnLastWindowClosed);
    });
    QScreen *screen = qvApp->primaryScreen();
    QVERIFY(screen);
    const QRect available = screen->availableGeometry();
    const QSize mainSize(qMin(1100, qMax(300, available.width() * 11 / 20)),
                         qMin(700, qMax(300, available.height() * 3 / 5)));
    window.resize(mainSize);
    window.move(available.topLeft() + QPoint(20, 20));
    window.show();
    window.showNormal();
    window.resize(mainSize);
    window.move(available.topLeft() + QPoint(20, 20));
    window.raise();
    window.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(window.isActiveWindow(), 2000);
    window.openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(window.getIsPixmapLoaded(), 5000);
    auto *view = window.findChild<QVGraphicsView *>(QStringLiteral("graphicsView"));
    QVERIFY(view);
    const auto rendererState = [view] {
        return view->nativePresentation().nativeMetalRendererDiagnostics();
    };
    const auto nativeSDRVisible = [&] {
        const auto state = rendererState();
        return view->nativePresentation().usesNativeSDRMetalRenderer()
                && state.usesPersistentSDRTileSurface && state.firstFramePresented
                && state.layerOpacity >= 0.999F
                && view->viewportUpdateMode() == QGraphicsView::NoViewportUpdate;
    };
    QTRY_VERIFY_WITH_TIMEOUT(window.getCurrentFileDetails().isNativeSDRLoaded, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(rendererState().presentationActiveRequested, 10000);
    QTRY_VERIFY_WITH_TIMEOUT(nativeSDRVisible(), 10000);
    QTest::qWait(150);

    const QSize viewportSize = view->viewport()->size();
    const auto captureScreenViewport = [&]() {
        // On macOS a desktop capture uses virtual-desktop coordinates; a
        // window-id capture can include the native titlebar in its result.
        // Capture the actual viewport rectangle so focus-dependent AppKit
        // titlebar rendering is not mistaken for a change to the image.
        const QPoint screenOrigin =
                view->viewport()->mapToGlobal(QPoint(0, 0)) - screen->geometry().topLeft();
        const QPixmap screenshot = screen->grabWindow(0, screenOrigin.x(), screenOrigin.y(),
                                                      viewportSize.width(), viewportSize.height());
        QImage image = screenshot.toImage().convertToFormat(QImage::Format_RGBA8888);
        image.setDevicePixelRatio(1.0);
        return image;
    };
    // Sample inside the image, away from the previous/next overlays at the
    // viewport edges. The fixture has a transparent interior around (330, 34).
    const auto transparentBackgroundSample = [view, viewportSize](const QImage &capture) {
        const QPoint sourcePoint = view->mapFromScene(QPointF(330.5, 34.5));
        const QPoint capturePoint(qRound(sourcePoint.x() * capture.width()
                                         / static_cast<qreal>(viewportSize.width())),
                                  qRound(sourcePoint.y() * capture.height()
                                         / static_cast<qreal>(viewportSize.height())));
        return capture.pixelColor(capturePoint);
    };
    const QImage focused = captureScreenViewport();
    QVERIFY(!focused.isNull());
    QVERIFY(focused.width() >= viewportSize.width());
    QVERIFY(focused.height() >= viewportSize.height());
    QCOMPARE(fixture.pixelColor(330, 34).alpha(), 0);
    const QColor focusedBackdrop = transparentBackgroundSample(focused);
    const QColor expectedBackdrop = Qv::viewportBackgroundColor(Qv::Theme::Dark);
    QVERIFY2(qAbs(focusedBackdrop.red() - expectedBackdrop.red()) <= 12
                     && qAbs(focusedBackdrop.green() - expectedBackdrop.green()) <= 12
                     && qAbs(focusedBackdrop.blue() - expectedBackdrop.blue()) <= 12,
             qPrintable(QStringLiteral("transparent PNG backdrop was %1,%2,%3; expected %4")
                                .arg(focusedBackdrop.red())
                                .arg(focusedBackdrop.green())
                                .arg(focusedBackdrop.blue())
                                .arg(expectedBackdrop.name())));
    QVERIFY(focused.save(dir.filePath(QStringLiteral("focused.png"))));

    QDialog informationWindow(nullptr, Qt::Window | Qt::Tool);
    informationWindow.setWindowTitle(QStringLiteral("Focus test information"));
    informationWindow.resize(220, 120);
    const QPoint informationPosition = available.width() >= mainSize.width() + 280
            ? available.topLeft() + QPoint(mainSize.width() + 40, 40)
            : available.topLeft() + QPoint(40, mainSize.height() + 40);
    informationWindow.move(informationPosition);
    const QRect mainFrame = window.frameGeometry();
    const QRect informationFrame = informationWindow.frameGeometry();
    QVERIFY2(!mainFrame.intersects(informationFrame),
             qPrintable(QStringLiteral("main=%1,%2 %3x%4 info=%5,%6 %7x%8 available=%9,%10 %11x%12")
                                .arg(mainFrame.x())
                                .arg(mainFrame.y())
                                .arg(mainFrame.width())
                                .arg(mainFrame.height())
                                .arg(informationFrame.x())
                                .arg(informationFrame.y())
                                .arg(informationFrame.width())
                                .arg(informationFrame.height())
                                .arg(available.x())
                                .arg(available.y())
                                .arg(available.width())
                                .arg(available.height())));
    informationWindow.show();
    informationWindow.raise();
    informationWindow.activateWindow();
    QTRY_VERIFY_WITH_TIMEOUT(informationWindow.isActiveWindow(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!window.isActiveWindow(), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(!rendererState().presentationActiveRequested, 2000);
    QTRY_VERIFY_WITH_TIMEOUT(nativeSDRVisible(), 2000);
    QTest::qWait(150);
    QVERIFY(nativeSDRVisible());
    const QImage inactive = captureScreenViewport();
    QVERIFY(!inactive.isNull());
    QVERIFY(inactive.save(dir.filePath(QStringLiteral("inactive.png"))));
    QCOMPARE(transparentBackgroundSample(inactive), focusedBackdrop);
    // The native macOS titlebar overlaps the top of this viewport capture.
    // Its controls and title change appearance on deactivation; exclude that
    // system-owned 32-point strip at the capture's device-pixel scale while
    // retaining the transparent-pixel sample and image content below it.
    const int frameMargin = static_cast<int>(32.0 * screen->devicePixelRatio() + 0.5);
    QVERIFY(focused.width() > frameMargin * 2 && focused.height() > frameMargin * 2);
    const QRect contentRect(frameMargin, frameMargin, focused.width() - frameMargin * 2,
                            focused.height() - frameMargin * 2);
    QVERIFY2(inactive.copy(contentRect) == focused.copy(contentRect),
             qPrintable(QStringLiteral("viewport screen pixels changed after deactivation; "
                                       "focused=%1x%2 inactive=%3x%4")
                                .arg(focused.width())
                                .arg(focused.height())
                                .arg(inactive.width())
                                .arg(inactive.height())));

    informationWindow.close();
}

#include "zoom_color_acceptance.inc"
#include "color_rendering_acceptance.inc"
#include "svg_css_acceptance.inc"
#include "vector_performance_acceptance.inc"
#include "vector_pipeline_acceptance.inc"
#include "viewport_acceptance.inc"

#include "remediation_tests.h"
#include "moc_remediation_tests.cpp"

int runAboutUpdateTests(int argc, char *argv[]);

int main(int argc, char *argv[])
{
    QCoreApplication::setOrganizationName("Fovelle");
    QCoreApplication::setOrganizationDomain("io.github.inostarlin-passion");
    QCoreApplication::setApplicationName("Fovelle");
    QGuiApplication::setApplicationDisplayName("Fovelle");
    QCoreApplication::setApplicationVersion(QStringLiteral(VERSION_STRING));
    // Test default construction must not inherit or mutate desktop preferences.
    // Keep the temporary settings store alive through QApplication teardown.
    if (argc == 2 && QByteArray(argv[1]) == "--conversion-worker")
        return ImageConversion::runCommand(argc, argv);
    QTemporaryDir settingsDirectory;
    if (!settingsDirectory.isValid())
        return 1;
    const QString probePhase = qEnvironmentVariable("FOVELLE_KEEP_ZOOM_PROBE_PHASE");
    if (!probePhase.isEmpty()) {
        const QString probeDomain = qEnvironmentVariable("FOVELLE_KEEP_ZOOM_PROBE_DOMAIN");
        if (!probeDomain.startsWith(QStringLiteral("org.fovelle.keepzoomtest.")))
            return 2;
        QCoreApplication::setOrganizationDomain(probeDomain);
        QCoreApplication::setApplicationName(QStringLiteral("KeepZoomProbe"));
        const bool native =
                qEnvironmentVariable("FOVELLE_KEEP_ZOOM_PROBE_BACKEND") == QStringLiteral("native");
        QSettings::setDefaultFormat(native ? QSettings::NativeFormat : QSettings::IniFormat);
        if (!native) {
            const QString root = qEnvironmentVariable("FOVELLE_KEEP_ZOOM_PROBE_ROOT");
            if (root.isEmpty())
                return 2;
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root);
        }
        QSettings seed;
        seed.setFallbacksEnabled(false);
        if (probePhase == QStringLiteral("cleanup")) {
            seed.clear();
            seed.sync();
            return seed.status() == QSettings::NoError ? 0 : 3;
        }
        if (probePhase == QStringLiteral("seed")) {
            seed.setValue(QStringLiteral("firstlaunch"), true);
            seed.setValue(QStringLiteral("options/language"), QStringLiteral("en"));
            seed.sync();
            if (seed.status() != QSettings::NoError)
                return 3;
        }
        // Match main.cpp: migration precedes SettingsManager/GUI construction.
        SettingsManager::migrateOldSettings();
    } else {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    }
    QVApplication app(argc, argv);
    if (qgetenv("FOVELLE_TEST_SUITE") == "AboutUpdateTests")
        return runAboutUpdateTests(argc, argv);
    if (!probePhase.isEmpty())
        return runKeepZoomPersistenceProbe(probePhase);
    const QString openWithProbe = qEnvironmentVariable("FOVELLE_OPENWITH_SHUTDOWN_PROBE");
    if (!openWithProbe.isEmpty()) {
        app.setQuitOnLastWindowClosed(false);
        QSettings saved(openWithProbe + "/saved.ini", QSettings::IniFormat);
        saved.setValue("saved", true);
        saved.sync();
        const QString imagePath = openWithProbe + "/probe.png";
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::red);
        if (!image.save(imagePath))
            return 2;
        auto started = std::make_shared<QSemaphore>();
        const int delay = qEnvironmentVariableIntValue("FOVELLE_READ_SHUTDOWN_DELAY_MS");
        MainWindow window(nullptr, { }, true, [started, delay](const QString &) {
            started->release();
            QThread::msleep(static_cast<unsigned long>(delay));
            return QList<OpenWith::OpenWithItem>{ };
        });
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openFile(imagePath);
        QElapsedTimer timer;
        timer.start();
        while (!window.getIsPixmapLoaded() && timer.elapsed() < 2000)
            QCoreApplication::processEvents();
        if (!window.getIsPixmapLoaded())
            return 3;
        window.requestPopulateOpenWithMenu();
        if (!started->tryAcquire(1, 1000))
            return 4;
        return 0;
    }
    const QString shutdownProbe = qEnvironmentVariable("FOVELLE_READ_SHUTDOWN_PROBE");
    if (!shutdownProbe.isEmpty()) {
        QSettings saved(shutdownProbe + "/saved.ini", QSettings::IniFormat);
        saved.setValue("saved", true);
        saved.sync();
        auto started = std::make_shared<QSemaphore>();
        const int delay = qEnvironmentVariableIntValue("FOVELLE_READ_SHUTDOWN_DELAY_MS");
        QvAsync::schedule([started, delay] {
            started->release();
            QThread::msleep(static_cast<unsigned long>(delay));
        });
        started->acquire();
        return 0; // Exercise the real QVApplication destructor/drain boundary.
    }
    qRegisterMetaType<QVImageLoader::Result>();

    RemediationTests remediationTests;
    ImageLoaderTests imageLoaderTests;
    FeatureTests featureTests;
    HDRPolicyTests hdrPolicyTests;
    HDRSampleTests hdrSampleTests;
    SDRSampleInteractionTests sdrSampleInteractionTests;
    GraphicsViewTests graphicsViewTests;
    ApplicationEventTests applicationEventTests;
    ImageCoreAndMovieTests imageCoreAndMovieTests;
    WindowBehaviorTests windowBehaviorTests;
    ShortcutSettingsTests shortcutSettingsTests;
    const QByteArray selectedSuite = qgetenv("FOVELLE_TEST_SUITE");
    const auto runSuite = [&](const QByteArray &suiteName, QObject *suite) {
        return selectedSuite.isEmpty() || selectedSuite == suiteName
                ? QTest::qExec(suite, argc, argv)
                : 0;
    };
    if (selectedSuite == "RemediationTests")
        return QTest::qExec(&remediationTests, argc, argv);
    if (selectedSuite == "ActionManagerTests") {
        ActionManagerTests actionManagerTests;
        return QTest::qExec(&actionManagerTests, argc, argv);
    }
    int result = runSuite("ImageLoaderTests", &imageLoaderTests);
    result |= runSuite("FeatureTests", &featureTests);
    result |= runSuite("HDRPolicyTests", &hdrPolicyTests);
    result |= runSuite("GraphicsViewTests", &graphicsViewTests);
    result |= runSuite("ApplicationEventTests", &applicationEventTests);
    result |= runSuite("ImageCoreAndMovieTests", &imageCoreAndMovieTests);
    result |= runSuite("WindowBehaviorTests", &windowBehaviorTests);
    if (selectedSuite == "HDRSampleTests")
        result |= QTest::qExec(&hdrSampleTests, argc, argv);
    if (selectedSuite == "SDRSampleInteractionTests")
        result |= QTest::qExec(&sdrSampleInteractionTests, argc, argv);
    if (selectedSuite == "ShortcutSettingsTests")
        result |= QTest::qExec(&shortcutSettingsTests, argc, argv);
    return result;
}

#include "tst_qviewtests.moc"
// The synchronous commit has no intermediate animation timeline.
// Its observable terminal state was validated immediately above.

#include "menu_lifecycle_acceptance.inc"

#include "lifecycle_fix_acceptance.inc"

#include "important_fixes_acceptance.inc"

#include "review_fixes_acceptance.inc"

#include "go_tools_acceptance.inc"

#include "thumbnail_acceptance.inc"

#include "file_io_acceptance.inc"

#include "comparison_acceptance.inc"

#include "performance_acceptance.inc"

#include "conversion_acceptance.inc"

#include "responsive_ui_acceptance.inc"
#include "document_state_acceptance.inc"

#include "hdr_navigation_acceptance.inc"
