#include "histogramcontroller.h"
#include "mainwindow.h"
#include "nativeimagepresentation.h"
#include "filenavigation.h"
#include "windowsession.h"
#include "conversiondialog.h"
#include "qvthumbnailstrip.h"
#include "qvcomparison.h"
#include "ui_mainwindow.h"
#include "qvapplication.h"
#include "qvcocoafunctions.h"
#include "qvrenamedialog.h"
#include "qvmenu.h"
#include "qvmovie.h"
#include "nativedialogs.h"

#include <QFileDialog>
#include <QMessageBox>
#include <QString>
#include <QPixmap>
#include <QClipboard>
#include <QCoreApplication>
#include <QFileSystemWatcher>
#include <QProcess>
#include <QDesktopServices>
#include <QContextMenuEvent>
#include <QImageWriter>
#include <sys/stat.h>
#include <QImage>
#include <QSettings>
#include <QStyle>
#include <QIcon>
#include <QLocale>
#include <QScreen>
#include <QCursor>
#include <QInputDialog>
#include <QProgressDialog>
#include <QPointer>
#include <QMenu>
#include <QWindow>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTemporaryFile>
#include <QLabel>
#include <QPushButton>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QTimer>
#include <QMouseEvent>
#include <QPainterPath>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QAccessible>
#include <QtMath>
#include <cmath>

namespace {
constexpr int AnimationSpeedStep = 25;

int zoomPercentDecimals(const double minimumPercent)
{
    return minimumPercent < 1.0 ? qCeil(-std::log10(minimumPercent)) + 2 : 1;
}

class ImageNavigationButton : public QPushButton
{
public:
    ImageNavigationButton(const bool previous, QWidget *parent)
        : QPushButton(parent), previous(previous)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setFlat(true);
        setStyleSheet(QStringLiteral(
                "QPushButton { background: transparent; border: none; padding: 0; }"));
        setProperty("paintOpacity", 0.0);
        setProperty("artworkComposition", QStringLiteral("single-composited-button"));
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);

        const qreal paintOpacity = qBound(0.0, property("paintOpacity").toReal(), 1.0);
        if (paintOpacity <= 0.001)
            return;

        // Compose the translucent bottom and opaque chevron at full strength
        // before applying the animated opacity once. Applying opacity to each
        // primitive separately makes their overlap accumulate alpha and gives
        // the two elements visibly different fade curves.
        const qreal dpr = devicePixelRatioF();
        QImage artwork(QSize(qMax(1, qCeil(width() * dpr)), qMax(1, qCeil(height() * dpr))),
                       QImage::Format_ARGB32_Premultiplied);
        artwork.setDevicePixelRatio(dpr);
        artwork.fill(Qt::transparent);
        QPainter artworkPainter(&artwork);
        artworkPainter.setRenderHint(QPainter::Antialiasing);

        const bool isHovered = underMouse() || isDown();
        QColor background(128, 128, 128, isHovered ? 235 : 220);
        if (!isEnabled())
            background.setAlpha(100);
        artworkPainter.setPen(Qt::NoPen);
        artworkPainter.setBrush(background);
        artworkPainter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 10, 10);

        QColor foreground(48, 48, 48);
        if (!isEnabled())
            foreground.setAlpha(90);

        QPainterPath chevron;
        const qreal centerX = width() / 2.0;
        const qreal centerY = height() / 2.0;
        const qreal direction = previous ? -1.0 : 1.0;
        chevron.moveTo(centerX - direction * 5.0, centerY - 12.0);
        chevron.lineTo(centerX + direction * 7.0, centerY);
        chevron.lineTo(centerX - direction * 5.0, centerY + 12.0);

        QPen pen(foreground, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        artworkPainter.setPen(pen);
        artworkPainter.setBrush(Qt::NoBrush);
        artworkPainter.drawPath(chevron);
        artworkPainter.end();

        // Fade only the already-composited artwork. The widget backing remains
        // transparent, avoiding the rectangular SDR surface over HDR content.
        QPainter painter(this);
        painter.setOpacity(paintOpacity);
        painter.drawImage(QPointF(0.0, 0.0), artwork);
    }

private:
    const bool previous;
};

class TitlebarBubble : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().brush(QPalette::Base));
        painter.drawRoundedRect(rect(), 8, 8);
        painter.end();

        QLabel::paintEvent(event);
    }
};

class NavigationBoundaryHint : public QWidget
{
public:
    explicit NavigationBoundaryHint(QWidget *parent = nullptr) : QWidget(parent)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        setObjectName(QStringLiteral("navigationBoundaryHint"));
    }

    void setMessage(const QString &message)
    {
        text = message;
        setAccessibleName(message);
        setFixedSize(sizeHint());
        update();
    }

    void setMessageId(const QString &id) { setProperty("hintMessageId", id); }

    void setAppearance(const Qv::Theme theme)
    {
        darkAppearance = theme == Qv::Theme::Dark;
        setProperty("hintAppearance",
                    darkAppearance ? QStringLiteral("dark") : QStringLiteral("light"));
        setProperty("hintBackground",
                    darkAppearance ? QColor(242, 242, 242, 238) : QColor(34, 34, 34, 232));
        setProperty("hintForeground", darkAppearance ? QColor(28, 28, 28) : QColor(255, 255, 255));
        update();
    }

    QSize sizeHint() const override
    {
        const QFontMetrics metrics(font());
        return QSize(qMax(180, metrics.horizontalAdvance(text) + 36), 42);
    }

    QImage nativeImage() const
    {
        const qreal dpr = devicePixelRatioF();
        QImage image(QSize(qCeil(width() * dpr), qCeil(height() * dpr)),
                     QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(dpr);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        drawHint(painter, 1.0);
        return image;
    }

    void setPaintOpacity(const qreal opacity)
    {
        paintOpacity = qBound(0.0, opacity, 1.0);
        update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        Q_UNUSED(event);
        QPainter painter(this);
        drawHint(painter, paintOpacity);
    }

private:
    void drawHint(QPainter &painter, const qreal opacity) const
    {
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setOpacity(opacity);
        painter.setPen(QPen(darkAppearance ? QColor(0, 0, 0, 28) : QColor(255, 255, 255, 36), 1.0));
        painter.setBrush(property("hintBackground").value<QColor>());
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 11.0, 11.0);
        painter.setPen(property("hintForeground").value<QColor>());
        painter.setFont(font());
        painter.drawText(rect().adjusted(16, 0, -16, 0), Qt::AlignCenter, text);
    }

    QString text;
    bool darkAppearance{ false };
    qreal paintOpacity{ 0.0 };
};
} // namespace

MainWindow::MainWindow(QWidget *parent, const QJsonObject &windowSessionState,
                       const bool deferMenus, OpenWithProvider openWithProvider)
    : QMainWindow(parent),
      ui(new Ui::MainWindow),
      openWithItemProvider(openWithProvider ? std::move(openWithProvider)
                                            : OpenWithProvider{ OpenWith::getOpenWithItems })
{
    QElapsedTimer constructionTimer;
    const bool traceConstruction = qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF");
    if (traceConstruction)
        constructionTimer.start();
    const auto markConstruction = [&](const char *phase) {
        if (traceConstruction)
            qInfo().noquote() << QStringLiteral("FOVELLE_MAINWINDOW phase=%1 elapsed_ms=%2")
                                         .arg(QString::fromLatin1(phase))
                                         .arg(constructionTimer.elapsed());
    };
    markConstruction("constructor-start");

    ui->setupUi(this);
    markConstruction("ui-ready");
    // Keep the bundle icon for Finder and the Dock, but do not assign an icon to
    // the image window itself. On macOS a window icon is part of the document
    // proxy shown in the titlebar when a file path is associated with the window.
    setWindowIcon(QIcon());
    setAttribute(Qt::WA_DeleteOnClose);
    setAttribute(Qt::WA_OpaquePaintEvent);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    // Configure the final native style before creating/showing the peer,
    // avoiding a style-mask and frame update on the first event-loop turn.
    setWindowFlag(Qt::ExpandedClientAreaHint, true);
#endif

    // Allow the titlebar to overlap widgets with full size content view
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
    centralWidget()->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);

    sessionStateToLoad = windowSessionState;
    lastActivated.start();

    // Initialize graphicsviewkDefaultBufferAlignment
    graphicsView = new QVGraphicsView(this);
    graphicsView->setObjectName(QStringLiteral("graphicsView"));
    comparison = new QVComparison(graphicsView, centralWidget());
    centralWidget()->layout()->addWidget(comparison);
    histogram = new HistogramController(this);
    connect(histogram, &HistogramController::visibilityChanged, this, &MainWindow::syncHistogram);
    connect(comparison, &QVComparison::stateChanged, this, &MainWindow::syncHistogram);
    histogram->bind(graphicsView, {});
    connect(comparison, &QVComparison::exitRequested, this, &MainWindow::leaveComparison);
    connect(comparison, &QVComparison::stateChanged, this, [this] {
        disableActions();
        syncCalculatedZoomMode();
        if (info && info->isVisible())
            refreshProperties();
    });
    markConstruction("graphics-view-ready");

    connect(&graphicsView->thumbnailImageCore(), &QVImageCore::imageRequestStarted, this,
            &MainWindow::ensureThumbnailStrip);
    connect(&graphicsView->thumbnailImageCore(), &QVImageCore::imageRequestStarted, this,
            &MainWindow::syncFileNavigationActions);
    connect(&graphicsView->thumbnailImageCore(), &QVImageCore::fileNavigationStateChanged, this,
            &MainWindow::syncFileNavigationActions);

    titlebarBubble = new TitlebarBubble(graphicsView);
    titlebarBubble->move(12, 4);
    titlebarBubble->setContentsMargins(8, 4, 8, 4);
    titlebarBubble->setForegroundRole(QPalette::Text);
    titlebarBubble->setAttribute(Qt::WA_TransparentForMouseEvents);
    titlebarBubbleOpacityEffect = new QGraphicsOpacityEffect(titlebarBubble);
    titlebarBubble->setGraphicsEffect(titlebarBubbleOpacityEffect);
    titlebarBubble->hide();

    titlebarBubbleHideTimer = new QTimer(this);
    titlebarBubbleHideTimer->setSingleShot(true);
    titlebarBubbleHideTimer->setInterval(3000);

    titlebarBubbleHideAnimation =
            new QPropertyAnimation(titlebarBubbleOpacityEffect, "opacity", this);
    titlebarBubbleHideAnimation->setDuration(250);
    titlebarBubbleHideAnimation->setStartValue(0.5);
    titlebarBubbleHideAnimation->setEndValue(0.0);

    connect(titlebarBubbleHideTimer, &QTimer::timeout, titlebarBubbleHideAnimation,
            [this]() { titlebarBubbleHideAnimation->start(); });
    connect(titlebarBubbleHideAnimation, &QPropertyAnimation::finished, titlebarBubble,
            &QLabel::hide);

    // Hide fullscreen label by default
    ui->fullscreenLabel->hide();

    // Connect graphicsview signals
    connect(graphicsView, &QVGraphicsView::fileChanged, this, &MainWindow::fileChanged);
    connect(&graphicsView->getLoadedMovie(), &QVMovie::stateChanged, this,
            &MainWindow::pauseChanged);
    connect(graphicsView, &QVGraphicsView::folderInfoChanged, this, [this] {
        if (!hasSlideshowTarget())
            cancelSlideshow();
        buildWindowTitle();
        disableActions();
        updateNavigationButtonVisibility(mapFromGlobal(QCursor::pos()));
    });
    connect(graphicsView, &QVGraphicsView::fileChanged, this, [this]() {
        if (!qEnvironmentVariableIsSet("FOVELLE_HDR_TEST_NAVIGATION"))
            return;
        // Opt-in system-test surface probe. Hold the real navigation widget at
        // a fractional paint opacity long enough for deterministic screen
        // capture, without moving the user's cursor or changing settings.
        const auto showNavigationProbe = [this]() {
            if (!nextImageButton)
                return;
            updateNavigationButtonGeometry();
            nextImageButtonAnimation->stop();
            setProperty("fovelleNavigationProbeActive", true);
            nextImageButton->setProperty("paintOpacity", 0.5);
            nextImageButtonRequestedVisible = true;
            if (graphicsView->nativePresentation().usesNativeHDRNavigationOverlay()) {
                nextImageButton->hide();
                syncNavigationButtonOverlay(nextImageButton);
            } else {
                nextImageButton->show();
                nextImageButton->raise();
                nextImageButton->update();
            }
            const QPoint nativeOverlayOrigin = graphicsView->viewport()->mapFrom(
                    graphicsView, nextImageButton->geometry().topLeft());
            const QPoint origin = graphicsView->viewport()->mapToGlobal(nativeOverlayOrigin);
            const QJsonObject event{
                { QStringLiteral("phase"), QStringLiteral("fractional-visible") },
                { QStringLiteral("global_x"), origin.x() },
                { QStringLiteral("global_y"), origin.y() },
                { QStringLiteral("viewport_x"), nativeOverlayOrigin.x() },
                { QStringLiteral("viewport_y"), nativeOverlayOrigin.y() },
                { QStringLiteral("width"), nextImageButton->width() },
                { QStringLiteral("height"), nextImageButton->height() },
                { QStringLiteral("paint_opacity"),
                  nextImageButton->property("paintOpacity").toDouble() },
                { QStringLiteral("has_graphics_effect"),
                  nextImageButton->graphicsEffect() != nullptr },
                { QStringLiteral("presentation_surface"),
                  graphicsView->nativePresentation().usesNativeHDRNavigationOverlay()
                          ? QStringLiteral("metal-sublayer")
                          : QStringLiteral("qt-widget") },
                { QStringLiteral("qt_widget_visible"), nextImageButton->isVisible() },
            };
            qInfo().noquote() << "FOVELLE_NAV"
                              << QJsonDocument(event).toJson(QJsonDocument::Compact);
        };
        // Start only after all deterministic zoom/pan work and deferred
        // geometry have settled.
        QTimer::singleShot(8200, this, showNavigationProbe);
        QTimer::singleShot(9600, this, [this]() {
            if (!nextImageButton)
                return;
            nextImageButton->setProperty("paintOpacity", 1.0);
            syncNavigationButtonOverlay(nextImageButton);
            const QPoint nativeOverlayOrigin = graphicsView->viewport()->mapFrom(
                    graphicsView, nextImageButton->geometry().topLeft());
            const QPoint origin = graphicsView->viewport()->mapToGlobal(nativeOverlayOrigin);
            qInfo().noquote()
                    << "FOVELLE_NAV"
                    << QJsonDocument(
                               QJsonObject{
                                       { QStringLiteral("phase"), QStringLiteral("fully-visible") },
                                       { QStringLiteral("global_x"), origin.x() },
                                       { QStringLiteral("global_y"), origin.y() },
                                       { QStringLiteral("viewport_x"), nativeOverlayOrigin.x() },
                                       { QStringLiteral("viewport_y"), nativeOverlayOrigin.y() },
                                       { QStringLiteral("width"), nextImageButton->width() },
                                       { QStringLiteral("height"), nextImageButton->height() },
                                       { QStringLiteral("paint_opacity"), 1.0 },
                               })
                               .toJson(QJsonDocument::Compact);
        });
        // Window-scoped HDR captures can take over a second on an XDR
        // desktop. Keep the probe visible well beyond the interaction settle
        // point so both comparison frames observe the same composition.
        QTimer::singleShot(10800, this, [this]() {
            if (!nextImageButton)
                return;
            setProperty("fovelleNavigationProbeActive", false);
            nextImageButtonRequestedVisible = false;
            nextImageButton->hide();
            nextImageButton->setProperty("paintOpacity", 0.0);
            syncNavigationButtonOverlay(nextImageButton);
            qInfo().noquote() << "FOVELLE_NAV"
                              << QJsonDocument(QJsonObject{ { QStringLiteral("phase"),
                                                              QStringLiteral("hidden") } })
                                         .toJson(QJsonDocument::Compact);
        });
    });
    connect(graphicsView, &QVGraphicsView::zoomLevelChanged, this, &MainWindow::zoomLevelChanged);
    connect(graphicsView, &QVGraphicsView::calculatedZoomModeChanged, this,
            &MainWindow::syncCalculatedZoomMode);
    connect(graphicsView, &QVGraphicsView::sortParametersChanged, this,
            &MainWindow::syncSortParameters);
    connect(graphicsView, &QVGraphicsView::cancelSlideshow, this, &MainWindow::cancelSlideshow);

    // Initialize escape shortcut
    escShortcut = new QShortcut(Qt::Key_Escape, this);
    connect(escShortcut, &QShortcut::activated, this, [this]() {
        if (isComparing()) {
            leaveComparison();
            return;
        }
        for (auto *strip : { thumbnailStrip, frameThumbnailStrip })
            if (strip && strip->dismissFocus())
                return;
        if (windowState().testFlag(Qt::WindowFullScreen))
            exitFullScreen();
        else
            close();
    });

    // Enable drag&dropping
    setAcceptDrops(true);

    // Timer for slideshow
    slideshowTimer = new QTimer(this);
    connect(slideshowTimer, &QTimer::timeout, this, &MainWindow::slideshowAction);

    // Timer for updating titlebar after zoom change
    zoomTitlebarUpdateTimer = new QTimer(this);
    zoomTitlebarUpdateTimer->setSingleShot(true);
    zoomTitlebarUpdateTimer->setInterval(50);
    connect(zoomTitlebarUpdateTimer, &QTimer::timeout, this, &MainWindow::buildWindowTitle);

    if (!deferMenus) {
        // Directly constructed windows retain the historical fully materialized
        // application-menu contract used by dialogs/tests and by callers that
        // need the global AppKit menu immediately. Startup-created windows
        // skip this fallback tree and build only their own menus below.
        qvApp->getMenuBar();
        ensureMenus();
    }

    // Connect functions to application components
    connect(&qvApp->getShortcutManager(), &ShortcutManager::shortcutsUpdated, this,
            &MainWindow::shortcutsUpdated);
    connect(&qvApp->getSettingsManager(), &SettingsManager::settingsUpdated, this,
            &MainWindow::settingsUpdated);
    settingsUpdated();
    shortcutsUpdated();
    markConstruction("settings-ready");

    QSettings settings;

    if (!sessionStateToLoad.isEmpty()) {
        loadSessionState(sessionStateToLoad, true);
    } else {
        // Load window geometry
        restoreGeometry(settings.value("geometry").toByteArray());
    }

    // Build the window menu before native show, after final settings/geometry.
    // Queuing this work behind show adds event-dispatch latency to readiness.
    ensureMenus();
    markConstruction("constructor-complete");
}

