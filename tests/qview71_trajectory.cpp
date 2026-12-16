// Standalone entry point for an isolated checkout of qView tag 7.1.
#include "qvapplication.h"
#include "qvgraphicsview.h"
#include "trackpad_trajectory.h"
#include <QEventLoop>
#include <QSettings>
#include <QTemporaryDir>

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    if (!dir.isValid())
        return 2;
    QCoreApplication::setOrganizationName("FovelleMotionRef");
    QCoreApplication::setApplicationName("FovelleMotionRef");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QVApplication app(argc, argv);
    QVGraphicsView view;
    view.resize(800, 560);
    view.show();
    QImage image(2400, 1600, QImage::Format_RGB32);
    image.fill(Qt::darkBlue);
    const auto path = dir.filePath("motion.bmp");
    if (!image.save(path))
        return 2;
    QEventLoop wait;
    QObject::connect(&view, &QVGraphicsView::fileChanged, &wait, &QEventLoop::quit);
    QTimer::singleShot(5000, &wait, &QEventLoop::quit);
    view.loadFile(path);
    if (!view.getCurrentFileDetails().isPixmapLoaded)
        wait.exec();
    if (!view.getCurrentFileDetails().isPixmapLoaded
        || view.getLoadedPixmap().size() != image.size())
        return 2;
    view.originalSize();
    view.setAttribute(Qt::WA_UnderMouse);
    view.zoom(1.25, QPoint(400, 260));
    view.horizontalScrollBar()->setValue(800);
    view.verticalScrollBar()->setValue(480);
    const QPoint pivot(370, 240);
    auto result = TrackpadTrajectory::measure(view, pivot, [&](qreal factor) {
        QNativeGestureEvent event(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(),
                                  2, pivot, pivot, view.mapToGlobal(pivot), factor - 1, { });
        return QApplication::sendEvent(&view, &event) && event.isAccepted();
    });
    TrackpadTrajectory::pan(view, result);
    return !result.delivered || !result.scaled || result.peak > 0.500001
            || QLineF(QPointF(), result.returnError).length() > 0.000001 || result.panPeak > 0.5
            || result.pan != QPoint(96, 160);
}
