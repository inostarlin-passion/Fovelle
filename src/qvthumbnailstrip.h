#ifndef QVTHUMBNAILSTRIP_H
#define QVTHUMBNAILSTRIP_H

#include "asyncwork.h"
#include "imagedecoding.h"
#include "qvnamespace.h"
#include "thumbnailpresentation.h"

#include <QCache>
#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QRectF>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>
#include <array>
#include <memory>
#include <optional>

class QAbstractScrollArea;
class QVImageCore;
class QPainter;
class ThumbnailWatch;
class QNativeGestureEvent;

class QVThumbnailStrip : public QWidget
{
    Q_OBJECT

public:
    enum class Contents { Files, Frames };

    // Two independent QCache instances, each charged in decoded bytes.
    static constexpr int PreviewCacheBytes = 128 * 1024 * 1024;

    enum class PreviewStatus {
        NotRequested,
        Queued,
        Loading,
        Ready,
        Limited, // A resource-limited attempt remains eligible for retry.
        Unavailable, // The applicable decoders failed for this content version.
        Failed // A temporary I/O, cancellation or conversion failure.
    };

    struct Cell
    {
        QRectF rect;
        int index = -1;
        QString path;
        QByteArray version;
        QImage preview;
        PreviewStatus status = PreviewStatus::NotRequested;
        QSize requestedPreviewSize;
        QSize completedPreviewSize;
        QImage tile;
        qint64 tileSource = 0;
        int tileStyle = -1;
        QString tileOrdinal;
        bool currentProxy = false;
        QvImage::ResourceReservation previewResources;
        QvImage::ResourceReservation tileResources;
    };

    QVThumbnailStrip(QWidget &window, QAbstractScrollArea &view, QVImageCore &core,
                     ThumbnailPresentation &presentation, std::function<int()> obscuredHeight,
                     Contents contents = Contents::Files);
    ~QVThumbnailStrip() override;

    static QList<Cell> layout(const QRectF &viewport, int count, int current, bool loop,
                              bool atTop = false);
    bool available() const;
    bool canOfferFocus() const;
    bool hitTest(const QPoint &pos) const;
    bool canBrowseAt(const QPointF &position) const;
    void trackpadScroll(const QPointF &position, const QPointF &delta, Qt::ScrollPhase phase);
    qreal opacity() const { return opacityValue; }
    const QList<Cell> &cells() const { return visibleCells; }
    int previewCount() const;
    qreal browseIndex() const { return browsePosition; }
    qreal transitionProgress() const { return selectionProgress; }
    QRect panelRect() const { return isHidden() ? QRect() : panel; }
    void setPeer(QVThumbnailStrip *other) { peer = other; }
    void focusStrip();
    bool dismissFocus();
    void suppress(bool suppressed);
    void setSlideshowRunning(bool running);
    void setHoverEnabled(bool enabled);
    void refresh();
    void imageCommitted();
    void setTheme(Qv::Theme theme);

#ifdef FOVELLE_HDR_SURFACE_TESTING
    std::function<void()> onStripRequest;
    std::function<void(bool)> onStripSubmit;
    quint64 backgroundRasterCount() const { return backgroundRasters; }
    quint64 tileRasterCount() const { return tileRasters; }
    void setValidationReader(std::function<QByteArray(const QString &)> reader)
    {
        validationReader = std::move(reader);
    }
#endif

signals:
    void overlayGeometryChanged();
    void messageRequested(const QString &message);
    void cursorHoldRequested(bool hold);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void customEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    struct CachedFramePreview
    {
        QImage image;
        QvImage::ResourceReservation resources;
    };

    struct WheelMotion
    {
        qreal project(const QPointF &delta, bool direct);
        qreal filterDirection(qreal slotDelta, bool allowReversal);

        std::optional<Qt::Orientation> axis;
        QPointF onset;
        qreal applied = 0;
        qreal reverseDistance = 0;
        int direction = 0;
    };

    struct PlaceholderLabel
    {
        QString text;
        QSize size;
        qreal scale;
        QRgb color;

        bool operator==(const PlaceholderLabel &other) const
        {
            return text == other.text && size == other.size && scale == other.scale
                    && color == other.color;
        }

        friend size_t qHash(const PlaceholderLabel &label, size_t seed)
        {
            return qHashMulti(seed, label.text, label.size, label.scale, label.color);
        }
    };

    struct OrdinalGlyph
    {
        QImage image;
        qreal advance = 0;
    };

