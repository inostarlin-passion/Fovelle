#ifndef QVCOMPARISON_H
#define QVCOMPARISON_H

#include "asyncwork.h"
#include "qvnamespace.h"

#include <QJsonObject>
#include <QPointF>
#include <QRect>
#include <QWidget>
#include <optional>

class CocoaPanClock;
class QCheckBox;
class QLabel;
class QPushButton;
class QSplitter;
class QTimer;
class QVGraphicsView;

class QVComparison : public QWidget
{
    Q_OBJECT

public:
    explicit QVComparison(QVGraphicsView *reference, QWidget *parent);
    ~QVComparison() override;

    bool isActive() const { return candidate != nullptr; }
    bool canStart() const;
    bool canSwap() const;
    bool syncZoom() const;
    bool syncPan() const;
    void setSyncZoom(bool value);
    void setSyncPan(bool value);
    void enter();
    void leave();
    void cancelPending();
    void swap();
    void selectFile(const QString &path);
    void removeCandidate();

    QVGraphicsView *activeView() const { return active; }
    QVGraphicsView *candidateView() const { return candidate; }
    const QJsonObject &originalSession() const { return referenceSession; }

    void activate(QVGraphicsView *view);
    void pan(QVGraphicsView *source, QPointF delta, CocoaPanClock *clock = nullptr);
    void relativeZoom(QVGraphicsView *source, qreal factor, std::optional<QPoint> anchor);
    void absoluteZoom(QVGraphicsView *source, qreal level);
    void calculatedZoom(QVGraphicsView *source, Qv::CalculatedZoomMode mode);
    QVGraphicsView *wheelTarget(QVGraphicsView *receiver, Qt::ScrollPhase phase);
    QVGraphicsView *gestureTarget(QVGraphicsView *receiver, Qt::NativeGestureType type);
    void cancelInput();
    void cancelDividerDrag();
    void scheduleLayout();

signals:
    void stateChanged();
    void exitRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QVGraphicsView *linkedView(QVGraphicsView *source, bool enabled) const;
    void chooseFile();
    void startPending();
    void scheduleHeaderRefresh();
    void refreshHeaders();
    void applyCalculatedZoom(QVGraphicsView *view, Qv::CalculatedZoomMode mode);
    void zoomBoth(Qv::CalculatedZoomMode mode);
    void setStatus(const QString &text, bool announce = false);
    void layoutStatus();
    void restoreLayout();
    void resetEqualWidths();
    void rememberCenter(QVGraphicsView *view);

    struct InputSequence
    {
        QVGraphicsView *owner = nullptr;
        bool blocked = false;
        QVGraphicsView *target(QVGraphicsView *receiver, bool begin);
    };

    struct PaneHeader
    {
        QWidget *widget;
        QLabel *activity;
        QLabel *role;
        QLabel *filename;
        QLabel *zoom;
    };
    PaneHeader makePaneHeader(QWidget *parent, const QString &role, const char *roleName);

    QVGraphicsView *const reference;
    QVGraphicsView *candidate = nullptr;
    QVGraphicsView *active;
    QWidget *referencePane;
    QWidget *candidatePane = nullptr;
    void ensureControls();

    QWidget *toolbar = nullptr;
    PaneHeader referenceHeader{ }, candidateHeader{ };
    QLabel *status = nullptr;
    QPushButton *choose = nullptr;
    QPushButton *remove = nullptr;
    QPushButton *swapButton = nullptr;
    QPushButton *fitBothButton = nullptr;
    QPushButton *actualSizeButton = nullptr;
    QCheckBox *zoomLink = nullptr;
    QCheckBox *panLink = nullptr;
    QSplitter *splitter;
    QTimer *layoutTimer;
    bool headerRefreshPending = false;
    QJsonObject referenceSession;
    bool resumeReferenceAnimation = false;
    QPointF referenceInitialCenter;
    QPointF referenceCenter;
    QPointF candidateCenter;
    QRect referenceViewportRect;
    InputSequence wheel;
    InputSequence gesture;
    QString selectedPath;
    quint64 selection = 0;
    QvAsync::Ticket job;
};

#endif