MainWindow::~MainWindow()
{
    unregisterFromApplication();
    shutdownBackgroundWork();

    delete frameThumbnailStrip;
    frameThumbnailStrip = nullptr;
    delete thumbnailStrip;
    thumbnailStrip = nullptr;
    delete ui;
}

void MainWindow::unregisterFromApplication()
{
    auto *application = qvApp;
    if (!application)
        return;

    application->deleteFromActiveWindows(this);
    auto &actionManager = application->getActionManager();
    if (contextMenu)
        actionManager.untrackClonedActions(contextMenu);
    if (mainMenuBar)
        actionManager.untrackClonedActions(mainMenuBar);
    if (virtualMenu)
        actionManager.untrackClonedActions(virtualMenu);
}

void MainWindow::shutdownBackgroundWork()
{
    if (backgroundWorkShutDown)
        return;

    backgroundWorkShutDown = true;
    histogram->shutdown();
    openWithPopulationPending = false;

    // Work owns values only. Cancel delivery now; the application drains the
    // managed pool before Qt teardown, with its existing finite deadline.
    QvAsync::cancel(openWithTicket);
    openWithTicket.reset();

    if (activeDownload)
        activeDownload->cancel();

    if (comparison) {
        comparison->cancelPending();
        if (auto *candidate = comparison->candidateView())
            candidate->shutdownAsyncWork();
    }
    if (graphicsView)
        graphicsView->shutdownAsyncWork();
}

void MainWindow::ensureMenus()
{
    if (menusInitialized || isClosing || qvApp->getIsApplicationQuitting())
        return;

    // A visible window supplies its own native menu bar. The fallback
    // application bar remains lazy via QVApplication::getMenuBar(); creating
    // both trees here duplicates launch work and subsequent teardown.
    auto &actionManager = qvApp->getActionManager();

    mainMenuBar = actionManager.buildMenuBar(this);
    setMenuBar(mainMenuBar);

    connect(mainMenuBar, &QMenuBar::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });

    // Register the visible menu actions with the window's shortcut map as well.
    // Only commands with no menu entry need their own window action.
    QSet<QString> registered;
    const auto menuActions = ActionManager::getAllNestedActions(mainMenuBar->actions());
    for (auto *action : menuActions) {
        const auto data = action->data().toStringList();
        if (action->menu() || data.isEmpty() || !actionManager.getAction(data.constFirst()))
            continue;
        action->setShortcutContext(Qt::WindowShortcut);
        addAction(action);
        registered.insert(data.constFirst());
    }

    virtualMenu = new QMenu(this);
    const auto &library = actionManager.getActionLibrary();
    for (auto it = library.cbegin(); it != library.cend(); ++it) {
        if (!registered.contains(it.key()))
            actionManager.addCloneOfAction(virtualMenu, it.key());
    }
    addActions(virtualMenu->actions());
    connect(virtualMenu, &QMenu::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });

    menusInitialized = true;
    syncMenuState();

    if (qEnvironmentVariableIsSet("FOVELLE_STARTUP_PERF"))
        qInfo().noquote() << "FOVELLE_MAINWINDOW phase=menus-ready";
}

void MainWindow::syncStatefulAction(const QString &key, const QString &text,
                                    const Qv::MaterialIcon icon)
{
    const auto actions = qvApp->getActionManager().getAllClonesOfAction(key, this);
    for (auto *action : actions) {
        action->setText(text);
        const auto *menu = qobject_cast<const QMenu *>(action->parent());
        const bool context = menu && menu->property("isContextMenu").toBool();
        const bool showIcon =
                context ? qvApp->getShowContextMenuIcons() : qvApp->getShowMainMenuIcons();
        action->setIcon(showIcon ? qvApp->iconFromFont(icon) : QIcon());
        action->setIconVisibleInMenu(showIcon);
    }
}

void MainWindow::syncFullscreenAction()
{
    const bool fullscreen = isFullScreen();
    syncStatefulAction(
            "fullscreen", fullscreen ? tr("Exit F&ull Screen") : tr("Enter F&ull Screen"),
            fullscreen ? Qv::MaterialIcon::FullscreenExit : Qv::MaterialIcon::Fullscreen);
}

void MainWindow::syncTitlebarAction()
{
    const auto actions = qvApp->getActionManager().getAllClonesOfAction("toggletitlebar", this);
    const QString text = getTitlebarHidden() ? tr("Show Title&bar") : tr("Hide Title&bar");
    for (auto *action : actions)
        action->setText(text);
}

void MainWindow::syncSlideshowAction()
{
    const bool running = slideshowTimer->isActive();
    syncStatefulAction("slideshow", running ? tr("Stop S&lideshow") : tr("Start S&lideshow"),
                       running ? Qv::MaterialIcon::CancelPresentation
                               : Qv::MaterialIcon::Slideshow);
}

void MainWindow::syncWindowOnTopAction()
{
    const bool onTop = getWindowOnTop();
    for (auto *action : qvApp->getActionManager().getAllClonesOfAction("windowontop", this))
        action->setChecked(onTop);
}

void MainWindow::syncMenuState()
{
    // A menu can be created after any state transition. Reconcile from the
    // owner, never from the global action templates shared by other windows.
    disableActions();
    syncCalculatedZoomMode();
    syncSortParameters();
    syncTitlebarAction();
    syncHistogram();
    syncFullscreenAction();
    pauseChanged();
    syncSlideshowAction();
    syncWindowOnTopAction();
}

bool MainWindow::event(QEvent *event)
{
    if (!menusInitialized && !isClosing
        && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        ensureMenus();
    }

    const bool activated = event->type() == QEvent::WindowActivate
            || (event->type() == QEvent::ActivationChange && isActiveWindow());
    const bool deactivated = event->type() == QEvent::WindowDeactivate
            || (event->type() == QEvent::ActivationChange && !isActiveWindow());
    const bool activeTool =
            deactivated && graphicsView && graphicsView->nativePresentation().hasActiveTool();
    if (activated && !qvApp->getIsApplicationQuitting()) {
        lastActivated.start();
        if (graphicsView)
            graphicsView->nativePresentation().setHDRPresentationActive(true);
    } else if (deactivated && graphicsView) {
        lastNavigationPressRect = { };
        filteredNavigationPresses = { };
        if (pressedNavigationButton >= 0) {
            pressedNavigationButton = -1;
            syncNavigationButtonOverlays();
        }
        if (!activeTool)
            graphicsView->nativePresentation().setHDRPresentationActive(false);
    }
    if (isComparing() && (activated || deactivated)) {
        comparison->candidateView()->nativePresentation().setHDRPresentationActive(activated
                                                                                   || activeTool);
        if (deactivated) {
            comparison->cancelInput();
            comparison->cancelDividerDrag();
        }
    }
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == info && event->type() == QEvent::Hide)
        QTimer::singleShot(0, this, &MainWindow::restoreImageFocusAfterInfo);

    if ((event->type() == QEvent::Resize || event->type() == QEvent::Move)
        && watched == graphicsView->viewport())
        scheduleNavigationBoundaryHintGeometryUpdate();

    const bool isNavigationWidget = watched == graphicsView || watched == graphicsView->viewport()
            || watched == previousImageButton || watched == nextImageButton;
    if (!isNavigationWidget)
        return QMainWindow::eventFilter(watched, event);

    QWidget *watchedWidget = qobject_cast<QWidget *>(watched);
    const auto navigationWindowRect = [this](QPushButton *button) {
        return QRect(graphicsView->mapTo(this, button->geometry().topLeft()), button->size());
    };
    const auto navigationButtonAt = [&](const QPoint &position) {
        if (previousImageButtonRequestedVisible
            && navigationWindowRect(previousImageButton).contains(position))
            return 0;
        if (nextImageButtonRequestedVisible
            && navigationWindowRect(nextImageButton).contains(position))
            return 1;
        return -1;
    };
    const auto updateNativeHover = [&](const QPoint &position) {
        if (!graphicsView->nativePresentation().usesNativeHDRNavigationOverlay())
            return;
        const int hit = navigationButtonAt(position);
        const bool previousHovered = hit == 0;
        const bool nextHovered = hit == 1;
        if (previousHovered == previousImageButtonHovered && nextHovered == nextImageButtonHovered)
            return;
        previousImageButtonHovered = previousHovered;
        nextImageButtonHovered = nextHovered;
        syncNavigationButtonOverlays();
    };
    const bool navigationProbeActive = property("fovelleNavigationProbeActive").toBool();
    if (event->type() == QEvent::MouseMove && watchedWidget) {
        const auto *mouseEvent = static_cast<QMouseEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QPoint watchedPosition = mouseEvent->position().toPoint();
#else
        const QPoint watchedPosition = mouseEvent->pos();
#endif
        const QPoint windowPosition = watchedWidget->mapTo(this, watchedPosition);
        if (!navigationProbeActive) {
            updateNavigationButtonVisibility(windowPosition);
            updateNativeHover(windowPosition);
        }
        if (pressedNavigationButton >= 0)
            return true;
    } else if (event->type() == QEvent::Enter) {
        if (!navigationProbeActive) {
            updateNavigationButtonVisibility(mapFromGlobal(QCursor::pos()));
            updateNativeHover(mapFromGlobal(QCursor::pos()));
        }
    } else if (event->type() == QEvent::Leave) {
        if (!navigationProbeActive) {
            updateNavigationButtonVisibility(mapFromGlobal(QCursor::pos()));
            updateNativeHover(mapFromGlobal(QCursor::pos()));
        }
    } else if (event->type() == QEvent::ContextMenu && watchedWidget) {
        auto *menu = static_cast<QContextMenuEvent *>(event);
        if (menu->reason() == QContextMenuEvent::Mouse
            && navigationButtonAt(watchedWidget->mapTo(this, menu->pos())) >= 0) {
            event->accept();
            return true;
        }
    } else if (watchedWidget
               && (event->type() == QEvent::MouseButtonPress
                   || event->type() == QEvent::MouseButtonDblClick
                   || event->type() == QEvent::MouseButtonRelease)) {
        const auto *mouse = static_cast<QMouseEvent *>(event);
        const auto key = mouse->button();
        const QPoint position = watchedWidget->mapTo(this, mouse->position().toPoint());
        const int hit = navigationButtonAt(position);
        if (event->type() == QEvent::MouseButtonRelease) {
            // A viewport drag ending over a button still belongs to the viewport.
            if (!filteredNavigationPresses.testFlag(key))
                return QMainWindow::eventFilter(watched, event);
            filteredNavigationPresses.setFlag(key, false);
            if (key == Qt::LeftButton && pressedNavigationButton >= 0) {
                const int pressed = pressedNavigationButton;
                pressedNavigationButton = -1;
                updateNativeHover(position);
                syncNavigationButtonOverlays();
                if (hit == pressed)
                    (pressed == 0 ? previousImageButton : nextImageButton)->click();
            }
        } else {
            // Qt replaces the second press with a double-click. A file change
            // can hide the first target before that event reaches the viewport.
            const bool continuation = event->type() == QEvent::MouseButtonDblClick
                    && key == Qt::LeftButton && lastNavigationPressRect.contains(position);
            filteredNavigationPresses.setFlag(key, false);
            if (key == Qt::LeftButton) {
                lastNavigationPressRect = hit < 0
                        ? QRect{ }
                        : navigationWindowRect(hit == 0 ? previousImageButton : nextImageButton);
            }
            if (hit < 0 && !continuation)
                return QMainWindow::eventFilter(watched, event);
            // A real QPushButton owns its left clicks. For layer hits the
            // viewport is the receiver, so keep the press until its release.
            if (key == Qt::LeftButton && hit >= 0) {
                if (watched == previousImageButton || watched == nextImageButton)
                    return QMainWindow::eventFilter(watched, event);
                pressedNavigationButton = hit;
                updateNativeHover(position);
                syncNavigationButtonOverlays();
            }
            filteredNavigationPresses.setFlag(key);
        }
        event->accept();
        return true;
    }

    return QMainWindow::eventFilter(watched, event);
}

