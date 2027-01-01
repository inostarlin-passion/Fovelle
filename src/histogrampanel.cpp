#include "histogrampanel.h"
#include <QAccessible>
#include <QComboBox>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QTextDocument>
#include <QVBoxLayout>
#include <cmath>

namespace {
using namespace Histogram;
constexpr int inset = 3;
constexpr int firstChannel(int mode)
{
    return mode == 1 ? Luminance : qMax(0, mode - 2);
}
constexpr int lastChannel(int mode)
{
    return mode == 0 ? Blue : firstChannel(mode);
}

QString percent(quint64 value, quint64 total)
{
    const QLocale locale;
    const auto suffix = locale.percent();
    if (!value || value == total)
        return locale.toString(value ? 100 : 0) + suffix;
    const double p = 100. * value / total;
    if (p < .01)
        return "<" + locale.toString(.01, 'f', 2) + suffix;
    if (p >= 99.995)
        return ">" + locale.toString(99.99, 'f', 2) + suffix;
    return locale.toString(p, 'f', 2) + suffix;
}
} // namespace

HistogramChart::HistogramChart(QWidget *parent) : QSlider(Qt::Horizontal, parent)
{
    setObjectName("histogramChart");
    setLayoutDirection(Qt::LeftToRight);
    setRange(0, 255);
    setValue(128);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_MacShowFocusRect, false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    connect(this, &QSlider::valueChanged, this, [this](int bin) {
        transientBin = fixed ? -1 : bin;
        emit selectionChanged(true);
        update();
    });
}

void HistogramChart::display(const Result *value, int selectedMode, bool logarithmic)
{
    if (!value || result != value) {
        fixed = false;
        transientBin = -1;
        const QSignalBlocker blocker(this);
        setValue(128);
    }
    if (mode != selectedMode || logScale != logarithmic)
        transientBin = -1;
    result = value;
    mode = selectedMode;
    logScale = logarithmic;
    setEnabled(value != nullptr);
    update();
}

int HistogramChart::selection() const
{
    if (!result)
        return -1;
    return fixed ? value() : transientBin;
}

int HistogramChart::binAt(qreal x) const
{
    return qBound(0, int(std::floor(256 * (x - inset) / (width() - 2 * inset))), 255);
}

