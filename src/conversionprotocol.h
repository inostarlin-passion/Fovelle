#ifndef CONVERSIONPROTOCOL_H
#define CONVERSIONPROTOCOL_H

#include <QJsonObject>

namespace ImageConversion {
constexpr int SourceDescriptor = 198;
constexpr int StageDescriptor = 199;
constexpr int SupervisorDescriptor = 200;
constexpr int LeaseDescriptor = SupervisorDescriptor + 1;

namespace Protocol {
constexpr int Version = 1;
constexpr int MaxMessage = 8 * 1024 * 1024;

QByteArray encode(QJsonObject message);
QJsonObject decode(const QByteArray &payload);
QJsonObject decodeCommand(const QByteArray &payload);
} // namespace Protocol
} // namespace ImageConversion

#endif