bool MainWindow::isNavigationEdgeActive(const QPoint &windowPosition, const QRect &contentRect,
                                        const int edgeWidth)
{
    if (!contentRect.isValid() || !contentRect.contains(windowPosition))
        return false;

    const int boundedEdgeWidth = qBound(1, edgeWidth, qMax(1, contentRect.width() / 2));
    return windowPosition.x() < contentRect.left() + boundedEdgeWidth
            || windowPosition.x() >= contentRect.right() - boundedEdgeWidth + 1;
}

int MainWindow::navigationEdgeWidth(const int windowWidth)
{
    return qMax(NavigationButtonActivationMinimumWidth,
                qCeil(windowWidth * NavigationButtonActivationPercentage / 100.0));
}

bool MainWindow::areNavigationButtonsSupported(const int windowWidth)
{
    return windowWidth >= NavigationButtonMinimumWindowWidth;
}

void MainWindow::ensureThumbnailStrip()
{
    if (thumbnailStrip)
        return;
    using Contents = QVThumbnailStrip::Contents;
    auto &settings = qvApp->getSettingsManager();
    const auto makeStrip = [this, &settings](Contents contents, const char *option, auto signal) {
        auto *strip = new QVThumbnailStrip(
                *this, *graphicsView, graphicsView->thumbnailImageCore(),
                graphicsView->nativePresentation(),
                [this] { return getViewportPosition().obscuredHeight; }, contents);
        strip->setTheme(settings.getEnum<Qv::Theme>("theme"));
        strip->setHoverEnabled(settings.getBoolean(QLatin1String(option)));
        connect(graphicsView, &QVGraphicsView::fileChanged, strip,
                &QVThumbnailStrip::imageCommitted);
        connect(strip, &QVThumbnailStrip::cursorHoldRequested, graphicsView,
                &QVGraphicsView::holdThumbnailCursor);
        connect(&settings, signal, strip, &QVThumbnailStrip::setHoverEnabled);
        return strip;
    };
    thumbnailStrip = makeStrip(Contents::Files, "thumbnailhoverenabled",
                               &SettingsManager::thumbnailHoverChanged);
    frameThumbnailStrip = makeStrip(Contents::Frames, "framethumbnailhoverenabled",
                                    &SettingsManager::frameThumbnailHoverChanged);
    thumbnailStrip->setPeer(frameThumbnailStrip);
    frameThumbnailStrip->setPeer(thumbnailStrip);
    connect(thumbnailStrip, &QVThumbnailStrip::messageRequested, this,
            &MainWindow::showThumbnailMessage);
    connect(thumbnailStrip, &QVThumbnailStrip::overlayGeometryChanged, this,
            &MainWindow::scheduleNavigationBoundaryHintGeometryUpdate);
}

void MainWindow::ensureImageNavigation()
{
    if (previousImageButton)
        return;
    initializeNavigationButtons();

    // Like the navigation buttons, stay outside the children moved by viewport()->scroll().
    navigationBoundaryHint = new NavigationBoundaryHint(graphicsView);
    navigationBoundaryHint->setProperty("transitionDurationMs",
                                        NavigationBoundaryHintAnimationDuration);
    navigationBoundaryHint->setProperty("displayDurationMs", NavigationBoundaryHintDisplayDuration);
    navigationBoundaryHint->hide();
    navigationBoundaryHintAnimation = new QPropertyAnimation(this, "boundaryHintOpacity", this);
    navigationBoundaryHintAnimation->setObjectName(
            QStringLiteral("navigationBoundaryHintOpacityAnimation"));
    navigationBoundaryHintAnimation->setDuration(NavigationBoundaryHintAnimationDuration);
    navigationBoundaryHintAnimation->setEasingCurve(QEasingCurve::InOutQuad);
    connect(navigationBoundaryHintAnimation, &QPropertyAnimation::finished, this, [this]() {
        if (navigationBoundaryHintAnimation->endValue().toReal() > 0.5) {
            navigationBoundaryHintTimer->start(NavigationBoundaryHintDisplayDuration);
        } else {
            navigationBoundaryHint->hide();
            graphicsView->nativePresentation().clearHDRBoundaryHintOverlay();
        }
    });
    navigationBoundaryHintTimer = new QTimer(this);
    navigationBoundaryHintTimer->setObjectName(
            QStringLiteral("navigationBoundaryHintDisplayTimer"));
    navigationBoundaryHintTimer->setSingleShot(true);
    navigationBoundaryHintTimer->setInterval(NavigationBoundaryHintDisplayDuration);
    connect(navigationBoundaryHintTimer, &QTimer::timeout, this, [this]() {
        navigationBoundaryHintAnimation->stop();
        navigationBoundaryHintAnimation->setStartValue(currentBoundaryHintOpacity);
        navigationBoundaryHintAnimation->setEndValue(0.0);
        navigationBoundaryHintAnimation->start();
    });
}

void MainWindow::initializeNavigationButtons()
{
    auto createButton = [this](const bool previous, const QString &objectName,
                               const QString &accessibleName) {
        auto *button = new ImageNavigationButton(previous, graphicsView);
        button->setObjectName(objectName);
        button->setAccessibleName(accessibleName);
        button->setFixedSize(NavigationButtonSize, NavigationButtonSize);
        button->setProperty("transitionDurationMs", NavigationButtonAnimationDuration);
        button->hide();
        button->raise();
        button->installEventFilter(this);
        return button;
    };

    previousImageButton =
            createButton(true, QStringLiteral("previousImageButton"), tr("Previous File"));
    nextImageButton = createButton(false, QStringLiteral("nextImageButton"), tr("Next File"));

    connect(previousImageButton, &QPushButton::clicked, this, &MainWindow::previousFile);
    connect(nextImageButton, &QPushButton::clicked, this, &MainWindow::nextFile);

    auto createOpacityAnimation = [this](QPushButton *button, QPropertyAnimation **animation,
                                         const QString &objectName) {
        *animation = new QPropertyAnimation(button, "paintOpacity", this);
        (*animation)->setObjectName(objectName);
        (*animation)->setDuration(NavigationButtonAnimationDuration);
        connect(*animation, &QPropertyAnimation::valueChanged, button, [this, button]() {
            button->update();
            syncNavigationButtonOverlay(button);
        });
        connect(*animation, &QPropertyAnimation::finished, button, [this, button, animation]() {
            if ((*animation)->endValue().toReal() <= 0.0
                && button->property("paintOpacity").toReal() <= 0.001)
                button->hide();
            syncNavigationButtonOverlay(button);
        });
    };

    createOpacityAnimation(previousImageButton, &previousImageButtonAnimation,
                           QStringLiteral("previousImageButtonOpacityAnimation"));
    createOpacityAnimation(nextImageButton, &nextImageButtonAnimation,
                           QStringLiteral("nextImageButtonOpacityAnimation"));

    graphicsView->installEventFilter(this);
    graphicsView->viewport()->installEventFilter(this);
    updateNavigationButtonGeometry();
}

qreal MainWindow::boundaryHintOpacity() const
{
    return currentBoundaryHintOpacity;
}

void MainWindow::setBoundaryHintOpacity(const qreal opacity)
{
    currentBoundaryHintOpacity = qBound(0.0, opacity, 1.0);
    if (auto *hint = static_cast<NavigationBoundaryHint *>(navigationBoundaryHint))
        hint->setPaintOpacity(currentBoundaryHintOpacity);
    // The queued layout will submit the latest opacity with the new viewport coordinates.
    if (!boundaryHintGeometryPending)
        syncNavigationBoundaryHintOverlay();
}

void MainWindow::showThumbnailMessage(const QString &message)
{
    if (!isActiveWindow() || isClosing)
        return;
    ensureImageNavigation();
    auto *hint = static_cast<NavigationBoundaryHint *>(navigationBoundaryHint);
    hint->setMessage(message);
    hint->setMessageId(QStringLiteral("thumbnail"));
    const Qv::Theme configuredTheme = qvApp->getSettingsManager().getEnum<Qv::Theme>("theme");
    hint->setAppearance(QVCocoaFunctions::resolvedTheme(configuredTheme));
    navigationBoundaryHintTimer->stop();
    navigationBoundaryHintAnimation->stop();
    hint->setPaintOpacity(currentBoundaryHintOpacity);
    updateNavigationBoundaryHintGeometry();
    hint->show();
    syncNavigationBoundaryHintOverlay();

    QAccessibleEvent accessibleEvent(hint, QAccessible::Alert);
    QAccessible::updateAccessibility(&accessibleEvent);

    navigationBoundaryHintAnimation->setStartValue(currentBoundaryHintOpacity);
    navigationBoundaryHintAnimation->setEndValue(1.0);
    navigationBoundaryHintAnimation->start();
}

void MainWindow::hideNavigationBoundaryHint()
{
    if (!navigationBoundaryHint)
        return;
    navigationBoundaryHintTimer->stop();
    navigationBoundaryHintAnimation->stop();
    if (currentBoundaryHintOpacity <= 0.001) {
        navigationBoundaryHint->hide();
        graphicsView->nativePresentation().clearHDRBoundaryHintOverlay();
        return;
    }
    navigationBoundaryHintAnimation->setStartValue(currentBoundaryHintOpacity);
    navigationBoundaryHintAnimation->setEndValue(0.0);
    navigationBoundaryHintAnimation->start();
}

void MainWindow::scheduleNavigationBoundaryHintGeometryUpdate()
{
    // The native overlay hides its QWidget even while the hint is on screen.
    const auto active = [this] {
        return !isClosing && navigationBoundaryHint && navigationBoundaryHintAnimation
                && navigationBoundaryHintTimer
                && (navigationBoundaryHintAnimation->state() == QAbstractAnimation::Running
                    || navigationBoundaryHintTimer->isActive()
                    || currentBoundaryHintOpacity > 0.001);
    };
    if (boundaryHintGeometryPending || !active())
        return;

    // A single zoom can toggle both scroll bars several times before layout settles.
    boundaryHintGeometryPending = true;
    QTimer::singleShot(0, this, [this, active] {
        boundaryHintGeometryPending = false;
        if (active())
            updateNavigationBoundaryHintGeometry();
    });
}

void MainWindow::updateNavigationBoundaryHintGeometry()
{
    if (!navigationBoundaryHint || !graphicsView)
        return;
    QWidget *viewport = graphicsView->viewport();
    const QSize hintSize = navigationBoundaryHint->sizeHint();
    const int x = qMax(0, (viewport->width() - hintSize.width()) / 2);
    const QRect stripRect = thumbnailStrip ? thumbnailStrip->panelRect() : QRect();
    const int y = qMax(0,
                       stripRect.isEmpty() ? viewport->height() - hintSize.height() - 24
                                           : stripRect.top() - hintSize.height() - 8);
    navigationBoundaryHint->setGeometry(
            QRect(viewport->mapTo(graphicsView, QPoint(x, y)), hintSize));
    navigationBoundaryHint->raise();
    syncNavigationBoundaryHintOverlay();
}

void MainWindow::syncNavigationBoundaryHintOverlay()
{
    if (!navigationBoundaryHint || !graphicsView)
        return;
    auto *hint = static_cast<NavigationBoundaryHint *>(navigationBoundaryHint);
    if (graphicsView->nativePresentation().usesNativeHDRNavigationOverlay()) {
        const QPoint origin = graphicsView->viewport()->mapFrom(graphicsView, hint->pos());
        graphicsView->nativePresentation().setHDRBoundaryHintOverlay(QRect(origin, hint->size()),
                                                                     hint->nativeImage());
        graphicsView->nativePresentation().setHDRBoundaryHintOpacity(
                currentBoundaryHintOpacity > 0.001 ? currentBoundaryHintOpacity : 0.0);
        hint->hide();
    } else if (currentBoundaryHintOpacity > 0.001) {
        graphicsView->nativePresentation().clearHDRBoundaryHintOverlay();
        hint->show();
        hint->raise();
    }
}

void MainWindow::updateNavigationButtonGeometry()
{
    if (!graphicsView || !previousImageButton || !nextImageButton)
        return;

    const ViewportPosition viewportPosition = getViewportPosition();
    const int contentTopInView = qBound(
            0,
            graphicsView
                    ->mapFrom(this,
                              QPoint(0, viewportPosition.widgetY + viewportPosition.obscuredHeight))
                    .y(),
            graphicsView->height());
    const int availableHeight = qMax(0, graphicsView->height() - contentTopInView);
    const int y = contentTopInView + qMax(0, (availableHeight - NavigationButtonSize) / 2);

    previousImageButton->setGeometry(NavigationButtonEdgeMargin, y, NavigationButtonSize,
                                     NavigationButtonSize);
    nextImageButton->setGeometry(graphicsView->width() - NavigationButtonEdgeMargin
                                         - NavigationButtonSize,
                                 y, NavigationButtonSize, NavigationButtonSize);
    previousImageButton->raise();
    nextImageButton->raise();
    syncNavigationButtonOverlays();
}

