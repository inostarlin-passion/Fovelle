#ifndef WINDOWSESSION_H
#define WINDOWSESSION_H

#include <QJsonObject>

namespace WindowSession {
struct State
{
    QByteArray geometry;
    bool windowOnTop = false;
    bool titlebarHidden = false;
    QString path;
    QString baseDir;
    QJsonObject graphicsView;
};

State decode(const QJsonObject &json);
QJsonObject encode(const State &state);
} // namespace WindowSession

#endif
