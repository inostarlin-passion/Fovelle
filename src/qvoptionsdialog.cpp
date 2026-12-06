#include "qvoptionsdialog.h"
#include "qvsettingswidgets.h"
#include "ui_qvoptionsdialog.h"
#include "qvapplication.h"
#include "qvshortcutdialog.h"
#include "qvcocoafunctions.h"
#include "nativedialogs.h"

#include <QMessageBox>
#include <QApplication>
#include <QSettings>
#include <QWindow>
#include <QSignalBlocker>
#include <QTimer>
#include <QGridLayout>
#include <QTabBar>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QHeaderView>
#include <QEasingCurve>
#include <QPropertyAnimation>
#include <QProxyStyle>
#include <QScrollBar>
#include <QStyle>
#include <QStyleHints>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QAbstractButton>
#include <QLabel>
#include <QScreen>
#include <QDynamicPropertyChangeEvent>
#include <QCursor>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QShortcut>
#include <QStyleOptionComboBox>
#include <QStyleOptionHeader>
#include <QStyleOptionSpinBox>

namespace {
constexpr int SettingsWidth = 500;
constexpr int SettingsMinimumWidth = 460;
constexpr int SettingsRowHeight = 32;

class GeneralScrollBarStyle : public QProxyStyle
{
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *data) const override
    {
        if (hint == SH_ScrollBar_Transient)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, data);
    }
};

void configureSeparator(QFrame *separator)
{
    separator->setFrameShape(QFrame::NoFrame);
    separator->setBackgroundRole(QPalette::Window);
    separator->setAutoFillBackground(true);
    separator->setFixedHeight(1);
}

QColor settingsTint(const QPalette &palette, const qreal weight)
{
    const QColor base = palette.color(QPalette::Window);
    const QColor text = palette.color(QPalette::WindowText);
    return QColor::fromRgbF(base.redF() + (text.redF() - base.redF()) * weight,
                            base.greenF() + (text.greenF() - base.greenF()) * weight,
                            base.blueF() + (text.blueF() - base.blueF()) * weight);
}

class ShortcutsHeader : public QHeaderView
{
public:
    explicit ShortcutsHeader(QWidget *parent) : QHeaderView(Qt::Horizontal, parent) { }

protected:
    void paintSection(QPainter *painter, const QRect &rect, int logicalIndex) const override
    {
        QStyleOptionHeader option;
        initStyleOption(&option);
        initStyleOptionForIndex(&option, logicalIndex);
        option.rect = rect.adjusted(5, 0, -5, 0);
        painter->fillRect(rect, option.palette.window());
        style()->drawControl(QStyle::CE_HeaderLabel, &option, painter, this);
        painter->setPen(settingsTint(option.palette,
                                     QVCocoaFunctions::increaseSettingsContrast() ? 0.42 : 0.13));
        painter->drawLine(rect.bottomLeft(), rect.bottomRight());
    }
};

void configureForms(QWidget *page)
{
    for (auto *form : page->findChildren<QGridLayout *>()) {
        for (int row = 0; row < form->rowCount(); ++row) {
            auto *labelItem = form->itemAtPosition(row, 0);
            auto *fieldItem = form->itemAtPosition(row, 1);
            if (!labelItem || !fieldItem || labelItem == fieldItem)
                continue;

            form->setRowMinimumHeight(row, SettingsRowHeight);
            auto *label = qobject_cast<QLabel *>(labelItem->widget());
            auto *field = fieldItem->widget();
            label->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            field->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            QWidget *editor = field;
            if (auto *spin = field->findChild<QDoubleSpinBox *>())
                editor = spin;
            else if (auto *button = field->findChild<QPushButton *>())
                editor = button;
            label->setBuddy(editor);
            if (qobject_cast<QCheckBox *>(editor)) {
                editor->setFixedSize(editor->sizeHint());
                editor->setAccessibleName(label->text().remove(QLatin1Char('&')));
            }
            if (auto *popup = qobject_cast<QComboBox *>(field)) {
                popup->setSizeAdjustPolicy(QComboBox::AdjustToContents);
                popup->setAttribute(Qt::WA_Hover);
                popup->setCursor(Qt::PointingHandCursor);
            }
        }
    }
    for (auto *line : page->findChildren<QFrame *>()) {
        if (line->objectName().endsWith(QStringLiteral("Separator")))
            configureSeparator(line);
    }
}

int measureForm(QWidget *content, int formWidth)
{
    auto *layout = content->layout();
    for (auto *popup : content->findChildren<QComboBox *>()) {
        const QSize hint = popup->sizeHint().expandedTo(popup->minimumSizeHint());
        popup->setFixedSize(hint.width(), qMax(24, hint.height()));
    }
    layout->setAlignment(Qt::AlignTop);
    return qMax(layout->minimumSize().height(), layout->heightForWidth(formWidth));
}

void invalidateFormGeometry(QWidget *widget)
{
    for (auto *child : widget->findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
        invalidateFormGeometry(child);
    if (auto *layout = widget->layout())
        layout->invalidate();
    widget->updateGeometry();
}

int shortcutIndex(const QTableWidget *table, const int row)
{
    const auto *item = table->item(row, 0);
    if (!item || !item->data(Qt::UserRole).isValid())
        return -1;
    return item->data(Qt::UserRole).toInt();
}
} // namespace

void QVSettingsGroup::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool contrast = QVCocoaFunctions::increaseSettingsContrast();
    painter.setBrush(settingsTint(palette(), 0.055));
    painter.setPen(contrast ? QPen(settingsTint(palette(), 0.45)) : Qt::NoPen);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
}

