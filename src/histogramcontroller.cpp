#include "histogramcontroller.h"
#include "histogrampanel.h"
#include "cocoawindow.h"
#include "qvapplication.h"
#include <QScreen>
#include <QSettings>
#include <QThread>
#include <QWindow>
#include <chrono>

namespace {
using namespace Histogram;
qint64 nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Only the worker closure owns the permit. Rejection, queue removal and
// cancellation all release it, even when no delivery reaches the GUI.
struct Permit
{
    static std::atomic_bool busy;
    ~Permit() { busy = false; }
};
std::atomic_bool Permit::busy{ false };
} // namespace

HistogramController::HistogramController(MainWindow *window) : QObject(window), owner(window)
{
    QSettings settings;
    requested = awaitingFirst = settings.value("histogram/visible", false).toBool();
    initialMode = settings.value("histogram/mode", 0).toInt();
    initialScale = settings.value("histogram/scale", 0).toInt();
    pending.setObjectName("histogramDispatch");
    pending.setSingleShot(true);
    pending.setTimerType(Qt::PreciseTimer);
    quietUntil = std::make_shared<std::atomic<qint64>>(0);
    connect(&pending, &QTimer::timeout, this, &HistogramController::dispatch);
    connect(qApp, &QGuiApplication::focusWindowChanged, this, &HistogramController::reconcile,
            Qt::QueuedConnection);
    owner->installEventFilter(this);
}

HistogramController::~HistogramController()
{
    shutdown();
}

void HistogramController::shutdown()
{
    if (stopped)
        return;
    stopped = true;
    invalidate();
    if (panel)
        panel->hide();
}

void HistogramController::toggle()
{
    if (stopped)
        return;
    awaitingFirst = false;
    requested = !requested;
    QSettings().setValue("histogram/visible", requested);
    emit visibilityChanged();
    reconcile();
    if (!requested && view) {
        owner->activateWindow();
        view->setFocus();
    }
}

void HistogramController::bind(QVGraphicsView *next, const QString &newRole)
{
    if (stopped)
        return;
    if (role != newRole) {
        role = newRole;
        if (panel)
            panel->setRole(role);
    }
    if (view == next)
        return;
    if (view)
        disconnect(view, nullptr, this, nullptr);
    invalidate();
    view = next;
    if (view) {
        connect(view, &QVGraphicsView::histogramChanged, this, &HistogramController::reconcile);
        connect(view, &QVGraphicsView::histogramMotion, this, &HistogramController::motion);
        connect(view, &QObject::destroyed, this, [this] {
            view.clear();
            invalidate();
        });
    }
    reconcile();
}

void HistogramController::invalidate()
{
    ++epoch;
    key.reset();
    pending.stop();
    QvAsync::cancel(ticket);
    ticket.reset();
    if (panel) {
        Result empty;
        empty.status = Status::Loading;
        panel->display(std::move(empty), role);
    }
}

bool HistogramController::eventFilter(QObject *watched, QEvent *event)
{
    if (stopped)
        return false;
    if (watched == owner) {
        switch (event->type()) {
        case QEvent::Show:
        case QEvent::WindowActivate:
        case QEvent::WindowDeactivate:
        case QEvent::WindowStateChange:
            QTimer::singleShot(0, this, &HistogramController::reconcile);
            break;
        case QEvent::Hide:
            if (panel) {
                panel->hide();
                invalidate();
            }
            break;
        case QEvent::ScreenChangeInternal:
        case QEvent::Move:
        case QEvent::Resize:
            if (panel && panel->isVisible())
                position();
            break;
        default:
            break;
        }
    } else if (panel) {
        if (watched == panel && event->type() == QEvent::Move && !moving && panel->isVisible())
            offset = panel->pos() - owner->pos();
        if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
            auto *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent->key() == Qt::Key_Escape
                || qvApp->getActionManager().wouldTriggerAction(keyEvent, "togglehistogram")) {
                event->accept();
                if (event->type() == QEvent::KeyPress)
                    toggle();
                return true;
            }
        }
    }
    return false;
}

