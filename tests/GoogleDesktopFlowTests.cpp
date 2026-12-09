#include "Infrastructure/Http/GoogleDesktopFlow.h"
#include "View/UICode/Views/ManagementForm.h"
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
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
    void google_account_settings_uses_google_for_website_password() {
        App::Views::ManagementForm view("Account settings", "account",
            {"First name", "Last name", "Email", "Current password", "New password", "Confirm password"});
        view.show();
        view.set_google_account(true);
        auto* save = view.findChild<QPushButton*>("register_button_");
        QVERIFY(save);
        QCOMPARE(save->text(), QStringLiteral("Set website password with Google"));
        auto* cancel = view.findChild<QPushButton*>("cancel_google_website_password");
        QVERIFY(cancel && cancel->isHidden());
        for (auto* field : view.findChildren<QLineEdit*>()) {
            if (field->placeholderText() == "Current password") QVERIFY(field->isHidden());
            if (field->placeholderText() == "New password" || field->placeholderText() == "Confirm password")
                field->setText("SyntheticWebsite1!");
        }
        QSignalSpy google(&view, &App::Views::ManagementForm::google_website_password_requested);
        QSignalSpy regular(&view, &App::Views::ManagementForm::password_change_requested);
        save->click();
        QCOMPARE(google.count(), 1);
        QCOMPARE(regular.count(), 0);
        view.set_google_password_status(true, true, "Confirm with Google in your browser.");
        QVERIFY(cancel->isVisible() && cancel->isEnabled());
        view.set_google_password_status(true, false, "Saving.");
        QVERIFY(!cancel->isEnabled());
        view.set_google_password_status(false, false, QString{});
        QVERIFY(cancel->isHidden());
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
