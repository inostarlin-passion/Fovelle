#include "qvcomparison.h"

#include "qvgraphicsview.h"
#include "qvcocoafunctions.h"
#include "mainwindow.h"
#include "nativedialogs.h"
#include "qvapplication.h"
#include "qvimageloader.h"

#include <QAccessible>
#include <QCheckBox>
#include <QCoreApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>
#include <utility>

namespace {
constexpr int ComparisonHandleWidth = 8;
constexpr int ComparisonButtonSpacing = 8;
constexpr int ComparisonHeaderInset = 14;
constexpr qreal ComparisonStrokeWidth = 2;

class ComparisonDividerHandle final : public QSplitterHandle
{
public:
    explicit ComparisonDividerHandle(QSplitter *parent)
        : QSplitterHandle(Qt::Horizontal, parent) { }

    QRectF strokeRect() const
    {
        return { (width() - ComparisonStrokeWidth) / 2, 0, ComparisonStrokeWidth, qreal(height()) };
    }

    void cancelDrag()
    {
        if (!pointerOffset)
            return;
        pointerOffset.reset();
        guide.hide();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Window));
        if (!pointerOffset)
            painter.fillRect(strokeRect(), palette().color(QPalette::Mid));
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide)
            cancelDrag();
        return QSplitterHandle::event(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        pointerOffset = event->pos().x();
        setFocus(Qt::MouseFocusReason);
        showGuide(x());
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!pointerOffset || !event->buttons().testFlag(Qt::LeftButton)) {
            cancelDrag();
            event->ignore();
            return;
        }
        showGuide(dragPosition(event));
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (!pointerOffset || event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        const int position = dragPosition(event);
        cancelDrag();
        moveSplitter(position);
        event->accept();
    }

private:
    int dragPosition(const QMouseEvent *event)
    {
        const int pointerX = splitter()->mapFromGlobal(event->globalPosition().toPoint()).x();
        return closestLegalPosition(pointerX - *pointerOffset);
    }

    void showGuide(int handleLeft)
    {
        const QRect bounds = splitter()->contentsRect();
        const qreal x = handleLeft + strokeRect().x();
        guide.show(splitter(), QRectF(x, bounds.y(), ComparisonStrokeWidth, bounds.height()),
                   palette().color(QPalette::Highlight));
    }

    std::optional<int> pointerOffset;
    QVCocoaFunctions::ComparisonDividerGuide guide;
};

class ComparisonSplitter final : public QSplitter
{
public:
    explicit ComparisonSplitter(QWidget *parent) : QSplitter(Qt::Horizontal, parent)
    {
        setHandleWidth(ComparisonHandleWidth);
    }

protected:
    QSplitterHandle *createHandle() override { return new ComparisonDividerHandle(this); }
};

QVBoxLayout *paneLayout(QWidget *pane)
{
    auto *layout = new QVBoxLayout(pane);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    return layout;
}

bool hasImage(const QVGraphicsView *view)
{
    return view && view->getCurrentFileDetails().isPixmapLoaded;
}

QString zoomLabel(qreal factor)
{
    return QVComparison::tr("%1%").arg(QLocale().toString(100 * factor, 'f', 1));
}
} // namespace

QVComparison::QVComparison(QVGraphicsView *view, QWidget *parent)
    : QWidget(parent), reference(view), active(view)
{
    auto *layout = paneLayout(this);
    splitter = new ComparisonSplitter(this);
    splitter->setObjectName(QStringLiteral("comparisonSplitter"));
    splitter->setChildrenCollapsible(false);
    splitter->setOpaqueResize(false);
    splitter->setLayoutDirection(Qt::LeftToRight);
    layout->addWidget(splitter, 1);

    referencePane = new QWidget(splitter);
    auto *pane = paneLayout(referencePane);
    pane->addWidget(reference, 1);
    splitter->addWidget(referencePane);

    layoutTimer = new QTimer(this);
    layoutTimer->setSingleShot(true);
    connect(layoutTimer, &QTimer::timeout, this, &QVComparison::restoreLayout);
    connect(splitter, &QSplitter::splitterMoved, this, [this] { restoreLayout(); });
    connect(reference, &QVGraphicsView::zoomLevelChanged, this,
            &QVComparison::scheduleHeaderRefresh);
    reference->viewport()->installEventFilter(this);
    connect(&reference->thumbnailImageCore(), &QVImageCore::imageRequestStarted, this,
            &QVComparison::stateChanged);
}

