#include "Application/Accounts/FrontendAccountSession.h"
#include "Application/Controllers/AppController.h"
#include "Infrastructure/Http/ApiClient.h"
#include "View/MainWindow.h"
#include "View/UICode/Views/Dashboard.h"
#include <QHttpServer>
#include <QJsonArray>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTcpServer>
#include <QTimer>
#include <QUrlQuery>
#include <QtTest>

namespace {
const QString business = QStringLiteral("65a000000000000000000001");
const QString invitation = QStringLiteral("65b000000000000000000001");
const QString email = QStringLiteral("staff@example.invalid");
using Method = QHttpServerRequest::Method;
using Status = QHttpServerResponder::StatusCode;

struct Server {
    QHttpServer http;
    QTcpServer* tcp = new QTcpServer(&http);
    bool member = false;
    bool offer = false;
    bool revoked = false;
    bool invited = false;
    bool suspended = false;
    int limit = 5;
    QString account_plan = QStringLiteral("basic");
    int other_business_seats = 0;
    QList<QByteArray> authorizations;
    QList<QJsonObject> create_requests, remove_requests, accept_requests;
    QString requested_business;

    bool start() {
        http.route("/auth/login", Method::Post, [] {
            return QHttpServerResponse(QJsonObject{{"ok", true}, {"token", "access-fixture-session"},
                {"user", QJsonObject{{"_id", "65c000000000000000000001"}, {"email", "test@example.invalid"}}}});
        });
        http.route("/account/plan", Method::Get, [this] { return QHttpServerResponse(QJsonObject{{"plan", account_plan}}); });
        http.route("/business/list", Method::Get, [this] {
            if (offer || revoked) return QHttpServerResponse(QJsonObject{});
            return QHttpServerResponse(QJsonObject{{business, QJsonObject{
                {"_id", business}, {"BusinessName", "Test Co"}, {"AccessRole", member ? "member" : "owner"}}}});
        });
        http.route("/business/items", Method::Get, [this] {
            if (revoked) return QHttpServerResponse(Status::Forbidden);
            return QHttpServerResponse(QJsonObject{{"BusinessID", business}, {"businesses", QJsonArray{}},
                {"clients", QJsonArray{}}, {"stocks", QJsonArray{}}});
        });
        http.route("/business/access", Method::Get, [this](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            requested_business = QUrlQuery(request.url()).queryItemValue("BusinessID");
            return QHttpServerResponse(QJsonObject{
                {"limit", limit}, {"used", other_business_seats + int(invited)},
                {"members", QJsonArray{}},
                {"invitations", invited ? QJsonArray{QJsonObject{{"_id", invitation}, {"Email", email}, {"Suspended", suspended}}} : QJsonArray{}}});
        });
        http.route("/business/access/invite", Method::Post, [this](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            create_requests.append(QJsonDocument::fromJson(request.body()).object());
            invited = true;
            return QHttpServerResponse(QJsonObject{}, Status::Created);
        });
        http.route("/business/access/remove", Method::Post, [this](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            remove_requests.append(QJsonDocument::fromJson(request.body()).object());
            invited = false;
            return QHttpServerResponse(QJsonObject{});
        });
        http.route("/business/invitations", Method::Get, [this](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            return QHttpServerResponse(offer ? QJsonArray{QJsonObject{{"_id", invitation}, {"BusinessName", "Test Co"}}}
                                             : QJsonArray{});
        });
        http.route("/business/invitations/accept", Method::Post, [this](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            accept_requests.append(QJsonDocument::fromJson(request.body()).object());
            offer = false;
            member = true;
            return QHttpServerResponse(QJsonObject{});
        });
        return tcp->listen(QHostAddress::LocalHost, 0) && http.bind(tcp);
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(tcp->serverPort())); }
};

struct AppFixture {
    explicit AppFixture(const QUrl& url) : api(url, &account), window(account), controller(&window, account, &api) {
        window.resize(940, 820);
        window.show();
    }
    Application::Accounts::FrontendAccountSession account;
    Infrastructure::Http::ApiClient api;
    App::Views::MainWindow window;
    Application::Controllers::AppController controller;
};
}

