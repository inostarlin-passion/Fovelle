#ifndef CONVERSIONDIALOG_H
#define CONVERSIONDIALOG_H

#include <QString>
#include <functional>
#include <memory>

namespace ConversionDialog {
void showSingle(const QString &path, std::shared_ptr<void> lifetime, int currentFrame);
void showBatch();
void showTasks();
bool deferExit(const std::function<void(bool)> &continuation);
void stopAndClose();
} // namespace ConversionDialog
#endif
