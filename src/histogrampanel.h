#ifndef HISTOGRAMPANEL_H
#define HISTOGRAMPANEL_H

#include "histogram.h"
#include <QDialog>
#include <QSlider>

class QLabel;
class QComboBox;
class QPushButton;

class HistogramChart final : public QSlider
{
    Q_OBJECT
public:
    explicit HistogramChart(QWidget *parent);
    void display(const Histogram::Result *value, int mode, bool logarithmic);
    void pin(int bin);
    int selection() const;
    int binAt(qreal x) const;
    QSize sizeHint() const override { return { 320, 158 }; }
    QSize minimumSizeHint() const override { return { 262, 139 }; }
signals:
    void selectionChanged(bool announce);

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override { }
    void leaveEvent(QEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusInEvent(QFocusEvent *) override;
    void focusOutEvent(QFocusEvent *) override;

private:
    const Histogram::Result *result = nullptr;
    bool fixed = false, logScale = false;
    int hover = -1, mode = 0;
};

class HistogramPanel final : public QDialog
{
    Q_OBJECT
public:
    explicit HistogramPanel(QWidget *parent, int mode, int scale);
    void display(Histogram::Result value, const QString &role);
    void setRole(const QString &role);
    const Histogram::Result &result() const { return data; }
signals:
    void retryRequested();

protected:
    void changeEvent(QEvent *event) override;

private:
    void translate();
    void refresh();
    void readout(bool announce);
    void announce(const QString &text);
    QString levels(int bin, bool detailed) const;
    QString statusText() const;
    QString role;
    Histogram::Result data;
    QLabel *name, *source, *legend, *reading;
    QComboBox *mode, *scale;
    HistogramChart *chart;
    QPushButton *left, *right, *retry;
};

#endif