void QVSettingsPopup::paintEvent(QPaintEvent *)
{
    QStyleOptionComboBox option;
    initStyleOption(&option);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool contrast = QVCocoaFunctions::increaseSettingsContrast();
    const bool popupOpen = option.state.testFlag(QStyle::State_On);
    const bool hovered = isEnabled()
            && (popupOpen || (underMouse() && rect().contains(mapFromGlobal(QCursor::pos()))));
    const bool showFocus = hasFocus() && keyboardFocus;
    if (hovered || showFocus) {
        painter.setBrush(hovered ? settingsTint(palette(), popupOpen ? 0.17 : 0.1)
                                 : QColor(Qt::transparent));
        painter.setPen(showFocus ? QPen(option.palette.color(QPalette::Highlight), 2) : Qt::NoPen);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 2, -1, -2), 6, 6);
    }
    const QColor text = isEnabled() ? settingsTint(palette(), contrast ? 0.92 : 0.72)
                                    : option.palette.color(QPalette::Disabled, QPalette::Text);
    painter.setPen(text);
    const QRect textRect = rect().adjusted(7, 0, -22, 0);
    painter.drawText(
            textRect, Qt::AlignRight | Qt::AlignVCenter,
            fontMetrics().elidedText(option.currentText, Qt::ElideRight, textRect.width()));
    const qreal x = width() - 10;
    const qreal y = height() / 2.0;
    QPainterPath chevron;
    chevron.moveTo(x - 3, y - 1);
    chevron.lineTo(x, y - 4);
    chevron.lineTo(x + 3, y - 1);
    chevron.moveTo(x - 3, y + 1);
    chevron.lineTo(x, y + 4);
    chevron.lineTo(x + 3, y + 1);
    painter.setPen(QPen(text, contrast ? 1.6 : 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(chevron);
}

void QVSettingsPopup::focusInEvent(QFocusEvent *event)
{
    if (event->reason() != Qt::PopupFocusReason && event->reason() != Qt::ActiveWindowFocusReason)
        keyboardFocus = event->reason() != Qt::MouseFocusReason;
    QComboBox::focusInEvent(event);
}

void QVSettingsPopup::mousePressEvent(QMouseEvent *event)
{
    keyboardFocus = false;
    update();
    QComboBox::mousePressEvent(event);
}

void QVSettingsPopup::keyPressEvent(QKeyEvent *event)
{
    keyboardFocus = true;
    update();
    QComboBox::keyPressEvent(event);
}

QVSettingsSwitch::QVSettingsSwitch(QWidget *parent) : QCheckBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize QVSettingsSwitch::sizeHint() const
{
    return { 42, SettingsRowHeight };
}

QSize QVSettingsSwitch::minimumSizeHint() const
{
    return sizeHint();
}

bool QVSettingsSwitch::hitButton(const QPoint &position) const
{
    return rect().contains(position);
}

void QVSettingsSwitch::paintEvent(QPaintEvent *event)
{
    const QImage image = QVCocoaFunctions::settingsSwitchImage(
            window()->windowHandle(), isChecked(), isEnabled(), devicePixelRatioF());
    if (image.isNull()) {
        QCheckBox::paintEvent(event);
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (hasFocus()) {
        painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        painter.drawRoundedRect(QRectF(rect()).adjusted(2, 4, -2, -4), 7, 7);
    }
    if (isDown())
        painter.setOpacity(0.8);
    const QSizeF size = QSizeF(image.size()) / image.devicePixelRatio();
    painter.drawImage(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), image);
}

void QVSettingsNumber::setUnitLabel(QLabel *label)
{
    unitLabel = label;
    label->setParent(this);
    label->setForegroundRole(QPalette::PlaceholderText);
    QFont unitFont = font();
    unitFont.setPointSizeF(qMax(10.0, unitFont.pointSizeF() - 1));
    label->setFont(unitFont);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->show();
    lineEdit()->setFrame(false);
    lineEdit()->setAlignment(Qt::AlignRight);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    updateGeometry();
    layoutEditor();
    refreshAppearance();
}

void QVSettingsNumber::refreshAppearance()
{
    QPalette editorPalette;
    editorPalette.setColor(QPalette::Base, settingsTint(palette(), 0.10));
    lineEdit()->setPalette(editorPalette);
    update();
}

QSize QVSettingsNumber::sizeHint() const
{
    const auto unitWidth = unitLabel ? unitLabel->sizeHint().width() + 4 : 0;
    const auto numberWidth = fontMetrics().horizontalAdvance(textFromValue(maximum()));
    return { qMax(86, numberWidth + unitWidth + 31), qMax(24, fontMetrics().height() + 6) };
}

QSize QVSettingsNumber::minimumSizeHint() const
{
    return sizeHint();
}

void QVSettingsNumber::layoutEditor()
{
    if (!unitLabel)
        return;
    QStyleOptionSpinBox option;
    initStyleOption(&option);
    const auto edit =
            style()->subControlRect(QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxEditField, this);
    const int unitWidth = unitLabel->sizeHint().width();
    const int unitLeft = edit.right() - unitWidth - 2;
    unitLabel->setGeometry(unitLeft, 0, unitWidth, height());
    lineEdit()->setGeometry(QRect(4, 2, qMax(1, unitLeft - 7), height() - 4));
}

void QVSettingsNumber::resizeEvent(QResizeEvent *event)
{
    QDoubleSpinBox::resizeEvent(event);
    layoutEditor();
}

void QVSettingsNumber::changeEvent(QEvent *event)
{
    QDoubleSpinBox::changeEvent(event);
    layoutEditor();
    if (unitLabel)
        refreshAppearance();
}

void QVSettingsNumber::paintEvent(QPaintEvent *)
{
    QStyleOptionSpinBox option;
    initStyleOption(&option);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool contrast = QVCocoaFunctions::increaseSettingsContrast();
    painter.setBrush(settingsTint(palette(), 0.10));
    painter.setPen(hasFocus()         ? QPen(palette().color(QPalette::Highlight), 1.5)
                           : contrast ? QPen(settingsTint(palette(), 0.45))
                                      : Qt::NoPen);
    painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 6, 6);
    const auto drawArrow = [&](QStyle::SubControl control, StepEnabledFlag enabled, int direction) {
        const QRect button = style()->subControlRect(QStyle::CC_SpinBox, &option, control, this);
        if (button.isEmpty())
            return;
        const auto group = isEnabled() && option.stepEnabled.testFlag(enabled) ? QPalette::Current
                                                                               : QPalette::Disabled;
        painter.setPen(QPen(palette().color(group, QPalette::WindowText), 1.2, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
        const QPointF center = QRectF(button).center();
        const QPointF points[] = { center + QPointF(-3, -direction), center + QPointF(0, direction),
                                   center + QPointF(3, -direction) };
        painter.drawPolyline(points, 3);
    };
    drawArrow(QStyle::SC_SpinBoxUp, StepUpEnabled, -1);
    drawArrow(QStyle::SC_SpinBoxDown, StepDownEnabled, 1);
}

QVOptionsDialog::QVOptionsDialog(QWidget *parent) : QDialog(parent), ui(new Ui::QVOptionsDialog)
{
    ui->setupUi(this);

    // Keep the native thumb visible whenever the General form needs scrolling.
    auto *bar = ui->generalScrollArea->verticalScrollBar();
    auto *barStyle = new GeneralScrollBarStyle;
    barStyle->setParent(bar);
    bar->setStyle(barStyle);

    ui->stackedWidget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    for (auto *scroll : { ui->generalScrollArea, ui->mouseScrollArea }) {
        scroll->viewport()->setBackgroundRole(QPalette::Window);
        scroll->widget()->setAutoFillBackground(false);
        configureForms(scroll->widget());
    }

    ui->slideshowTimerSpinBox->setAttribute(Qt::WA_MacSmallSize);
    ui->slideshowTimerSpinBox->setFrame(false);
    ui->slideshowTimerSpinBox->setUnitLabel(ui->slideshowIntervalUnit);
    ui->editShortcutButton->setAutoDefault(false);
    ui->editShortcutButton->setEnabled(false);
    ui->editShortcutButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    ui->shortcutsFooter->setStretch(0, 1);
    configureSeparator(ui->shortcutFooterSeparator);

    auto *table = ui->shortcutsTable;
    table->setHorizontalHeader(new ShortcutsHeader(table));
    table->setWordWrap(false);
    table->setAlternatingRowColors(true);
    table->horizontalHeader()->setSectionsClickable(false);
    ui->shortcutSearch->setAttribute(Qt::WA_MacSmallSize);
    auto *closeShortcut = new QShortcut(QKeySequence::Close, this);
    connect(closeShortcut, &QShortcut::activated, this, &QDialog::close);
    connect(ui->shortcutSearch, &QLineEdit::textChanged, this, &QVOptionsDialog::filterShortcuts);
    table->setTabKeyNavigation(false);
    table->horizontalHeaderItem(0)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeaderItem(1)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->setTextElideMode(Qt::ElideRight);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    setAttribute(Qt::WA_DeleteOnClose);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setSizeGripEnabled(false);
    setProperty("settingsVisibleShortcutRows", ShortcutsVisibleRows);
    setProperty("settingsCategoryTransitionDuration", SettingsCategoryTransitionDuration);
    setProperty("settingsCategoryTransitionActive", false);

    categorySizeAnimation = new QPropertyAnimation(this, "settingsAnimatedSize", this);
    categorySizeAnimation->setObjectName(QStringLiteral("settingsCategorySizeAnimation"));
    categorySizeAnimation->setDuration(SettingsCategoryTransitionDuration);
    categorySizeAnimation->setEasingCurve(QEasingCurve::InOutCubic);
    connect(categorySizeAnimation, &QPropertyAnimation::finished, this, [this]() {
        if (categoryTargetHeight > 0)
            setFixedSize(settingsWidth, categoryTargetHeight);
        setProperty("settingsCategoryTransitionActive", false);
    });

    ui->categoryTabs->setShape(QTabBar::RoundedNorth);
    // QTabBar remains the lightweight Qt page model used by tests and the
    // stacked widget connection.  AppKit supplies the visible Settings
    // toolbar once the native window exists.
    ui->categoryTabs->hide();

    connect(ui->categoryTabs, &QTabBar::currentChanged, this, [this](int currentIndex) {
        resizeForCategory(currentIndex);
        ui->stackedWidget->setCurrentIndex(currentIndex);
        scheduleAppearanceRefresh();

        // AppKit may move first-responder status back to the first focusable
        // Qt control after the native Settings toolbar changes panes.  The
        // toolbar is the navigation control, so a pane change must not make
        // General's Appearance combo look selected or steal keyboard input.
        QTimer::singleShot(0, this, [this]() {
            if (auto *focused = QApplication::focusWidget(); focused && focused->window() == this)
                focused->clearFocus();
        });
    });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            &QVOptionsDialog::scheduleAppearanceRefresh);
#endif
    connect(table, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int) { editShortcut(row); });
    connect(table, &QTableWidget::currentCellChanged, this, [this, table](int row, int, int, int) {
        ui->editShortcutButton->setEnabled(shortcutIndex(table, row) >= 0);
    });
    connect(ui->editShortcutButton, &QPushButton::clicked, this,
            [this, table] { editShortcut(table->currentRow()); });
    connect(ui->defaultImageViewerSwitch, &QAbstractButton::clicked, this,
            &QVOptionsDialog::associateSupportedFormats);

    qApp->installEventFilter(this);
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
                if (state == Qt::ApplicationActive && isVisible())
                    refreshFileAssociations();
            });

    QSettings settings;

    // The former Display and Miscellaneous tabs occupied indexes 0 and 1.
    // Map both to General, and shift Shortcuts/Mouse down by one.
    int selectedTab = settings.value("optionstab", 0).toInt();
    if (settings.value("optionstabversion", 0).toInt() < 2) {
        selectedTab = selectedTab <= 1 ? 0 : selectedTab - 1;
        settings.setValue("optionstab", selectedTab);
        settings.setValue("optionstabversion", 2);
        settings.sync();
    }
    populateCategories(selectedTab);
    populateComboBoxes();
    populateLanguages();

    if (QOperatingSystemVersion::current()
        < QOperatingSystemVersion(QOperatingSystemVersion::MacOS, 13))
        setWindowTitle(tr("Preferences"));

    ui->menubarCheckbox->hide();

    QString ctrlKeyName = QKeySequence(Qt::CTRL)
                                  .toString(QKeySequence::NativeText)
                                  .replace(QRegularExpression("\\+$"), "");
    ui->altDoubleClickLabel->setText(tr("%1 + Double Click").arg(ctrlKeyName));
    ui->altDragLabel->setText(tr("%1 + Drag").arg(ctrlKeyName));
    ui->altMiddleClickLabel->setText(tr("%1 + Middle Click").arg(ctrlKeyName));
    ui->altVerticalScrollLabel->setText(tr("%1 + Vertical Scroll").arg(ctrlKeyName));
    ui->altHorizontalScrollLabel->setText(tr("%1 + Horizontal Scroll").arg(ctrlKeyName));

    syncSettings(false, true);
    connect(ui->langComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &QVOptionsDialog::languageComboBoxCurrentIndexChanged);
    syncShortcuts();
    updatePageGeometry();

    connect(qvApp, &QVApplication::windowOnTopChanged, this, [this]() {
        if (windowHandle())
            windowHandle()->setFlag(Qt::WindowStaysOnTopHint, qvApp->foundOnTopWindow());
    });
}

