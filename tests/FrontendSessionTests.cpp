#include "DemoSessionFixture.h"
#include "Application/Accounts/FrontendAccountSession.h"
#include "Domain/Accounts/User.h"
#include "Infrastructure/Http/ApiClient.h"
#include <QHttpServer>
#include <QMessageBox>
#include <QPushButton>
#include "View/UICode/Views/ManagementForm.h"
#include <QHttpServerResponder>
#include <QJsonArray>
#include <QFile>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTimer>
#include <QtTest>
#include <QCryptographicHash>
#include <QEventLoop>
#include <QScopeGuard>
#include <QSettings>
#include <QUuid>
#include <qt6keychain/keychain.h>
#include "View/UICode/Views/SignupPage.h"

using Application::Accounts::FrontendAccountSession;
using Infrastructure::Http::ApiClient;
using StatusCode = QHttpServerResponder::StatusCode;

namespace {
struct SessionServer {
    QHttpServer http;
    QTcpServer* tcp = new QTcpServer(&http);
    QByteArray login_body;
    QByteArray pending_login_body;
    QByteArray resume_body = "{}";
    StatusCode resume_status = StatusCode::Ok;
    QList<QByteArray> resume_authorizations;
    int login_count = 0;
    QList<QByteArray> logout_authorizations;
    StatusCode login_status = StatusCode::Ok;
    QByteArray pdf_body = "%PDF-1.4\ntransport fixture\n%%EOF\n";
    QByteArray pdf_type = "application/pdf";
    StatusCode pdf_status = StatusCode::Ok;
    QList<QByteArray> demo_authorizations, demo_tokens;
    QList<QJsonObject> demo_payloads;
    bool hold_demo = false;
    std::unique_ptr<QHttpServerResponder> pending_demo;
    bool hold_login = false;
    bool hold_logout = false;
    std::unique_ptr<QHttpServerResponder> pending_login;
    std::unique_ptr<QHttpServerResponder> pending_logout;
    QStringList requests;
    QByteArray businesses_body = "{}";
    QList<QByteArray> business_authorizations;
    bool hold_businesses = false;
    std::unique_ptr<QHttpServerResponder> pending_businesses;

    DemoSessionFixture demo;
    bool start() {
        demo.install(http);
        http.route("/business/list", QHttpServerRequest::Method::Get,
            [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
                requests.append("businesses");
                business_authorizations.append(request.value("Authorization"));
                if (hold_businesses)
                    pending_businesses = std::make_unique<QHttpServerResponder>(std::move(responder));
                else
                    responder.write(businesses_body, "application/json");
            });
        http.route("/demo/invoices/pdf", QHttpServerRequest::Method::Post,
            [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
                requests.append("demo-pdf");
                demo_authorizations.append(request.value("Authorization"));
                demo_tokens.append(request.value("X-Demo-Session"));
                demo_payloads.append(QJsonDocument::fromJson(request.body()).object());
                if (hold_demo) {
                    pending_demo = std::make_unique<QHttpServerResponder>(std::move(responder));
                } else {
                    QHttpHeaders headers;
                    headers.append("Content-Type", pdf_type);
                    if (pdf_status == StatusCode::TooManyRequests) headers.append("Retry-After", "20");
                    if (pdf_status == StatusCode::TemporaryRedirect) headers.append("Location", "/unexpected");
                    responder.write(pdf_body, headers, pdf_status);
                }
            });
        http.route("/auth/login", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
                       requests.append("login");
                       ++login_count;
                       const auto identity = QJsonObject{
                           {"_id", "65d000000000000000000003"},
                           {"firstName", "Alex"}, {"lastName", "Taylor"},
                           {"email", QJsonDocument::fromJson(request.body()).object().value("email")}};
                       const auto body = login_body.isNull()
                           ? QJsonDocument(QJsonObject{{"ok", true}, {"token", QString("session-%1").arg(login_count)},
                                                       {"user", identity}}).toJson(QJsonDocument::Compact)
                           : login_body;
                       if (hold_login) {
                           pending_login_body = body;
                           pending_login = std::make_unique<QHttpServerResponder>(std::move(responder));
                       } else
                           responder.write(body, "application/json", login_status);
                   });
        http.route("/auth/resume", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
                       requests.append("resume");
                       resume_authorizations.append(request.value("Authorization"));
                       responder.write(resume_body, "application/json", resume_status);
                   });
        http.route("/auth/logout", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest& request, QHttpServerResponder& responder) {
                       requests.append("logout");
                       logout_authorizations.append(request.value("Authorization"));
                       if (hold_logout)
                           pending_logout = std::make_unique<QHttpServerResponder>(std::move(responder));
                       else
                           responder.write(QJsonDocument(QJsonObject{{"ok", true}}));
                   });
        http.route("/invoices/stock-list", QHttpServerRequest::Method::Post, [this]() {
            requests.append("pdf");
            return QHttpServerResponse(pdf_type, pdf_body, pdf_status);
        });
        http.route("/invoices/invoice_start", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        http.route("/invoices/pdf", QHttpServerRequest::Method::Get, [this]() {
            requests.append("archived-pdf");
            QHttpServerResponse response(pdf_type, pdf_body, pdf_status);
            if (pdf_status == StatusCode::TooManyRequests) {
                auto headers = response.headers(); headers.append("Retry-After", "20");
                response.setHeaders(std::move(headers));
            }
            return response;
        });
        return tcp->listen(QHostAddress::LocalHost, 0) && http.bind(tcp);
    }

    void finish_login() {
        pending_login->write(pending_login_body, "application/json", login_status);
        pending_login.reset();
    }

    void finish_logout() {
        pending_logout->write(QJsonDocument(QJsonObject{{"ok", true}}));
        pending_logout.reset();
    }

    QUrl url() const { return QUrl(QString("http://127.0.0.1:%1").arg(tcp->serverPort())); }
};
void begin_demo(ApiClient& api, const QString& directory) {
    api.set_offline(true);
    QTRY_VERIFY(api.demo_ready());
    api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Demo Business"}}));
    api.business_selected(QJsonObject{{"_id", ("DEMO-" + api.demo_session_id() + "-1")}, {"BusinessName", "Demo Business"}});
    api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Demo Customer"}}));
    api.save_resource("stock", QJsonDocument(QJsonObject{{"Name", "Widget"}, {"Quantity", 5}, {"Price", 10}}));
    api.invoice_details(QJsonDocument(QJsonObject{{"ClientID", ("DEMO-" + api.demo_session_id() + "-2")}, {"file_dir", directory}, {"file_name", "demo"}}));
}
QJsonDocument demo_lines(const ApiClient& api) {
    return QJsonDocument(QJsonArray{QJsonObject{{"_id", ("DEMO-" + api.demo_session_id() + "-3")}, {"Name", "Widget"}, {"Quantity", 2}, {"Price", 10}}});
}
int demo_quantity(ApiClient& api) {
    QSignalSpy records(&api, &ApiClient::business_items_received);
    api.get_business_items();
    return qvariant_cast<QJsonDocument>(records.last().first()).object().value("stocks").toArray().first().toObject().value("Quantity").toInt();
}
} // namespace