void QVComparison::ensureControls()
{
    if (toolbar)
        return;
    toolbar = new QWidget(this);
    toolbar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *controls = new QHBoxLayout(toolbar);
    controls->setContentsMargins(14, 4, 14, 4);
    controls->setSpacing(12);
    zoomLink = new QCheckBox(tr("Sync Zoom"), toolbar);
    zoomLink->setObjectName(QStringLiteral("comparisonSyncZoom"));
    zoomLink->setToolTip(tr("Zoom gestures apply the same factor to both images."));
    panLink = new QCheckBox(tr("Sync Pan"), toolbar);
    panLink->setObjectName(QStringLiteral("comparisonSyncPan"));
    panLink->setToolTip(tr("Pan by the same fraction of each image."));
    swapButton = new QPushButton(tr("Swap Sides"), toolbar);
    swapButton->setToolTip(tr("Swap positions while keeping the reference image."));
    fitBothButton = new QPushButton(tr("Fit Both"), toolbar);
    fitBothButton->setObjectName("comparisonFitBoth");
    actualSizeButton = new QPushButton(tr("100% Both"), toolbar);
    actualSizeButton->setObjectName("comparisonActualSizeBoth");
    auto *exitButton = new QPushButton(tr("Done"), toolbar);
    auto *linkControls = new QHBoxLayout;
    linkControls->addWidget(zoomLink);
    linkControls->addWidget(panLink);
    linkControls->addStretch();
    auto *commandControls = new QHBoxLayout;
    commandControls->setSpacing(ComparisonButtonSpacing);
    commandControls->addStretch();
    commandControls->addWidget(fitBothButton);
    commandControls->addWidget(actualSizeButton);
    commandControls->addWidget(swapButton);
    commandControls->addWidget(exitButton);
    controls->addLayout(linkControls, 1);
    controls->addLayout(commandControls);
    static_cast<QVBoxLayout *>(layout())->insertWidget(0, toolbar);
    toolbar->hide();

    connect(zoomLink, &QCheckBox::toggled, this, &QVComparison::stateChanged);
    connect(panLink, &QCheckBox::toggled, this, &QVComparison::stateChanged);
    connect(fitBothButton, &QPushButton::clicked, this,
            [this] { zoomBoth(Qv::CalculatedZoomMode::ZoomToFit); });
    connect(actualSizeButton, &QPushButton::clicked, this,
            [this] { zoomBoth(Qv::CalculatedZoomMode::OriginalSize); });
    connect(swapButton, &QPushButton::clicked, this, &QVComparison::swap);
    connect(exitButton, &QPushButton::clicked, this, &QVComparison::exitRequested);
    referenceHeader = makePaneHeader(referencePane, tr("Reference"), "comparisonReferenceRole");
    static_cast<QVBoxLayout *>(referencePane->layout())->insertWidget(0, referenceHeader.widget);
}

QVComparison::PaneHeader QVComparison::makePaneHeader(QWidget *parent, const QString &role,
                                                      const char *roleName)
{
    auto *header = new QWidget(parent);
    auto *column = new QVBoxLayout(header);
    column->setContentsMargins(ComparisonHeaderInset, 2, ComparisonHeaderInset, 3);
    column->setSpacing(4);
    auto *identity = new QHBoxLayout;
    identity->setSpacing(8);
    column->addLayout(identity);
    auto *activity = new QLabel(header);
    activity->setForegroundRole(QPalette::Link);
    activity->setFixedWidth(activity->fontMetrics().horizontalAdvance(QStringLiteral("●")));
    auto *roleLabel = new QLabel(role, header);
    roleLabel->setObjectName(QString::fromLatin1(roleName));
    QFont font = roleLabel->font();
    font.setWeight(QFont::DemiBold);
    roleLabel->setFont(font);
    auto *filename = new QLabel(header);
    filename->setTextFormat(Qt::PlainText);
    filename->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *zoom = new QLabel(header);
    zoom->setForegroundRole(QPalette::PlaceholderText);
    identity->addWidget(roleLabel);
    identity->addWidget(activity);
    identity->addWidget(filename, 1);
    identity->addWidget(zoom);
    column->addStretch();
    return { header, activity, roleLabel, filename, zoom };
}

QVComparison::~QVComparison()
{
    QvAsync::cancel(job);
    reference->setComparison(nullptr);
    candidate = nullptr;
    // Release pane owners before the reservation member releases its charge.
    delete candidatePane;
}