void HistogramChart::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor(24, 27, 33));
    const int h = height() - 24 - inset;
    const int spanWidth = width() - 2 * inset;
    const double w = spanWidth / 256.;
    painter.save();
    painter.translate(inset, inset);
    painter.setPen(QColor(59, 64, 74));
    for (int i = 1; i < 4; ++i) {
        painter.drawLine(i * spanWidth / 4, 0, i * spanWidth / 4, h);
        painter.drawLine(0, i * h / 4, spanWidth, i * h / 4);
    }
    painter.setPen(QColor(220, 224, 232));
    for (int i : { 0, 64, 128, 192, 255 }) {
        const auto label = QString::number(i);
        const int span = fontMetrics().horizontalAdvance(label);
        painter.drawText(qBound(5, int((i + .5) * w) - span / 2, spanWidth - span - 5),
                         height() - 6 - inset, label);
    }
    if (result) {
        quint64 peak = 0;
        for (int c = firstChannel(mode); c <= lastChannel(mode); ++c)
            for (auto n : result->bins[c])
                peak = qMax(peak, n);
        if (peak) {
            const double divisor = logScale ? std::log1p(double(peak)) : double(peak);
            static const QColor colors[] = { { },
                                             { 240, 81, 94 },
                                             { 59, 193, 117 },
                                             { 238, 208, 80 },
                                             { 83, 145, 255 },
                                             { 222, 115, 225 },
                                             { 83, 211, 218 },
                                             { 222, 226, 233 },
                                             { 222, 226, 233 } };
            for (int i = 0; i < 256; ++i) {
                std::array<std::pair<double, int>, 3> bars{ };
                int mask = 0, used = 0;
                for (int c = firstChannel(mode); c <= lastChannel(mode); ++c) {
                    const double n = result->bins[c][i];
                    if (n) {
                        bars[used++] = { h * (logScale ? std::log1p(n) : n) / divisor, 1 << c };
                        mask |= 1 << c;
                    }
                }
                std::sort(bars.begin(), bars.begin() + used);
                double bottom = 0;
                for (int j = 0; j < used; ++j) {
                    const auto [top, bit] = bars[j];
                    if (top > bottom) {
                        painter.fillRect(QRectF(i * w, h - top, w, top - bottom), colors[mask]);
                        int outline = bit;
                        for (int k = j + 1; k < used && bars[k].first == top; ++k)
                            outline |= bars[k].second;
                        painter.fillRect(QRectF(i * w, h - top, w, qMin(1., top - bottom)),
                                         colors[outline].lighter(125));
                    }
                    bottom = top;
                    mask &= ~bit;
                }
            }
        }
        if (selection() >= 0) {
            const double x = (selection() + .5) * w;
            painter.setPen(QPen(QColor(0, 0, 0, 140), 2));
            painter.drawLine(QLineF(x, 0, x, h));
            painter.setPen(QPen(Qt::white, 1, fixed ? Qt::SolidLine : Qt::DashLine));
            painter.drawLine(QLineF(x, 0, x, h));
        }
    }
    painter.restore();
    painter.setPen(QPen(QColor(111, 120, 132), 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

void HistogramChart::pin(int bin)
{
    fixed = true;
    transientBin = -1;
    if (value() != bin)
        setValue(bin);
    else
        emit selectionChanged(true);
    update();
}

void HistogramChart::mouseMoveEvent(QMouseEvent *event)
{
    if (fixed)
        return;
    transientBin = binAt(event->position().x());
    emit selectionChanged(false);
    update();
}

void HistogramChart::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    if (!fixed)
        pin(binAt(event->position().x()));
    else {
        fixed = false;
        mouseMoveEvent(event);
    }
}

void HistogramChart::leaveEvent(QEvent *)
{
    transientBin = -1;
    emit selectionChanged(false);
    update();
}

void HistogramChart::keyPressEvent(QKeyEvent *event)
{
    int bin = value();
    switch (event->key()) {
    case Qt::Key_Space:
        if (!fixed) {
            pin(transientBin >= 0 ? transientBin : value());
            return;
        }
        fixed = false;
        transientBin = -1;
        emit selectionChanged(true);
        update();
        return;
    case Qt::Key_Left:
        bin = qMax(0, bin - 1);
        break;
    case Qt::Key_Right:
        bin = qMin(255, bin + 1);
        break;
    case Qt::Key_Home:
        bin = 0;
        break;
    case Qt::Key_End:
        bin = 255;
        break;
    default:
        QSlider::keyPressEvent(event);
        return;
    }
    if (bin != value())
        setValue(bin);
    else if (!fixed) {
        transientBin = bin;
        emit selectionChanged(true);
        update();
    }
}

void HistogramChart::wheelEvent(QWheelEvent *event)
{
    event->ignore();
}

void HistogramChart::focusOutEvent(QFocusEvent *event)
{
    QSlider::focusOutEvent(event);
    transientBin = -1;
    emit selectionChanged(false);
    update();
}

HistogramPanel::HistogramPanel(QWidget *parent, int selectedMode, int selectedScale)
    : QDialog(parent, Qt::Tool | Qt::WindowTitleHint | Qt::WindowCloseButtonHint)
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    setObjectName("histogramPanel");
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(7);
    auto label = [&] {
        auto *item = new QLabel(this);
        item->setTextFormat(Qt::PlainText);
        layout->addWidget(item);
        return item;
    };
    name = label();
    auto font = name->font();
    font.setBold(true);
    name->setFont(font);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    source = label();
    source->setWordWrap(true);
    auto *controls = new QHBoxLayout;
    layout->addLayout(controls);
    mode = new QComboBox(this);
    mode->setObjectName("histogramMode");
    scale = new QComboBox(this);
    scale->setObjectName("histogramScale");
    controls->addWidget(mode, 1);
    controls->addWidget(scale);
    legend = label();
    legend->setAlignment(Qt::AlignCenter);
    auto *endpoints = new QVBoxLayout;
    endpoints->setSpacing(1);
    layout->addLayout(endpoints);
    left = new QPushButton(this);
    right = new QPushButton(this);
    for (auto *button : { left, right }) {
        button->setAutoDefault(false);
        button->setLayoutDirection(Qt::LeftToRight);
        endpoints->addWidget(button);
    }
    chart = new HistogramChart(this);
    layout->addWidget(chart, 1);
    chart->setMinimumSize(256 + 2 * inset, 112 + 24 + inset);
    reading = label();
    reading->setWordWrap(true);
    reading->setMinimumHeight(fontMetrics().lineSpacing() * 4 + 4);
    reading->setAlignment(Qt::AlignTop | Qt::AlignLeading);
    retry = new QPushButton(this);
    layout->addWidget(retry);
    translate();
    mode->setCurrentIndex(qBound(0, selectedMode, 4));
    scale->setCurrentIndex(qBound(0, selectedScale, 1));
    connect(left, &QPushButton::clicked, this, [this] { chart->pin(0); });
    connect(right, &QPushButton::clicked, this, [this] { chart->pin(255); });
    connect(chart, &HistogramChart::selectionChanged, this, &HistogramPanel::readout);
    connect(retry, &QPushButton::clicked, this, &HistogramPanel::retryRequested);
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int index) {
        QSettings().setValue("histogram/mode", index);
        refresh();
    });
    connect(scale, &QComboBox::currentIndexChanged, this, [this](int index) {
        QSettings().setValue("histogram/scale", index);
        refresh();
    });
    resize(370, 450);
}

