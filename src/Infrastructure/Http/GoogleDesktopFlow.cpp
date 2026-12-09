#include "Infrastructure/Http/GoogleDesktopFlow.h"
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QHostAddress>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <openssl/rand.h>
#include <memory>
#include <utility>

using namespace Infrastructure::Http;

namespace {
QByteArray base64_url(const QByteArray& value) {
    return value.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}
QString random_value() {
    QByteArray data(32, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(data.data()), static_cast<int>(data.size())) != 1) return {};
    return QString::fromLatin1(base64_url(data));
}
void answer(QTcpSocket* socket, bool accepted) {
    // No network resources, authorization code, account data or app credentials.
    const QByteArray body = accepted
        ? "<!doctype html><meta charset=utf-8><title>Invoke Business Management System</title>"
          "<p>Return to Invoke Business Management System to continue. You can close this tab.</p>"
        : "<!doctype html><meta charset=utf-8><title>Invoke Business Management System</title>"
          "<p>That was not the current Invoke sign-in. Start again from the app if needed.</p>";
    socket->write(QByteArray(accepted ? "HTTP/1.1 200 OK" : "HTTP/1.1 400 Bad Request") +
        "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\n"
        "Referrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; frame-ancestors 'none'\r\n"
        "Connection: close\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}
}

GoogleDesktopFlow::GoogleDesktopFlow(QObject* parent, Completion completion)
    : QObject(parent), completion_(std::move(completion)) {
    connect(&listener_, &QTcpServer::newConnection, this, [this] {
        while (auto* socket = listener_.nextPendingConnection()) {
            if (listener_.findChildren<QTcpSocket*>().size() > 8) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            socket->setReadBufferSize(8193);
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(4000, socket, [socket] { socket->abort(); socket->deleteLater(); });
            auto bytes = std::make_shared<QByteArray>();
            const auto read = [this, socket, bytes] {
                *bytes += socket->readAll();
                if (bytes->size() > 8192) {
                    socket->abort();
                    return;
                }
                if (bytes->contains("\r\n\r\n")) {
                    socket->disconnect(this);
                    received(*bytes, socket);
                }
            };
            connect(socket, &QTcpSocket::readyRead, this, read);
            if (socket->bytesAvailable()) read();
        }
    });
}

bool GoogleDesktopFlow::start(const QString& client_id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9]+-[A-Za-z0-9_-]+\\.apps\\.googleusercontent\\.com\\z"));
    if (client_id.size() > 200 || !pattern.match(client_id).hasMatch()) return false;
    state_ = random_value();
    verifier_ = random_value();
    nonce_ = random_value();
    if (state_.isEmpty() || verifier_.isEmpty() || nonce_.isEmpty() ||
        !listener_.listen(QHostAddress::LocalHost, 0)) return false;
    redirect_ = QUrl(QStringLiteral("http://127.0.0.1:%1/oauth/google/callback").arg(listener_.serverPort()));
    QUrl authorize(QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth"));
    QUrlQuery query;
    query.addQueryItem("client_id", client_id);
    query.addQueryItem("redirect_uri", redirect_.toString(QUrl::FullyEncoded));
    query.addQueryItem("response_type", "code");
    query.addQueryItem("scope", "openid email profile");
    query.addQueryItem("prompt", "select_account");
    query.addQueryItem("state", state_);
    query.addQueryItem("nonce", nonce_);
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("code_challenge", QString::fromLatin1(base64_url(
        QCryptographicHash::hash(verifier_.toLatin1(), QCryptographicHash::Sha256))));
    authorize.setQuery(query);
    if (!QDesktopServices::openUrl(authorize)) { stop(); return false; }
    QTimer::singleShot(180000, this, [this] {
        if (!stopped_) {
            stop();
            completion_({}, tr("Google sign-in timed out. Please try again."));
        }
    });
    return true;
}

void GoogleDesktopFlow::stop() {
    stopped_ = true;
    listener_.close();
    state_.clear();
    verifier_.clear();
    nonce_.clear();
}

void GoogleDesktopFlow::received(const QByteArray& request, QTcpSocket* socket) {
    const auto request_line = request.left(request.indexOf("\r\n")).split(' ');
    if (stopped_ || request_line.size() != 3 || request_line[0] != "GET" ||
        !request_line[1].startsWith('/') || request_line[1].startsWith("//")) {
        answer(socket, false);
        return;
    }
    const auto target = QUrl::fromEncoded(request_line[1], QUrl::StrictMode);
    const QUrlQuery query(target);
    if (!target.isValid() || target.path() != redirect_.path() ||
        query.allQueryItemValues("state", QUrl::FullyDecoded) != QStringList{state_}) {
        answer(socket, false);
        return;
    }
    const auto codes = query.allQueryItemValues("code", QUrl::FullyDecoded);
    const auto provider_issuer = query.allQueryItemValues("iss", QUrl::FullyDecoded);
    if (!provider_issuer.isEmpty() && provider_issuer != QStringList{QStringLiteral("https://accounts.google.com")}) {
        answer(socket, false);
        return;
    }
    const auto errors = query.allQueryItemValues("error", QUrl::FullyDecoded);
    if ((codes.size() != 1 || codes.front().isEmpty()) && errors.size() != 1) {
        answer(socket, false);
        return;
    }
    const auto exchange = errors.isEmpty()
        ? QJsonObject{{"code", codes.front()}, {"verifier", verifier_}, {"nonce", nonce_},
                      {"redirectUri", redirect_.toString(QUrl::FullyEncoded)}}
        : QJsonObject{};
    answer(socket, true);
    stop();
    completion_(exchange, errors.isEmpty() ? QString{} : tr("Google sign-in was cancelled or not approved."));
}
