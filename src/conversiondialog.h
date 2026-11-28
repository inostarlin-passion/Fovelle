#ifndef CONVERSIONDIALOG_H
#define CONVERSIONDIALOG_H

#include <QString>
#include <functional>
#include <memory>

class QWidget;

namespace ConversionDialog {
void showSingle(const QString &path, std::shared_ptr<void> lifetime, int currentFrame,
                QWidget *owner = nullptr);
void showBatch(QWidget *owner = nullptr);
bool deferExit(const std::function<void(bool)> &continuation);
void stopAndClose();
} // namespace ConversionDialog
#endif
