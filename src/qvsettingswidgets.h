#ifndef QVSETTINGSWIDGETS_H
#define QVSETTINGSWIDGETS_H

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QWidget>

class QLabel;

class QVSettingsGroup : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *event) override;
};

class QVSettingsPopup : public QComboBox
{
public:
    using QComboBox::QComboBox;

protected:
    void paintEvent(QPaintEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    bool keyboardFocus{ false };
};

class QVSettingsSwitch : public QCheckBox
{
public:
    explicit QVSettingsSwitch(QWidget *parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool hitButton(const QPoint &position) const override;
    void paintEvent(QPaintEvent *event) override;
};

class QVFileAssociationSwitch : public QVSettingsSwitch
{
public:
    using QVSettingsSwitch::QVSettingsSwitch;

protected:
    // Activation requests an association. Only a system read changes the checked state.
    void nextCheckState() override { }
};

class QVSettingsNumber : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;
    void setUnitLabel(QLabel *label);
    void refreshAppearance();
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void layoutEditor();
    QLabel *unitLabel = nullptr;
};

#endif