void MainWindow::syncNavigationButtonOverlay(QPushButton *button)
{
    if (!graphicsView || !button)
        return;

    const int index = button == previousImageButton ? 0 : button == nextImageButton ? 1 : -1;
    if (index < 0)
        return;

    const bool nativeOverlay = graphicsView->nativePresentation().usesNativeHDRNavigationOverlay();
    const bool requestedVisible =
            index == 0 ? previousImageButtonRequestedVisible : nextImageButtonRequestedVisible;
    if (!nativeOverlay) {
        if (requestedVisible && button->property("paintOpacity").toReal() > 0.001)
            button->show();
        button->update();
        return;
    }

    // Never leave an alien/raster QWidget above EDR pixels. Its transparent
    // corners resolve against Qt's SDR backing store instead of the sibling
    // CAMetalLayer. The shape-only overlay below is a CAMetalLayer sublayer.
    button->hide();
    const QPoint viewportOrigin =
            graphicsView->viewport()->mapFrom(graphicsView, button->geometry().topLeft());
    const QRectF viewportRect(viewportOrigin, button->size());
    const bool hovered = index == 0 ? previousImageButtonHovered : nextImageButtonHovered;
    graphicsView->nativePresentation().setHDRNavigationOverlay(
            index, viewportRect, button->property("paintOpacity").toReal(), index == 0, hovered,
            pressedNavigationButton == index, button->isEnabled());
}

void MainWindow::syncNavigationButtonOverlays()
{
    if (!graphicsView)
        return;
    if (!graphicsView->nativePresentation().usesNativeHDRNavigationOverlay()) {
        graphicsView->nativePresentation().clearHDRNavigationOverlays();
        syncNavigationButtonOverlay(previousImageButton);
        syncNavigationButtonOverlay(nextImageButton);
        return;
    }
    syncNavigationButtonOverlay(previousImageButton);
    syncNavigationButtonOverlay(nextImageButton);
}

void MainWindow::setNavigationButtonVisible(QPushButton *button, QPropertyAnimation *animation,
                                            const bool visible)
{
    if (!button || !animation)
        return;

    bool &requestedVisible = button == previousImageButton ? previousImageButtonRequestedVisible
                                                           : nextImageButtonRequestedVisible;
    button->setProperty("navigationRequestedVisible", visible);
    if (requestedVisible == visible) {
        if (graphicsView->nativePresentation().usesNativeHDRNavigationOverlay())
            button->hide();
        else if (visible && button->property("paintOpacity").toReal() > 0.001)
            button->show();
        syncNavigationButtonOverlay(button);
        return;
    }
    requestedVisible = visible;

    if (visible) {
        animation->stop();
        const bool nativeOverlay =
                graphicsView->nativePresentation().usesNativeHDRNavigationOverlay();
        if (!nativeOverlay && button->property("paintOpacity").toReal() <= 0.001)
            button->show();
        if (nativeOverlay)
            button->hide();
        button->raise();
        animation->setStartValue(button->property("paintOpacity").toReal());
        animation->setEndValue(1.0);
        animation->start();
        return;
    }

    animation->stop();
    animation->setStartValue(button->property("paintOpacity").toReal());
    animation->setEndValue(0.0);
    animation->start();
}

void MainWindow::hideNavigationButtonsImmediately()
{
    if (!previousImageButton || !nextImageButton)
        return;

    previousImageButtonAnimation->stop();
    nextImageButtonAnimation->stop();
    previousImageButtonRequestedVisible = false;
    nextImageButtonRequestedVisible = false;
    previousImageButtonHovered = false;
    nextImageButtonHovered = false;
    pressedNavigationButton = -1;
    previousImageButton->setProperty("paintOpacity", 0.0);
    nextImageButton->setProperty("paintOpacity", 0.0);
    previousImageButton->setProperty("navigationRequestedVisible", false);
    nextImageButton->setProperty("navigationRequestedVisible", false);
    previousImageButton->update();
    nextImageButton->update();
    previousImageButton->hide();
    nextImageButton->hide();
    if (graphicsView)
        graphicsView->nativePresentation().clearHDRNavigationOverlays();
}

void MainWindow::updateNavigationButtonVisibility(const QPoint &windowPosition)
{
    if (isComparing() || !areNavigationButtonsSupported(width()) || !getIsPixmapLoaded()
        || getCurrentFileDetails().folderFileInfoList.size() < 2) {
        hideNavigationButtonsImmediately();
        return;
    }

    updateNavigationButtonGeometry();
    const ViewportPosition viewportPosition = getViewportPosition();
    const int contentTop = viewportPosition.widgetY + viewportPosition.obscuredHeight;
    const QRect contentRect(0, contentTop, width(), qMax(0, height() - contentTop));
    const QRect previousWindowRect(
            graphicsView->mapTo(this, previousImageButton->geometry().topLeft()),
            previousImageButton->size());
    const QRect nextWindowRect(graphicsView->mapTo(this, nextImageButton->geometry().topLeft()),
                               nextImageButton->size());
    const int activationWidth = navigationEdgeWidth(width());
    const bool leftAvailable = graphicsView->hasPreviousFile();
    const bool rightAvailable = graphicsView->hasNextFile();
    const bool leftVisible = leftAvailable && contentRect.contains(windowPosition)
            && (windowPosition.x() < contentRect.left() + activationWidth
                || previousWindowRect.contains(windowPosition));
    const bool rightVisible = rightAvailable && contentRect.contains(windowPosition)
            && (windowPosition.x() >= contentRect.right() - activationWidth + 1
                || nextWindowRect.contains(windowPosition));

    setNavigationButtonVisible(previousImageButton, previousImageButtonAnimation, leftVisible);
    setNavigationButtonVisible(nextImageButton, nextImageButtonAnimation, rightVisible);
}

void MainWindow::contextMenuEvent(QContextMenuEvent *event)
{
    // Qt is configured to send this after the real right-button release. The
    // Cocoa bridge can therefore start menu tracking without manufacturing a
    // second down/up pair or leaving Qt's pointer state pressed.
    ensureContextMenu();
    event->accept();
    QVCocoaFunctions::showMenu(contextMenu);
}

QMenu *MainWindow::getContextMenuForTesting()
{
    ensureContextMenu();
    return contextMenu;
}

void MainWindow::ensureContextMenu()
{
    if (contextMenuInitialized)
        return;

    auto &actionManager = qvApp->getActionManager();

    contextMenu = new QVMenu(this);
    contextMenu->setProperty("isContextMenu", true);

    actionManager.addCloneOfAction(contextMenu, "open");
    actionManager.addCloneOfAction(contextMenu, "openurl");
    contextMenu->addMenu(actionManager.buildRecentsMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildOpenWithMenu(contextMenu));
    actionManager.addCloneOfAction(contextMenu, "openwithplaceholder");
    actionManager.addCloneOfAction(contextMenu, "opencontainingfolder");
    actionManager.addCloneOfAction(contextMenu, "showfileinfo");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "rename");
    actionManager.addCloneOfAction(contextMenu, "delete");
    contextMenu->addSeparator();
    actionManager.addCloneOfAction(contextMenu, "nextfile");
    actionManager.addCloneOfAction(contextMenu, "previousfile");
    contextMenu->addSeparator();
    contextMenu->addMenu(actionManager.buildViewMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildToolsMenu(contextMenu));
    contextMenu->addMenu(actionManager.buildHelpMenu(contextMenu));

    connect(contextMenu, &QMenu::triggered, this, [this](QAction *triggeredAction) {
        ActionManager::actionTriggered(triggeredAction, this);
    });

    contextMenuInitialized = true;
    // The menu may be created after a file has already loaded. Bring its
    // freshly cloned actions to the same state as the always-present window
    // actions before the first Cocoa menu tracking pass.
    syncMenuState();
}

void MainWindow::ensureInfoDialog()
{
    if (!info) {
        info = new QVInfoDialog(this);
        info->installEventFilter(this);
        connect(info, &QVInfoDialog::frameRequested, this, [this](int index) {
            if (isComparing())
                return;
            graphicsView->seekFrame(index);
            pauseChanged();
        });
        const auto &movie = graphicsView->getLoadedMovie();
        connect(&movie, &QVMovie::frameChanged, info, [this](int index) {
            const auto &loaded = graphicsView->getLoadedMovie();
            if (info->isVisible() && !isComparing() && !loaded.isTimed())
                info->setSequencePosition(index, loaded.frameCount());
        });
        info->setColorInfoProvider([this]() {
            const auto *view = activeImageView();
            return view->fileInfoColorInformation();
        });
        info->setZoomLevelProvider([this]() -> QString {
            const auto *activeView = activeImageView();
            if (!activeView->getCurrentFileDetails().isPixmapLoaded)
                return { };

            QLocale numberLocale;
            numberLocale.setNumberOptions(numberLocale.numberOptions()
                                          | QLocale::OmitGroupSeparator);
            const int decimals = zoomPercentDecimals(activeView->minimumViewZoom() * 100.0);
            return numberLocale.toString(activeView->getZoomLevel() * 100.0, 'f', decimals)
                    + numberLocale.percent();
        });
    }
}

void MainWindow::restoreImageFocusAfterInfo()
{
    const auto canRestore = [this]() {
        if (isClosing || qvApp->getIsApplicationQuitting() || !isVisible() || isMinimized()
            || qvApp->applicationState() != Qt::ApplicationActive || !info || info->isVisible())
            return false;
        const auto *active = QApplication::activeWindow();
        return !(active && active != this && active != info);
    };
    if (!canRestore())
        return;

    activateWindow();
    // Closing a modeless dialog need not deliver another WindowActivate if
    // Qt already considers its owner active. Reconcile the HDR state after
    // the focus handoff, using current eligibility rather than a saved flag.
    QTimer::singleShot(0, this, [this, canRestore]() {
        if (canRestore() && isActiveWindow() && graphicsView)
            graphicsView->nativePresentation().setHDRPresentationActive(true);
    });
}

void MainWindow::showEvent(QShowEvent *event)
{
    QTimer::singleShot(0, this, [this]() {
        QVCocoaFunctions::setFullSizeContentView(this, true);
        QVCocoaFunctions::setWindowTheme(qvApp->getSettingsManager().getEnum<Qv::Theme>("theme"),
                                         windowHandle());
        if (!isFullScreen()
            && QSettings().value(QStringLiteral("options/titlebarhidden"), false).toBool())
            setTitlebarHidden(true, false);
        QTimer::singleShot(0, this, [this]() {
            if (graphicsView)
                graphicsView->refreshVerticalScrollBarGeometry();
        });
    });

    if (mainMenuBar && !mainMenuBar->sizeHint().isEmpty()) {
        ui->fullscreenLabel->setMargin(0);
        ui->fullscreenLabel->setMinimumHeight(mainMenuBar->sizeHint().height());
    }

    syncCalculatedZoomMode();
    syncSortParameters();

    if (!sessionStateToLoad.isEmpty()) {
        QTimer::singleShot(0, this, [this]() {
            loadSessionState(sessionStateToLoad, false);
            sessionStateToLoad = { };
        });
    }

    qvApp->addToActiveWindows(this);

    QMainWindow::showEvent(event);
    clearTitlebarIcons();
    updateNavigationButtonGeometry();
    updateNavigationBoundaryHintGeometry();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    isClosing = true;
    histogram->shutdown();
    if (comparison) {
        comparison->cancelPending();
        comparison->cancelDividerDrag();
    }
    hideNavigationButtonsImmediately();

    // Keep the native style until destruction. Restyling a closing window
    // performs an unnecessary frame/layout transaction during quit.

    if (qvApp->getIsSessionStateSaveRequested())
        qvApp->addClosedWindowSessionState(getSessionState(), getLastActivatedTimestamp());

    QSettings settings;
    settings.setValue("geometry", saveGeometry());

    unregisterFromApplication();
    QMainWindow::closeEvent(event);
}

void MainWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::WindowStateChange) {
        const auto *changeEvent = static_cast<QWindowStateChangeEvent *>(event);
        if (windowState().testFlag(Qt::WindowFullScreen)
            != changeEvent->oldState().testFlag(Qt::WindowFullScreen))
            fullscreenChanged();
    } else if (event->type() == QEvent::PaletteChange
               || event->type() == QEvent::ApplicationPaletteChange) {
        // System Theme inherits the AppKit appearance. Recompute the
        // viewport and native titlebar immediately when macOS changes it.
        settingsUpdated();
    }

    QMainWindow::changeEvent(event);
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    updateTitlebarBubbleText();
    syncThumbnailActions();
    updateNavigationButtonGeometry();
    updateNavigationBoundaryHintGeometry();
    if (!areNavigationButtonsSupported(width()))
        hideNavigationButtonsImmediately();
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    static const bool sdrPerformanceLoggingEnabled =
            qEnvironmentVariableIsSet("FOVELLE_SDR_PERF_LOG");
    const bool logSDRPerformance =
            sdrPerformanceLoggingEnabled && !getCurrentFileDetails().isNativeHDRLoaded;
    QElapsedTimer paintTimer;
    if (logSDRPerformance)
        paintTimer.start();

    QPainter painter(this);

    const ViewportPosition viewportPos = getViewportPosition();
    const int adjustedViewportY = viewportPos.widgetY + viewportPos.obscuredHeight;
    const QRect headerRect = QRect(0, 0, width(), adjustedViewportY);
    const QRect viewportRect = rect().adjusted(0, adjustedViewportY, 0, 0);

    if (headerRect.isValid()) {
        painter.eraseRect(headerRect);
    }

    if (viewportRect.isValid()) {
        if (checkerboardBackground && getIsPixmapLoaded()) {
            const int gridSize = 16;
            const QColor darkColor = QColor(204, 204, 204);
            const QColor lightColor = QColorConstants::White;
            const int numHorizontalSquares = (viewportRect.width() + (gridSize - 1)) / gridSize;
            const int numVerticalSquares = (viewportRect.height() + (gridSize - 1)) / gridSize;
            for (int iY = 0; iY < numVerticalSquares; iY++) {
                for (int iX = 0; iX < numHorizontalSquares; iX++) {
                    const bool isDarkSquare = (iX % 2) != (iY % 2);
                    painter.fillRect(viewportRect.x() + (iX * gridSize),
                                     viewportRect.y() + (iY * gridSize), gridSize, gridSize,
                                     isDarkSquare ? darkColor : lightColor);
                }
            }
        } else {
            const QColor &backgroundColor = customBackgroundColor.isValid()
                    ? customBackgroundColor
                    : painter.background().color();
            // Both scrollbars can invalidate an L-shaped region on every
            // trackpad update. Keep the raster fill local to those strips.
            if (event->region().rectCount() == 2 && getCurrentFileDetails().isNativeSDRLoaded) {
                for (const auto &dirty : event->region())
                    painter.fillRect(viewportRect.intersected(dirty), backgroundColor);
            } else {
                painter.fillRect(viewportRect, backgroundColor);
            }

            if (getCurrentFileDetails().errorData.has_value()) {
                const QVImageCore::ErrorData &errorData = getCurrentFileDetails().errorData.value();
                const QString errorMessage =
                        tr("Error occurred opening\n%3\n%2 (Error %1)")
                                .arg(QString::number(errorData.errorNum), errorData.errorString,
                                     getCurrentFileDetails().fileInfo.fileName());
                painter.setFont(font());
                painter.setPen(Qv::getPerceivedBrightness(backgroundColor) > 0.5
                                       ? QColorConstants::Black
                                       : QColorConstants::White);
                painter.drawText(viewportRect, errorMessage, QTextOption(Qt::AlignCenter));
            }
        }
    }

    if (logSDRPerformance) {
        qint64 dirtyArea = 0;
        for (const QRect &rect : event->region())
            dirtyArea += static_cast<qint64>(rect.width()) * rect.height();
        const qint64 windowArea = static_cast<qint64>(width()) * height();
        qInfo().noquote() << "FOVELLE_SDR_WINDOW_PAINT"
                          << "duration_ms=" << paintTimer.nsecsElapsed() / 1000000.0
                          << "dirty_rects=" << event->region().rectCount()
                          << "dirty_area=" << dirtyArea << "window_area=" << windowArea
                          << "dirty_ratio="
                          << (windowArea > 0 ? static_cast<qreal>(dirtyArea) / windowArea : 0.0)
                          << "dpr=" << devicePixelRatioF();
    }
}