    QRectF usableViewport() const;
    bool inHoverBand(const QRectF &area, const QPoint &pos) const;
    bool peerBlocksHover() const;
    void retryPeerHover();
    int entryCount() const;
    int entryIndex() const;
    bool entriesReady() const;
    bool loopEntries() const;
    bool sameEntry(const Cell &a, const Cell &b) const;
    void holdCursor(bool hold);
    void requestFramePreviews(bool warm = false);
    bool useCurrentFramePreview(Cell &cell, const QSize &size);
    void cacheFramePreview(int index, const QSize &size, const QImage &image,
                           const QvImage::ResourceReservation &resources);
    int slotAt(const QPoint &pos) const;
    void updatePointer(const QPoint &pos, bool canEnter);
    void animateTo(bool visible);
    void hideImmediately(bool releaseContent = false);
    void dismissToolTip();
    bool rebuild();
    QRectF cellClip() const;
    void refreshVisible(bool imageCommitted);
    void finishTransition();
    void updateSelectionRendering();
    bool handleWheel(const QPointF &position, const QPointF &delta, Qt::ScrollPhase phase,
                     bool pixel, bool precise);
    bool handleNativeBrowse(QNativeGestureEvent *event);
    void scrollBy(qreal slotDelta);
    bool shiftVisibleCells(qreal previous, qreal next);
    void warmNeighbors();
    void stopWarming();
    void requestPreviews();
    void queuePreviewRendering(const QRect &changedCell, bool immediate = false);
    void updateRendering(bool contentChanged, QRect changedCell = { });
    void drawContent(QPainter &painter) const;
    QString previewStatusText(PreviewStatus status) const;
    QImage placeholderLabel(const Cell &cell, qreal scale, const QColor &foreground);
    using OrdinalGlyphs = std::array<OrdinalGlyph, 11>;
    static OrdinalGlyphs makeOrdinalGlyphs(QFont font, qreal scale, const QColor &foreground);
    void drawOrdinal(QPainter &painter, const QRectF &caption, const QString &ordinal) const;
    void syncWatch();
    void filesChanged(bool rescan, const QSet<QString> &paths, bool all = false);
    void syncAccessibleButtons(const QRect &changedCell);
    void moveFocus(int step);
    void activate(int slot);
    void cancelActivation();
    bool blocked() const;

    QWidget *window;
    QAbstractScrollArea *view;
    QVImageCore &imageCore;
    ThumbnailPresentation &presentation;
    std::function<int()> obscuredHeight;
    const bool frameStrip;
    QPointer<QVThumbnailStrip> peer;
    QTimer pausedPreviewTimer;
    QvAsync::Ticket framePreviewTicket;
    std::function<QImage(int, const QSize &)> framePreviewReader;
    QCache<QPair<int, QSize>, CachedFramePreview> framePreviews{ PreviewCacheBytes };
    bool resumePlayback = false;
    bool cursorHeld = false;
    Qv::Theme theme = Qv::Theme::System;
    QList<Cell> visibleCells;
    QRect panel;
    QImage background;
    QCache<PlaceholderLabel, QImage> placeholderLabels{ 4 * 1024 * 1024 };
    QSet<PlaceholderLabel> pendingPlaceholderLabels;
    QFont ordinalFont;
    OrdinalGlyphs ordinalGlyphs;
    QColor panelForeground;
    QColor panelTint;
    QColor panelFocus;
    QRectF selectionRect;
    QImage animatedContent;
    QPoint lastPointer{ -1, -1 };
    QRect toolTipArea;
    QString toolTipText;
    QPointer<QWidget> toolTipWindow;
    QPoint pressedPosition;
    QTimer warmTimer;
    QTimer enterTimer;
    QTimer leaveTimer;
    QTimer gestureTimer;
    QTimer validationTimer;
    QTimer directoryChangeTimer;
    QTimer previewRenderTimer;
    QRect pendingPreviewDamage;
    std::unique_ptr<ThumbnailWatch> watch;
    QTimer wheelSequenceTimer;
    QTimer nativeSequenceTimer;
    QVariantAnimation fade;
    QVariantAnimation selectionFade;
    qreal browsePosition = -1;
    qreal selectionProgress = 1;
    qreal opacityValue = 0;
    qreal targetOpacity = 0;
    quint64 previewGeneration = 0;
    quint64 listVersion = 0;
    int currentIndex = -1;
    int listingSize = 0;
    QString currentPath;
    int hoverSlot = -1;
    int pressedSlot = -1;
    int focusSlot = -1;
    bool ownsPress = false;
    bool hoverEnabled = true;
    bool suppressHoverUntilExit = false;
    bool suppressed = false;
    bool dragActive = false;
    bool fileDragActive = false;
    bool slideshowRunning = false;
    bool focusRequested = false;
    enum class ScrollOwner { None, Strip, Viewport, ExpiredStrip };
    WheelMotion phasedWheelMotion;
    WheelMotion unphasedWheelMotion;
    WheelMotion nativePanMotion;
    QElapsedTimer unphasedWheelTime;
    bool unphasedWheelIsPrecise = false;
    ScrollOwner wheelOwner = ScrollOwner::None;
    ScrollOwner nativeGestureOwner = ScrollOwner::None;
    bool nativeSurface = false;
    bool scrollRenderQueued = false;
    bool scrollPreviewsPending = false;
    bool accessibilityActive = false;
    bool currentSourceChanged = false;
    bool watchNeedsCatchup = false;
    bool fullListingCheck = false;
    QSet<QString> listingChanges;
#ifdef FOVELLE_HDR_SURFACE_TESTING
    quint64 backgroundRasters = 0;
    quint64 tileRasters = 0;
    std::function<QByteArray(const QString &)> validationReader;
#endif
    QString waitingPath;
    QList<QWidget *> accessibleButtons;
    QWidget *reportedAccessibleFocus = nullptr;
};

#endif