class BusinessAccessTests : public QObject {
    Q_OBJECT

  private slots:
    void ownerInvitesAndRevokesFromDashboard() {
        Server server;
        server.other_business_seats = 4;
        QVERIFY(server.start());
        AppFixture app(server.url());
        auto* manage = app.window.findChild<QPushButton*>("manage_business_access_button");
        QVERIFY(manage);
        QVERIFY(!manage->isVisible());
        app.api.do_login("test@example.invalid", "Synthetic-password", false);
        QTRY_VERIFY(manage->isVisible() && manage->isEnabled());
        QTest::mouseClick(manage, Qt::LeftButton);
        auto* dialog = app.window.findChild<QDialog*>("manage_business_access_dialog");
        auto* summary = dialog->findChild<QLabel*>("business_access_summary");
        auto* invite = dialog->findChild<QPushButton*>("business_invite_send");
        auto* input = dialog->findChild<QLineEdit*>("business_invite_email");
        auto* rows = dialog->findChild<QTableWidget*>("business_access_rows");
        QTRY_VERIFY(summary->text().startsWith("4 of 5"));
        QCOMPARE(server.requested_business, business);
        QCOMPARE(server.authorizations.first(), QByteArray("Bearer access-fixture-session"));
        QVERIFY(!invite->isEnabled());
        input->setText("not-an-email");
        QVERIFY(!invite->isEnabled());
        input->setText(email);
        QVERIFY(invite->isEnabled());
        QTest::mouseClick(invite, Qt::LeftButton);
        QVERIFY(!invite->isEnabled());
        QTRY_COMPARE(server.create_requests.size(), 1);
        QCOMPARE(server.create_requests.first().value("BusinessID").toString(), business);
        QCOMPARE(server.create_requests.first().value("Email").toString(), email);
        QTRY_COMPARE(rows->rowCount(), 1);
        QCOMPARE(rows->item(0, 0)->text(), email);
        QCOMPARE(rows->item(0, 1)->text(), QString("Pending"));
        QVERIFY(summary->text().startsWith("5 of 5"));
        QVERIFY(!input->isEnabled());

        server.suspended = true;
        QTest::mouseClick(dialog->findChild<QPushButton*>("business_access_refresh"), Qt::LeftButton);
        QTRY_VERIFY(rows->rowCount() == 1 && rows->item(0, 1)->text() == "Paused by plan");

        rows->selectRow(0);
        auto* remove = dialog->findChild<QPushButton*>("business_access_row_action");
        QVERIFY(remove->isEnabled());
        QTimer::singleShot(0, [] {
            if (auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                prompt->button(QMessageBox::Yes)->click();
        });
        QTest::mouseClick(remove, Qt::LeftButton);
        QTRY_COMPARE(server.remove_requests.size(), 1);
        QCOMPARE(server.remove_requests.first().value("AccessID").toString(), invitation);
        QTRY_COMPARE(rows->rowCount(), 0);
        QTRY_VERIFY(input->isEnabled());

        server.limit = 1000;
        QTest::mouseClick(dialog->findChild<QPushButton*>("business_access_refresh"), Qt::LeftButton);
        QTRY_VERIFY(summary->text().startsWith("4 of 1000"));
    }

    void freeOwnerSeesWhyInvitesAreUnavailableButCanReviewAccess() {
        Server server;
        server.account_plan = QStringLiteral("free");
        server.limit = 0;
        server.invited = true;
        server.suspended = true;
        QVERIFY(server.start());
        AppFixture app(server.url());
        auto* manage = app.window.findChild<QPushButton*>("manage_business_access_button");
        auto* hint = app.window.findChild<QLabel*>("manage_business_access_hint");
        QVERIFY(manage && hint);
        app.api.do_login("test@example.invalid", "Synthetic-password", false);
        QTRY_VERIFY(manage->isVisible() && manage->isEnabled());
        QTRY_VERIFY(hint->isVisible() && hint->text().contains("Free plan"));
        QTest::mouseClick(manage, Qt::LeftButton);
        auto* dialog = app.window.findChild<QDialog*>("manage_business_access_dialog");
        auto* summary = dialog->findChild<QLabel*>("business_access_summary");
        auto* invite = dialog->findChild<QPushButton*>("business_invite_send");
        auto* rows = dialog->findChild<QTableWidget*>("business_access_rows");
        QTRY_VERIFY(summary->text().contains("doesn’t include adding people"));
        QVERIFY(!invite->isEnabled());
        rows->selectRow(0);
        QVERIFY(dialog->findChild<QPushButton*>("business_access_row_action")->isEnabled());
    }

    void googleAccountGetsWebsitePasswordHintOnFreePlan() {
        Server server;
        server.account_plan = QStringLiteral("free");
        QVERIFY(server.start());
        AppFixture app(server.url());
        auto* dashboard = app.window.dashboard_page();
        auto* banner = dashboard->findChild<QLabel*>("subscription_banner_text");
        auto* compare = dashboard->findChild<QPushButton*>("compare_plans_button");
        QVERIFY(banner && compare);
        app.api.do_login("test@example.invalid", "Synthetic-password", false);
        QTRY_VERIFY(banner->isVisible());
        QVERIFY(!banner->text().contains("website password"));
        dashboard->set_google_account(true);
        QVERIFY(banner->text().contains("website password in Account settings"));
        QVERIFY(compare->isEnabled());
        dashboard->set_logged_in(false);
        dashboard->set_logged_in(true);
        dashboard->set_account_plan("free");
        QVERIFY(!banner->text().contains("website password"));
    }

    void recipientAcceptsAndLosesRevokedAccess() {
        Server server;
        server.offer = true;
        QVERIFY(server.start());
        AppFixture app(server.url());
        auto* invitations = app.window.findChild<QPushButton*>("business_invitations_button");
        auto* manage = app.window.findChild<QPushButton*>("manage_business_access_button");
        auto* settings = app.window.findChild<QPushButton*>("default_invoice_settings_button");
        app.api.do_login("test@example.invalid", "Synthetic-password", false);
        QTRY_VERIFY(invitations->isVisible() && invitations->isEnabled());
        QVERIFY(manage->isVisible());
        QVERIFY(!manage->isEnabled());
        QVERIFY(settings->isVisible());
        QVERIFY(!settings->isEnabled());
        QTest::mouseClick(invitations, Qt::LeftButton);
        auto* dialog = app.window.findChild<QDialog*>("business_invitations_dialog");
        auto* rows = dialog->findChild<QTableWidget*>("business_access_rows");
        QTRY_COMPARE(rows->rowCount(), 1);
        QCOMPARE(rows->item(0, 0)->text(), QString("Test Co"));
        rows->selectRow(0);
        auto* accept = dialog->findChild<QPushButton*>("business_access_row_action");
        QVERIFY(accept->isEnabled());
        QTest::mouseClick(accept, Qt::LeftButton);
        QTRY_COMPARE(server.accept_requests.size(), 1);
        QCOMPARE(server.accept_requests.first().value("InvitationID").toString(), invitation);
        QTRY_VERIFY(app.window.dashboard_page()->has_business());
        QVERIFY(manage->isVisible());
        QVERIFY(!manage->isEnabled());
        QVERIFY(settings->isVisible());
        QVERIFY(!settings->isEnabled());
        dialog->close();

        server.revoked = true;
        QTest::mouseClick(app.window.findChild<QPushButton*>("browse_items_button"), Qt::LeftButton);
        QTRY_VERIFY(!app.window.dashboard_page()->has_business());
        QVERIFY(app.window.dashboard_page()->isVisible());
        QVERIFY(manage->isVisible());
        QVERIFY(!manage->isEnabled());
    }
};

QTEST_MAIN(BusinessAccessTests)
#include "BusinessAccessTests.moc"