void MainWindow::fullscreenChanged()
{
    syncFullscreenAction();

    // The former "Show titlebar text in full screen" preference was removed;
    // fullscreen titlebar details are now always hidden.
    ui->fullscreenLabel->setVisible(false);

    updateMenuBarVisible();

    graphicsView->setCursorVisible(true);
}

void MainWindow::beginNativeFullScreenTransition()
{
    if (!isClosing) {
        for (auto *strip : { thumbnailStrip, frameThumbnailStrip })
            if (strip)
                strip->suppress(true);
        if (!isFullScreen() && !isMaximized() && !normalGeometryBeforeFullScreen.isValid())
            normalGeometryBeforeFullScreen = geometry();
        if (qEnvironmentVariableIsSet("FOVELLE_DIAGNOSTIC_LOG"))
            qInfo() << "FULLSCREEN_GEOMETRY_BEGIN" << windowState() << geometry()
                    << normalGeometryBeforeFullScreen;
        graphicsView->beginFullScreenPanPreservation();
        if (isComparing()) {
            comparison->cancelInput();
            comparison->cancelDividerDrag();
            comparison->candidateView()->beginFullScreenPanPreservation();
        }
    }
}

void MainWindow::endNativeFullScreenTransition()
{
    if (qEnvironmentVariableIsSet("FOVELLE_DIAGNOSTIC_LOG"))
        qInfo() << "FULLSCREEN_GEOMETRY_END" << windowState() << geometry()
                << normalGeometryBeforeFullScreen;
    // macOS 26 can restore an expanded-content window one titlebar taller.
    // Reconcile the normal geometry after native exit, while pan preservation
    // still covers the resize. Maximized windows retain AppKit's restoration.
    if (!isFullScreen() && normalGeometryBeforeFullScreen.isValid()) {
        const QRect geometryToRestore = normalGeometryBeforeFullScreen;
        normalGeometryBeforeFullScreen = QRect();
        if (!isClosing && geometry() != geometryToRestore)
            setGeometry(geometryToRestore);
    }
    graphicsView->endFullScreenPanPreservation();
    graphicsView->nativePresentation().synchronizeNativeImageGeometryForFullScreenTransition();
    if (isComparing()) {
        comparison->candidateView()->endFullScreenPanPreservation();
        comparison->scheduleLayout();
    }
    if (!isClosing)
        for (auto *strip : { thumbnailStrip, frameThumbnailStrip })
            if (strip)
                strip->suppress(isComparing());
}

void MainWindow::pauseChanged()
{
    const auto state = graphicsView->getLoadedMovie().state();
    const bool canPlay = getIsMovieLoaded() && state != QVMovie::Running;
    const QString label = !canPlay     ? tr("Pa&use")
            : state == QVMovie::Paused ? tr("Res&ume")
                                       : tr("Re&play");
    syncStatefulAction("pause", label,
                       canPlay ? Qv::MaterialIcon::PlayArrow : Qv::MaterialIcon::Pause);
}

void MainWindow::openFile(const QString &fileName, const QString &baseDir,
                          std::shared_ptr<void> sourceLifetime)
{
    leaveComparison();
    graphicsView->loadFile(fileName, baseDir, std::move(sourceLifetime));
    cancelSlideshow();
}

void MainWindow::settingsUpdated()
{
    auto &settingsManager = qvApp->getSettingsManager();

    buildWindowTitle();

    // theme
    const Qv::Theme theme = settingsManager.getEnum<Qv::Theme>("theme");
    customBackgroundColor = Qv::viewportBackgroundColor(QVCocoaFunctions::resolvedTheme(theme));

    // checkerboardbackground
    checkerboardBackground = settingsManager.getBoolean("checkerboardbackground");

    // The application theme is installed by QVApplication before this
    // window exists. Avoid promoting the hidden window to a native Cocoa peer
    // during construction; showEvent applies the titlebar state once the peer
    // is needed, and visible windows still update immediately on preference
    // changes.
    if (isVisible())
        QVCocoaFunctions::setWindowTheme(theme, windowHandle());

    // slideshow timer
    const int slideshowInterval = qRound(settingsManager.getDouble("slideshowtimer") * 1000);
    if (slideshowTimer->interval() != slideshowInterval)
        slideshowTimer->setInterval(slideshowInterval);
    syncFileNavigationActions();

    // The former "Show titlebar text in full screen" preference was removed;
    // fullscreen titlebar details are now always hidden.
    ui->fullscreenLabel->setVisible(false);

    updateMenuBarVisible();

    updateNavigationButtonGeometry();
    if (navigationBoundaryHint) {
        static_cast<NavigationBoundaryHint *>(navigationBoundaryHint)
                ->setAppearance(QVCocoaFunctions::resolvedTheme(theme));
        updateNavigationBoundaryHintGeometry();
    }

    for (auto *strip : { thumbnailStrip, frameThumbnailStrip }) {
        if (strip) {
            strip->setTheme(theme);
            strip->refresh();
        }
    }

    // repaint in case background color changed
    update();
}

void MainWindow::shortcutsUpdated()
{
    // Esc always exits fullscreen or closes this window.
    escShortcut->setKey(Qt::Key_Escape);
}

void MainWindow::openRecent(int i)
{
    auto &actions = qvApp->getActionManager();
    const QString filePath = actions.getRecentsList().value(i).filePath;
    if (filePath.isEmpty())
        return;
    leaveComparison();
    graphicsView->loadFile(filePath);
    actions.auditMissingRecents(filePath);
    cancelSlideshow();
}

void MainWindow::fileChanged(const bool isRestoringState)
{
    if (getIsPixmapLoaded())
        ensureImageNavigation();
    hideNavigationBoundaryHint();
    disableActions();

    if (info && info->isVisible())
        refreshProperties();
    buildWindowTitle();
    clearTitlebarIcons();
    hideNavigationButtonsImmediately();
    if (!isRestoringState)
        setWindowSize();
    pauseChanged();

    // full repaint to handle error message
    update();
    updateNavigationButtonGeometry();
    QTimer::singleShot(
            0, this, [this]() { updateNavigationButtonVisibility(mapFromGlobal(QCursor::pos())); });
}

void MainWindow::zoomLevelChanged()
{
    if (!zoomTitlebarUpdateTimer->isActive())
        zoomTitlebarUpdateTimer->start();
}

void MainWindow::syncCalculatedZoomMode()
{
    const bool isFillWindow =
            activeImageView()->getCalculatedZoomMode() == Qv::CalculatedZoomMode::FillWindow;
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction("fillwindow", this))
        action->setChecked(isFillWindow);
}

void MainWindow::syncSortParameters()
{
    const Qv::SortMode mode = graphicsView->getSortMode();
    const bool descending = graphicsView->getSortDescending();
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction(
                 "sortmode" + QString::number(static_cast<int>(mode)), this))
        action->setChecked(true);
    for (const auto &action : qvApp->getActionManager().getAllClonesOfAction(
                 "sortdirection" + QString::number(static_cast<int>(descending)), this))
        action->setChecked(true);
    buildWindowTitle();
}

void MainWindow::focusThumbnails()
{
    if (!isComparing() && thumbnailStrip)
        QTimer::singleShot(0, thumbnailStrip, &QVThumbnailStrip::focusStrip);
}

void MainWindow::focusFrameThumbnails()
{
    if (!isComparing() && frameThumbnailStrip)
        QTimer::singleShot(0, frameThumbnailStrip, &QVThumbnailStrip::focusStrip);
}

void MainWindow::syncThumbnailActions()
{
    auto &actions = qvApp->getActionManager();
    const auto sync = [this, &actions](const char *key, QVThumbnailStrip *strip) {
        const bool enabled = strip && !isComparing() && strip->canOfferFocus();
        for (auto *action : actions.getAllClonesOfAction(QLatin1String(key), this))
            action->setEnabled(enabled);
    };
    sync("focusthumbnails", thumbnailStrip);
    sync("focusframethumbnails", frameThumbnailStrip);
}

void MainWindow::syncFileNavigationActions()
{
    const auto &core = graphicsView->thumbnailImageCore();
    const auto count = getCurrentFileDetails().folderFileInfoList.size();
    const int index = core.navigationIndex();
    const bool available = !isComparing() && core.canNavigateFiles();
    auto &actions = qvApp->getActionManager();
    const auto setEnabled = [this, &actions](const char *key, bool enabled) {
        for (auto *action : actions.getAllClonesOfAction(QLatin1String(key), this))
            action->setEnabled(enabled);
    };
    setEnabled("firstfile", available && index != 0);
    setEnabled("previousfile", available);
    setEnabled("nextfile", available);
    setEnabled("lastfile", available && index != count - 1);
    setEnabled("randomfile", available && (count > 1 || index < 0));
    const bool canStartSlideshow = available && getIsPixmapLoaded() && hasSlideshowTarget();
    setEnabled("slideshow", slideshowTimer && (slideshowTimer->isActive() || canStartSlideshow));
}

void MainWindow::disableActions()
{
    syncThumbnailActions();
    const auto &actionLibrary = qvApp->getActionManager().getActionLibrary();
    for (const auto &action : actionLibrary) {
        const auto &data = action->data().toStringList();
        const auto &clonesOfAction =
                qvApp->getActionManager().getAllClonesOfAction(data.first(), this);

        // Enable this window's actions when a file is loaded
        if (data.last().contains("disable")) {
            for (const auto &clone : clonesOfAction) {
                const auto &cloneData = clone->data().toStringList();
                if (cloneData.last() == "disable") {
                    clone->setEnabled(getIsPixmapLoaded());
                } else if (cloneData.last() == "conversiondisable") {
                    clone->setEnabled(canConvertImage());
                } else if (cloneData.last() == "gifdisable") {
                    const auto &key = cloneData.first();
                    const auto &movie = graphicsView->getLoadedMovie();
                    const bool needsTimeline = key == "pause" || key.endsWith("speed");
                    const bool pages = getCurrentFileDetails().imageCount > 1
                            && (key == "nextframe" || key == "previousframe");
                    const bool speedAvailable =
                            (key != "decreasespeed" || movie.speed() > Qv::MinimumAnimationSpeed)
                            && (key != "increasespeed"
                                || movie.speed() < Qv::MaximumAnimationSpeed);
                    if (key == "nextframe")
                        clone->setText(pages ? tr("Next Image in File") : action->text());
                    else if (key == "previousframe")
                        clone->setText(pages ? tr("Previous Image in File") : action->text());
                    clone->setEnabled(
                            !isComparing()
                            && (pages
                                || (getIsMovieLoaded() && (!needsTimeline || movie.isTimed())
                                    && speedAvailable)));
                } else if (cloneData.last() == "undodisable") {
                    clone->setEnabled(!lastDeletedFiles.isEmpty()
                                      && !lastDeletedFiles.top().pathInTrash.isEmpty());
                } else if (cloneData.last() == "windowdisable") {
                    clone->setEnabled(true);
                }
            }
        }
    }
    syncFileNavigationActions();

    auto &actions = qvApp->getActionManager();
    const bool comparing = isComparing();
    const auto setAction = [this, &actions](const QString &key, bool enabled,
                                            bool checked = false) {
        for (auto *clone : actions.getAllClonesOfAction(key, this)) {
            clone->setEnabled(enabled);
            if (clone->isCheckable())
                clone->setChecked(checked);
        }
    };
    setAction("compare", comparison && (comparing || comparison->canStart()), comparing);
    setAction("comparezoom", comparing, comparing && comparison->syncZoom());
    setAction("comparepan", comparing, comparing && comparison->syncPan());
    setAction("compareswap", comparing && comparison->canSwap());

    const auto &activeDetails = activeImageView()->getCurrentFileDetails();
    const bool activeHasPath = !activeDetails.fileInfo.filePath().isEmpty();
    const bool hasFile = getIsPixmapLoaded() && getCurrentFileDetails().sourceIsFile;
    setAction("copy", activeDetails.isPixmapLoaded);
    setAction("opencontainingfolder", activeDetails.isPixmapLoaded && activeHasPath);
    setAction("reloadfile", activeHasPath);
    setAction("paste", !comparing);
    for (const auto &key : { "rename", "delete", "deletepermanent" })
        setAction(key, hasFile && !comparing);
    if (comparing) {
        static const QStringList singleImageActions{ "undo",          "rotateright",
                                                     "rotateleft",    "mirror",
                                                     "flip",          "resettransformation",
                                                     "matchimagesize" };
        for (const auto &key : singleImageActions)
            for (auto *clone : actions.getAllClonesOfAction(key, this))
                clone->setEnabled(false);
        for (const auto &key :
             { "zoomin", "zoomout", "zoomcustom", "togglefitand100", "fillwindow" })
            for (auto *clone : actions.getAllClonesOfAction(key, this))
                clone->setEnabled(activeDetails.isPixmapLoaded);
    }

    if (!openWithPopulatedFilePath.isEmpty()
        && openWithPopulatedFilePath != activeDetails.fileInfo.absoluteFilePath()) {
        openWithPopulatedFilePath.clear();
        populateOpenWithMenu({ });
    }
    const bool canOpenWith = activeDetails.isPixmapLoaded && activeDetails.sourceIsFile;
    const auto &openWithMenus = actions.getAllClonesOfMenu("openwith", this);
    for (const auto &menu : openWithMenus) {
        menu->setEnabled(canOpenWith);
        menu->menuAction()->setVisible(canOpenWith);
    }

    const auto &openWithPlaceholderActions =
            qvApp->getActionManager().getAllClonesOfAction("openwithplaceholder", this);
    for (const auto &action : openWithPlaceholderActions) {
        action->setVisible(!canOpenWith);
    }
}