class FrontendSessionTests : public QObject {
    Q_OBJECT

  private slots:
    void demo_cannot_start_without_backend_verification() {
        SessionServer server; server.demo.status = StatusCode::ServiceUnavailable; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy started(&api, &ApiClient::demo_started), ended(&api, &ApiClient::demo_ended);
        api.set_offline(true); QTRY_COMPARE(ended.count(), 1);
        QVERIFY(started.isEmpty()); QVERIFY(!api.is_offline()); QVERIFY(!api.demo_ready());
    }
    void expired_demo_clears_records_and_new_demo_rejects_old_records() {
        SessionServer server; server.demo.remaining_seconds = 1; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy ended(&api, &ApiClient::demo_ended), lists(&api, &ApiClient::business_list_received);
        api.set_offline(true); QTRY_VERIFY(api.demo_ready());
        const auto old_id = api.demo_session_id();
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Temporary"}}));
        api.get_business_list();
        const auto businesses = qvariant_cast<QJsonDocument>(lists.last().first()).object();
        const auto old_record = businesses.begin().value().toObject();
        QTRY_COMPARE_WITH_TIMEOUT(ended.count(), 1, 3000);
        QVERIFY(!api.is_offline()); QVERIFY(api.demo_session_id().isEmpty());
        server.demo.remaining_seconds = 21600;
        api.set_offline(true); QTRY_VERIFY(api.demo_ready());
        QVERIFY(api.demo_session_id() != old_id); QVERIFY(server.demo.tokens[0] != server.demo.tokens[1]);
        lists.clear(); api.get_business_list();
        QVERIFY(qvariant_cast<QJsonDocument>(lists.last().first()).object().isEmpty());
        QSignalSpy failed(&api, &ApiClient::resource_save_failed);
        api.save_resource("business", QJsonDocument(old_record)); QCOMPARE(failed.count(), 1);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "New demo"}}));
        api.get_business_list();
        const auto fresh = qvariant_cast<QJsonDocument>(lists.last().first()).object();
        QVERIFY(fresh.begin().key() != businesses.begin().key());
        api.business_selected(old_record);
        QSignalSpy items(&api, &ApiClient::business_items_received);
        api.get_business_items();
        QVERIFY(items.isEmpty() || qvariant_cast<QJsonDocument>(items.last().first()).object().value("BusinessID").toString().isEmpty());
    }
    void paused_app_cannot_mutate_demo_after_deadline() {
        SessionServer server; server.demo.remaining_seconds = 1; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr); api.set_offline(true); QTRY_VERIFY(api.demo_ready());
        QSignalSpy ended(&api, &ApiClient::demo_ended), saved(&api, &ApiClient::resource_saved);
        QTest::qSleep(1100); // No event processing: expiry timer cannot run until we resume.
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Too late"}}));
        QCOMPARE(ended.count(), 1); QVERIFY(saved.isEmpty()); QVERIFY(!api.is_offline());
    }
    void active_demo_is_not_renewed_by_starting_again() {
        SessionServer server; QVERIFY(server.start()); ApiClient api(server.url(), nullptr);
        api.set_offline(true); QTRY_VERIFY(api.demo_ready());
        const auto id = api.demo_session_id(); api.set_offline(true); QTest::qWait(30);
        QCOMPARE(server.demo.tokens.size(), 1); QCOMPARE(api.demo_session_id(), id);
    }
    void cancelled_start_cannot_restore_demo() {
        SessionServer server; server.demo.hold_start = true; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr); QSignalSpy started(&api, &ApiClient::demo_started);
        api.set_offline(true); QTRY_VERIFY(server.demo.pending != nullptr);
        api.set_offline(false); server.demo.finish_start(); QTest::qWait(50);
        QVERIFY(started.isEmpty()); QVERIFY(!api.demo_ready()); QVERIFY(!api.is_offline());
    }
    void demo_revalidation_failure_ends_session() {
        SessionServer server; QVERIFY(server.start()); ApiClient api(server.url(), nullptr);
        api.set_offline(true); QTRY_VERIFY(api.demo_ready());
        QSignalSpy ended(&api, &ApiClient::demo_ended);
        server.demo.status = StatusCode::Unauthorized;
        QVERIFY(QMetaObject::invokeMethod(qGuiApp, "applicationStateChanged", Qt::DirectConnection, Q_ARG(Qt::ApplicationState, Qt::ApplicationActive)));
        QTRY_COMPARE(ended.count(), 1); QVERIFY(!api.is_offline());
        for (const auto& authorization : server.demo.authorizations) QVERIFY(authorization.isEmpty());
    }
    void server_expired_export_logs_out_without_writing_pdf() {
        SessionServer server; QVERIFY(server.start()); QTemporaryDir output;
        ApiClient api(server.url(), nullptr); begin_demo(api, output.path());
        server.pdf_status = StatusCode::Unauthorized; server.pdf_type = "application/json"; server.pdf_body = R"({"code":"demo_expired"})";
        QSignalSpy ended(&api, &ApiClient::demo_ended), saved(&api, &ApiClient::pdf_generated);
        api.stock_list(demo_lines(api)); QTRY_COMPARE(ended.count(), 1);
        QVERIFY(saved.isEmpty()); QVERIFY(!QFile::exists(output.filePath("demo.pdf"))); QVERIFY(!api.is_offline());
    }

    void account_sign_out_all_is_confirmed_and_clears_only_after_success() {
        SessionServer server; QVERIFY(server.start());
        bool serverFailed = true;
        QList<QByteArray> authorizations, bodies;
        QVERIFY(server.http.route("/auth/logout-all", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            authorizations.append(request.value("Authorization"));
            bodies.append(request.body());
            return serverFailed ? QHttpServerResponse(QJsonObject{{"error", "Temporarily unavailable"}}, StatusCode::ServiceUnavailable)
                                : QHttpServerResponse(QJsonObject{{"ok", true}});
        }));
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        App::Views::ManagementForm form("Account", "account", {"Current password", "New password", "Confirm password"});
        form.show();
        connect(&form, &App::Views::ManagementForm::logout_all_sessions_requested, &api, &ApiClient::logout_all_sessions);
        connect(&api, &ApiClient::logout_all_sessions_failed, &form, &App::Views::ManagementForm::save_failed);
        QSignalSpy submitted(&form, &App::Views::ManagementForm::logout_all_sessions_requested);
        QSignalSpy login(&api, &ApiClient::login_succeeded), completed(&api, &ApiClient::all_sessions_logged_out);
        QSignalSpy failed(&api, &ApiClient::logout_all_sessions_failed);
        api.do_login("person@example.invalid", "Synthetic1!", false);
        QTRY_COMPARE(login.count(), 1);

        auto* button = form.findChild<QPushButton*>("account_logout_all");
        QVERIFY(button);
        const auto answer = [&](bool accept) {
            QTimer::singleShot(0, &form, [&form, accept] {
                auto* box = form.findChild<QMessageBox*>("account_logout_all_confirmation");
                if (!box) return;
                auto* target = accept ? box->findChild<QPushButton*>("account_logout_all_accept") : box->button(QMessageBox::Cancel);
                if (target) target->click(); else box->reject();
            });
            button->click();
        };
        answer(false);
        QCOMPARE(submitted.count(), 0);
        QVERIFY(authorizations.isEmpty());
        answer(true);
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(account.is_logged_in());
        QVERIFY(button->isEnabled());
        serverFailed = false;
        answer(true);
        QTRY_COMPARE(completed.count(), 1);
        QVERIFY(!account.is_logged_in());
        QCOMPARE(authorizations, (QList<QByteArray>{"Bearer session-1", "Bearer session-1"}));
        QCOMPARE(bodies, (QList<QByteArray>{"{}", "{}"}));
        QVERIFY(server.logout_authorizations.isEmpty()); // Account-wide success needs no per-device duplicate.
    }

    void password_change_uses_bearer_and_clears_session_only_after_success() {
        SessionServer server; QVERIFY(server.start());
        server.login_body = R"({"ok":true,"token":"first-token","user":{"_id":"65d000000000000000000001","email":"person@example.invalid"}})";
        QJsonObject received; QByteArray authorization; bool fail = true;
        server.http.route("/auth/change-password", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            received = QJsonDocument::fromJson(request.body()).object(); authorization = request.value("Authorization");
            return fail ? QHttpServerResponse(QJsonObject{{"error", "Current password is incorrect"}}, StatusCode::Forbidden)
                        : QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy login(&api, &ApiClient::login_succeeded), changed(&api, &ApiClient::password_changed);
        QSignalSpy failed(&api, &ApiClient::password_change_failed);
        api.do_login("person@example.invalid", " old password ", false); QTRY_COMPARE(login.size(), 1);
        api.change_password(" old password ", " new password 123 "); QTRY_COMPARE(failed.size(), 1);
        QVERIFY(account.is_logged_in()); QCOMPARE(changed.size(), 0);
        QCOMPARE(authorization, QByteArray("Bearer first-token"));
        QCOMPARE(received.value("currentPassword").toString(), QString(" old password "));
        QCOMPARE(received.value("newPassword").toString(), QString(" new password 123 "));
        fail = false; api.change_password(" old password ", " new password 123 "); QTRY_COMPARE(changed.size(), 1);
        QVERIFY(!account.is_logged_in());
        api.change_password(" old password ", " new password 123 "); QCOMPARE(failed.size(), 2);
        api.set_offline(true); api.change_password(" old password ", " new password 123 "); QCOMPARE(failed.size(), 3);
    }

    void unverified_login_opens_verification_without_authenticating() {
        SessionServer server;
        QVERIFY(server.start());
        server.login_status = StatusCode::Forbidden;
        server.login_body = R"({"error":"Verify your email","code":"email_verification_required"})";
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy required(&api, &ApiClient::verification_required);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        api.do_login("Person@example.invalid", "Synthetic1!", false);
        QTRY_COMPARE(required.count(), 1);
        QCOMPARE(required.first().first().toString(), "person@example.invalid");
        QVERIFY(logged_in.isEmpty());
        QVERIFY(!account.is_logged_in());
    }

    void signup_and_code_requests_follow_verification_protocol() {
        SessionServer server;
        server.http.route("/auth/signup", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{{"ok", true}, {"verificationRequired", true}}, StatusCode::Created);
        });
        server.http.route("/auth/verify-email", QHttpServerRequest::Method::Post, [](const QHttpServerRequest& request) {
            const auto code = QJsonDocument::fromJson(request.body()).object().value("code").toString();
            return code == "012345" ? QHttpServerResponse(QJsonObject{{"ok", true}})
                : QHttpServerResponse(QJsonObject{{"error", "Invalid code"}}, StatusCode::BadRequest);
        });
        server.http.route("/auth/resend-verification", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy required(&api, &ApiClient::verification_required);
        QSignalSpy sent(&api, &ApiClient::verification_code_sent);
        QSignalSpy verified(&api, &ApiClient::verification_succeeded);
        QSignalSpy failed(&api, &ApiClient::verification_failed);
        QSignalSpy legacy_signup(&api, &ApiClient::signup_succeeded);
        api.do_signup(QJsonDocument(QJsonObject{{"email", "Person@example.invalid"}, {"password", "Synthetic1!"}}));
        QTRY_COMPARE(required.count(), 1); QTRY_COMPARE(sent.count(), 1);
        QVERIFY(legacy_signup.isEmpty()); QVERIFY(!account.is_logged_in());
        api.verify_email("person@example.invalid", "999999"); QTRY_COMPARE(failed.count(), 1);
        QVERIFY(verified.isEmpty());
        api.resend_verification("person@example.invalid"); QTRY_COMPARE(sent.count(), 2);
        api.verify_email("person@example.invalid", "012345"); QTRY_COMPARE(verified.count(), 1);
        QVERIFY(!account.is_logged_in());
    }

    void signup_page_submits_codes_and_applies_resend_cooldown() {
        App::Views::SignupPage page;
        page.resize(820, 700);
        QFile stylesheet(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath() + "/../forms/UI/Global.qss");
        QVERIFY(stylesheet.open(QIODevice::ReadOnly));
        page.setStyleSheet(QString::fromUtf8(stylesheet.readAll()));
        page.show();
        auto* existing = page.findChild<QPushButton*>("existing_verification_button");
        auto* title = page.findChild<QLabel*>("titleLabel");
        auto* back = page.findChild<QPushButton*>("login_button_");
        QVERIFY(existing); QVERIFY(title); QVERIFY(back);
        QVERIFY(existing->isVisible());
        existing->click();
        QVERIFY(!existing->isVisible());
        QCOMPARE(title->text(), "Verify your email");
        page.show_verification("person@example.invalid");
        auto* code = page.findChild<QLineEdit*>("verification_code");
        auto* verify = page.findChild<QPushButton*>("verify_email_button");
        auto* resend = page.findChild<QPushButton*>("resend_code_button");
        auto* email = page.findChild<QLineEdit*>("verification_email");
        QVERIFY(code); QVERIFY(verify); QVERIFY(resend);
        QVERIFY(email);
        QCOMPARE(resend->text(), "Send code");
        QSignalSpy requested(&page, &App::Views::SignupPage::resend_requested);
        resend->click();
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.first().first().toString(), "person@example.invalid");
        QCOMPARE(resend->text(), "Send code");
        page.set_status("Could not send code");
        QCOMPARE(resend->text(), "Send code");
        QCoreApplication::processEvents();
        QVERIFY(resend->mapTo(&page, QPoint{}).y() < code->mapTo(&page, QPoint{}).y());
        QVERIFY(back->mapTo(&page, QPoint{}).y() > resend->mapTo(&page, QPoint{}).y());
        int visible_titles = 0;
        for (const auto* label : page.findChildren<QLabel*>())
            if (label->isVisible() && label->property("role").toString() == "title") ++visible_titles;
        QCOMPARE(visible_titles, 1);
        if (const auto screenshot = qEnvironmentVariable("INVOICE_TEST_UI_CAPTURE"); !screenshot.isEmpty())
            QVERIFY(page.grab().save(screenshot));
        QSignalSpy submitted(&page, &App::Views::SignupPage::verification_requested);
        code->setText("123"); verify->click(); QVERIFY(submitted.isEmpty());
        code->setText("012345"); verify->click(); QCOMPARE(submitted.count(), 1);
        QCOMPARE(submitted.first().at(0).toString(), "person@example.invalid");
        QCOMPARE(submitted.first().at(1).toString(), "012345");
        QVERIFY(!verify->isEnabled());
        QVERIFY(!code->isEnabled());
        page.set_status("Invalid code"); QVERIFY(verify->isEnabled());
        QVERIFY(code->isEnabled());
        page.code_sent(); QVERIFY(!resend->isEnabled());
        QCOMPARE(resend->text(), "Resend code (60s)");
        email->setFocus();
        email->selectAll();
        QTest::keyClicks(email, "other@example.invalid");
        QCOMPARE(resend->text(), "Send code");
        QVERIFY(resend->isEnabled());
        QVERIFY(code->text().isEmpty());
        QCOMPARE(requested.count(), 1); // Editing an address never sends an email.
        page.code_sent(); // Also covers automatic delivery following signup.
        QCOMPARE(resend->text(), "Resend code (60s)");
        page.reset_form(); QVERIFY(code->text().isEmpty());
        QCOMPARE(resend->text(), "Send code");
        QCOMPARE(title->text(), "Create your account");
        QVERIFY(existing->isVisible());
        QVERIFY(!verify->isVisible());
    }

    void large_business_list_loads_after_rejected_login() {
        SessionServer server;
        QVERIFY(server.start());
        server.login_status = StatusCode::Unauthorized;
        server.login_body = "{\"error\":\"Invalid email or password\"}";
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy login_failed(&api, &ApiClient::login_failed);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        QSignalSpy loaded(&api, &ApiClient::business_list_received);
        QSignalSpy failed(&api, &ApiClient::business_list_failed);
        api.do_login("test@example.com", "wrong", false);
        QTRY_COMPARE(login_failed.count(), 1);
        server.login_status = StatusCode::Ok;
        server.login_body = QByteArray{};
        const QJsonObject business{{"_id", "65d000000000000000000004"},
            {"BusinessName", "Large logo business"}, {"LogoData", QString(1200000, QLatin1Char('A'))}};
        const QJsonDocument expected(QJsonObject{{"65d000000000000000004", business}});
        server.businesses_body = expected.toJson(QJsonDocument::Compact);
        connect(&api, &ApiClient::login_succeeded, &api, &ApiClient::get_business_list);
        api.do_login("test@example.com", "Secret1!", false);
        QTRY_COMPARE(logged_in.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
        QCOMPARE(qvariant_cast<QJsonDocument>(loaded.first().first()), expected);
        QCOMPARE(server.business_authorizations, QList<QByteArray>{"Bearer session-2"});
        QVERIFY(failed.isEmpty());
    }

    void malformed_business_list_reports_failure_and_can_retry() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy loaded(&api, &ApiClient::business_list_received);
        QSignalSpy failed(&api, &ApiClient::business_list_failed);
        for (const QByteArray body : {QByteArray("{broken"), QByteArray("[]")}) {
            server.businesses_body = body;
            api.get_business_list();
            QTRY_VERIFY(!failed.isEmpty());
            QVERIFY(failed.takeFirst().first().toString().contains("invalid business list"));
            QVERIFY(loaded.isEmpty());
        }
        server.businesses_body = "{}";
        api.get_business_list();
        QTRY_COMPARE(loaded.count(), 1);
        QVERIFY(failed.isEmpty());
    }

    void stalled_business_list_times_out_and_cancelled_session_stays_clear() {
        SessionServer server;
        server.hold_businesses = true;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy loaded(&api, &ApiClient::business_list_received);
        QSignalSpy failed(&api, &ApiClient::business_list_failed);
        api.get_business_list();
        auto* deadline = api.findChild<QTimer*>("business_list_deadline");
        QVERIFY(deadline);
        auto* reply = qobject_cast<QNetworkReply*>(deadline->parent());
        QVERIFY(reply);
        QVERIFY(!reply->request().attribute(QNetworkRequest::Http2AllowedAttribute).toBool());
        QCOMPARE(deadline->interval(), 45000);
        QTRY_VERIFY(server.pending_businesses != nullptr);
        deadline->start(1);
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains("timed out"));
        QVERIFY(loaded.isEmpty());
        server.pending_businesses.reset();
        server.hold_businesses = false;
        api.get_business_list();
        QTRY_COMPARE(loaded.count(), 1);
        loaded.clear();
        failed.clear();
        server.hold_businesses = true;
        api.get_business_list();
        QTRY_VERIFY(server.pending_businesses != nullptr);
        api.clear_session();
        server.pending_businesses->write(QJsonDocument(QJsonObject{}));
        server.pending_businesses.reset();
        QTest::qWait(30);
        QVERIFY(loaded.isEmpty());
        QVERIFY(failed.isEmpty());
    }

    void hosted_demo_export_and_saved_export_use_only_anonymous_endpoint() {
        SessionServer server;
        QVERIFY(server.start());
        QTemporaryDir output;
        ApiClient api(server.url(), nullptr);
        begin_demo(api, output.path());
        QCOMPARE(server.requests.size(), 0);
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(pdf.count(), 1);
        QCOMPARE(demo_quantity(api), 3);
        QCOMPARE(server.demo_payloads.first().value("Total").toDouble(), 20.0);
        QVERIFY(!QJsonDocument(server.demo_payloads.first()).toJson().contains(output.path().toUtf8()));
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(pdf.count(), 2);
        QCOMPARE(demo_quantity(api), 3);
        QSignalSpy history(&api, &ApiClient::invoices_received);
        api.get_invoices();
        const auto invoices = qvariant_cast<QJsonDocument>(history.last().first()).object().value("invoices").toArray();
        QCOMPARE(invoices.size(), 1);
        const auto id = invoices.first().toObject().value("_id").toString();
        api.set_invoice_paid(id, true);
        QSignalSpy exported(&api, &ApiClient::invoice_exported);
        api.export_saved_invoice(id, output.filePath("saved.pdf"));
        QTRY_COMPARE(exported.count(), 1);
        QCOMPARE(server.demo_payloads.last().value("Paid").toBool(), true);
        QCOMPARE(server.requests, (QStringList{"demo-pdf", "demo-pdf", "demo-pdf"}));
        for (const auto& authorization : server.demo_authorizations) QVERIFY(authorization.isEmpty());
        for (const auto& token : server.demo_tokens) QCOMPARE(token, server.demo.tokens.first());
        for (const auto& payload : server.demo_payloads) QCOMPARE(payload.value("DemoSessionId").toString(), api.demo_session_id());
    }

    void saved_demo_invoice_uses_only_its_customers_contacts_and_keeps_them_out_of_pdfs() {
        SessionServer server;
        QVERIFY(server.start());
        QTemporaryDir output;
        QVERIFY(output.isValid());
        ApiClient api(server.url(), nullptr);
        begin_demo(api, output.path());
        // The first customer has the same display name. Invoice the second one.
        const QString prefix = "DEMO-" + api.demo_session_id() + "-";
        const QString clientId = prefix + "4";
        const QJsonObject alternate{{"FirstName", "Jan"}, {"LastName", "Lee"}, {"Email", "accounts@example.org"}};
        auto privateContact = alternate;
        privateContact["Phone"] = "private-phone";
        const QJsonObject details{{"Type", "Business"}, {"FirstName", "Alex"}, {"LastName", "Taylor"},
            {"Remarks", "private-remarks"}, {"Contacts", QJsonArray{privateContact}}};
        QJsonObject client{{"Name", "Demo Customer"}, {"Email", "original@example.org"}, {"ContactName", "Original"},
            {"Address", ""}, {"Phone", ""}, {"CustomerDetails", details}};
        api.save_resource("client", QJsonDocument(client));
        api.invoice_details(QJsonDocument(QJsonObject{{"ClientID", clientId}, {"file_dir", output.path()}, {"file_name", "second"}}));
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(pdf.size(), 1);
        QSignalSpy history(&api, &ApiClient::invoices_received);
        api.get_invoices();
        QCOMPARE(history.size(), 1);
        const auto invoices = qvariant_cast<QJsonDocument>(history.first().first()).object().value("invoices").toArray();
        QCOMPARE(invoices.size(), 1);
        const auto id = invoices.first().toObject().value("_id").toString();

        client["_id"] = clientId;
        client["BusinessID"] = prefix + "1";
        client["Email"] = "current@example.org";
        client["ContactName"] = "";
        QSignalSpy updated(&api, &ApiClient::record_updated);
        api.update_record("client", client, 1);
        QCOMPARE(updated.size(), 1);
        QSignalSpy received(&api, &ApiClient::saved_invoice_received);
        api.get_saved_invoice(id);
        QCOMPARE(received.size(), 1);
        const auto saved = received.first().first().toJsonObject().value("Client").toObject();
        QCOMPARE(saved.value("_id").toString(), clientId);
        QCOMPARE(saved.value("Email").toString(), QString("original@example.org"));
        QCOMPARE(saved.value("ContactName").toString(), QString("Original"));
        const QJsonObject primary{{"FirstName", "Alex Taylor"}, {"LastName", ""}, {"Email", "current@example.org"}, {"Primary", true}};
        const QJsonObject expected{{"Contacts", QJsonArray{primary, alternate}}};
        QCOMPARE(saved.value("CustomerDetails").toObject(), expected);

        QSignalSpy exported(&api, &ApiClient::invoice_exported);
        api.export_saved_invoice(id, output.filePath("saved.pdf"));
        QTRY_COMPARE(exported.size(), 1);
        QCOMPARE(server.demo_payloads.size(), 2);
        for (const auto& payload : server.demo_payloads) {
            QCOMPARE(payload.value("Client").toObject().value("Email").toString(), QString("original@example.org"));
            const auto body = QJsonDocument(payload).toJson();
            QVERIFY(!body.contains("CustomerDetails"));
            QVERIFY(!body.contains("current@example.org"));
            QVERIFY(!body.contains("accounts@example.org"));
            QVERIFY(!body.contains("private-"));
        }
    }

    void hosted_demo_failure_preserves_file_stock_and_history_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("type");
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("server failure") << 503 << QByteArray("application/json") << QByteArray("{}");
        QTest::newRow("wrong content type") << 200 << QByteArray("text/html") << QByteArray("%PDF-fake");
        QTest::newRow("invalid PDF") << 200 << QByteArray("application/pdf") << QByteArray("not a PDF");
        QTest::newRow("redirect") << 307 << QByteArray("application/pdf") << QByteArray("%PDF-redirect");
        QTest::newRow("oversized") << 200 << QByteArray("application/pdf") << (QByteArray("%PDF-") + QByteArray(16 * 1024 * 1024, 'x'));
    }

    void hosted_demo_failure_preserves_file_stock_and_history() {
        QFETCH(int, status); QFETCH(QByteArray, type); QFETCH(QByteArray, body);
        SessionServer server;
        server.pdf_status = static_cast<StatusCode>(status); server.pdf_type = type; server.pdf_body = body;
        QVERIFY(server.start());
        QTemporaryDir output;
        QFile original(output.filePath("demo.pdf"));
        QVERIFY(original.open(QIODevice::WriteOnly)); original.write("previous invoice"); original.close();
        ApiClient api(server.url(), nullptr);
        begin_demo(api, output.path());
        QSignalSpy failed(&api, &ApiClient::pdf_failed);
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(pdf.isEmpty());
        QCOMPARE(demo_quantity(api), 5);
        QSignalSpy history(&api, &ApiClient::invoices_received);
        api.get_invoices();
        QVERIFY(qvariant_cast<QJsonDocument>(history.last().first()).object().value("invoices").toArray().isEmpty());
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), QByteArray("previous invoice")); original.close();
        server.pdf_status = StatusCode::Ok; server.pdf_type = "application/pdf"; server.pdf_body = "%PDF-1.4\nretry\n%%EOF";
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(pdf.count(), 1);
        QCOMPARE(demo_quantity(api), 3);
        QCOMPARE(server.requests.size(), 2);
    }

    void hosted_demo_rate_limit_is_honoured() {
        SessionServer server; server.pdf_status = StatusCode::TooManyRequests;
        QVERIFY(server.start());
        QTemporaryDir output; ApiClient api(server.url(), nullptr); begin_demo(api, output.path());
        QSignalSpy failed(&api, &ApiClient::pdf_failed);
        api.stock_list(demo_lines(api)); QTRY_COMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains("20"));
        api.stock_list(demo_lines(api)); QCOMPARE(failed.count(), 2);
        QCOMPARE(server.requests.size(), 1); QCOMPARE(demo_quantity(api), 5);
    }

    void hosted_demo_late_reply_cannot_cross_session_or_overwrite_changes_data() {
        QTest::addColumn<int>("change");
        QTest::newRow("exit") << 0;
        QTest::newRow("new invoice") << 1;
        QTest::newRow("edited records") << 2;
        QTest::newRow("different business") << 3;
        QTest::newRow("changed settings") << 4;
    }
    void hosted_demo_late_reply_cannot_cross_session_or_overwrite_changes() {
        QFETCH(int, change);
        SessionServer server; server.hold_demo = true; QVERIFY(server.start());
        QTemporaryDir output; ApiClient api(server.url(), nullptr); begin_demo(api, output.path());
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        api.stock_list(demo_lines(api)); QTRY_VERIFY(server.pending_demo != nullptr);
        if (change == 0) api.set_offline(false);
        if (change == 1) api.reset_invoice();
        if (change == 2) api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Another client"}}));
        if (change == 3) api.business_selected(QJsonObject{});
        if (change == 4) api.save_invoice_settings(QJsonObject{{"BusinessID", ("DEMO-" + api.demo_session_id() + "-1")}, {"InvoicePrefix", "CHANGED-"}});
        server.pending_demo->write(server.pdf_body, "application/pdf"); server.pending_demo.reset();
        QTest::qWait(100);
        QVERIFY(pdf.isEmpty()); QVERIFY(!QFile::exists(output.filePath("demo.pdf")));
        if (change == 2) QCOMPARE(demo_quantity(api), 5);
    }

    void hosted_backend_roundtrip() {
        const auto url = qEnvironmentVariable("INVOICE_TEST_DEMO_URL");
        if (url.isEmpty()) QSKIP("Set INVOICE_TEST_DEMO_URL to run against the separately built backend.");
        QVERIFY(QUrl(url).host() == "127.0.0.1");
        QTemporaryDir output; ApiClient api(QUrl(url), nullptr); begin_demo(api, output.path());
        QSignalSpy pdf(&api, &ApiClient::pdf_generated); QSignalSpy failed(&api, &ApiClient::pdf_failed);
        api.stock_list(demo_lines(api));
        QTRY_COMPARE(pdf.count() + failed.count(), 1);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QFile file(output.filePath("demo.pdf")); QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.size() > 500); QCOMPARE(file.read(5), QByteArray("%PDF-"));
        QCOMPARE(demo_quantity(api), 3);
    }

    void remembered_sign_in_round_trips_via_windows_credential_manager() {
#if defined(Q_OS_WIN)
        const auto previousOrganization = QCoreApplication::organizationName();
        const auto previousApplication = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName("InvokeAuthTests");
        QCoreApplication::setApplicationName("RememberSession-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        auto resetSettings = qScopeGuard([=] {
            QSettings s; s.clear(); s.sync();
            QCoreApplication::setApplicationName(previousApplication);
            QCoreApplication::setOrganizationName(previousOrganization);
        });
        SessionServer server;
        QVERIFY(server.start());
        const auto key = QString::fromLatin1(QCryptographicHash::hash(server.url().toEncoded(), QCryptographicHash::Sha256).toHex());
        const auto markerKey = "remember/" + key;
        const QString remembered = "rm1_" + QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128);
        const auto until = QDateTime::currentDateTimeUtc().addMonths(1).toString(Qt::ISODateWithMs);
        const QJsonObject user{{"_id", "65d000000000000000000003"}, {"email", "test@example.invalid"}};
        server.login_body = QJsonDocument(QJsonObject{{"ok", true}, {"user", user},
            {"token", "session-login"}, {"rememberToken", remembered}, {"rememberUntil", until}}).toJson();
        server.resume_body = QJsonDocument(QJsonObject{{"ok", true}, {"user", user},
            {"token", "session-resumed"}, {"rememberUntil", until}}).toJson();
        QString marker;
        auto cleanKeychain = qScopeGuard([&] {
            if (marker.isEmpty()) marker = QSettings().value(markerKey).toString();
            if (marker.isEmpty()) return;
            QKeychain::DeletePasswordJob cleanup("keychain.invoke.remember-me.v1");
            cleanup.setAutoDelete(false);
            cleanup.setInsecureFallback(false);
            cleanup.setKey(key + marker);
            QEventLoop loop;
            connect(&cleanup, &QKeychain::Job::finished, &loop, &QEventLoop::quit);
            QTimer::singleShot(3000, &loop, &QEventLoop::quit);
            cleanup.start();
            loop.exec();
        });
        {
            FrontendAccountSession account;
            ApiClient api(server.url(), &account);
            QSignalSpy signedIn(&api, &ApiClient::login_succeeded);
            QSignalSpy notice(&api, &ApiClient::remember_me_notice);
            api.do_login("test@example.invalid", "Synthetic1!", true);
            QTRY_COMPARE(signedIn.count(), 1);
            QTRY_VERIFY_WITH_TIMEOUT(notice.count() || !QSettings().value(markerKey).toString().isEmpty(), 10000);
            QVERIFY2(notice.isEmpty(), "Windows credential storage failed");
            marker = QSettings().value(markerKey).toString();
            QVERIFY(!marker.isEmpty() && marker != remembered);
            for (const auto& setting : QSettings().allKeys()) {
                const auto value = QSettings().value(setting).toString();
                QVERIFY(!value.contains(remembered) && !value.contains("Synthetic1!") && !value.contains("session-login"));
            }
        }
        // A temporary API failure must not erase the saved sign-in.
        {
            server.resume_status = StatusCode::ServiceUnavailable;
            FrontendAccountSession account;
            ApiClient api(server.url(), &account);
            QSignalSpy notice(&api, &ApiClient::remember_me_notice);
            api.restore_remembered_session();
            QTRY_COMPARE(notice.count(), 1);
            QCOMPARE(QSettings().value(markerKey).toString(), marker);
            QVERIFY(!account.is_logged_in());
        }
        {
            server.resume_status = StatusCode::Ok;
            FrontendAccountSession account;
            ApiClient api(server.url(), &account);
            QSignalSpy signedIn(&api, &ApiClient::login_succeeded);
            api.restore_remembered_session();
            QTRY_COMPARE(signedIn.count(), 1);
            QCOMPARE(server.login_count, 1);
            QCOMPARE(server.resume_authorizations,
                (QList<QByteArray>{QByteArray("Bearer ") + remembered.toLatin1(), QByteArray("Bearer ") + remembered.toLatin1()}));
            api.get_business_list();
            QTRY_COMPARE(server.business_authorizations, (QList<QByteArray>{"Bearer session-resumed"}));
            api.clear_session();
            QVERIFY(!QSettings().contains(markerKey));
            QTRY_COMPARE(server.logout_authorizations.count(), 2);
            QVERIFY(server.logout_authorizations.contains("Bearer " + remembered.toLatin1()));
        }
        {
            FrontendAccountSession account;
            ApiClient api(server.url(), &account);
            api.restore_remembered_session();
            QTest::qWait(50);
            QCOMPARE(server.resume_authorizations.count(), 2);
            QVERIFY(!account.is_logged_in());
        }