QVOptionsDialog::~QVOptionsDialog()
{
    delete ui;
}

void QVOptionsDialog::refreshAppearance()
{
    ui->slideshowTimerSpinBox->refreshAppearance();
    const bool contrast = QVCocoaFunctions::increaseSettingsContrast();
    const QColor secondaryColor = settingsTint(palette(), contrast ? 0.95 : 0.68);
    QPalette labelPalette;
    labelPalette.setColor(QPalette::WindowText, secondaryColor);
    for (auto *label : ui->stackedWidget->findChildren<QLabel *>()) {
        if (label->objectName().endsWith(QStringLiteral("Heading"))
            || label == ui->shortcutEditHint)
            label->setPalette(labelPalette);
    }

    auto *shortcutTable = ui->shortcutsTable;
    QPalette tablePalette;
    tablePalette.setColor(QPalette::Base, palette().color(QPalette::Window));
    tablePalette.setColor(QPalette::AlternateBase, settingsTint(palette(), 0.035));
    shortcutTable->setPalette(tablePalette);
    for (int row = 0; row < shortcutTable->rowCount(); ++row) {
        if (shortcutIndex(shortcutTable, row) < 0)
            shortcutTable->item(row, 0)->setForeground(secondaryColor);
    }
    const QColor separatorColor = settingsTint(palette(), contrast ? 0.42 : 0.13);
    QPalette separatorPalette;
    separatorPalette.setColor(QPalette::Window, separatorColor);
    for (auto *separator : ui->stackedWidget->findChildren<QFrame *>()) {
        if (separator->objectName().endsWith(QStringLiteral("Separator")))
            separator->setPalette(separatorPalette);
    }
    for (auto *control : ui->stackedWidget->findChildren<QWidget *>())
        control->update();
}