void MainWindow::requestPopulateOpenWithMenu()
{
    if (isClosing || backgroundWorkShutDown)
        return;

    if (openWithTicket) {
        openWithPopulationPending = true;
        return;
    }

    const auto *view = activeImageView();
    const QString filePath = view->getCurrentFileDetails().fileInfo.absoluteFilePath();
    if (filePath.isEmpty() || filePath == openWithPopulatedFilePath)
        return;

    const QPointer<MainWindow> owner(this);
    const auto sourceLifetime = view->getSourceLifetime();
    openWithTicket = QvAsync::run(
            *this, // The worker must never dereference a window, including during shutdown.
            [filePath, sourceLifetime,
             provider = openWithItemProvider]() -> QList<OpenWith::OpenWithItem> {
                Q_UNUSED(sourceLifetime);
                return provider(filePath);
            },
            [owner, filePath](QList<OpenWith::OpenWithItem> items) {
                // QvAsync delivers on the GUI thread; owner checks and GUI access
                // therefore cannot race with window destruction.
                if (!owner || owner->backgroundWorkShutDown)
                    return;
                owner->openWithTicket.reset();
                const auto &active = owner->activeImageView()->getCurrentFileDetails();
                if (!owner->isClosing && filePath == active.fileInfo.absoluteFilePath()) {
                    owner->populateOpenWithMenu(items);
                    owner->openWithPopulatedFilePath = filePath;
                }
                if (owner->openWithPopulationPending && !owner->isClosing) {
                    owner->openWithPopulationPending = false;
                    QTimer::singleShot(0, owner.data(), &MainWindow::requestPopulateOpenWithMenu);
                }
            });
}

void MainWindow::populateOpenWithMenu(const QList<OpenWith::OpenWithItem> &openWithItems)
{
    for (int i = 0; i < qvApp->getActionManager().getOpenWithMaxLength(); i++) {
        const auto clonedActions = qvApp->getActionManager().getAllClonesOfAction(
                "openwith" + QString::number(i), this);
        for (const auto &action : clonedActions) {
            // If we are within the bounds of the open with list
            if (i < openWithItems.length()) {
                auto openWithItem = openWithItems.value(i);

                action->setVisible(true);
                action->setIconVisibleInMenu(
                        false); // Hide icon temporarily to speed up updates in certain cases
                action->setText(openWithItem.name);
                if (qvApp->getShowSubmenuIcons()) {
                    if (!openWithItem.iconName.isEmpty())
                        action->setIcon(QIcon::fromTheme(openWithItem.iconName));
                    else
                        action->setIcon(openWithItem.icon);
                }
                auto data = action->data().toList();
                data.replace(1, QVariant::fromValue(openWithItem));
                action->setData(data);
                if (qvApp->getShowSubmenuIcons())
                    action->setIconVisibleInMenu(true);
            } else {
                action->setVisible(false);
            }
        }
    }
}

void MainWindow::refreshProperties()
{
    ensureInfoDialog();
    const auto *view = activeImageView();
    const auto &fileDetails = view->getCurrentFileDetails();
    const auto &movie = view->getLoadedMovie();
    const int frames = fileDetails.isMovieLoaded ? movie.frameCount() : 0;
    const int count = fileDetails.imageCount > 1 ? fileDetails.imageCount
            : movie.isTimed()                    ? 0
                                                 : frames;
    const int index =
            fileDetails.imageCount > 1 ? fileDetails.imageIndex : movie.currentFrameNumber();
    info->setSequencePosition(index, isComparing() ? 0 : count);
    info->setInfo(fileDetails.fileInfo, fileDetails.dimensions.source, frames,
                  fileDetails.cameraModel);
}

void MainWindow::buildWindowTitle()
{
    QString newString = "Fovelle";
    const auto &fileDetails = getCurrentFileDetails();
    if (fileDetails.sourceIsFile) {
        const bool hasError = fileDetails.errorData.has_value();
        auto getFileName = [&]() { return fileDetails.fileInfo.fileName(); };
        auto getZoomLevel = [&]() {
            QLocale numberLocale;
            numberLocale.setNumberOptions(numberLocale.numberOptions()
                                          | QLocale::OmitGroupSeparator);
            return numberLocale.toString((hasError ? 1.0 : graphicsView->getZoomLevel()) * 100.0,
                                         'f', 1)
                    + numberLocale.percent();
        };
        auto getImageIndex = [&]() { return QString::number(fileDetails.loadedIndexInFolder + 1); };
        auto getImageCount = [&]() {
            return QString::number(fileDetails.folderFileInfoList.count());
        };
        auto getImageWidth = [&]() {
            return fileDetails.dimensions.source.isEmpty()
                    ? QStringLiteral("?")
                    : QString::number(fileDetails.dimensions.source.width());
        };
        auto getImageHeight = [&]() {
            return fileDetails.dimensions.source.isEmpty()
                    ? QStringLiteral("?")
                    : QString::number(fileDetails.dimensions.source.height());
        };
        auto getFileSize = [&]() {
            return QVInfoDialog::formatBytes(hasError ? 0 : fileDetails.sourceFileSize);
        };
        switch (qvApp->getSettingsManager().getEnum<Qv::TitleBarText>("titlebarmode")) {
        case Qv::TitleBarText::Minimal: {
            newString = getFileName();
            break;
        }
        case Qv::TitleBarText::Practical: {
            newString = getFileName();
            break;
        }
        case Qv::TitleBarText::Verbose: {
            newString = getFileName() + " - " + getImageWidth() + "x" + getImageHeight() + " - "
                    + getFileSize() + " - " + getZoomLevel();
            break;
        }
        case Qv::TitleBarText::Custom: {
            newString = "";
            const QString customText = qvApp->getSettingsManager().getString("customtitlebartext");
            for (int i = 0; i < customText.length(); i++) {
                const QChar c = customText.at(i);
                if (c == '%') {
                    i++;
                    if (i >= customText.length())
                        break;
                    const QChar n = customText.at(i);
                    if (n == 'n')
                        newString += getFileName();
                    else if (n == 'z')
                        newString += getZoomLevel();
                    else if (n == 'i')
                        newString += getImageIndex();
                    else if (n == 'c')
                        newString += getImageCount();
                    else if (n == 'w')
                        newString += getImageWidth();
                    else if (n == 'h')
                        newString += getImageHeight();
                    else if (n == 's')
                        newString += getFileSize();
                    else
                        newString += n;
                } else
                    newString += c;
            }
            break;
        }
        default:
            break;
        }
        if (fileDetails.imageCount > 1)
            newString += tr(" — Image %1 of %2")
                                 .arg(fileDetails.imageIndex + 1)
                                 .arg(fileDetails.imageCount);
        QString ordinal;
        if (graphicsView->thumbnailImageCore().getSourceLifetime() && fileDetails.isPixmapLoaded)
            ordinal = QStringLiteral("1/1");
        else if (fileDetails.loadedIndexInFolder >= 0
                 && fileDetails.loadedIndexInFolder < fileDetails.folderFileInfoList.size())
            ordinal = getImageIndex() + QLatin1Char('/') + getImageCount();
        if (!ordinal.isEmpty()) {
            const QString suffix = QStringLiteral(" - ") + ordinal;
            if (!newString.endsWith(suffix))
                newString += suffix;
        }
    }

    const bool titleChanged = newString != windowTitle();
    setWindowTitle(newString);

    // Update fullscreen label to titlebar text as well
    ui->fullscreenLabel->setText(newString);

    if (titleChanged)
        revealTitlebarBubble();
}

void MainWindow::clearTitlebarIcons()
{
    if (auto *handle = windowHandle()) {
        // QWindow::setFilePath() maps to NSWindow.representedURL on macOS and
        // causes AppKit to display a document proxy icon in the titlebar.
        handle->setIcon(QIcon());
        handle->setFilePath(QString());
    }
}

void MainWindow::updateMenuBarVisible()
{
    if (mainMenuBar)
        mainMenuBar->setVisible(true);
}

void MainWindow::updateTitlebarBubbleText()
{
    const int horizontalMargin = titlebarBubble->pos().x() * 2;
    const int horizontalPadding =
            titlebarBubble->contentsMargins().left() + titlebarBubble->contentsMargins().right();
    const int availableTextWidth =
            qMax(graphicsView->width() - horizontalMargin - horizontalPadding, 0);
    titlebarBubble->setText(titlebarBubble->fontMetrics().elidedText(windowTitle(), Qt::ElideRight,
                                                                     availableTextWidth));
    titlebarBubble->adjustSize();
}

void MainWindow::revealTitlebarBubble()
{
    titlebarBubbleHideTimer->stop();
    titlebarBubbleHideAnimation->stop();

    const bool shouldShow =
            !windowTitle().isEmpty() && !slideshowTimer->isActive() && getTitlebarHidden();
    if (!shouldShow) {
        titlebarBubble->hide();
        return;
    }

    updateTitlebarBubbleText();
    titlebarBubbleOpacityEffect->setOpacity(titlebarBubbleHideAnimation->startValue().toDouble());
    titlebarBubble->show();
    titlebarBubbleHideTimer->start();
}

bool MainWindow::getWindowOnTop() const
{
    const QWindow *winHandle = windowHandle();
    return winHandle && winHandle->flags().testFlag(Qt::WindowStaysOnTopHint);
}

bool MainWindow::getTitlebarHidden() const
{
    if (!windowHandle())
        return false;

    return QVCocoaFunctions::getTitlebarHidden(this);
}

void MainWindow::setTitlebarHidden(const bool shouldHide, const bool persistPreference)
{
    if (!windowHandle())
        return;

    const auto customizeWindowFlags = [this](const Qt::WindowFlags flagsToChange, const bool on) {
        Qv::alterWindowFlags(this, [&](Qt::WindowFlags f) {
            return (on ? (f | flagsToChange) : (f & ~flagsToChange)) | Qt::CustomizeWindowHint;
        });
    };

    QVCocoaFunctions::setTitlebarHidden(this, shouldHide);
    customizeWindowFlags(Qt::WindowCloseButtonHint | Qt::WindowMinMaxButtonsHint
                                 | Qt::WindowFullscreenButtonHint,
                         !shouldHide);

    if (persistPreference) {
        QSettings settings;
        settings.setValue(QStringLiteral("options/titlebarhidden"), shouldHide);
        settings.sync();
    }

    syncTitlebarAction();

    clearTitlebarIcons();
    updateMenuBarVisible();
    revealTitlebarBubble();
    update();
    graphicsView->fitOrConstrainImage();
    updateNavigationButtonGeometry();
}

void MainWindow::setWindowSize(const bool isReapplying, const bool isExplicitRequest)
{
    if (!getIsPixmapLoaded())
        return;

    // check if the program is configured to resize the window
    const auto windowResizeMode =
            qvApp->getSettingsManager().getEnum<Qv::WindowResizeMode>("windowresizemode");
    const bool shouldResize = isExplicitRequest
            || windowResizeMode == Qv::WindowResizeMode::WhenOpeningImages
            || (windowResizeMode == Qv::WindowResizeMode::WhenLaunching && justLaunchedWithImage);
    if (!shouldResize)
        return;

    justLaunchedWithImage = false;

    // check if window is maximized or fullscreened
    if (windowState().testFlag(Qt::WindowMaximized) || windowState().testFlag(Qt::WindowFullScreen))
        return;

    const qreal minWindowResizedPercentage =
            qvApp->getSettingsManager().getInteger("minwindowresizedpercentage") / 100.0;
    const qreal maxWindowResizedPercentage =
            qvApp->getSettingsManager().getInteger("maxwindowresizedpercentage") / 100.0;

    // Try to grab the current screen
    QScreen *currentScreen = screenContaining(frameGeometry());
    // If completely offscreen, use first screen as fallback
    if (!currentScreen)
        currentScreen = QGuiApplication::screens().at(0);

    QSize extraWidgetsSize{ 0, 0 };

    if (mainMenuBar && mainMenuBar->isVisible())
        extraWidgetsSize.rheight() += mainMenuBar->height();

    const int titlebarOverlap = getTitlebarOverlap();
    if (titlebarOverlap != 0)
        extraWidgetsSize.rheight() += titlebarOverlap;

    const QSize windowFrameSize = frameGeometry().size() - geometry().size();
    const QSize hardLimitSize = currentScreen->availableSize() - windowFrameSize - extraWidgetsSize;
    const QSize screenSize = currentScreen->size();
    const QSize minWindowSize = (screenSize * minWindowResizedPercentage).boundedTo(hardLimitSize);
    const QSize maxWindowSize =
            (screenSize * qMax(maxWindowResizedPercentage, minWindowResizedPercentage))
                    .boundedTo(hardLimitSize);
    const bool isZoomFixed = (!graphicsView->getNavigationResetsZoom() || isReapplying)
            && !graphicsView->getCalculatedZoomMode().has_value();
    const QSizeF imageSize = graphicsView->getEffectiveOriginalSize()
            * (isZoomFixed ? graphicsView->getZoomLevel() : 1.0);
    const int fitOverscan = graphicsView->getFitOverscan();
    const QSize fitOverscanSize = QSize(fitOverscan * 2, fitOverscan * 2);
    const LogicalPixelFitter fitter = graphicsView->getPixelFitter();
    const bool enforceMinSizeBothDimensions = false;

    QSize targetSize = fitter.snapSize(imageSize) - fitOverscanSize;

    const bool limitToMin = targetSize.width() < minWindowSize.width()
            && targetSize.height() < minWindowSize.height();
    const bool limitToMax = targetSize.width() > maxWindowSize.width()
            || targetSize.height() > maxWindowSize.height();
    if (limitToMin || limitToMax) {
        const QSizeF enforcedSize =
                fitter.unsnapSize(limitToMin ? minWindowSize : maxWindowSize) + fitOverscanSize;
        const qreal fitRatio = qMin(enforcedSize.width() / imageSize.width(),
                                    enforcedSize.height() / imageSize.height());
        targetSize = fitter.snapSize(imageSize * fitRatio) - fitOverscanSize;
    }

    if (enforceMinSizeBothDimensions)
        targetSize = targetSize.expandedTo(minWindowSize);

    const bool recenterImage = isZoomFixed && geometry().size() != targetSize + extraWidgetsSize;

    const auto afterMatchingSizeMode =
            qvApp->getSettingsManager().getEnum<Qv::AfterMatchingSize>("aftermatchingsizemode");
    const QPoint referenceCenter = afterMatchingSizeMode == Qv::AfterMatchingSize::CenterOnPrevious
            ? geometry().center()
            : afterMatchingSizeMode == Qv::AfterMatchingSize::CenterOnScreen
            ? currentScreen->availableGeometry().center()
            : QPoint();

    // Resize window first, reposition later
    // This is smoother than a single geometry set for some reason
    resize(targetSize + extraWidgetsSize);
    QRect newRect = geometry();

    if (afterMatchingSizeMode != Qv::AfterMatchingSize::AvoidRepositioning)
        newRect.moveCenter(referenceCenter);

    // Ensure titlebar is not above or below the available screen area
    const QRect availableScreenRect = currentScreen->availableGeometry();
    const int topFrameHeight = geometry().top() - frameGeometry().top();
    const int windowMinY = availableScreenRect.top() + topFrameHeight;
    const int windowMaxY =
            availableScreenRect.top() + availableScreenRect.height() - titlebarOverlap;
    if (newRect.top() < windowMinY)
        newRect.moveTop(windowMinY);
    if (newRect.top() > windowMaxY)
        newRect.moveTop(windowMaxY);

    // Reposition window
    setGeometry(newRect);

    if (recenterImage)
        graphicsView->centerImage();
}