#else
        QSKIP("Native credential round-trip runs on the Windows CI runner.");
#endif
    }

    void remember_opt_in_still_signs_in_with_an_older_backend() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy signed_in(&api, &ApiClient::login_succeeded);
        QSignalSpy notice(&api, &ApiClient::remember_me_notice);
        api.do_login("test@example.invalid", "Synthetic1!", true);
        QTRY_COMPARE(signed_in.count(), 1);
        QCOMPARE(notice.count(), 1);
        QVERIFY(account.getAccount()->getPassword().empty());
        QCOMPARE(server.requests, QStringList{"login"});
    }

    void successful_http_login_updates_frontend_without_storing_password() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QVERIFY(!account.is_logged_in());
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        QSignalSpy failed(&api, &ApiClient::login_failed);
        api.do_login("test@example.com", "Secret1!", false);
        QTRY_COMPARE(logged_in.count(), 1);
        QVERIFY(account.is_logged_in());
        QCOMPARE(account.getAccount()->getEmail(), std::string("test@example.com"));
        QCOMPARE(account.getAccount()->getFirstName(), std::string("Alex"));
        QCOMPARE(account.getAccount()->getLastName(), std::string("Taylor"));
        QVERIFY(account.getAccount()->getPassword().empty());
        QVERIFY(failed.isEmpty());
        QCOMPARE(server.requests, QStringList{"login"});
    }

    void failed_login_does_not_authenticate_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("message");
        QTest::newRow("rejected") << QByteArray("{\"error\":\"Invalid email or password\"}") << 401
                                  << QString("Invalid email or password");
        QTest::newRow("malformed") << QByteArray("not json") << 200
                                   << QString("The server returned an invalid sign-in response. Please update the backend.");
        QTest::newRow("missing-success") << QByteArray("{}") << 200
                                         << QString("The server returned an invalid sign-in response. Please update the backend.");
        QTest::newRow("missing-token") << QByteArray("{\"ok\":true,\"user\":{\"_id\":\"65d000000000000000000003\"}}") << 200
                                       << QString("The server returned an invalid sign-in response. Please update the backend.");
    }

    void failed_login_does_not_authenticate() {
        QFETCH(QByteArray, body);
        QFETCH(int, status);
        QFETCH(QString, message);
        SessionServer server;
        server.login_body = body;
        server.login_status = static_cast<StatusCode>(status);
        QVERIFY(server.start());
        FrontendAccountSession account;
        account.login("previous@example.com", "");
        ApiClient api(server.url(), &account);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        QSignalSpy failed(&api, &ApiClient::login_failed);
        api.do_login("test@example.com", "wrong", false);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().first().toString(), message);
        QVERIFY(!account.is_logged_in());
        QVERIFY(logged_in.isEmpty());
        QCOMPARE(server.requests, QStringList{"login"});
        QVERIFY(server.logout_authorizations.isEmpty()); // No token was issued to revoke.
    }

    void sign_out_clears_local_and_backend_sessions() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        api.do_login("test@example.com", "Secret1!", false);
        QTRY_COMPARE(logged_in.count(), 1);
        api.clear_session();
        QVERIFY(!account.is_logged_in());
        QVERIFY(!account.getAccount());
        QTRY_COMPARE(server.requests, (QStringList{"login", "logout"}));
        QCOMPARE(server.logout_authorizations, (QList<QByteArray>{"Bearer session-1"}));
    }

    void old_token_logout_cannot_clear_new_login() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        api.do_login("first@example.com", "Secret1!", false);
        QTRY_COMPARE(logged_in.count(), 1);
        server.hold_logout = true;
        api.clear_session();
        QTRY_VERIFY(server.pending_logout != nullptr);
        QCOMPARE(server.requests, (QStringList{"login", "logout"}));
        QVERIFY(!account.is_logged_in());
        QCOMPARE(server.logout_authorizations, (QList<QByteArray>{"Bearer session-1"}));
        api.do_login("second@example.com", "Secret2!", false);
        QTRY_COMPARE(logged_in.count(), 2);
        QCOMPARE(server.requests, (QStringList{"login", "logout", "login"}));
        QCOMPARE(account.getAccount()->getEmail(), std::string("second@example.com"));
        server.finish_logout();
        QTest::qWait(50);
        QVERIFY(account.is_logged_in());
        QCOMPARE(account.getAccount()->getEmail(), std::string("second@example.com"));
        server.hold_logout = false;
        api.clear_session();
        QTRY_COMPARE(server.logout_authorizations.size(), 2);
        QCOMPARE(server.logout_authorizations.last(), QByteArray("Bearer session-2"));
    }

    void entering_demo_ends_online_session() {
        SessionServer server;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        api.do_login("test@example.com", "Secret1!", false);
        QTRY_COMPARE(logged_in.count(), 1);
        api.set_offline(true);
        QVERIFY(api.is_offline());
        QVERIFY(!account.is_logged_in());
        QTRY_COMPARE(server.requests, (QStringList{"login", "logout"}));
    }

    void pending_login_cannot_authenticate_after_entering_demo() {
        SessionServer server;
        server.hold_login = true;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        api.do_login("test@example.com", "Secret1!", false);
        QTRY_VERIFY(server.pending_login != nullptr);
        api.set_offline(true);
        server.finish_login();
        QTest::qWait(50); // The aborted request's response must not authenticate a demo.
        QCOMPARE(server.requests, QStringList{"login"});
        QVERIFY(api.is_offline());
        QVERIFY(!account.is_logged_in());
        QVERIFY(logged_in.isEmpty());
    }

    void fresh_demo_requires_backend_session_but_no_account() {
        SessionServer server;
        QVERIFY(server.start());
        QSignalSpy connections(server.tcp, &QTcpServer::newConnection);
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        api.get_business_list();
        QCOMPARE(businesses.count(), 1);
        api.set_offline(false);
        QTest::qWait(50);
        QVERIFY(!connections.isEmpty());
        QVERIFY(server.requests.isEmpty());
    }

    void archived_pdf_export_enforces_wait_and_preserves_files_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("success");
        QTest::newRow("pdf") << 200 << QByteArray("%PDF-1.4\narchived invoice\n%%EOF\n") << true;
        QTest::newRow("invalid-pdf") << 200 << QByteArray("invalid") << false;
        QTest::newRow("server-wait") << 429 << QByteArray("{\"error\":\"Please wait\"}") << false;
    }

    void archived_pdf_export_enforces_wait_and_preserves_files() {
        QFETCH(int, status); QFETCH(QByteArray, body); QFETCH(bool, success);
        SessionServer server;
        server.pdf_status = static_cast<StatusCode>(status); server.pdf_body = body;
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        api.business_selected({{"_id", "65a000000000000000000001"}});
        QTemporaryDir output; QVERIFY(output.isValid());
        const auto path = output.filePath("saved.pdf");
        { QFile previous(path); QVERIFY(previous.open(QIODevice::WriteOnly)); previous.write("original file"); }
        QSignalSpy exported(&api, &ApiClient::invoice_exported);
        QSignalSpy failed(&api, &ApiClient::invoice_export_failed);
        QSignalSpy waits(&api, &ApiClient::invoice_export_wait);
        api.export_saved_invoice("65e000000000000000000001", path);
        QTRY_COMPARE(exported.count() + failed.count(), 1);
        QCOMPARE(exported.count(), success ? 1 : 0);
        if (status == 429) QCOMPARE(waits.last().first().toInt(), 20);
        QFile result(path); QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), success ? body : QByteArray("original file"));
        api.export_saved_invoice("65e000000000000000000002", output.filePath("another.pdf"));
        QCOMPARE(failed.count(), success ? 1 : 2);
        QCOMPARE(server.requests, QStringList{"archived-pdf"});
        QVERIFY(!QFile::exists(output.filePath("another.pdf")));
    }

    void pdf_results_cross_the_http_boundary_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QByteArray>("content_type");
        QTest::addColumn<int>("status");
        QTest::addColumn<bool>("succeeds");
        QTest::addColumn<QString>("result");
        QTest::newRow("created") << QByteArray("%PDF-1.4\ntransport fixture\n%%EOF\n") << QByteArray("application/pdf") << 200
                                 << true << QString{};
        QTest::newRow("generation-failed") << QByteArray("{\"error\":\"Output folder is unavailable\"}") << QByteArray("application/json") << 500
                                           << false << QString("Output folder is unavailable");
        QTest::newRow("legacy-path-response") << QByteArray("{\"ok\":true,\"path\":\"C:/invoices/example.pdf\"}") << QByteArray("application/json") << 200
                                          << false << QString("The backend did not return a PDF. Please update the backend and try again.");
        QTest::newRow("invalid-pdf-body") << QByteArray("not a PDF") << QByteArray("application/pdf") << 200
                                          << false << QString("The backend did not return a PDF. Please update the backend and try again.");
    }

    void pdf_results_cross_the_http_boundary() {
        QFETCH(QByteArray, body);
        QFETCH(QByteArray, content_type);
        QFETCH(int, status);
        QFETCH(bool, succeeds);
        QFETCH(QString, result);
        SessionServer server;
        server.pdf_body = body;
        server.pdf_type = content_type;
        server.pdf_status = static_cast<StatusCode>(status);
        QVERIFY(server.start());
        FrontendAccountSession account;
        ApiClient api(server.url(), &account);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        QSignalSpy started(&api, &ApiClient::invoice_started);
        api.invoice_details(QJsonDocument(QJsonObject{{"ClientID", "65b000000000000000000001"},
                                                     {"file_dir", output.path()}, {"file_name", "example"}}));
        QTRY_COMPARE(started.count(), 1);
        QSignalSpy generated(&api, &ApiClient::pdf_generated);
        QSignalSpy failed(&api, &ApiClient::pdf_failed);
        api.stock_list(QJsonDocument(QJsonArray{}));
        QTRY_COMPARE(generated.count() + failed.count(), 1);
        QCOMPARE(generated.count(), succeeds ? 1 : 0);
        QCOMPARE((succeeds ? generated : failed).first().first().toString(),
                 succeeds ? output.filePath("example.pdf") : result);
        QCOMPARE(server.requests, QStringList{"pdf"});
        QFile pdf(output.filePath("example.pdf"));
        if (succeeds) {
            QVERIFY(pdf.open(QIODevice::ReadOnly));
            QCOMPARE(pdf.readAll(), body);
        } else {
            QVERIFY(!pdf.exists());
        }
    }
};

QTEST_MAIN(FrontendSessionTests)
#include "FrontendSessionTests.moc"
