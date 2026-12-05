#pragma once
#include <QCryptographicHash>
#include <QDateTime>
#include <QHttpServer>
#include <QJsonObject>
#include <QJsonDocument>
#include <QHttpServerResponder>
#include <memory>
#include <QUuid>

struct DemoSessionFixture {
    int remaining_seconds = 21600;
    QHttpServerResponse::StatusCode status = QHttpServerResponse::StatusCode::Ok;
    QJsonObject current;
    QList<QByteArray> tokens, authorizations;
    int checks = 0;
    bool hold_start = false;
    std::unique_ptr<QHttpServerResponder> pending;
    void finish_start() { pending->write(QJsonDocument(current)); pending.reset(); }
    void install(QHttpServer& http) {
        http.route("/demo/session", QHttpServerRequest::Method::Post, [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
            authorizations.append(request.value("Authorization"));
            const auto token = (QUuid::createUuid().toRfc4122() + QUuid::createUuid().toRfc4122()).toHex();
            tokens.append(token);
            const auto expires = QDateTime::currentDateTimeUtc().addSecs(remaining_seconds);
            current = {{"token", QString::fromLatin1(token)},
                {"sessionId", QString::fromLatin1(QCryptographicHash::hash(token, QCryptographicHash::Sha256).toHex())},
                {"createdAt", expires.addSecs(-21600).toString(Qt::ISODateWithMs)},
                {"expiresAt", expires.toString(Qt::ISODateWithMs)}, {"remainingSeconds", remaining_seconds}};
            if (hold_start) pending = std::make_unique<QHttpServerResponder>(std::move(responder));
            else responder.write(QJsonDocument(current), status);
        });
        http.route("/demo/session", QHttpServerRequest::Method::Get, [this](const QHttpServerRequest& request) {
            ++checks; authorizations.append(request.value("Authorization"));
            return QHttpServerResponse(current, status);
        });
        http.route("/demo/logout", QHttpServerRequest::Method::Post, [] { return QHttpServerResponse(QJsonObject{{"ok", true}}); });
    }
};
