#include "conversionprotocol.h"
#include <QJsonDocument>

namespace ImageConversion::Protocol {
QByteArray encode(QJsonObject message)
{
    message.insert("protocol", Version);
    const auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
    return bytes.size() <= MaxMessage ? bytes : QByteArray();
}

QJsonObject decode(const QByteArray &payload)
{
    const auto message = decodeCommand(payload);
    return message.value("protocol").toInt() == Version ? message : QJsonObject();
}

QJsonObject decodeCommand(const QByteArray &payload)
{
    if (payload.size() > MaxMessage)
        return { };
    return QJsonDocument::fromJson(payload).object();
}
} // namespace ImageConversion::Protocol