bool QVComparison::canStart() const
{
    const auto &details = reference->getCurrentFileDetails();
    return details.isPixmapLoaded && details.sourceIsFile && !details.errorData
            && !reference->thumbnailImageCore().thumbnailNavigationBusy()
            && !reference->getSourceLifetime();
}

bool QVComparison::canSwap() const
{
    return hasImage(candidate);
}

bool QVComparison::syncZoom() const
{
    return !zoomLink || zoomLink->isChecked();
}
bool QVComparison::syncPan() const
{
    return !panLink || panLink->isChecked();
}
void QVComparison::setSyncZoom(bool value)
{
    if (zoomLink)
        zoomLink->setChecked(value);
}
void QVComparison::setSyncPan(bool value)
{
    if (panLink)
        panLink->setChecked(value);
}

void QVComparison::enter()
{
    if (isActive() || !canStart())
        return;
    ensureControls();
    resumeReferenceAnimation = reference->getLoadedMovie().state() == QVMovie::Running;
    if (resumeReferenceAnimation)
        reference->setPaused(true);
    referenceSession = reference->getSessionState();
    referenceInitialCenter = reference->comparisonImageCenter();
    referenceCenter = referenceInitialCenter;
    referenceViewportRect = { };
    candidateCenter = { 0.5, 0.5 };
    candidatePane = new QWidget(splitter);
    // Let the reference pane determine the shared minimum height even when feedback wraps.
    candidatePane->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    auto *column = paneLayout(candidatePane);
    candidateHeader = makePaneHeader(candidatePane, tr("Comparison"), "comparisonCandidateRole");
    auto *header = candidateHeader.widget;
    auto *row = new QHBoxLayout;
    row->setSpacing(ComparisonButtonSpacing);
    static_cast<QVBoxLayout *>(header->layout())->addLayout(row);
    choose = new QPushButton(tr("Choose comparison image…"), header);
    choose->setObjectName(QStringLiteral("comparisonChoose"));
    remove = new QPushButton(tr("Remove"), header);
    remove->setObjectName(QStringLiteral("comparisonRemove"));
    remove->setAccessibleName(tr("Remove from Comparison"));
    remove->setToolTip(remove->accessibleName());
    remove->hide();
    status = new QLabel(candidatePane);
    status->setAccessibleName(tr("Comparison image status"));
    status->setObjectName(QStringLiteral("comparisonStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setContentsMargins(14, 0, 14, 3);
    status->setWordWrap(true);
    status->setBackgroundRole(QPalette::Window);
    status->setAutoFillBackground(true);
    status->setAttribute(Qt::WA_TransparentForMouseEvents);
    status->hide();
    row->addStretch();
    row->addWidget(choose);
    row->addWidget(remove);
    column->addWidget(header);
    candidate = new QVGraphicsView(candidatePane);
    candidate->setObjectName(QStringLiteral("comparisonView"));
    candidate->setMinimumWidth(240);
    candidate->setComparison(this);
    candidate->viewport()->installEventFilter(this);
    column->addWidget(candidate, 1);
    splitter->addWidget(candidatePane);

    reference->setMinimumWidth(240);
    reference->setComparison(this);
    reference->thumbnailImageCore().setComparisonPreloadsSuspended(true);
    referenceHeader.widget->show();
    toolbar->show();
    zoomLink->setChecked(true);
    panLink->setChecked(true);
    active = reference;
    wheel = { };
    gesture = { };
    const int minimumPaneWidth = qMax(referencePane->minimumSizeHint().width(),
                                      candidatePane->minimumSizeHint().width());
    referencePane->setMinimumWidth(minimumPaneWidth);
    candidatePane->setMinimumWidth(minimumPaneWidth);
    layout()->activate();
    resetEqualWidths();
    // Reordering the panes changes which of their handles is visible.
    for (int index = 0; index < splitter->count(); ++index) {
        auto *handle = splitter->handle(index);
        handle->setFocusPolicy(Qt::StrongFocus);
        handle->setAccessibleName(tr("Comparison divider"));
        handle->installEventFilter(this);
    }
    connect(choose, &QPushButton::clicked, this, &QVComparison::chooseFile);
    connect(remove, &QPushButton::clicked, this, &QVComparison::removeCandidate);
    connect(candidate, &QVGraphicsView::zoomLevelChanged, this,
            &QVComparison::scheduleHeaderRefresh);
    connect(candidate, &QVGraphicsView::calculatedZoomModeChanged, this,
            &QVComparison::stateChanged);
    reference->setFocus();
    refreshHeaders();
    restoreLayout();
    emit stateChanged();
}

void QVComparison::cancelPending()
{
    ++selection;
    selectedPath.clear();
    QvAsync::cancel(job);
    job.reset();
}

void QVComparison::leave()
{
    if (!isActive())
        return;
    cancelPending();
    cancelInput();
    cancelDividerDrag();
    auto *oldCandidate = candidate;
    candidate = nullptr;
    active = reference;
    oldCandidate->setComparison(nullptr);
    oldCandidate->shutdownAsyncWork();
    delete candidatePane;
    candidatePane = nullptr;
    reference->setComparison(nullptr);
    reference->setMinimumWidth(0);
    referencePane->setMinimumWidth(0);
    reference->setAccessibleName(QString());
    referenceHeader.widget->hide();
    toolbar->hide();
    layout()->setContentsMargins(0, 0, 0, 0);
    layout()->activate();
    reference->loadSessionState(referenceSession);
    reference->fitOrConstrainImage();
    reference->restoreComparisonCenter(referenceInitialCenter);
    reference->refreshComparisonPresentation();
    reference->thumbnailImageCore().setComparisonPreloadsSuspended(false);
    if (std::exchange(resumeReferenceAnimation, false))
        reference->setPaused(false);
    reference->setFocus();
    emit stateChanged();
}

void QVComparison::swap()
{
    if (!canSwap())
        return;
    cancelInput();
    cancelDividerDrag();
    const QList<int> widths = splitter->sizes();
    splitter->insertWidget(0, splitter->widget(1));
    splitter->setSizes(widths);
    QWidget::setTabOrder(splitter->widget(0) == referencePane ? reference : candidate,
                         splitter->widget(0) == referencePane ? candidate : reference);
    restoreLayout();
    refreshHeaders();
    active->setFocus();
}

void QVComparison::chooseFile()
{
    if (!isActive())
        return;
    auto *dialog = new QFileDialog(this, tr("Choose comparison image"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setNameFilters(qvApp->getNameFilterList());
    NativeDialogs::applyTheme(dialog);
    if (hasImage(candidate))
        dialog->setDirectory(candidate->getCurrentFileDetails().fileInfo.absolutePath());
    else
        dialog->setDirectory(reference->getCurrentFileDetails().fileInfo.absolutePath());
    const auto owner = QPointer<QVGraphicsView>(candidate);
    connect(dialog, &QFileDialog::fileSelected, this, [this, owner](const QString &path) {
        if (owner && candidate == owner.data())
            selectFile(path);
    });
    dialog->open();
}

void QVComparison::selectFile(const QString &path)
{
    if (!isActive() || path.isEmpty())
        return;
    selectedPath = path;
    ++selection;
    setStatus(tr("Loading %1…").arg(QFileInfo(path).fileName()));
    refreshHeaders();
    if (!job)
        startPending();
}

void QVComparison::startPending()
{
    if (!isActive() || selectedPath.isEmpty())
        return;
    const QString path = selectedPath;
    const quint64 request = selection;

    job = QvAsync::run(
            *this, [path] { return QVImageLoader::readComparisonImage(path); },
            [this, request](QVImageLoader::Result result) {
                job.reset();
                if (request != selection) {
                    result = { };
                    startPending();
                    return;
                }
                if (!isActive())
                    return;
                selectedPath.clear();
                if (result.errorData) {
                    setStatus(result.errorData->errorString, true);
                    refreshHeaders();
                    return;
                }
                cancelInput();
                candidateCenter = { 0.5, 0.5 };
                candidate->thumbnailImageCore().commitComparisonImage(result);
                candidate->setCalculatedZoomMode(Qv::CalculatedZoomMode::ZoomToFit, true);
                candidate->fitOrConstrainImage();
                candidate->centerImage();
                setStatus(QString());
                refreshHeaders();
                QAccessibleEvent loaded(candidate, QAccessible::NameChanged);
                QAccessible::updateAccessibility(&loaded);
                emit stateChanged();
            },
            0, QvAsync::Lane::Comparison);
}

void QVComparison::removeCandidate()
{
    if (!isActive())
        return;
    cancelPending();
    cancelInput();
    active = reference;
    candidate->closeImage();
    candidateCenter = { 0.5, 0.5 };
    setStatus(tr("Choose or drop an image in this pane."));
    refreshHeaders();
    choose->setFocus();
    emit stateChanged();
}

void QVComparison::setStatus(const QString &message, bool announce)
{
    if (status->text() == message)
        return;
    status->setText(message);
    layoutStatus();
    status->setVisible(!message.isEmpty());
    status->raise();
    status->setToolTip(message);
    status->setAccessibleName(message.isEmpty() ? tr("Comparison image status") : message);
    if (announce && status->isVisible()) {
        QAccessibleEvent event(status, QAccessible::Alert);
        QAccessible::updateAccessibility(&event);
    }
}

void QVComparison::layoutStatus()
{
    auto *viewport = candidate->viewport();
    const int width = viewport->width();
    const int height = qBound(0, status->heightForWidth(width), viewport->height());
    status->setGeometry(QRect(viewport->mapTo(candidatePane, QPoint()), QSize(width, height)));
}

void QVComparison::scheduleHeaderRefresh()
{
    if (!isActive() || headerRefreshPending)
        return;
    headerRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        headerRefreshPending = false;
        refreshHeaders();
    });
}

void QVComparison::refreshHeaders()
{
    if (!isActive())
        return;
    const bool referenceOnLeft = splitter->indexOf(referencePane) == 0;
    const auto *handle = static_cast<const ComparisonDividerHandle *>(splitter->handle(1));
    // The right pane starts after the handle, while its title is measured from the painted line.
    const int rightInset =
            ComparisonHeaderInset - qRound(handle->width() - handle->strokeRect().right());
    const auto updateTitle = [this, rightInset](QVGraphicsView *view, const PaneHeader &header,
                                                bool left) {
        auto *layout = header.widget->layout();
        auto margins = layout->contentsMargins();
        margins.setLeft(left ? ComparisonHeaderInset : rightInset);
        layout->setContentsMargins(margins);
        const auto &file = view->getCurrentFileDetails().fileInfo;
        const bool loaded = hasImage(view);
        const QString filename = loaded ? file.fileName() : QString();
        const QString zoom = loaded ? zoomLabel(view->getZoomLevel()) : QString();
        header.zoom->setText(zoom);
        layout->activate();
        header.activity->setText(view == active ? QStringLiteral("●") : QString());
        header.filename->setText(header.filename->fontMetrics().elidedText(
                filename, Qt::ElideMiddle, header.filename->width()));
        header.filename->setToolTip(loaded ? file.absoluteFilePath().toHtmlEscaped() : QString());
        const QString identity = loaded
                ? tr("%1 · %2 · %3").arg(header.role->text(), filename, zoom)
                : header.role->text();
        QString pane =
                left ? tr("Left pane, %1").arg(identity) : tr("Right pane, %1").arg(identity);
        if (view == active)
            pane = tr("Active pane: %1").arg(pane);
        view->setAccessibleName(pane);
    };
    updateTitle(reference, referenceHeader, referenceOnLeft);
    updateTitle(candidate, candidateHeader, !referenceOnLeft);
    const bool ready = hasImage(candidate);
    choose->setText(ready ? tr("Replace…") : tr("Choose comparison image…"));
    remove->setVisible(ready || !selectedPath.isEmpty());
    swapButton->setEnabled(ready);
    fitBothButton->setEnabled(ready);
    actualSizeButton->setEnabled(ready);
    referenceHeader.widget->setFixedHeight(candidateHeader.widget->sizeHint().height());
}

void QVComparison::activate(QVGraphicsView *view)
{
    if (!isActive() || (view != reference && view != candidate) || active == view
        || !hasImage(view))
        return;
    active = view;
    refreshHeaders();
    emit stateChanged();
}

QVGraphicsView *QVComparison::linkedView(QVGraphicsView *source, bool enabled) const
{
    if (!enabled || !hasImage(source))
        return nullptr;
    auto *other = source == reference ? candidate : reference;
    return hasImage(other) ? other : nullptr;
}

void QVComparison::rememberCenter(QVGraphicsView *view)
{
    (view == reference ? referenceCenter : candidateCenter) = view->comparisonImageCenter();
}

void QVComparison::pan(QVGraphicsView *source, QPointF delta, CocoaPanClock *clock)
{
    if (!hasImage(source) || delta.isNull())
        return;
    activate(source);
    const QSizeF sourceSize = source->imageViewportRect().size();
    const QPointF used = source->moveForPan(delta, clock);
    if (used.isNull())
        return;
    rememberCenter(source);
    auto *peer = linkedView(source, syncPan());
    if (!peer || sourceSize.isEmpty())
        return;
    const QSizeF peerSize = peer->imageViewportRect().size();
    const QPointF mapped(used.x() * peerSize.width() / sourceSize.width() * source->getRtlFlip()
                                 * peer->getRtlFlip(),
                         used.y() * peerSize.height() / sourceSize.height());
    if (!peer->moveForPan(mapped, clock).isNull())
        rememberCenter(peer);
}

void QVComparison::relativeZoom(QVGraphicsView *source, qreal factor, std::optional<QPoint> anchor)
{
    if (!hasImage(source) || !std::isfinite(factor) || factor <= 0)
        return;
    activate(source);
    auto *peer = linkedView(source, syncZoom());
    qreal minimum = source->minimumViewZoom() / source->getZoomLevel();
    qreal maximum = Qv::MaximumZoomLevel / source->getZoomLevel();
    if (peer) {
        minimum = qMax(minimum, peer->minimumViewZoom() / peer->getZoomLevel());
        maximum = qMin(maximum, Qv::MaximumZoomLevel / peer->getZoomLevel());
    }
    const qreal common = qBound(minimum, factor, maximum);
    if (QVGraphicsView::zoomLevelsEquivalent(common, 1.0))
        return;
    const QRectF own = source->getUsableViewportRect();
    QPointF relative(0.5, 0.5);
    if (anchor && *anchor != Qv::CalculateViewportCenterPos && source->zoomToCursor
        && source->isCursorVisible && !own.isEmpty()) {
        relative = { qBound(0.0, (anchor->x() - own.left()) / own.width(), 1.0),
                     qBound(0.0, (anchor->y() - own.top()) / own.height(), 1.0) };
    }
    const auto apply = [this, common, relative](QVGraphicsView *view) {
        const QRectF rect = view->getUsableViewportRect();
        const QPointF position =
                rect.topLeft() + QPointF(relative.x() * rect.width(), relative.y() * rect.height());
        view->zoomAbsolute(common * view->getZoomLevel(), position.toPoint());
        rememberCenter(view);
    };
    apply(source);
    if (peer)
        apply(peer);
}

void QVComparison::absoluteZoom(QVGraphicsView *source, qreal level)
{
    if (!hasImage(source))
        return;
    auto *peer = linkedView(source, syncZoom());
    const qreal minimum = peer ? qMax(source->minimumViewZoom(), peer->minimumViewZoom())
                               : source->minimumViewZoom();
    level = qBound(minimum, level, Qv::MaximumZoomLevel);
    source->zoomAbsolute(level, Qv::CalculateViewportCenterPos);
    rememberCenter(source);
    if (peer) {
        peer->zoomAbsolute(level, Qv::CalculateViewportCenterPos);
        rememberCenter(peer);
    }
}

void QVComparison::calculatedZoom(QVGraphicsView *source, Qv::CalculatedZoomMode mode)
{
    if (!hasImage(source))
        return;
    if (mode == Qv::CalculatedZoomMode::OriginalSize) {
        absoluteZoom(source, 1.0);
        return;
    }
    applyCalculatedZoom(source, mode);
    if (auto *peer = linkedView(source, syncZoom()))
        applyCalculatedZoom(peer, mode);
}

void QVComparison::applyCalculatedZoom(QVGraphicsView *view, Qv::CalculatedZoomMode mode)
{
    view->setCalculatedZoomMode(mode, true, Qv::CalculateViewportCenterPos);
    if (mode == Qv::CalculatedZoomMode::ZoomToFit)
        view->centerImage();
    rememberCenter(view);
}

void QVComparison::zoomBoth(Qv::CalculatedZoomMode mode)
{
    if (!canSwap())
        return;
    for (auto *view : { reference, candidate }) {
        if (mode == Qv::CalculatedZoomMode::OriginalSize) {
            view->setCalculatedZoomMode(std::nullopt);
            if (view->getZoomLevel() == 1.0)
                continue;
            view->zoomAbsolute(1.0, Qv::CalculateViewportCenterPos);
            rememberCenter(view);
        } else {
            applyCalculatedZoom(view, mode);
        }
    }
}

QVGraphicsView *QVComparison::InputSequence::target(QVGraphicsView *receiver, bool begin)
{
    if (begin || (!owner && !blocked)) {
        owner = receiver;
        blocked = false;
    }
    return blocked ? nullptr : owner;
}

QVGraphicsView *QVComparison::wheelTarget(QVGraphicsView *receiver, Qt::ScrollPhase phase)
{
    if (phase == Qt::NoScrollPhase || phase == Qt::ScrollBegin)
        activate(receiver);
    if (phase == Qt::NoScrollPhase)
        return receiver;
    auto *view = wheel.target(receiver, phase == Qt::ScrollBegin);
    if (phase == Qt::ScrollEnd)
        wheel = { };
    return view;
}

QVGraphicsView *QVComparison::gestureTarget(QVGraphicsView *receiver, Qt::NativeGestureType type)
{
    if (type == Qt::BeginNativeGesture)
        activate(receiver);
    auto *view = gesture.target(receiver, type == Qt::BeginNativeGesture);
    // Linked zoom calls the peer directly, bypassing its gesture boundaries.
    if (view && (type == Qt::BeginNativeGesture || type == Qt::EndNativeGesture)) {
        if (auto *peer = linkedView(view, syncZoom()))
            peer->zoomRemainder.reset();
    }
    if (type == Qt::EndNativeGesture)
        gesture = { };
    return view;
}

void QVComparison::cancelInput()
{
    if (!isActive())
        return;
    wheel.blocked = wheel.owner != nullptr;
    gesture.blocked = gesture.owner != nullptr;
    reference->cancelComparisonInput();
    candidate->cancelComparisonInput();
}

void QVComparison::cancelDividerDrag()
{
    if (auto *handle = splitter->handle(1))
        static_cast<ComparisonDividerHandle *>(handle)->cancelDrag();
}

void QVComparison::resetEqualWidths()
{
    const int available = splitter->contentsRect().width() - splitter->handle(1)->width();
    const int widthPerPane = qMax(referencePane->minimumWidth(), (available + 1) / 2);
    splitter->setSizes({ widthPerPane, widthPerPane });
}

void QVComparison::scheduleLayout()
{
    if (isActive() && !layoutTimer->isActive())
        layoutTimer->start(0);
}

void QVComparison::restoreLayout()
{
    if (!isActive())
        return;
    auto *controls = static_cast<QHBoxLayout *>(toolbar->layout());
    const auto margins = controls->contentsMargins();
    const int controlsWidth = controls->itemAt(0)->layout()->sizeHint().width()
            + controls->itemAt(1)->layout()->sizeHint().width() + controls->spacing()
            + margins.left() + margins.right();
    controls->setDirection(width() < controlsWidth ? QBoxLayout::TopToBottom
                                                   : QBoxLayout::LeftToRight);
    if (const auto *owner = qobject_cast<const MainWindow *>(window())) {
        const int overlap = qMax(0, owner->getTitlebarOverlap() - mapTo(owner, QPoint()).y());
        if (layout()->contentsMargins().top() != overlap) {
            layout()->setContentsMargins(0, overlap, 0, 0);
            layout()->activate();
        }
    }
    // Candidate-only layout changes must not replay the reference pan anchor.
    if (reference->getUsableViewportRect() != referenceViewportRect) {
        reference->restoreComparisonCenter(referenceCenter);
        referenceViewportRect = reference->getUsableViewportRect();
    }
    if (hasImage(candidate))
        candidate->restoreComparisonCenter(candidateCenter);
    reference->refreshComparisonPresentation();
    candidate->refreshComparisonPresentation();
    layoutStatus();
    refreshHeaders();
}

bool QVComparison::eventFilter(QObject *watched, QEvent *event)
{
    if (!isActive())
        return QWidget::eventFilter(watched, event);
    if (watched == splitter->handle(1)) {
        if (event->type() == QEvent::MouseButtonDblClick
            && static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
            cancelDividerDrag();
            resetEqualWidths();
            restoreLayout();
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Left || key->key() == Qt::Key_Right) {
                auto widths = splitter->sizes();
                const int delta = key->key() == Qt::Key_Left ? -16 : 16;
                widths[0] += delta;
                widths[1] -= delta;
                splitter->setSizes(widths);
                restoreLayout();
                return true;
            }
        }
    } else if (event->type() == QEvent::Resize || event->type() == QEvent::Move) {
        scheduleLayout();
    }
    return QWidget::eventFilter(watched, event);
}
