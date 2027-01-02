#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "fileoperations.h"

#include "qvinfodialog.h"
#include "qvimagecore.h"
#include "qvgraphicsview.h"
#include "openwith.h"
#include "urldownload.h"
#include "asyncwork.h"

#include <QMainWindow>
#include <QShortcut>
#include <QNetworkAccessManager>
#include <QStack>
#include <functional>

namespace Ui {
class MainWindow;
}

class QLabel;
class QPushButton;
class QGraphicsOpacityEffect;
class QPropertyAnimation;
class QMenuBar;
class QMenu;
class QVThumbnailStrip;
class QVComparison;
class HistogramController;

class MainWindow : public QMainWindow
{
    Q_OBJECT
    Q_PROPERTY(qreal boundaryHintOpacity READ boundaryHintOpacity WRITE setBoundaryHintOpacity)

public:
    struct DeletedPaths
    {
        QString pathInTrash;
        QString previousPath;
        std::shared_ptr<void> sourceLifetime;
    };

    struct ViewportPosition
    {
        int widgetY;
        int obscuredHeight;
    };

    using OpenWithProvider = std::function<QList<OpenWith::OpenWithItem>(const QString &)>;

    explicit MainWindow(QWidget *parent = nullptr, const QJsonObject &windowSessionState = { },
                        bool deferMenus = false,
                        OpenWithProvider openWithProvider = OpenWith::getOpenWithItems);
    ~MainWindow() override;

    void shutdownBackgroundWork();

    void requestPopulateOpenWithMenu();

    // Materialize the same menu used by the native context-menu path without
    // starting platform menu tracking. This is intentionally exposed for
    // deterministic menu-contract tests.
    QMenu *getContextMenuForTesting();

    void populateOpenWithMenu(const QList<OpenWith::OpenWithItem> &openWithItems);

    void refreshProperties();

    void buildWindowTitle();

    void updateMenuBarVisible();

    bool getWindowOnTop() const;

    bool getTitlebarHidden() const;

    void setTitlebarHidden(const bool shouldHide, const bool persistPreference = true);

    void setWindowSize(const bool isReapplying = false, const bool isExplicitRequest = false);

    void setJustLaunchedWithImage(bool value);

    QScreen *screenContaining(const QRect &rect);

    const QJsonObject getSessionState() const;

    void loadSessionState(const QJsonObject &state, const bool isInitialPhase);

    void openRecent(int i);

    void openUrl(const QUrl &url);

    void pickUrl();

    void reloadFile();

    void openContainingFolder();

    void openWith(const OpenWith::OpenWithItem &exec);
    void openWithOther();

    void showFileInfo();
    void toggleHistogram();

    void askDeleteFile(bool permanent = false);

    void deleteFile(bool permanent);

    void undoDelete();

    void copy();

    void paste();

    void rename();

    void zoomIn();

    void zoomOut();

    void zoomCustom();

    void toggleFitAnd100();

    void setFillWindow(const bool value);
    void toggleComparison();
    void setComparisonZoom(bool enabled);
    void setComparisonPan(bool enabled);
    void swapComparison();

    void setSortMode(const Qv::SortMode mode);

    void setSortDescending(const bool descending);

    void rotateRight();

    void rotateLeft();

    void mirror();

    void flip();

    void resetTransformation();

    void firstFile();

    void previousFile();

    void nextFile();

    void lastFile();

    void randomFile();

    void saveFrameAs();
    bool canConvertImage() const;
    void convertImage();

    void pause();

    void nextFrame();

    void previousFrame();

    void decreaseSpeed();

    void resetSpeed();

    void increaseSpeed();

    void toggleFullScreen();

    void toggleWindowOnTop();

    void toggleTitlebarHidden();

    int getTitlebarOverlap() const;

    ViewportPosition getViewportPosition(const QVGraphicsView *view = nullptr) const;

    const QVImageCore::FileDetails &getCurrentFileDetails() const
    {
        return graphicsView->getCurrentFileDetails();
    }

    bool hasFileOrPendingLoad() const { return graphicsView->hasFileOrPendingLoad(); }

    bool getIsPixmapLoaded() const { return getCurrentFileDetails().isPixmapLoaded; }

    bool getIsMovieLoaded() const { return getCurrentFileDetails().isMovieLoaded; }

    qint64 getLastActivatedTimestamp() const { return lastActivated.msecsSinceReference(); }

    bool getIsClosing() const { return isClosing; }

    static constexpr int NavigationButtonActivationMinimumWidth = 72;
    static constexpr int NavigationButtonActivationPercentage = 8;
    static constexpr int NavigationButtonMinimumWindowWidth = 216;
    static constexpr int NavigationButtonSize = 60;
    static constexpr int NavigationButtonEdgeMargin = 20;
    static constexpr int NavigationButtonAnimationDuration = 180;
    static constexpr int NavigationBoundaryHintAnimationDuration = 180;
    static constexpr int NavigationBoundaryHintDisplayDuration = 4000;

    static int navigationEdgeWidth(int windowWidth);

    static bool areNavigationButtonsSupported(int windowWidth);

    static bool isNavigationEdgeActive(const QPoint &windowPosition, const QRect &contentRect,
                                       int edgeWidth = NavigationButtonActivationMinimumWidth);

public slots:
    void openFile(const QString &fileName, const QString &baseDir = "",
                  std::shared_ptr<void> sourceLifetime = { });

    void beginNativeFullScreenTransition();

    void endNativeFullScreenTransition();