// Initially copied from Qt source code (QGuiApplication::screenAt) and then customized
QScreen *MainWindow::screenContaining(const QRect &rect)
{
    QScreen *bestScreen = nullptr;
    int bestScreenArea = 0;
    QVarLengthArray<const QScreen *, 8> visitedScreens;
    const auto screens = QGuiApplication::screens();
    for (const QScreen *screen : screens) {
        if (visitedScreens.contains(screen))
            continue;
        // The virtual siblings include the screen itself, so iterate directly
        const auto siblings = screen->virtualSiblings();
        for (QScreen *sibling : siblings) {
            const QRect intersect = sibling->geometry().intersected(rect);
            const int area = intersect.width() * intersect.height();
            if (area > bestScreenArea) {
                bestScreen = sibling;
                bestScreenArea = area;
            }
            visitedScreens.append(sibling);
        }
    }
    return bestScreen;
}

const QJsonObject MainWindow::getSessionState() const
{
    WindowSession::State state;
    state.geometry = saveGeometry();
    state.windowOnTop = getWindowOnTop();
    state.titlebarHidden = getTitlebarHidden();
    if (getIsPixmapLoaded() && !graphicsView->getSourceLifetime()) {
        const auto &details = getCurrentFileDetails();
        state.path = details.fileInfo.absoluteFilePath();
        if (details.folderFileInfoList.getIsRecursive())
            state.baseDir = details.folderFileInfoList.getBaseDir();
    }
    state.graphicsView =
            isComparing() ? comparison->originalSession() : graphicsView->getSessionState();
    return WindowSession::encode(state);
}

void MainWindow::loadSessionState(const QJsonObject &json, const bool isInitialPhase)
{
    const auto state = WindowSession::decode(json);
    if (isInitialPhase) {
        restoreGeometry(state.geometry);
        graphicsView->loadSessionState(state.graphicsView);
        return;
    }

    if (state.windowOnTop != getWindowOnTop())
        toggleWindowOnTop();
    if (state.titlebarHidden != getTitlebarHidden())
        toggleTitlebarHidden();
    if (!state.path.isEmpty()) {
        graphicsView->setLoadIsFromSessionRestore(true);
        openFile(state.path, state.baseDir);
    }
}

void MainWindow::setJustLaunchedWithImage(bool value)
{
    justLaunchedWithImage = value;
}

void MainWindow::openUrl(const QUrl &url)
{
    if (backgroundWorkShutDown)
        return;
    if (!UrlDownload::isSupportedUrl(url)) {
        NativeDialogs::showMessage(QMessageBox::Warning,
                                   tr("Enter a valid HTTP or HTTPS image URL."), { },
                                   QMessageBox::Ok, this);
        return;
    }
    if (activeDownload)
        activeDownload->cancel();

    auto *download = new UrlDownload(this);
    auto *progressDialog =
            new QProgressDialog(tr("Downloading image..."), tr("Cancel"), 0, 0, this);
    progressDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    progressDialog->setAutoClose(false);
    progressDialog->setAutoReset(false);
    progressDialog->setWindowTitle(tr("Open URL..."));
    NativeDialogs::applyTheme(progressDialog);
    activeDownload = download;
    const auto cleanup = [this, download, progressDialog] {
        if (activeDownload == download)
            activeDownload = nullptr;
        progressDialog->close();
        progressDialog->deleteLater();
        download->deleteLater();
    };
    connect(progressDialog, &QProgressDialog::canceled, download, &UrlDownload::cancel);
    connect(download, &UrlDownload::progress, progressDialog,
            [progressDialog](qint64 received, qint64 total) {
                if (total > 0) {
                    progressDialog->setRange(0, 100);
                    progressDialog->setValue(
                            int(qBound(0.0, 100.0 * double(received) / double(total), 100.0)));
                } else {
                    progressDialog->setRange(0, 0);
                }
            });
    connect(download, &UrlDownload::succeeded, this,
            [this, cleanup](const UrlDownload::Artifact &artifact) {
                if (!backgroundWorkShutDown)
                    openFile(artifact.path, { }, artifact.directory);
                cleanup();
            });
    connect(download, &UrlDownload::failed, this, [this, cleanup](const QString &message) {
        cleanup();
        if (!backgroundWorkShutDown)
            NativeDialogs::showMessage(QMessageBox::Critical, tr("Error: %1").arg(message), { },
                                       QMessageBox::Ok, this);
    });
    connect(download, &UrlDownload::canceled, this, cleanup);
    progressDialog->open();
    download->start(url);
}

void MainWindow::pickUrl()
{
    auto inputDialog = new QInputDialog(this);
    inputDialog->setWindowTitle(tr("Open URL..."));
    inputDialog->setLabelText(tr("URL of a supported image file:"));
    inputDialog->resize(350, inputDialog->height());
    inputDialog->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    NativeDialogs::applyTheme(inputDialog);
    connect(inputDialog, &QInputDialog::finished, this, [inputDialog, this](int result) {
        if (result) {
            const auto url = QUrl(inputDialog->textValue().trimmed());
            openUrl(url);
        }
        inputDialog->deleteLater();
    });
    inputDialog->open();
}

void MainWindow::reloadFile()
{
    auto *view = activeImageView();
    if (view == graphicsView)
        view->reloadFile();
    else if (const auto path = view->getCurrentFileDetails().fileInfo.absoluteFilePath();
             !path.isEmpty())
        comparison->selectFile(path);
}

void MainWindow::openWith(const OpenWith::OpenWithItem &openWithItem)
{
    OpenWith::openWith(activeImageView()->getCurrentFileDetails().fileInfo.absoluteFilePath(),
                       openWithItem);
}

void MainWindow::openWithOther()
{
    const auto *view = activeImageView();
    OpenWith::showOpenWithDialog(this, view->getCurrentFileDetails().fileInfo.absoluteFilePath(),
                                 view->getSourceLifetime());
}

void MainWindow::openContainingFolder()
{
    const auto *view = activeImageView();
    const auto &details = view->getCurrentFileDetails();
    if (!details.isPixmapLoaded || details.fileInfo.filePath().isEmpty())
        return;

    const auto selectedFile = details.fileInfo;
    auto *process = new QProcess(this);
    const auto showError = [this, selectedFile]() {
        if (isClosing)
            return;
        NativeDialogs::showMessage(QMessageBox::Warning,
                                   tr("Could not show %1 in Finder.").arg(selectedFile.fileName()),
                                   { }, QMessageBox::Ok, this);
    };
    connect(process, &QProcess::errorOccurred, this,
            [process, showError](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    process->deleteLater();
                    showError();
                }
            });
    connect(process, &QProcess::finished, this,
            [process, showError, sourceLifetime = view->getSourceLifetime()](
                    int exitCode, QProcess::ExitStatus status) {
                Q_UNUSED(sourceLifetime);
                process->deleteLater();
                if (exitCode != 0 || status != QProcess::NormalExit)
                    showError();
            });
    process->start(QStringLiteral("/usr/bin/open"),
                   { QStringLiteral("-R"), selectedFile.absoluteFilePath() });
}

void MainWindow::showFileInfo()
{
    ensureInfoDialog();
    refreshProperties();
    info->show();
    info->raise();
    info->activateWindow();
}

void MainWindow::askDeleteFile(bool permanent)
{
    if (!permanent && !qvApp->getSettingsManager().getBoolean("askdelete")) {
        deleteFile(permanent);
        return;
    }

    const QFileInfo &fileInfo = getCurrentFileDetails().fileInfo;
    const QString fileName = getCurrentFileDetails().fileInfo.fileName();
    const auto target = FileOperations::captureDeleteTarget(fileInfo.absoluteFilePath());

    if (!target) {
        NativeDialogs::showMessage(QMessageBox::Critical, tr("Can't delete %1.").arg(fileName), { },
                                   QMessageBox::Ok, this);
        return;
    }

    if (permanent && !fileInfo.isWritable()) {
        NativeDialogs::showMessage(
                QMessageBox::Critical,
                tr("Can't delete %1:\nNo write permission or file is read-only.").arg(fileName),
                { }, QMessageBox::Ok, this);
        return;
    }

    QString messageText;
    if (permanent) {
        messageText = tr("Are you sure you want to permanently delete %1? This can't be undone.")
                              .arg(fileName);
    } else {
        messageText = tr("Are you sure you want to move %1 to the Trash?").arg(fileName);
    }

    auto *msgBox = NativeDialogs::createMessageBox(QMessageBox::Question, messageText, { },
                                                   QMessageBox::Yes | QMessageBox::No, this);

    const auto sourceLifetime = graphicsView->getSourceLifetime();
    connect(msgBox, &QMessageBox::finished, this,
            [this, target, permanent, sourceLifetime](int result) {
                if (result == QMessageBox::Yes)
                    deleteTarget(*target, permanent, sourceLifetime);
            });

    msgBox->show();
}

void MainWindow::deleteFile(bool permanent)
{
    const auto target = FileOperations::captureDeleteTarget(
            getCurrentFileDetails().fileInfo.absoluteFilePath());
    if (target)
        deleteTarget(*target, permanent);
}

void MainWindow::deleteTarget(const DeleteTarget &target, bool permanent,
                              std::shared_ptr<void> sourceLifetime)
{
    const QString filePath = target.path;
    const QString fileName = QFileInfo(filePath).fileName();
    if (!FileOperations::matches(target)) {
        NativeDialogs::showMessage(QMessageBox::Critical, tr("Can't delete %1.").arg(fileName), { },
                                   QMessageBox::Ok, this);
        return;
    }

    const bool wasCurrent = getCurrentFileDetails().fileInfo.absoluteFilePath() == filePath;
    // Keep a downloaded source alive across closeImage and the filesystem operation.
    if (wasCurrent) {
        sourceLifetime = graphicsView->getSourceLifetime();
        graphicsView->closeImage(true);
    }

    const auto deleted = FileOperations::remove(target, permanent);
    if (!deleted.success) {
        if (wasCurrent) {
            graphicsView->loadFile(filePath, { }, sourceLifetime);
            cancelSlideshow();
        }
        NativeDialogs::showMessage(QMessageBox::Critical, tr("Can't delete %1.").arg(fileName), { },
                                   QMessageBox::Ok, this);
        return;
    }

    qvApp->getActionManager().auditMissingRecents();
    qvApp->invalidateFolderListings();

    auto afterDelete = qvApp->getSettingsManager().getEnum<Qv::AfterDelete>("afterdelete");
    if (wasCurrent && afterDelete == Qv::AfterDelete::MoveForward)
        graphicsView->goToFile(Qv::GoToFileMode::Next, 0, FileNavigation::Origin::AfterDelete);
    else if (wasCurrent && afterDelete == Qv::AfterDelete::MoveBack)
        graphicsView->goToFile(Qv::GoToFileMode::Previous, 0, FileNavigation::Origin::AfterDelete);

    if (!deleted.trashPath.isEmpty())
        lastDeletedFiles.push({ deleted.trashPath, filePath, sourceLifetime });

    disableActions();
}

void MainWindow::undoDelete()
{
    if (lastDeletedFiles.isEmpty())
        return;

    const DeletedPaths lastDeletedFile = lastDeletedFiles.top();

    if (lastDeletedFile.pathInTrash.isEmpty() || lastDeletedFile.previousPath.isEmpty())
        return;

    const QFileInfo fileInfo(lastDeletedFile.pathInTrash);
    bool success =
            FileOperations::restore(lastDeletedFile.pathInTrash, lastDeletedFile.previousPath);
    if (!success) {
        NativeDialogs::showMessage(QMessageBox::Critical,
                                   tr("Failed undoing deletion of %1.").arg(fileInfo.fileName()),
                                   { }, QMessageBox::Ok, this);
        return;
    }

    lastDeletedFiles.pop();
    disableActions();
    qvApp->invalidateFolderListings();
    openFile(lastDeletedFile.previousPath, { }, lastDeletedFile.sourceLifetime);
}

void MainWindow::copy()
{
    auto mimeData = std::unique_ptr<QMimeData>(activeImageView()->getMimeData());
    if (!mimeData->hasImage() && !mimeData->hasUrls())
        return;

    QApplication::clipboard()->setMimeData(mimeData.release());
}

