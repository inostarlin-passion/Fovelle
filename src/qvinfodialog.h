#ifndef QVINFODIALOG_H
#define QVINFODIALOG_H

#include <QDialog>
#include <functional>
#include "colorinformation.h"
#include <QDateTime>
#include <QFileInfo>
#include <QLocale>

class QTimer;
class QLabel;

namespace Ui {
class QVInfoDialog;
}

class QVInfoDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QVInfoDialog(QWidget *parent = nullptr);
    ~QVInfoDialog();

    void setInfo(const QFileInfo fileInfo, const QSize imageSize, const int frameCount,
                 const QString &cameraModel = { });

    void updateInfo();
    void setColorInfoProvider(std::function<QvColor::Information()> provider);

    static QString formatModifiedDateTime(const QDateTime &dateTime, const QString &languageCode);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void updateColorInfo();
    std::function<QvColor::Information()> colorInfoProvider;
    QTimer *colorRefreshTimer;
    Ui::QVInfoDialog *ui;
    QLabel *fileSection, *imageSection, *colorSection;

    QFileInfo fileInfo;
    QSize imageSize;
    int frameCount{ 0 };
    QString cameraModel;

public:
    static QString formatBytes(qint64 bytes)
    {
        QLocale locale;
        return locale.formattedDataSize(bytes);
    }

protected:
    void showEvent(QShowEvent *event) override;
};

#endif // QVINFODIALOG_H