void QVOptionsDialog::scheduleAppearanceRefresh()
{
    if (appearanceRefreshPending)
        return;
    appearanceRefreshPending = true;
    QTimer::singleShot(0, this, [this] {
        appearanceRefreshPending = false;
        refreshAppearance();
    });
}

void QVOptionsDialog::updatePageGeometry()
{
    refreshAppearance();
    for (auto *label : ui->stackedWidget->findChildren<QLabel *>()) {
        const bool heading = label->objectName().endsWith(QStringLiteral("Heading"));
        if (!heading && label != ui->shortcutEditHint)
            continue;
        QFont font = this->font();
        font.setPointSizeF(qMax(11.0, font.pointSizeF() - 2.0));
        if (heading)
            font.setWeight(QFont::Medium);
        label->setFont(font);
    }

    const QMargins margins = ui->verticalLayout->contentsMargins();
    if (const auto *display = screen()) {
        settingsWidth = qBound(SettingsMinimumWidth, display->availableGeometry().width() - 24,
                               SettingsWidth);
    }
    const int pageWidth = settingsWidth - margins.left() - margins.right();
    const int mouseScrollbarWidth =
            ui->mouseScrollArea->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    ui->mouse->setMinimumHeight(measureForm(ui->mouse, pageWidth - qMax(0, mouseScrollbarWidth)));

    auto *table = ui->shortcutsTable;
    const int rowHeight = qMax(26, table->fontMetrics().height() + 6);
    table->verticalHeader()->setDefaultSectionSize(rowHeight);
    const int headerHeight = table->horizontalHeader()->sizeHint().height();
    const int tableHeight =
            headerHeight + rowHeight * qMin(ShortcutsVisibleRows, table->rowCount());
    const int footerHeight = ui->shortcutsFooter->sizeHint().height()
            + ui->shortcutFooterSeparator->height() + ui->shortcutSearch->sizeHint().height()
            + 3 * ui->shortcutsLayout->spacing();
    pageHeights = { 0, tableHeight + footerHeight, ui->mouse->minimumHeight() };

    setProperty("settingsTabWidths", QVariantList{ pageWidth, pageWidth, pageWidth });
    setProperty("settingsFixedWidth", settingsWidth);
    setProperty("settingsTabWidth", pageWidth);
    pageMetricsReady = true;
    resizeForCategory(ui->categoryTabs->currentIndex(), false);
}