void MainWindow::paste()
{
    const QMimeData *mimeData = QApplication::clipboard()->mimeData();
    if (mimeData && mimeData->hasText()) {
        const auto url = QUrl(mimeData->text().trimmed());

        if (UrlDownload::isSupportedUrl(url)) {
            openUrl(url);
            return;
        }
    }

    if (!graphicsView->loadMimeData(mimeData)) {
        NativeDialogs::showMessage(QMessageBox::Information,
                                   tr("The clipboard does not contain an image or an image URL."),
                                   { }, QMessageBox::Ok, this);
    }
}

void MainWindow::rename()
{
    if (!getIsPixmapLoaded() || !getCurrentFileDetails().sourceIsFile)
        return;

    auto *renameDialog = new QVRenameDialog(this, getCurrentFileDetails().fileInfo);
    connect(renameDialog, &QVRenameDialog::newFileToOpen, this,
            [this, sourceLifetime = graphicsView->getSourceLifetime()](const QString &filePath) {
                qvApp->invalidateFolderListings();
                openFile(filePath, { }, sourceLifetime);
            });
    connect(renameDialog, &QVRenameDialog::readyToRenameFile, this, [this]() {
        if (auto device = graphicsView->getLoadedMovie().device()) {
            device->close();
        }
    });

    renameDialog->open();
}

bool MainWindow::isComparing() const
{
    return comparison && comparison->isActive();
}

QVGraphicsView *MainWindow::activeImageView() const
{
    return isComparing() ? comparison->activeView() : graphicsView;
}

void MainWindow::toggleComparison()
{
    if (isComparing()) {
        leaveComparison();
        return;
    }
    if (isClosing || !comparison || !comparison->canStart())
        return;
    cancelSlideshow();
    for (auto *strip : { thumbnailStrip, frameThumbnailStrip }) {
        if (strip) {
            strip->dismissFocus();
            strip->suppress(true);
        }
    }
    hideNavigationButtonsImmediately();
    hideNavigationBoundaryHint();
    comparison->enter();
}

void MainWindow::leaveComparison()
{
    if (!isComparing())
        return;
    comparison->leave();
    if (!isClosing)
        for (auto *strip : { thumbnailStrip, frameThumbnailStrip })
            if (strip)
                strip->suppress(false);
    syncThumbnailActions();
}

void MainWindow::setComparisonZoom(bool enabled)
{
    if (isComparing())
        comparison->setSyncZoom(enabled);
}

void MainWindow::setComparisonPan(bool enabled)
{
    if (isComparing())
        comparison->setSyncPan(enabled);
}

void MainWindow::swapComparison()
{
    if (isComparing())
        comparison->swap();
}

void MainWindow::zoomIn()
{
    if (isComparing())
        comparison->activeView()->zoomIn();
    else
        graphicsView->zoomIn();
}

void MainWindow::zoomOut()
{
    if (isComparing())
        comparison->activeView()->zoomOut();
    else
        graphicsView->zoomOut();
}

void MainWindow::zoomCustom()
{
    const QPointer<QVGraphicsView> view = activeImageView();
    const double oldValue = view->getZoomLevel() * 100.0;
    const double minimum = view->minimumViewZoom() * 100.0;
    const int decimals = zoomPercentDecimals(minimum);
    const double precision = std::pow(10.0, decimals);
    bool ok;
    const double newValue =
            NativeDialogs::getDouble(this, tr("Set Zoom Level"), tr("Zoom Level (%):"), oldValue,
                                     std::floor(minimum * precision) / precision,
                                     Qv::MaximumZoomLevel * 100.0, decimals, &ok);
    if (!ok || !view || view != activeImageView()
        || qRound64(newValue * precision) == qRound64(oldValue * precision))
        return;
    if (isComparing()) {
        comparison->absoluteZoom(view, newValue / 100.0);
        return;
    }
    view->zoomAbsolute(newValue / 100.0, Qv::CalculateViewportCenterPos);
    view->fitOrConstrainImage();
}

void MainWindow::toggleFitAnd100()
{
    if (isComparing()) {
        auto *view = activeImageView();
        comparison->calculatedZoom(view,
                                   view->isImageAtFit() ? Qv::CalculatedZoomMode::OriginalSize
                                                        : Qv::CalculatedZoomMode::ZoomToFit);
        return;
    }
    graphicsView->toggleFitAnd100();
}

void MainWindow::setFillWindow(const bool value)
{
    const auto mode =
            value ? Qv::CalculatedZoomMode::FillWindow : Qv::CalculatedZoomMode::ZoomToFit;
    if (isComparing()) {
        comparison->calculatedZoom(activeImageView(), mode);
        return;
    }
    graphicsView->setCalculatedZoomMode(mode);
}

void MainWindow::setSortMode(const Qv::SortMode mode)
{
    graphicsView->setSortMode(mode);
}

void MainWindow::setSortDescending(const bool descending)
{
    graphicsView->setSortDescending(descending);
}

void MainWindow::rotateRight()
{
    graphicsView->rotateImage(90);
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::rotateLeft()
{
    graphicsView->rotateImage(-90);
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::mirror()
{
    graphicsView->mirrorImage();
    graphicsView->fitOrConstrainImage();
}

void MainWindow::flip()
{
    graphicsView->flipImage();
    graphicsView->fitOrConstrainImage();
}

void MainWindow::resetTransformation()
{
    graphicsView->resetTransformation();
    graphicsView->fitOrConstrainImage();
    setWindowSize(true);
}

void MainWindow::firstFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::First);
}

void MainWindow::previousFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Previous);
}

void MainWindow::nextFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Next);
}

void MainWindow::lastFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Last);
}

void MainWindow::randomFile()
{
    graphicsView->goToFile(Qv::GoToFileMode::Random);
}

QStringList MainWindow::frameExportNameFilters()
{
    QStringList patterns;
    for (const auto &format : QImageWriter::supportedImageFormats())
        patterns.append("*." + QString::fromLatin1(format).toLower());
    patterns.removeDuplicates();
    patterns.sort();
    return { QVApplication::tr("Supported Images") + " (" + patterns.join(' ') + ')' };
}

bool MainWindow::canConvertImage() const
{
    const auto &details = activeImageView()->getCurrentFileDetails();
    return details.sourceIsFile && details.isPixmapLoaded && !details.errorData;
}

void MainWindow::convertImage()
{
    if (!canConvertImage())
        return;
    auto *view = activeImageView();
    const auto &details = view->getCurrentFileDetails();
    ConversionDialog::showSingle(details.fileInfo.absoluteFilePath(), view->getSourceLifetime(),
                                 this);
}

void MainWindow::saveFrameAs()
{
    QSettings settings;
    settings.beginGroup("recents");
    if (!getIsMovieLoaded())
        return;

    const auto &movie = graphicsView->getLoadedMovie();
    const bool resumeOnClose = movie.state() == QVMovie::Running;
    if (resumeOnClose)
        graphicsView->setPaused(true);
    const QImage frame = movie.currentImage();
    QFileDialog *saveDialog = new QFileDialog(this, tr("Save Frame As..."));
    saveDialog->setAttribute(Qt::WA_DeleteOnClose);
    saveDialog->setDirectory(settings.value("lastFileDialogDir", QDir::homePath()).toString());
    saveDialog->setNameFilters(frameExportNameFilters());
    saveDialog->selectFile(getCurrentFileDetails().fileInfo.baseName() + "-"
                           + QString::number(movie.currentFrameNumber()) + ".png");
    saveDialog->setDefaultSuffix("png");
    saveDialog->setAcceptMode(QFileDialog::AcceptSave);
    NativeDialogs::applyTheme(saveDialog);
    connect(saveDialog, &QFileDialog::fileSelected, this, [this, frame](const QString &fileName) {
        qvApp->saveAnimationFrame(frame, fileName, this);
    });
    if (resumeOnClose) {
        const auto resumePlayback = connect(saveDialog, &QFileDialog::finished, this, [this] {
            if (!isClosing && !isComparing()
                && !graphicsView->thumbnailImageCore().thumbnailNavigationBusy()
                && graphicsView->getLoadedMovie().state() == QVMovie::Paused)
                graphicsView->setPaused(false);
        });
        connect(graphicsView, &QVGraphicsView::fileChanged, saveDialog,
                [resumePlayback] { QObject::disconnect(resumePlayback); });
    }
    saveDialog->open();
}

void MainWindow::pause()
{
    if (!getIsMovieLoaded())
        return;

    const bool isPausing = graphicsView->getLoadedMovie().state() == QVMovie::Running;
    graphicsView->setPaused(isPausing);
}

void MainWindow::nextFrame()
{
    graphicsView->jumpToNextFrame();
}

void MainWindow::previousFrame()
{
    graphicsView->jumpToPreviousFrame();
}

void MainWindow::toggleSlideshow()
{
    const bool isStarting = !slideshowTimer->isActive();
    if (isStarting) {
        if (isComparing() || !getIsPixmapLoaded()
            || !graphicsView->thumbnailImageCore().canNavigateFiles() || !hasSlideshowTarget())
            return;
        slideshowTimer->start();
    } else {
        slideshowTimer->stop();
    }
    for (auto *strip : { thumbnailStrip, frameThumbnailStrip })
        if (strip)
            strip->setSlideshowRunning(isStarting);
    syncSlideshowAction();
    syncFileNavigationActions();
}

void MainWindow::cancelSlideshow()
{
    if (slideshowTimer->isActive())
        toggleSlideshow();
}

Qv::GoToFileMode MainWindow::slideshowNavigationMode() const
{
    switch (qvApp->getSettingsManager().getEnum<Qv::SlideshowDirection>("slideshowdirection")) {
    case Qv::SlideshowDirection::Backward:
        return Qv::GoToFileMode::Previous;
    case Qv::SlideshowDirection::Random:
        return Qv::GoToFileMode::Random;
    case Qv::SlideshowDirection::Forward:
        return Qv::GoToFileMode::Next;
    }
    return Qv::GoToFileMode::Next;
}

bool MainWindow::hasSlideshowTarget() const
{
    return getCurrentFileDetails().folderFileInfoList.size() > 1;
}

void MainWindow::slideshowAction()
{
    if (!slideshowTimer->isActive() || graphicsView->thumbnailImageCore().thumbnailNavigationBusy())
        return;
    if (!hasSlideshowTarget()) {
        cancelSlideshow();
        return;
    }

    const auto mode = slideshowNavigationMode();
    graphicsView->goToFile(mode, 0, FileNavigation::Origin::Slideshow);
}

void MainWindow::decreaseSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed() - AnimationSpeedStep);
    disableActions();
}

void MainWindow::resetSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(100);
    disableActions();
}

void MainWindow::increaseSpeed()
{
    if (!getIsMovieLoaded())
        return;

    graphicsView->setSpeed(graphicsView->getLoadedMovie().speed() + AnimationSpeedStep);
    disableActions();
}

void MainWindow::exitFullScreen()
{
    if (!windowState().testFlag(Qt::WindowFullScreen))
        return;

    // Escape is handled by AppKit's native full-screen action. Route the View
    // command through the same asynchronous action and let Qt publish the
    // resulting state only after NSWindowDidExitFullScreenNotification.
    graphicsView->refreshFullScreenPanPreservation();
    const bool updatesDisabled = testAttribute(Qt::WA_ForceUpdatesDisabled);
    setUpdatesEnabled(false);
    if (!QVCocoaFunctions::requestFullScreenExit(windowHandle()))
        graphicsView->endFullScreenPanPreservation();
    setUpdatesEnabled(!updatesDisabled);
}

void MainWindow::toggleFullScreen()
{
    if (windowState().testFlag(Qt::WindowFullScreen)) {
        exitFullScreen();
    } else {
        // QWindow can publish WindowFullScreen before AppKit starts its native
        // transition. Capture the user's edge before any geometry change can
        // fire the delayed constraint.
        beginNativeFullScreenTransition();

        // Keep the user's titlebar presentation through native entry. Restoring
        // it here exposes window chrome and fits the image into a smaller
        // viewport before AppKit captures the transition's starting frame.
        const bool updatesDisabled = testAttribute(Qt::WA_ForceUpdatesDisabled);
        setUpdatesEnabled(false);
        showFullScreen();
        setUpdatesEnabled(!updatesDisabled);
    }
}

void MainWindow::toggleWindowOnTop()
{
    if (!windowHandle())
        return;

    const bool targetValue = !getWindowOnTop();

    Qv::alterWindowFlags(this, [&](Qt::WindowFlags f) {
        return f.setFlag(Qt::WindowStaysOnTopHint, targetValue);
    });

    if (info && info->windowHandle())
        Qv::alterWindowFlags(info, [&](Qt::WindowFlags f) {
            return f.setFlag(Qt::WindowStaysOnTopHint, targetValue);
        });

    syncWindowOnTopAction();

    // Make sure window still participates in Mission Control
    QVCocoaFunctions::setWindowCollectionBehaviorManaged(this);
}

void MainWindow::toggleTitlebarHidden()
{
    if (windowState().testFlag(Qt::WindowFullScreen))
        return;

    setTitlebarHidden(!getTitlebarHidden());
}

int MainWindow::getTitlebarOverlap() const
{
    // To account for fullsizecontentview on mac
    return QVCocoaFunctions::getObscuredHeight(window()->windowHandle());
}

MainWindow::ViewportPosition MainWindow::getViewportPosition(const QVGraphicsView *view) const
{
    ViewportPosition result;
    // This accounts for anything that may be above the viewport such as the menu bar (if it's
    // inside the window) and/or the label that displays titlebar text in full screen mode.
    const QWidget *source = view ? view->viewport() : graphicsView;
    result.widgetY = windowHandle() && source ? source->mapTo(this, QPoint()).y() : 0;
    // On macOS, part of the viewport may be additionally covered with the window's translucent
    // titlebar due to full size content view.
    result.obscuredHeight = qMax(getTitlebarOverlap() - result.widgetY, 0);
    return result;
}

void MainWindow::toggleHistogram()
{
    histogram->toggle();
}

void MainWindow::syncHistogram()
{
    auto *view = activeImageView();
    const auto role = !isComparing() ? QString()
            : view == graphicsView ? tr("Reference") : tr("Candidate");
    histogram->bind(view, role);
    const auto actions = qvApp->getActionManager().getAllClonesOfAction("togglehistogram", this);
    for (auto *action : actions)
        action->setText(histogram->wanted() ? tr("Hide Histogram") : tr("Show Histogram"));
}
