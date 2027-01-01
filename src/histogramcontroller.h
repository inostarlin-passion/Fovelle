#ifndef HISTOGRAMCONTROLLER_H
#define HISTOGRAMCONTROLLER_H

#include "histogram.h"
#include "asyncwork.h"
#include <QPointer>
#include <QTimer>
#include <optional>

class MainWindow;
class QVGraphicsView;
class HistogramPanel;

class HistogramController final : public QObject
{
    Q_OBJECT
public:
    explicit HistogramController(MainWindow *window);
    ~HistogramController() override;
    void bind(QVGraphicsView *view, const QString &role);
    void toggle();
    void shutdown();
    bool wanted() const { return requested; }
signals:
    void visibilityChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void reconcile();
    void position();
    void invalidate();
    void refresh(bool immediate);
    void dispatch();
    void motion();
    MainWindow *owner;
    HistogramPanel *panel = nullptr;
    QPointer<QVGraphicsView> view;
    QString role;
    bool requested, awaitingFirst, stopped = false, moving = false;
    int initialMode, initialScale;
    std::optional<QPoint> offset;
    QTimer pending;
    quint64 epoch = 0;
    std::optional<Histogram::Key> key;
    QvAsync::Ticket ticket;
    std::shared_ptr<std::atomic<qint64>> quietUntil;
};
#endif