void QVOptionsDialog::resizeForCategory(const int categoryIndex, const bool animate)
{
    if (!pageMetricsReady || categoryIndex < 0 || categoryIndex >= pageHeights.size())
        return;

    int maximumHeight = QWIDGETSIZE_MAX;
    if (const auto *display = screen()) {
        const int nativeChrome = qMax(0, frameGeometry().height() - height());
        const int screenPadding = categoryIndex == 0 ? 0 : 20;
        maximumHeight =
                qMax(1, display->availableGeometry().height() - nativeChrome - screenPadding);
    }
    const QMargins margins = ui->verticalLayout->contentsMargins();
    if (categoryIndex == 0) {
        // Child layouts can still hold pre-polish hints when the dialog is hidden.
        invalidateFormGeometry(ui->generalContent);
        pageHeights[0] =
                measureForm(ui->generalContent, settingsWidth - margins.left() - margins.right());
        ui->generalContent->setMinimumHeight(pageHeights[0]);
    }
    const int contentHeight = pageHeights.at(categoryIndex);
    const int naturalHeight = contentHeight + margins.top() + margins.bottom();
    const int targetHeight = qMin(naturalHeight, maximumHeight);
    categoryTargetHeight = targetHeight;

    // A short opening or animation frame does not make a fitting form scrollable.
    if (categoryIndex == 0 && isVisible())
        ui->generalScrollArea->setVerticalScrollBarPolicy(
                targetHeight < naturalHeight ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);

    if (animate && isVisible() && height() != targetHeight
        && !QVCocoaFunctions::reduceThumbnailMotion()) {
        categorySizeAnimation->stop();
        setProperty("settingsCategoryTransitionActive", true);
        categorySizeAnimation->setStartValue(QSize(settingsWidth, height()));
        categorySizeAnimation->setEndValue(QSize(settingsWidth, targetHeight));
        categorySizeAnimation->start();
    } else {
        finishCategoryTransition();
    }
    setProperty("settingsCategoryIndex", categoryIndex);
    setProperty("settingsCategoryTargetWidth", settingsWidth);
    setProperty("settingsCategoryContentHeight", contentHeight);
}

QSize QVOptionsDialog::settingsAnimatedSize() const
{
    return size();
}

void QVOptionsDialog::setSettingsAnimatedSize(const QSize &size)
{
    setFixedSize(qMax(1, size.width()), qMax(1, size.height()));
}

void QVOptionsDialog::finishCategoryTransition()
{
    if (categorySizeAnimation)
        categorySizeAnimation->stop();
    if (categoryTargetHeight > 0)
        setFixedSize(settingsWidth, categoryTargetHeight);
    setProperty("settingsCategoryTransitionActive", false);
}

void QVOptionsDialog::prepareForDisplay()
{
    if (displayPrepared) {
        if (!isVisible())
            updatePageGeometry();
        return;
    }

    ensurePolished();
    // QWidget::winId() creates the native NSWindow without ordering it front.
    // The toolbar therefore contributes to frameGeometry before centering.
    (void)winId();
    if (windowHandle())
        windowHandle()->setFlag(Qt::WindowStaysOnTopHint, qvApp->foundOnTopWindow());
    NativeDialogs::applyTheme(this);
    QVCocoaFunctions::configureSettingsToolbar(windowHandle(), ui->categoryTabs);
    refreshFileAssociations();
    // Measure after AppKit installs the toolbar so the first frame includes
    // its chrome when applying the display's available-height constraint.
    updatePageGeometry();
    displayPrepared = true;
}

void QVOptionsDialog::done(int r)
{
    // Never persist an interpolated frame. Settings size is derived from the
    // selected language and page contents; only the selected category is user
    // state. A saved size would introduce a competing source of truth when a
    // fresh dialog instance is opened.
    finishCategoryTransition();

    QSettings settings;
    settings.remove("optionsgeometry");
    settings.setValue("optionstab", ui->categoryTabs->currentIndex());
    settings.setValue("optionstabversion", 2);

    QDialog::done(r);
}

void QVOptionsDialog::showEvent(QShowEvent *event)
{
    // Direct callers still receive the native toolbar and application theme;
    // QVApplication invokes this before positioning to prevent visible moves.
    prepareForDisplay();
    QDialog::showEvent(event);
    // The shown form can have different size hints from the hidden layout.
    updatePageGeometry();
    QTimer::singleShot(0, this, [this]() {
        // The native toolbar and control metrics can finish updating after show.
        if (isVisible())
            updatePageGeometry();
    });
}

void QVOptionsDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
        ui->slideshowTimerSpinBox->setUnitLabel(ui->slideshowIntervalUnit);
    }
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
        scheduleAppearanceRefresh();
    if (event->type() == QEvent::LanguageChange || event->type() == QEvent::StyleChange
        || event->type() == QEvent::FontChange) {
        QTimer::singleShot(0, this, [this]() {
            if (pageMetricsReady)
                updatePageGeometry();
        });
    }
}

void QVOptionsDialog::modifySetting(QString key, QVariant value)
{
    QSettings settings;
    settings.beginGroup("options");
    settings.setValue(key, value);
    settings.endGroup();
    settings.sync();
    qvApp->getSettingsManager().loadSettings();
    if (key == QStringLiteral("theme")) {
        NativeDialogs::applyTheme(this);
        scheduleAppearanceRefresh();
    }
}