void HistogramPanel::translate()
{
    setWindowTitle(tr("Histogram"));
    const QSignalBlocker blockMode(mode), blockScale(scale);
    const int m = qMax(0, mode->currentIndex()), s = qMax(0, scale->currentIndex());
    mode->clear();
    mode->addItems({ "RGB", tr("Luminance"), tr("R · Red"), tr("G · Green"), tr("B · Blue") });
    mode->setCurrentIndex(m);
    mode->setAccessibleName(tr("Channel"));
    scale->clear();
    scale->addItems({ tr("Linear"), tr("Logarithmic") });
    scale->setCurrentIndex(s);
    scale->setAccessibleName(tr("Scale"));
    retry->setText(tr("Retry"));
    left->setToolTip(tr("Endpoints count the darkest and brightest converted levels. They may "
                        "include intentional solid colors."));
    right->setToolTip(left->toolTip());
}

void HistogramPanel::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        translate();
        refresh();
    }
}

QString HistogramPanel::levels(int bin, bool detailed) const
{
    const int m = mode->currentIndex();
    QStringList parts;
    const QLocale locale;
    for (int c = firstChannel(m); c <= lastChannel(m); ++c) {
        const quint64 n = data.bins[c][bin];
        const auto channel = c == Luminance ? tr("Luminance") : QString("RGB").mid(c, 1);
        parts << channel + "  "
                        + (detailed ? locale.toString(n) + " / " + locale.toString(data.count)
                                           + "   "
                                    : QString())
                        + percent(n, data.count);
    }
    return tr("Level %1").arg(bin) + (detailed ? "\n" : "   ")
            + parts.join(detailed ? "\n" : "   ");
}