void HistogramController::position()
{
    const auto screen = owner->screen()->availableGeometry().adjusted(16, 16, -16, -16);
    const auto frame = owner->frameGeometry();
    QPoint point = frame.topRight() + QPoint(16, 0);
    if (offset)
        point = owner->pos() + *offset;
    else if (point.x() + panel->width() > screen.right())
        point = frame.topRight() + QPoint(-panel->width() - 16, 16);
    const QSize size = panel->frameGeometry().size().expandedTo(panel->size());
    point.setX(qBound(screen.left(), point.x(),
                      qMax(screen.left(), screen.right() - size.width() + 1)));
    point.setY(qBound(screen.top(), point.y(),
                      qMax(screen.top(), screen.bottom() - size.height() + 1)));
    moving = true;
    panel->move(point);
    moving = false;
}

void HistogramController::reconcile()
{
    if (stopped || !view)
        return;
    if (!requested && !key && (!panel || !panel->isVisible()))
        return;
    auto *active = QApplication::activeWindow();
    const bool otherWindow =
            active && active != panel && active != owner && !owner->isAncestorOf(active);
    if (!requested || !owner->isVisible() || owner->isMinimized() || otherWindow) {
        if (panel && (panel->isVisible() || key)) {
            panel->hide();
            invalidate();
        }
        return;
    }
    const auto current = view->histogramKey();
    if (awaitingFirst && (current.status == Status::Empty || current.status == Status::Loading))
        return;
    awaitingFirst = false;
    if (!panel) {
        panel = new HistogramPanel(owner, initialMode, initialScale);
        panel->installEventFilter(this);
        for (auto *child : panel->findChildren<QWidget *>())
            child->installEventFilter(this);
        connect(panel, &QDialog::rejected, this, [this] {
            if (requested && !owner->getIsClosing() && !qvApp->getIsApplicationQuitting())
                toggle();
        });
        connect(panel, &HistogramPanel::retryRequested, this, [this] { refresh(true); });
    }
    const bool opening = !panel->isVisible();
    if (opening) {
        position();
        if (QGuiApplication::platformName() == "cocoa")
            QVCocoaFunctions::setFullScreenAuxiliary(panel);
        panel->show();
        position();
    }
    if (!opening && key && current.status == Status::Playing && key->status == Status::Playing
        && current.version == key->version)
        return;
    if (opening || !key || !(current == *key))
        refresh(opening);
}

void HistogramController::refresh(bool immediate)
{
    invalidate();
    if (!view || !panel->isVisible())
        return;
    key = view->histogramKey();
    if (key->status != Status::Ready) {
        Result placeholder;
        placeholder.description = view->histogramSource().description;
        placeholder.status = key->status;
        if (placeholder.status == Status::Loading)
            placeholder.description = { };
        panel->display(std::move(placeholder), role);
    } else if (immediate)
        dispatch();
    else
        pending.start(80);
}

void HistogramController::motion()
{
    if (key && (pending.isActive() || ticket))
        quietUntil->store(nowMs() + 120);
}

void HistogramController::dispatch()
{
    if (!view || !key || !panel->isVisible() || !(view->histogramKey() == *key))
        return;
    const auto wait = quietUntil->load() - nowMs();
    if (wait > 0 || Permit::busy.exchange(true)) {
        pending.start(int(qMax<qint64>(wait, 10)));
        return;
    }
    const auto permit = std::make_shared<Permit>();
    const auto expected = *key;
    const auto generation = epoch;
    ticket = QvAsync::run(
            *this,
            [permit, source = view->histogramSource(), quiet = quietUntil] {
                return calculate(source, [&] {
                    while (!QvAsync::isCanceled() && nowMs() < quiet->load())
                        QThread::msleep(5);
                    return QvAsync::isCanceled();
                });
            },
            [this, generation, expected](Result result) {
                if (generation != epoch || !(result.description.key == expected) || !view
                    || !panel->isVisible() || !key || !(expected == *key)
                    || !(view->histogramKey() == expected))
                    return;
                ticket.reset();
                panel->display(std::move(result), role);
                position();
            },
            0, QvAsync::Lane::Histogram);
    if (ticket->canceled.load()) {
        Result failed;
        panel->display(std::move(failed), role);
        ticket.reset();
    }
}