void QVOptionsDialog::syncSettings(bool defaults, bool makeConnections)
{
    auto &settingsManager = qvApp->getSettingsManager();
    settingsManager.loadSettings();

    // theme
    syncComboBox(ui->themeComboBox, "theme", defaults, makeConnections);
    // checkerboardbackground
    syncCheckbox(ui->checkerboardBackgroundCheckbox, "checkerboardbackground", defaults,
                 makeConnections);
    // menubarenabled
    syncCheckbox(ui->menubarCheckbox, "menubarenabled", defaults, makeConnections);
    // reusewindow
    syncCheckbox(ui->reuseWindowCheckbox, "reusewindow", defaults, makeConnections);
    // Preserve the historical inverse key and its default for existing users.
    {
        const QSignalBlocker blocker(ui->keepZoomCheckbox);
        ui->keepZoomCheckbox->setChecked(!settingsManager.getBoolean("navresetszoom", defaults));
    }
    if (makeConnections)
        connect(ui->keepZoomCheckbox, &QCheckBox::toggled, this,
                [this](bool checked) { modifySetting(QStringLiteral("navresetszoom"), !checked); });
    // smoothscalingmode
    syncComboBox(ui->smoothScalingComboBox, "smoothscalingmode", defaults, makeConnections);
    // smallimageoneone
    syncCheckbox(ui->smallImagesOneToOneCheckbox, "smallimageoneone", defaults, makeConnections);
    // language
    syncComboBox(ui->langComboBox, "language", defaults, makeConnections);
    // slideshowdirection
    syncComboBox(ui->slideshowDirectionComboBox, "slideshowdirection", defaults, makeConnections);
    // slideshowtimer
    syncDoubleSpinBox(ui->slideshowTimerSpinBox, "slideshowtimer", defaults, makeConnections);
    // afterdelete
    syncComboBox(ui->afterDeletionComboBox, "afterdelete", defaults, makeConnections);
    // askdelete
    syncCheckbox(ui->askDeleteCheckbox, "askdelete", defaults, makeConnections);
    // updatecheckfrequency
    syncComboBox(ui->updateFrequencyComboBox, "updatecheckfrequency", defaults, makeConnections);

    // mouse actions
    syncComboBox(ui->doubleClickComboBox, "viewportdoubleclickaction", defaults, makeConnections);
    syncComboBox(ui->altDoubleClickComboBox, "viewportaltdoubleclickaction", defaults,
                 makeConnections);
    syncComboBox(ui->dragComboBox, "viewportdragaction", defaults, makeConnections);
    syncComboBox(ui->altDragComboBox, "viewportaltdragaction", defaults, makeConnections);
    syncComboBox(ui->middleClickComboBox, "viewportmiddleclickaction", defaults, makeConnections);
    syncComboBox(ui->altMiddleClickComboBox, "viewportaltmiddleclickaction", defaults,
                 makeConnections);
    syncComboBox(ui->verticalScrollComboBox, "viewportverticalscrollaction", defaults,
                 makeConnections);
    syncComboBox(ui->horizontalScrollComboBox, "viewporthorizontalscrollaction", defaults,
                 makeConnections);
    syncComboBox(ui->altVerticalScrollComboBox, "viewportaltverticalscrollaction", defaults,
                 makeConnections);
    syncComboBox(ui->altHorizontalScrollComboBox, "viewportalthorizontalscrollaction", defaults,
                 makeConnections);
}

void QVOptionsDialog::syncCheckbox(QCheckBox *checkbox, const QString &key, bool defaults,
                                   bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getBoolean(key, defaults);
    const QSignalBlocker blocker(checkbox);
    checkbox->setChecked(val);

    if (makeConnection) {
        connect(checkbox, &QCheckBox::checkStateChanged, this, [this, key](Qt::CheckState state) {
            modifySetting(key, static_cast<bool>(state));
        });
    }
}

void QVOptionsDialog::syncComboBox(QComboBox *comboBox, const QString &key, bool defaults,
                                   bool makeConnection)
{
    const QVariant val = qvApp->getSettingsManager().getSetting(key, defaults);
    const QSignalBlocker blocker(comboBox);
    int index = comboBox->findData(val);
    if (index < 0)
        index = comboBox->findData(val.toInt());
    comboBox->setCurrentIndex(index);

    if (makeConnection) {
        connect(comboBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, key, comboBox](int index) {
                    Q_UNUSED(index)
                    modifySetting(key, comboBox->currentData());
                });
    }
}

void QVOptionsDialog::syncSpinBox(QSpinBox *spinBox, const QString &key, bool defaults,
                                  bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getInteger(key, defaults);
    const QSignalBlocker blocker(spinBox);
    spinBox->setValue(val);

    if (makeConnection) {
        connect(spinBox, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this, key](int i) { modifySetting(key, i); });
    }
}

void QVOptionsDialog::syncDoubleSpinBox(QDoubleSpinBox *doubleSpinBox, const QString &key,
                                        bool defaults, bool makeConnection)
{
    auto val = qvApp->getSettingsManager().getDouble(key, defaults);
    const QSignalBlocker blocker(doubleSpinBox);
    doubleSpinBox->setValue(val);

    if (makeConnection) {
        connect(doubleSpinBox, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                [this, key](double d) { modifySetting(key, d); });
    }
}

void QVOptionsDialog::syncShortcuts()
{
    auto &manager = qvApp->getShortcutManager();
    manager.updateShortcuts();

    const QHash<QString, QString> categoryStarts{
        { QStringLiteral("open"), tr("Files & Clipboard") },
        { QStringLiteral("firstfile"), tr("Navigation") },
        { QStringLiteral("zoomin"), tr("View & Comparison") },
        { QStringLiteral("saveframeas"), tr("Animation & Slideshow") },
        { QStringLiteral("options"), tr("App & Windows") },
    };

    auto *table = ui->shortcutsTable;
    table->clearSpans();
    table->setRowCount(0);
    transientShortcuts.clear();
    const auto &shortcuts = manager.getShortcutsList();
    for (int index = 0; index < shortcuts.size(); ++index) {
        const auto &shortcut = shortcuts.at(index);
        if (const QString category = categoryStarts.value(shortcut.name); !category.isEmpty()) {
            const int row = table->rowCount();
            table->insertRow(row);
            auto *heading = new QTableWidgetItem(category);
            heading->setFlags(Qt::ItemIsEnabled);
            QFont font = table->font();
            font.setWeight(QFont::Medium);
            font.setPointSizeF(qMax(11.0, font.pointSizeF() - 1.0));
            heading->setFont(font);
            table->setItem(row, 0, heading);
            table->setSpan(row, 0, 1, 2);
        }

        const int row = table->rowCount();
        table->insertRow(row);
        auto *name = new QTableWidgetItem(shortcut.readableName);
        name->setData(Qt::UserRole, index);
        table->setItem(row, 0, name);
        auto *keys = new QTableWidgetItem;
        keys->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table->setItem(row, 1, keys);
        transientShortcuts.append(shortcut.shortcuts);
    }
    updateShortcutsTable();
}

