#ifndef QVOPTIONSDIALOG_H
#define QVOPTIONSDIALOG_H

#include "qvnamespace.h"

#include <QDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QSize>
#include <QSpinBox>
#include <QVector>

namespace Ui {
class QVOptionsDialog;

template <typename TEnum>
using ComboBoxItems = QVector<std::pair<TEnum, QString>>;
} // namespace Ui

class QPropertyAnimation;

class QVOptionsDialog : public QDialog
{
    Q_OBJECT
    Q_PROPERTY(QSize settingsAnimatedSize READ settingsAnimatedSize WRITE setSettingsAnimatedSize)

public:
    explicit QVOptionsDialog(QWidget *parent = nullptr);
    ~QVOptionsDialog() override;

    QSize settingsAnimatedSize() const;
    void setSettingsAnimatedSize(const QSize &size);

    // Create and finish configuring the hidden native Settings window so its
    // final frame can be positioned before the first visible presentation.
    void prepareForDisplay();

protected:
    void done(int r) override;

    void showEvent(QShowEvent *event) override;

    void changeEvent(QEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;

    void modifySetting(QString key, QVariant value);
    void syncSettings(bool defaults = false, bool makeConnections = false);
    void syncCheckbox(QCheckBox *checkbox, const QString &key, bool defaults = false,
                      bool makeConnection = false);
    void syncComboBox(QComboBox *comboBox, const QString &key, bool defaults = false,
                      bool makeConnection = false);
    void syncSpinBox(QSpinBox *spinBox, const QString &key, bool defaults = false,
                     bool makeConnection = false);
    void syncDoubleSpinBox(QDoubleSpinBox *doubleSpinBox, const QString &key, bool defaults = false,
                           bool makeConnection = false);
    void syncShortcuts();
    void updateShortcutsTable();
    void filterShortcuts();
    void refreshFileAssociations();
    void editShortcut(int row);
    void refreshAppearance();
    void scheduleAppearanceRefresh();
    void updatePageGeometry();
    void resizeForCategory(int categoryIndex, bool animate = true);
    void finishCategoryTransition();
    void populateCategories(int selectedRow);
    void populateLanguages();
    void populateComboBoxes();

    const Ui::ComboBoxItems<Qv::AfterDelete> mapAfterDelete();
    const Ui::ComboBoxItems<Qv::SlideshowDirection> mapSlideshowDirection();
    const Ui::ComboBoxItems<Qv::SmoothScalingMode> mapSmoothScalingMode();
    const Ui::ComboBoxItems<Qv::Theme> mapTheme();
    const Ui::ComboBoxItems<Qv::UpdateCheckFrequency> mapUpdateCheckFrequency();
    const Ui::ComboBoxItems<Qv::ViewportClickAction> mapViewportClickAction();
    const Ui::ComboBoxItems<Qv::ViewportDragAction> mapViewportDragAction();
    const Ui::ComboBoxItems<Qv::ViewportScrollAction> mapViewportScrollAction();

private slots:
    void languageComboBoxCurrentIndexChanged(int index);

    void associateSupportedFormats();

private:
    static constexpr int ShortcutsVisibleRows = 16;
    static constexpr int SettingsCategoryTransitionDuration = 180;

    Ui::QVOptionsDialog *ui;

    QList<QStringList> transientShortcuts;

    bool isInitialLoad{ true };

    bool languageRestartMessageShown{ false };

    bool displayPrepared{ false };

    bool pageMetricsReady{ false };
    bool appearanceRefreshPending{ false };

    QPropertyAnimation *categorySizeAnimation{ nullptr };

    QVector<int> pageHeights;

    int settingsWidth{ 500 };
    int categoryTargetHeight{ 0 };
};

#endif // QVOPTIONSDIALOG_H
