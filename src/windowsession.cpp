#include "windowsession.h"

WindowSession::State WindowSession::decode(const QJsonObject &json)
{
    return { QByteArray::fromBase64(json.value("geometry").toString().toUtf8()),
             json.value("windowOnTop").toBool(),
             json.value("titlebarHidden").toBool(),
             json.value("path").toString(),
             json.value("baseDir").toString(),
             json.value("graphicsView").toObject() };
}

QJsonObject WindowSession::encode(const State &state)
{
    QJsonObject json{ { "geometry", QString::fromLatin1(state.geometry.toBase64()) },
                      { "windowOnTop", state.windowOnTop },
                      { "titlebarHidden", state.titlebarHidden },
                      { "graphicsView", state.graphicsView } };
    if (!state.path.isEmpty()) {
        json.insert("path", state.path);
        if (!state.baseDir.isEmpty())
            json.insert("baseDir", state.baseDir);
    }
    return json;
}