void QVOptionsDialog::updateShortcutsTable()
{
    auto *table = ui->shortcutsTable;
    for (int row = 0; row < table->rowCount(); ++row) {
        const int index = shortcutIndex(table, row);
        if (index < 0)
            continue;
        const QString text =
                ShortcutManager::stringListToReadableString(transientShortcuts.at(index));
        table->item(row, 1)->setText(text.isEmpty() ? QStringLiteral("—") : text);
    }
    filterShortcuts();
}

void QVOptionsDialog::filterShortcuts()
{
    auto *table = ui->shortcutsTable;
    const QString query = ui->shortcutSearch->text().trimmed();
    int heading = -1;
    bool sectionHasMatch = false;
    for (int row = 0; row < table->rowCount(); ++row) {
        if (shortcutIndex(table, row) < 0) {
            if (heading >= 0)
                table->setRowHidden(heading, !sectionHasMatch);
            heading = row;
            sectionHasMatch = false;
            continue;
        }
        const bool matches = table->item(row, 0)->text().contains(query, Qt::CaseInsensitive)
                || table->item(row, 1)->text().contains(query, Qt::CaseInsensitive);
        table->setRowHidden(row, !matches);
        sectionHasMatch |= matches;
    }
    if (heading >= 0)
        table->setRowHidden(heading, !sectionHasMatch);
    if (table->currentRow() >= 0 && table->isRowHidden(table->currentRow())) {
        table->clearSelection();
        table->setCurrentItem(nullptr);
    }
    ui->editShortcutButton->setEnabled(shortcutIndex(table, table->currentRow()) >= 0);
}

void QVOptionsDialog::editShortcut(int row)
{
    const int index = shortcutIndex(ui->shortcutsTable, row);
    if (index < 0 || ui->shortcutsTable->isRowHidden(row))
        return;

    const auto getTransientShortcut = [this](int shortcutIndex) {
        return transientShortcuts.value(shortcutIndex);
    };
    auto *shortcutDialog = new QVShortcutDialog(index, getTransientShortcut, this);
    connect(shortcutDialog, &QVShortcutDialog::shortcutsListChanged, this,
            [this](int index, const QStringList &values) {
                transientShortcuts.replace(index, values);
                const auto &shortcut = qvApp->getShortcutManager().getShortcutsList().at(index);
                QSettings settings;
                settings.setValue(QStringLiteral("shortcuts/") + shortcut.name, values);
                settings.sync();
                qvApp->getShortcutManager().updateShortcuts();
                updateShortcutsTable();
            });
    shortcutDialog->open();
}

void QVOptionsDialog::populateCategories(int selectedRow)
{
    const int iconSize = 20;
    const auto addItem = [&](const Qv::MaterialIcon iconName, const QString &text) {
        ui->categoryTabs->addTab(qvApp->iconFromFont(iconName), text);
    };
    ui->categoryTabs->setIconSize(QSize(iconSize, iconSize));
    while (ui->categoryTabs->count() > 0)
        ui->categoryTabs->removeTab(0);
    addItem(Qv::MaterialIcon::Tune, tr("General"));
    addItem(Qv::MaterialIcon::Keyboard, tr("Shortcuts"));
    addItem(Qv::MaterialIcon::Mouse, tr("Mouse"));
    const int safeRow = qBound(0, selectedRow, ui->categoryTabs->count() - 1);
    ui->categoryTabs->setCurrentIndex(safeRow);
    ui->stackedWidget->setCurrentIndex(safeRow);
}

void QVOptionsDialog::populateLanguages()
{
    ui->langComboBox->clear();

    ui->langComboBox->addItem(tr("System Language"), "system");

    ui->langComboBox->addItem(QStringLiteral("English"), QStringLiteral("en"));
    ui->langComboBox->addItem(QStringLiteral("简体中文"), QStringLiteral("zh_Hans"));
    ui->langComboBox->addItem(QStringLiteral("繁體中文"), QStringLiteral("zh_Hant"));
    ui->langComboBox->addItem(QStringLiteral("Español"), QStringLiteral("es"));
    ui->langComboBox->addItem(QStringLiteral("日本語"), QStringLiteral("ja"));
}

void QVOptionsDialog::languageComboBoxCurrentIndexChanged(int index)
{
    Q_UNUSED(index)
    if (!languageRestartMessageShown) {
        NativeDialogs::showMessage(
                QMessageBox::Information, tr("Restart Required"),
                tr("You must restart Fovelle for the language change to take effect."),
                QMessageBox::Ok, this);
        languageRestartMessageShown = true;
    }
}

bool QVOptionsDialog::eventFilter(QObject *object, QEvent *event)
{
    if (object == qApp && event->type() == QEvent::ApplicationPaletteChange)
        scheduleAppearanceRefresh();
    if (object == qApp && event->type() == QEvent::DynamicPropertyChange) {
        const auto name = static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName();
        if (name == "fovelleFileAssociationInProgress" && isVisible())
            refreshFileAssociations();
        if (name == "fovelleAccessibilityDisplayRevision")
            scheduleAppearanceRefresh();
    }
    return QDialog::eventFilter(object, event);
}

