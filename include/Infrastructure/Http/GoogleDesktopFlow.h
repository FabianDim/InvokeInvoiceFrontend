#pragma once

#include <QObject>
#include <QByteArray>
#include <QJsonObject>
#include <QUrl>
#include <QTcpServer>
#include <QTcpSocket>
#include <functional>

namespace Infrastructure::Http {

class GoogleDesktopFlow : public QObject {
public:
    using Completion = std::function<void(QJsonObject request, QString error)>;
    GoogleDesktopFlow(QObject* parent, Completion completion);
    bool start(const QString& client_id);
    void stop();

private:
    void received(const QByteArray& request, QTcpSocket* socket);
    QTcpServer listener_;
    Completion completion_;
    QString state_, verifier_, nonce_;
    QUrl redirect_;
    bool stopped_ = false;
};
} // namespace Infrastructure::Http
