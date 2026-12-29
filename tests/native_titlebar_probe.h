#pragma once
#include <QRectF>
#include <QImage>
#include <QColor>
#include <QStringList>
class QWindow;
class QMenu;
struct NativeTitlebarSnapshot
{
    bool hidden;
    int entries;
    int exits;
};
NativeTitlebarSnapshot nativeTitlebarSnapshot(QWindow *window);
QSize nativeWindowContentSize(QWindow *window);
bool nativeWindowHasFixedContentSize(QWindow *window, const QSize &size);
QRect nativeWindowFrame(QWindow *window);
QRect nativeAttachedSheetFrame(QWindow *window);
bool nativeAcceptAlert(QWindow *window);
int nativeWindowNumber(QWindow *window);
void nativeActivateTestWindow(QWindow *window);
QStringList nativeSettingsPaneLabels(QWindow *window);
int nativeSelectedSettingsPane(QWindow *window);
bool nativeSelectSettingsPane(QWindow *window, int pane);

// Observe the public proxy lifecycle: presentation geometry while running,
// committed geometry after removal. Neither Qt state nor a production clock.
struct NativeFullScreenPresentation
{
    bool active{ false };
    QRectF windowRect;
    QRectF imageRect;
    bool running{ false };
};
NativeFullScreenPresentation nativeFullScreenPresentation(QWindow *window,
                                                          bool refreshTransaction = true);

// Read actual proxy contents and rasterize its model-layer transform. This is
// an offscreen correctness oracle, not a physical-display frame measurement.
struct NativeFullScreenImageSnapshot
{
    bool active{ false };
    QSize sourceSize;
    QSizeF orientedSize;
    QImage sourcePreview;
    QImage orientedPreview;
};
NativeFullScreenImageSnapshot nativeFullScreenImageSnapshot(QWindow *window);

bool nativeFullScreenUsesSystemAnimation(QWindow *window);
void nativeToggleFullScreen(QWindow *window);

#include <functional>
bool nativeTracksContextMenu(QMenu *menu, const std::function<void()> &open);

struct NativeSDRBindings
{
    QList<quintptr> contents;
    QStringList visibleFilters;
};
NativeSDRBindings nativeSDRBindings(QWindow *window);
struct NativeSDRLayerGeometry
{
    bool active{ false };
    QRectF viewport;
    QRectF image;
    QRectF background;
    QImage bottomBand;
    QString minificationFilter;
    QString magnificationFilter;
};
NativeSDRLayerGeometry nativeSDRLayerGeometry(QWindow *window);
void nativeSetResizeProbe(QWindow *window, std::function<void()> callback);

struct NativeHDRLayerGeometry
{
    bool active{ false };
    QRectF viewport;
    QRectF image;
    QRectF background;
    QImage bottomBand;
    QImage expectedBottomBand;
};
NativeHDRLayerGeometry nativeHDRLayerGeometry(QWindow *window, const QRectF &expectedImage);

QColor nativeWindowBackground(QWindow *window);

void nativeSetContentHidden(QWindow *window, bool hidden);

struct NativeHDRSurfaceData
{
    quintptr identity{ 0 };
    float contentHeadroom{ 0 };
    float layerHeadroom{ 0 };
    QByteArray pixels;
};
NativeHDRSurfaceData nativeHDRSurfaceData(QWindow *window);

struct NativeNavigationArtwork
{
    bool visible{ false };
    bool groupOpacity{ false };
    bool pointsLeft{ false };
    float opacity{ 0.0F };
    QColor tile;
    QColor chevron;
};
NativeNavigationArtwork nativeNavigationArtwork(QWindow *window, bool previous);
NativeNavigationArtwork sampleNavigationGroupOpacity(QWindow *window, bool enabled);

struct NativeComparisonGuide
{
    QRectF frame;
    bool aboveOverlappingLayers{ false };
    int overlappingLayers{ 0 };
};
NativeComparisonGuide nativeComparisonGuide(QWindow *window);
