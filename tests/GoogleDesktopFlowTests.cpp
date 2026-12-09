#include "Infrastructure/Http/GoogleDesktopFlow.h"
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonObject>
#include <QTest>
#include <QUrlQuery>

namespace {
using Infrastructure::Http::GoogleDesktopFlow;
class GoogleDesktopFlowTests : public QObject {
    Q_OBJECT
private slots:
    void capture(const QUrl& url) { browser_ = url; }
    void init() {
        browser_ = QUrl{};
        QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "capture");
    }
    void cleanup() { QDesktopServices::unsetUrlHandler(QStringLiteral("https")); }

    void loopback_retains_native_proof() {
        QJsonObject request;
        bool finished = false;
        GoogleDesktopFlow flow(this, [&](QJsonObject data, QString error) {
            QVERIFY(error.isEmpty());
            request = std::move(data);
            finished = true;
        });
        QVERIFY(flow.start(QStringLiteral("1234-test.apps.googleusercontent.com")));
        QCOMPARE(browser_.scheme(), QStringLiteral("https"));
        QCOMPARE(browser_.host(), QStringLiteral("accounts.google.com"));
        const QUrlQuery start(browser_);
        const auto callback = QUrl(start.queryItemValue("redirect_uri", QUrl::FullyDecoded));
        QVERIFY(callback.port() > 0);
        QCOMPARE(callback.host(), QStringLiteral("127.0.0.1"));
        QCOMPARE(start.queryItemValue("code_challenge_method"), QStringLiteral("S256"));
        QCOMPARE(start.queryItemValue("scope", QUrl::FullyDecoded), QStringLiteral("openid email profile"));
        QVERIFY(!start.hasQueryItem("client_secret"));
        QVERIFY(!start.hasQueryItem("code_verifier"));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, callback.port());
        QTRY_COMPARE(client.state(), QAbstractSocket::ConnectedState);
        const QByteArray target = callback.path().toUtf8() + "?code=test-code&state=" +
            start.queryItemValue("state").toLatin1();
        client.write("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
        QTRY_VERIFY(finished);
        QTRY_VERIFY(client.bytesAvailable() > 0);
        const auto browser_response = client.readAll();
        QVERIFY(browser_response.startsWith("HTTP/1.1 200"));
        QVERIFY(!browser_response.contains("test-code"));
        QCOMPARE(request.value("nonce").toString(), start.queryItemValue("nonce"));
        QCOMPARE(request.value("redirectUri").toString(), callback.toString(QUrl::FullyEncoded));
        QCOMPARE(request.value("code").toString(), QStringLiteral("test-code"));
        const auto digest = QCryptographicHash::hash(request.value("verifier").toString().toLatin1(),
            QCryptographicHash::Sha256).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        QCOMPARE(QString::fromLatin1(digest), start.queryItemValue("code_challenge"));
    }
    void stop_closes_loopback() {
        GoogleDesktopFlow flow(this, [](QJsonObject, QString) { QFAIL("Cancelled flow must not complete."); });
        QVERIFY(flow.start(QStringLiteral("1234-test.apps.googleusercontent.com")));
        const QUrl callback(QUrlQuery(browser_).queryItemValue("redirect_uri", QUrl::FullyDecoded));
        flow.stop();
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, callback.port());
        QTRY_COMPARE(client.error(), QAbstractSocket::ConnectionRefusedError);
    }

private:
    QUrl browser_;
};
}
QTEST_MAIN(GoogleDesktopFlowTests)
#include "GoogleDesktopFlowTests.moc"