QString HistogramPanel::statusText() const
{
    switch (data.status) {
    case Status::Empty:
        return tr("No image open");
    case Status::Loading:
        return tr("Loading…");
    case Status::Unreadable:
        return tr("Cannot read image");
    case Status::Playing:
        return tr("Pause to inspect the current frame");
    case Status::Vector:
        return tr("Vector images have no fixed pixel size");
    case Status::Transparent:
        return tr("No visible pixels");
    case Status::ColorError:
        return tr("Cannot determine pixel colors");
    case Status::Memory:
        return tr("Insufficient memory. Try again later.");
    case Status::Ready:
        return tr("%1 valid pixels").arg(QLocale().toString(data.count));
    case Status::Canceled:
    case Status::Failed:
        return tr("Histogram unavailable");
    }
    Q_UNREACHABLE();
}

void HistogramPanel::readout(bool speak)
{
    const int bin = chart->selection();
    reading->setText(bin < 0 ? statusText() : levels(bin, true));
    if (speak || (chart->hasFocus() && bin == chart->value()))
        chart->setAccessibleDescription(
                left->text() + " " + right->text() + " " + statusText()
                + (chart->isEnabled() ? " " + levels(chart->value(), true) : QString()));
    if (speak)
        announce(legend->text() + " " + reading->text());
}

void HistogramPanel::announce(const QString &text)
{
    if (!isVisible() || !QAccessible::isActive())
        return;
    QAccessibleAnnouncementEvent event(chart, text);
    QAccessible::updateAccessibility(&event);
}

void HistogramPanel::setRole(const QString &newRole)
{
    role = newRole;
    refresh();
}

void HistogramPanel::display(Result value, const QString &newRole)
{
    chart->display(nullptr, 0, false);
    data = std::move(value);
    setRole(newRole);
    if (data.status != Status::Loading && data.status != Status::Playing)
        announce(chart->accessibleName() + " " + statusText());
}

void HistogramPanel::refresh()
{
    const auto &info = data.description;
    const bool ready = data.status == Status::Ready;
    QStringList parts;
    if (!role.isEmpty())
        parts << role;
    if (!info.name.isEmpty())
        parts << info.name;
    else if (!info.size.isEmpty())
        parts << tr("Clipboard");
    const auto title = parts.join(" · ");
    name->setToolTip(Qt::convertFromPlainText(title));
    name->setAccessibleName(title);
    name->setText(name->fontMetrics().elidedText(title, Qt::ElideMiddle, qMax(256, width() - 44)));
    parts.clear();
    if (info.movie)
        parts << tr("Frame %1").arg(info.key.index + 1);
    else if (info.pages)
        parts << tr("Page %1").arg(info.key.index + 1);
    if (!info.size.isEmpty()) {
        parts << QString("%1 × %2").arg(info.size.width()).arg(info.size.height());
        if (info.raw)
            parts << (info.preview ? tr("RAW preview") : tr("Developed RAW"));
        else
            parts << (info.preview ? tr("Preview") : tr("Full image"));
        if (info.mapped)
            parts << tr("HDR to SDR");
        if (ready || data.status == Status::Transparent)
            parts << (info.assumed ? tr("Assumed sRGB") : QString("sRGB"));
    }
    source->setText(parts.join(" · "));
    source->setToolTip(info.preview ? tr("Preview only. Original endpoints may differ.")
                                    : QString());
    const int m = mode->currentIndex();
    legend->setText(m == 0 ? mode->itemText(2) + "     " + mode->itemText(3) + "     "
                                    + mode->itemText(4)
                            : m == 1 ? tr("Luminance · sRGB gray")
                                     : mode->currentText());
    left->setEnabled(ready);
    right->setEnabled(ready);
    left->setText(ready ? levels(0, false) : tr("Level %1").arg(0));
    right->setText(ready ? levels(255, false) : tr("Level %1").arg(255));
    retry->setVisible(data.status == Status::Memory || data.status == Status::Failed);
    chart->display(ready ? &data : nullptr, m, scale->currentIndex() == 1);
    chart->setAccessibleName(title + " " + source->text() + " " + legend->text());
    chart->setAccessibleDescription(left->text() + " " + right->text() + " " + statusText());
    readout(false);
}