    void toggleSlideshow();

    void slideshowAction();

    void cancelSlideshow();

    void fileChanged(const bool isRestoringState);

    void zoomLevelChanged();

    void syncCalculatedZoomMode();

    void syncSortParameters();

    void disableActions();
    void focusThumbnails();
    void focusFrameThumbnails();
    void showThumbnailMessage(const QString &message);

protected:
    bool event(QEvent *event) override;

    bool eventFilter(QObject *watched, QEvent *event) override;

    void contextMenuEvent(QContextMenuEvent *event) override;

    void showEvent(QShowEvent *event) override;

    void closeEvent(QCloseEvent *event) override;

    void changeEvent(QEvent *event) override;

    void resizeEvent(QResizeEvent *event) override;

    void paintEvent(QPaintEvent *event) override;

    void fullscreenChanged();

    void pauseChanged();

protected slots:
    void settingsUpdated();
    void shortcutsUpdated();

private:
    friend class WindowBehaviorTests;

    using DeleteTarget = FileOperations::DeleteTarget;
    void deleteTarget(const DeleteTarget &target, bool permanent,
                      std::shared_ptr<void> sourceLifetime = { });

    static QStringList frameExportNameFilters();

    qreal boundaryHintOpacity() const;
    void setBoundaryHintOpacity(qreal opacity);
    void hideNavigationBoundaryHint();
    void scheduleNavigationBoundaryHintGeometryUpdate();
    void updateNavigationBoundaryHintGeometry();
    void syncNavigationBoundaryHintOverlay();

    void syncThumbnailActions();
    void syncFileNavigationActions();
    void leaveComparison();
    bool isComparing() const;
    QVGraphicsView *activeImageView() const;
    void ensureMenus();
    void ensureThumbnailStrip();
    void ensureImageNavigation();
    void unregisterFromApplication();
    void syncMenuState();
    void syncTitlebarAction();
    void syncSlideshowAction();
    Qv::GoToFileMode slideshowNavigationMode() const;
    bool hasSlideshowTarget() const;
    void syncWindowOnTopAction();
    void syncFullscreenAction();
    void syncStatefulAction(const QString &key, const QString &text, Qv::MaterialIcon icon);

    void clearTitlebarIcons();

    void ensureContextMenu();

    void ensureInfoDialog();
    void restoreImageFocusAfterInfo();

    void exitFullScreen();

    void initializeNavigationButtons();

    void updateNavigationButtonGeometry();

    void updateNavigationButtonVisibility(const QPoint &windowPosition);

    void setNavigationButtonVisible(QPushButton *button, QPropertyAnimation *animation,
                                    bool visible);

    void hideNavigationButtonsImmediately();

    void syncNavigationButtonOverlay(QPushButton *button);

    void syncNavigationButtonOverlays();

    void updateTitlebarBubbleText();

    void revealTitlebarBubble();

    Ui::MainWindow *ui;
    QVGraphicsView *graphicsView = nullptr;
    void syncHistogram();
    HistogramController *histogram = nullptr;
    QVComparison *comparison = nullptr;
    QVThumbnailStrip *thumbnailStrip = nullptr;
    QVThumbnailStrip *frameThumbnailStrip = nullptr;

    QLabel *titlebarBubble;
    QGraphicsOpacityEffect *titlebarBubbleOpacityEffect;
    QTimer *titlebarBubbleHideTimer;
    QPropertyAnimation *titlebarBubbleHideAnimation;

    QPushButton *previousImageButton{ nullptr };
    QPushButton *nextImageButton{ nullptr };
    QPropertyAnimation *previousImageButtonAnimation{ nullptr };
    QPropertyAnimation *nextImageButtonAnimation{ nullptr };
    QWidget *navigationBoundaryHint{ nullptr };
    QPropertyAnimation *navigationBoundaryHintAnimation{ nullptr };
    QTimer *navigationBoundaryHintTimer{ nullptr };
    qreal currentBoundaryHintOpacity{ 0.0 };
    bool boundaryHintGeometryPending{ false };
    bool previousImageButtonRequestedVisible{ false };
    bool nextImageButtonRequestedVisible{ false };
    bool previousImageButtonHovered{ false };
    bool nextImageButtonHovered{ false };
    int pressedNavigationButton{ -1 };
    Qt::MouseButtons filteredNavigationPresses;
    QRect lastNavigationPressRect;

    QMenu *contextMenu{ nullptr };
    QMenu *virtualMenu{ nullptr };

    QTimer *slideshowTimer = nullptr;
    QTimer *zoomTitlebarUpdateTimer;

    QShortcut *escShortcut;

    QVInfoDialog *info{ nullptr };

    QColor customBackgroundColor;
    bool checkerboardBackground{ false };

    QJsonObject sessionStateToLoad;
    bool justLaunchedWithImage{ false };
    bool isClosing{ false };
    QRect normalGeometryBeforeFullScreen;
    QElapsedTimer lastActivated;

    UrlDownload *activeDownload{ nullptr };

    QStack<DeletedPaths> lastDeletedFiles;

    QMenuBar *mainMenuBar{ nullptr };
    OpenWithProvider openWithItemProvider;
    QvAsync::Ticket openWithTicket;
    QString openWithPopulatedFilePath;
    bool openWithPopulationPending{ false };
    bool contextMenuInitialized{ false };
    bool menusInitialized{ false };
    bool backgroundWorkShutDown{ false };
};

#endif // MAINWINDOW_H