void QVOptionsDialog::refreshFileAssociations()
{
    using State = QVCocoaFunctions::FileAssociationState;
    const bool busy = QVCocoaFunctions::isChangingFileAssociations();
    auto *viewer = ui->defaultImageViewerSwitch;
    if (!busy) {
        const auto extensions = Qv::setToSortedList(qvApp->getAllFileExtensionList());
        viewer->setChecked(QVCocoaFunctions::readFileAssociations(extensions).state()
                           == State::All);
    }
    viewer->setDisabled(busy || viewer->isChecked());
}

void QVOptionsDialog::associateSupportedFormats()
{
    if (!ui->defaultImageViewerSwitch->isEnabled())
        return;

    const QPointer<QVOptionsDialog> dialog(this);
    const auto extensions = Qv::setToSortedList(qvApp->getAllFileExtensionList());
    QVCocoaFunctions::associateAllSupportedFormats(
            extensions, [dialog](QVCocoaFunctions::FileAssociationAttempt result) {
                if (!dialog || !dialog->isVisible() || result.failures.isEmpty())
                    return;
                NativeDialogs::showMessage(QMessageBox::Warning, tr("File Associations"),
                                           tr("Some formats could not be updated. %1")
                                                   .arg(result.failures.join(QLatin1Char('\n'))),
                                           QMessageBox::Ok, dialog);
            });
}

const Ui::ComboBoxItems<Qv::AfterDelete> QVOptionsDialog::mapAfterDelete()
{
    return { { Qv::AfterDelete::MoveBack, tr("Move Back") },
             { Qv::AfterDelete::DoNothing, tr("No Action") },
             { Qv::AfterDelete::MoveForward, tr("Move Forward") } };
}

const Ui::ComboBoxItems<Qv::SlideshowDirection> QVOptionsDialog::mapSlideshowDirection()
{
    return { { Qv::SlideshowDirection::Forward, tr("Forward") },
             { Qv::SlideshowDirection::Backward, tr("Backward") },
             { Qv::SlideshowDirection::Random, tr("Random") } };
}

const Ui::ComboBoxItems<Qv::SmoothScalingMode> QVOptionsDialog::mapSmoothScalingMode()
{
    return { { Qv::SmoothScalingMode::Disabled, tr("Disabled") },
             { Qv::SmoothScalingMode::Bilinear, tr("Bilinear") },
             { Qv::SmoothScalingMode::Expensive, tr("High Quality") } };
}

const Ui::ComboBoxItems<Qv::Theme> QVOptionsDialog::mapTheme()
{
    return { { Qv::Theme::Light, tr("Light") },
             { Qv::Theme::Dark, tr("Dark") },
             { Qv::Theme::System, tr("System") } };
}

const Ui::ComboBoxItems<Qv::UpdateCheckFrequency> QVOptionsDialog::mapUpdateCheckFrequency()
{
    return { { Qv::UpdateCheckFrequency::Never, tr("Never") },
             { Qv::UpdateCheckFrequency::Daily, tr("Daily") },
             { Qv::UpdateCheckFrequency::Weekly, tr("Weekly") },
             { Qv::UpdateCheckFrequency::Monthly, tr("Monthly") } };
}

const Ui::ComboBoxItems<Qv::ViewportClickAction> QVOptionsDialog::mapViewportClickAction()
{
    return { { Qv::ViewportClickAction::None, tr("None") },
             { Qv::ViewportClickAction::ZoomToFit, tr("Zoom to Fit") },
             { Qv::ViewportClickAction::FillWindow, tr("Fill Window") },
             { Qv::ViewportClickAction::OriginalSize, tr("Original Size") },
             { Qv::ViewportClickAction::CenterImage, tr("Center Image") },
             { Qv::ViewportClickAction::ToggleFullScreen, tr("Toggle Full Screen") },
             { Qv::ViewportClickAction::ToggleTitlebarHidden, tr("Toggle Titlebar Hidden") } };
}

const Ui::ComboBoxItems<Qv::ViewportDragAction> QVOptionsDialog::mapViewportDragAction()
{
    return { { Qv::ViewportDragAction::None, tr("None") },
             { Qv::ViewportDragAction::Pan, tr("Pan") },
             { Qv::ViewportDragAction::MoveWindow, tr("Move Window") } };
}

const Ui::ComboBoxItems<Qv::ViewportScrollAction> QVOptionsDialog::mapViewportScrollAction()
{
    return { { Qv::ViewportScrollAction::None, tr("None") },
             { Qv::ViewportScrollAction::Zoom, tr("Zoom") },
             { Qv::ViewportScrollAction::Navigate, tr("Navigate") },
             { Qv::ViewportScrollAction::Pan, tr("Pan") } };
}

template <typename TEnum>
static void populateComboBox(QComboBox *comboBox, const Ui::ComboBoxItems<TEnum> &items)
{
    comboBox->clear();
    for (const auto &item : items) {
        comboBox->addItem(item.second, static_cast<int>(item.first));
    }
}

void QVOptionsDialog::populateComboBoxes()
{
    populateComboBox(ui->themeComboBox, mapTheme());

    populateComboBox(ui->smoothScalingComboBox, mapSmoothScalingMode());

    populateComboBox(ui->slideshowDirectionComboBox, mapSlideshowDirection());

    populateComboBox(ui->afterDeletionComboBox, mapAfterDelete());

    populateComboBox(ui->updateFrequencyComboBox, mapUpdateCheckFrequency());

    populateComboBox(ui->doubleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->altDoubleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->middleClickComboBox, mapViewportClickAction());
    populateComboBox(ui->altMiddleClickComboBox, mapViewportClickAction());

    populateComboBox(ui->dragComboBox, mapViewportDragAction());
    populateComboBox(ui->altDragComboBox, mapViewportDragAction());

    populateComboBox(ui->verticalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->horizontalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->altVerticalScrollComboBox, mapViewportScrollAction());
    populateComboBox(ui->altHorizontalScrollComboBox, mapViewportScrollAction());
}
