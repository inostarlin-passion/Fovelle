#ifndef QVINFODIALOG_H
#define QVINFODIALOG_H

#include <QDialog>
#include <functional>
#include "asyncwork.h"
#include "colorinformation.h"
#include <QDateTime>
#include <QFileInfo>
#include <QLocale>

class QLabel;
class QSlider;
class QTimer;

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

    void setSequencePosition(int index, int count, bool animation);
    void updateInfo();
    void setColorInfoProvider(std::function<QvColor::Information()> provider);
    void setZoomLevelProvider(std::function<QString()> provider);

    static QString formatModifiedDateTime(const QDateTime &dateTime, const QString &languageCode);

signals:
    void frameRequested(int index);

protected:
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    struct FileMetadata
    {
        bool exists = false;
        qint64 size = 0;
        QDateTime created;
        QDateTime modified;
        QString format;
    };

    void updateFileMetadata();
    void updateColorInfo(bool refreshMetadata = false);
    void fitToContent();
    std::function<QvColor::Information()> colorInfoProvider;
    std::function<QString()> zoomLevelProvider;
    QTimer *colorRefreshTimer;
    Ui::QVInfoDialog *ui;
    QWidget *sequenceControls;
    QLabel *sequenceCaption;
    QSlider *sequenceSlider;
    QLabel *sequencePosition;

    QFileInfo fileInfo;
    FileMetadata fileMetadata;
    QvAsync::Ticket metadataTicket;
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
