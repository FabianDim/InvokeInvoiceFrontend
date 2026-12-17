#include "DemoSessionFixture.h"
#include "Domain/Records/RecordDefinition.h"
#include "Domain/Invoices/InvoiceFilename.h"
#include "Domain/Invoices/InvoiceRecord.h"
#include "Application/Accounts/FrontendAccountSession.h"
#include <QtTest>
#include <QPropertyAnimation>
#include <QHttpServer>
#include <QTcpServer>
#include <QUrlQuery>
#include <QJsonArray>
#include <QFontDatabase>
#include <QMenuBar>
#include <QMenu>
#include <QDesktopServices>
#include "View/MainWindow.h"
#include "View/UiStyle.h"
#include "View/UICode/Views/Dashboard.h"
#include "View/UICode/Views/NewInvoiceStock.h"
#include "Infrastructure/Http/ApiClient.h"
#include "Application/Controllers/AppController.h"
#include "Utils/BusinessLogo.h"
#include <QTemporaryDir>
#include <QSettings>
#include <QClipboard>
#include <QScrollArea>
#include <QScrollBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include "Domain/Stock/StockShortage.h"
#include "View/UICode/Views/InvoicesPage.h"
#include <QTableWidget>
#include <QCheckBox>

using App::Views::Dashboard;
using Infrastructure::Http::ApiClient;

namespace {
class UrlRecorder : public QObject {
    Q_OBJECT
  public:
    QList<QUrl> urls;
    Q_INVOKABLE void record(const QUrl& url) { urls.append(url); }
};

class TestAccountManager : public Invoke::Domain::Accounts::IAccountManager {
  public:
    bool logged_in = false;
    std::shared_ptr<User> user;
    bool validEmail(const std::string&) override { return true; }
    bool validName(const std::string&) override { return true; }
    bool doesAccountExist(const std::string&) override { return true; }
    bool doesPasswordMatch(const std::string&) override { return true; }
    bool validatePassword(const std::string&) override { return true; }
    void createAccount(std::string&, std::string&) override {}
    void login(const std::string&, const std::string&) override { logged_in = true; }
    void logOut() override { logged_in = false; user.reset(); }
    bool is_logged_in() const override { return logged_in; }
    bool needsAccountSetup(const std::string&) override { return false; }
    std::shared_ptr<User> getAccount() override { return user; }
    void set_authenticated_user(std::shared_ptr<User> identity) override { user = std::move(identity); logged_in = true; }
};

QJsonDocument business_list() {
    return QJsonDocument(QJsonObject{
        {"65a000000000000000000001", QJsonObject{{"_id", "65a000000000000000000001"}, {"BusinessName", "Alpha Plumbing"}}},
        {"65a000000000000000000002", QJsonObject{{"_id", "65a000000000000000000002"}, {"BusinessName", "Beta Electrical"}}}});
}

QJsonDocument business_items(const QString& id) {
    return QJsonDocument(QJsonObject{
        {"BusinessID", id},
        {"businesses", QJsonArray{business_list().object().value(id)}},
        {"clients", QJsonArray{QJsonObject{{"_id", "65b000000000000000000001"}, {"Name", "Example client"}, {"Email", "client@example.com"},
                                          {"Address", "10 Example Street, Sydney NSW 2000"}, {"Phone", "02 1234 5678"}}}},
        {"stocks", QJsonArray{QJsonObject{{"_id", "65c000000000000000000001"}, {"Name", "Copper pipe"}, {"Quantity", 10},
                                         {"Price", 12.5}, {"Unit", "metre"}, {"Keywords", QJsonArray{"pipe", "copper"}}}}}});
}

QPushButton* button(Dashboard& dashboard, const QString& text) {
    for (auto* button : dashboard.findChildren<QPushButton*>()) {
        if (button->text() == text)
            return button;
    }
    return nullptr;
}

// Record real HTTP requests without connecting to MongoDB or writing business data.
struct RecordingServer {
    QHttpServer http;
    QTcpServer* tcp = new QTcpServer(&http);
    QList<QJsonObject> saves;
    QList<QJsonObject> invoices;
    QList<QString> stock_businesses;
    QList<QString> items_businesses;
    bool invalid_items = false;
    bool fail_items = false;
    bool fail_saves = false;
    QString account_plan = "free";
    bool fail_plan = false;
    QList<QByteArray> plan_authorizations;
    QByteArray pdf_body = "%PDF-1.4\ntransport test fixture\n%%EOF\n";
    QByteArray pdf_type = "application/pdf";
    int pdf_status = 200;
    int pdf_requests = 0;
    QString assigned_number;
    QList<QJsonDocument> pdf_payloads;

    DemoSessionFixture demo;
    bool start() {
        demo.install(http);
        http.route("/account/plan", QHttpServerRequest::Method::Get, [this](const QHttpServerRequest& request) {
            plan_authorizations.append(request.value("Authorization"));
            return fail_plan ? QHttpServerResponse(QHttpServerResponder::StatusCode::ServiceUnavailable)
                             : QHttpServerResponse(QJsonObject{{"plan", account_plan}});
        });
        http.route("/demo/invoices/pdf", QHttpServerRequest::Method::Post, [this](const QHttpServerRequest& request) {
            ++pdf_requests;
            pdf_payloads.append(QJsonDocument::fromJson(request.body()));
            return QHttpServerResponse(pdf_type, pdf_body, static_cast<QHttpServerResponder::StatusCode>(pdf_status));
        });
        http.route("/invoices/stock-list", QHttpServerRequest::Method::Post, [this](const QHttpServerRequest& request) {
            ++pdf_requests;
            pdf_payloads.append(QJsonDocument::fromJson(request.body()));
            return QHttpServerResponse(pdf_type, pdf_body, static_cast<QHttpServerResponder::StatusCode>(pdf_status));
        });
        http.route("/business/list", QHttpServerRequest::Method::Get, []() { return QHttpServerResponse(business_list().object()); });
        http.route("/business/items", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest& request) {
                       const auto id = QUrlQuery(request.url()).queryItemValue("BusinessID");
                       items_businesses.append(id);
                       if (fail_items)
                           return QHttpServerResponse(QJsonObject{{"error", "Database unavailable"}},
                                                      QHttpServerResponder::StatusCode::InternalServerError);
                       return QHttpServerResponse(invalid_items ? QJsonObject{} : business_items(id).object());
                   });
        http.route("/data/<arg>", QHttpServerRequest::Method::Post,
                   [this](const QString& resource, const QHttpServerRequest& request) {
                       saves.append(QJsonDocument::fromJson(request.body()).object());
                       if (fail_saves)
                           return QHttpServerResponse(QJsonObject{{"error", "Stock could not be saved"}},
                                                      QHttpServerResponder::StatusCode::InternalServerError);
                       return QHttpServerResponse(QJsonObject{{"ok", true}, {"_id", resource == "business" ? "65a000000000000000000001" : "65c000000000000000000002"}});
                   });
        http.route("/invoices/invoice_start", QHttpServerRequest::Method::Post,
                   [this](const QHttpServerRequest& request) {
                       invoices.append(QJsonDocument::fromJson(request.body()).object());
                       return QHttpServerResponse(QJsonObject{{"ok", true}, {"invoice_number", assigned_number}});
                   });
        http.route("/stock/list", QHttpServerRequest::Method::Get,
                   [this](const QHttpServerRequest& request) {
                       stock_businesses.append(QUrlQuery(request.url()).queryItemValue("BusinessID"));
                       return QHttpServerResponse(QJsonArray{});
                   });
        http.route("/auth/login", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{
                {"ok", true}, {"token", "recording-session"},
                {"user", QJsonObject{{"_id", "65d000000000000000000003"}, {"email", "test@example.invalid"}}}});
        });
        return tcp->listen(QHostAddress::LocalHost, 0) && http.bind(tcp);
    }

    QUrl url() const { return QUrl(QString("http://127.0.0.1:%1").arg(tcp->serverPort())); }
};
}

class BusinessSessionTests : public QObject {
    Q_OBJECT
    QTemporaryDir settings_directory_;
  private slots:
    void saved_invoice_replies_must_match_the_current_selection_and_business() {
        RecordingServer server;
        QVERIFY(server.start());
        QStringList requested;
        server.http.route("/invoices/details", QHttpServerRequest::Method::Get, [&](const QHttpServerRequest& request) {
            const QUrlQuery query(request.url());
            const auto id = query.queryItemValue("InvoiceID");
            const auto business = query.queryItemValue("BusinessID");
            requested.append(business + "/" + id);
            return QHttpServerResponse(QJsonObject{
                {"_id", id == "wrong-invoice" ? "first" : id},
                {"BusinessID", id == "wrong-business" ? "other" : business},
                {"Business", QJsonObject{{"_id", id == "wrong-bank" ? "other" : business}}},
                {"ClientID", id == "wrong-customer" ? "other" : "customer"},
                {"Client", QJsonObject{{"_id", "customer"}}}});
        });
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        QSignalSpy received(&api, &ApiClient::saved_invoice_received);
        QSignalSpy failed(&api, &ApiClient::saved_invoice_failed);
        const QJsonObject shop{{"_id", "shop"}};
        api.business_selected(shop);
        api.get_saved_invoice("first");
        api.get_saved_invoice("second");
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.first().first().toJsonObject().value("_id").toString(), "second");
        api.get_saved_invoice("old-context");
        api.business_selected({{"_id", "other"}});
        api.business_selected(shop);
        for (auto id : {"wrong-invoice", "wrong-business", "wrong-bank", "wrong-customer"}) {
            api.get_saved_invoice(id);
            QTRY_COMPARE(failed.size(), 1);
            QCOMPARE(failed.takeFirst().first().toString(), QString(id));
        }
        QTRY_COMPARE(requested.size(), 7);
        QVERIFY(requested.contains("shop/first"));
        QVERIFY(requested.contains("shop/second"));
        QCOMPARE(received.size(), 1);
    }

    void history_and_inbox_keep_same_number_invoices_separate() {
        RecordingServer server;
        QVERIFY(server.start());
        const QString business = "65a000000000000000000001";
        const auto today = QDate::currentDate();
        const auto make_invoice = [&](bool first) {
            const QJsonObject issuer{{"_id", business}, {"BusinessName", "Alpha Plumbing"},
                {"BankBSB", "000-000"}, {"BankAccountNumber", first ? "11112222" : "33334444"}};
            const QJsonObject client{{"_id", first ? "customer-1" : "customer-2"},
                {"Name", first ? "Willow Studio" : "Harbour Coffee"}, {"ContactName", first ? "Riley" : "Taylor"},
                {"Email", first ? "riley@example.invalid" : "taylor@example.invalid"}};
            const int amount = first ? 120 : 350;
            const QJsonObject item{{"Name", first ? "Tap repair" : "Drain inspection"}, {"Quantity", 1}, {"Price", amount}};
            return QJsonObject{{"_id", first ? "first" : "second"}, {"BusinessID", business}, {"InvoiceNumber", "INV-000012"},
                {"Business", issuer}, {"Client", client}, {"Items", QJsonArray{item}}, {"Paid", false},
                {"DateCreated", today.addDays(-20).toString(Qt::ISODate)},
                {"DateDue", today.addDays(first ? -6 : -3).toString(Qt::ISODate)},
                {"Currency", "AUD"}, {"Total", amount}, {"Subtotal", amount}, {"GST", 0}};
        };
        auto first = make_invoice(true);
        const auto second = make_invoice(false);
        QStringList looked_up;
        QJsonObject payment;
        QUrl export_url;
        server.http.route("/invoices/list", QHttpServerRequest::Method::Get, [&](const QHttpServerRequest& request) {
            const QUrlQuery query(request.url());
            const auto offset = query.queryItemValue("offset").toInt();
            const bool overdue = query.queryItemValue("format") == "overdue" &&
                query.queryItemValue("before") == today.toString(Qt::ISODate);
            QJsonArray rows;
            if (!overdue || (offset == 0 && !first.value("Paid").toBool())) rows.append(Domain::Invoices::summary(first));
            const bool more = overdue && !rows.isEmpty();
            if (!more) rows.append(Domain::Invoices::summary(second));
            return QHttpServerResponse(QJsonObject{{"BusinessID", query.queryItemValue("BusinessID")}, {"offset", offset},
                {"format", overdue ? "overdue" : ""}, {"has_more", more}, {"invoices", rows}});
        });
        server.http.route("/invoices/details", QHttpServerRequest::Method::Get, [&](const QHttpServerRequest& request) {
            const QUrlQuery query(request.url());
            looked_up << query.queryItemValue("BusinessID") + "/" + query.queryItemValue("InvoiceID");
            return QHttpServerResponse(query.queryItemValue("InvoiceID") == "first" ? first : second);
        });
        server.http.route("/invoices/payment", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            payment = QJsonDocument::fromJson(request.body()).object();
            first["Paid"] = payment.value("Paid");
            return QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        server.http.route("/invoices/pdf", QHttpServerRequest::Method::Get, [&](const QHttpServerRequest& request) {
            export_url = request.url();
            return QHttpServerResponse(server.pdf_type, server.pdf_body);
        });
        TestAccountManager account;
        account.logged_in = true;
        account.user = std::make_shared<User>("tester@example.invalid", "");
        account.user->setMongoUserID("inbox-test");
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.resize(1100, 820);
        window.show();
        controller.page_navigation(Page::Dashboard);
        window.dashboard_page()->populate_business_list(business_list());
        auto* businesses = window.dashboard_page()->findChild<QComboBox*>("business_selector");
        QVERIFY(businesses);
        businesses->setCurrentIndex(1);
        auto* inbox = window.reminder_inbox();
        QTRY_COMPARE(inbox->count(), 2);
        controller.page_navigation(Page::Invoices);
        auto* table = window.invoices_page()->findChild<QTableWidget*>("invoice_records");
        auto* view = window.invoices_page()->findChild<QPushButton*>("invoice_view");
        auto* page = window.invoice_detail_page();
        auto* message = page->findChild<QPlainTextEdit*>("invoice_detail_message");
        auto* recipient = page->findChild<QComboBox*>("invoice_detail_recipient");
        auto* lines = page->findChild<QTableWidget*>("invoice_detail_items");
        auto* back = page->findChild<QPushButton*>("invoice_detail_back");
        auto* forward = window.findChild<QToolButton*>("navigation_forward");
        QVERIFY(table && view && page && message && recipient && lines && back && forward);
        QTRY_COMPARE(table->rowCount(), 2);
        table->selectRow(1);
        view->click();
        QTRY_VERIFY(message->toPlainText().contains("33334444"));
        QCOMPARE(page->invoice_id(), "second");
        QVERIFY(recipient->currentText().contains("taylor@example.invalid"));
        QCOMPARE(lines->item(0, 0)->text(), "Drain inspection");
        QVERIFY(!message->toPlainText().contains("Riley"));
        QSignalSpy refreshed(&api, &ApiClient::overdue_received);
        inbox->click();
        QTRY_COMPARE(refreshed.size(), 1);
        auto* list = window.findChild<QScrollArea*>("reminder_list");
        QVERIFY(list && list->widget());
        auto* open = list->widget()->findChild<QToolButton*>("reminder_open");
        QVERIFY(open && open->isVisible());
        open->click();
        QCOMPARE(page->invoice_id(), "first");
        QVERIFY(message->toPlainText().isEmpty());
        QTRY_VERIFY(message->toPlainText().contains("11112222"));
        QVERIFY(!message->toPlainText().contains("33334444"));
        QVERIFY(recipient->currentText().contains("riley@example.invalid"));
        QCOMPARE(lines->item(0, 0)->text(), "Tap repair");
        back->click();
        QTRY_VERIFY(message->toPlainText().contains("Taylor"));
        forward->click();
        QTRY_VERIFY(message->toPlainText().contains("Riley"));
        QCOMPARE(looked_up, QStringList({business + "/second", business + "/first", business + "/second", business + "/first"}));
        page->findChild<QPushButton*>("invoice_detail_payment")->click();
        QVERIFY(!inbox->isEnabled() && !back->isEnabled());
        QTRY_COMPARE(inbox->count(), 1);
        QCOMPARE(payment, QJsonObject({{"BusinessID", business}, {"InvoiceID", "first"}, {"Paid", true}}));
        QVERIFY(!message->toPlainText().contains("11112222"));
        back->click();
        QTRY_VERIFY(message->toPlainText().contains("Taylor"));
        QTemporaryDir folder;
        const auto path = folder.filePath("second.pdf");
        page->export_requested(page->invoice_id(), path);
        QTRY_VERIFY(QFileInfo::exists(path));
        QCOMPARE(QUrlQuery(export_url).queryItemValue("InvoiceID"), "second");
        QCOMPARE(QUrlQuery(export_url).queryItemValue("BusinessID"), business);
        back->click();
        QTRY_VERIFY(table->isVisible() && table->isEnabled());
        table->selectRow(0);
        window.invoices_page()->findChild<QPushButton*>("invoice_payment")->click();
        QVERIFY(!inbox->isEnabled() && !view->isEnabled());
        QTRY_VERIFY(inbox->isEnabled() && view->isEnabled());
        table->cellActivated(0, 0);
        QTRY_VERIFY(message->toPlainText().contains("Riley"));
        businesses->setCurrentIndex(2);
        QVERIFY(message->toPlainText().isEmpty());
        QCOMPARE(recipient->count(), 0);
        QCOMPARE(lines->rowCount(), 0);
        QVERIFY(!forward->isEnabled());
        window.logged_out();
        QVERIFY(inbox->isHidden());
        QVERIFY(page->invoice_id().isEmpty());
    }

    void help_opens_the_guides_page() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto* guides = window.menuBar()->findChild<QAction*>("help_guides_action");
        QVERIFY(guides);
        auto* menu = qobject_cast<QMenu*>(guides->parent());
        QVERIFY(menu);
        QCOMPARE(menu->title(), "&Help");
        QCOMPARE(menu->actions(), QList<QAction*>{guides});
        QCOMPARE(guides->text(), "Help && guides");

        UrlRecorder recorder;
        QDesktopServices::setUrlHandler("https", &recorder, "record");
        QDesktopServices::setUrlHandler("mailto", &recorder, "record");
        guides->trigger();
        QDesktopServices::unsetUrlHandler("mailto");
        QDesktopServices::unsetUrlHandler("https");
        QCOMPARE(recorder.urls, QList<QUrl>{QUrl("https://invokesystems.app/help/")});
    }

    void browser_navigation_shares_buttons_and_mouse_history() {
        TestAccountManager account;
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.show();
        auto* back = window.findChild<QToolButton*>("navigation_back");
        auto* forward = window.findChild<QToolButton*>("navigation_forward");
        QVERIFY(back && forward);
        QVERIFY(!back->isEnabled() && !forward->isEnabled());
        controller.page_navigation(Page::Signup);
        controller.page_navigation(Page::Signup);
        auto* verify = window.signup_page()->findChild<QPushButton*>("existing_verification_button");
        QVERIFY(verify);
        verify->click();
        QVERIFY(window.signup_page()->verification_visible());
        QTest::mouseClick(window.signup_page()->findChild<QLineEdit*>("verification_email"), Qt::BackButton);
        QVERIFY(!window.signup_page()->verification_visible());
        back->click();
        QVERIFY(window.login_page()->isVisible());
        QVERIFY(!back->isEnabled() && forward->isEnabled());
        QTest::mouseClick(window.login_page()->findChild<QLineEdit*>(), Qt::ForwardButton);
        QVERIFY(window.signup_page()->isVisible());
        forward->click();
        QVERIFY(window.signup_page()->verification_visible());
        QVERIFY(!forward->isEnabled());
        back->click();
        controller.page_navigation(Page::Landing);
        QVERIFY(!forward->isEnabled());
        window.set_offline(true);
        controller.page_navigation(Page::BusinessSettings);
        QVERIFY(!back->isEnabled() && !forward->isEnabled());
        controller.exit_offline();
        QVERIFY(!back->isEnabled() && !forward->isEnabled());
    }

    void navigation_within_tabs_and_between_businesses() {
        TestAccountManager account;
        account.logged_in = true;
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.show();
        controller.page_navigation(Page::Dashboard);
        window.dashboard_page()->populate_business_list(business_list());
        auto* businesses = window.dashboard_page()->findChild<QComboBox*>();
        QVERIFY(businesses);
        businesses->setCurrentIndex(1);
        controller.page_navigation(Page::Items);
        auto* tabs = window.items_page()->findChild<QTabWidget*>("business_items_tabs");
        QVERIFY(tabs);
        tabs->setCurrentIndex(1);
        tabs->setCurrentIndex(2);
        QTest::mouseClick(tabs->currentWidget()->findChild<QWidget*>(), Qt::BackButton);
        QCOMPARE(tabs->currentIndex(), 1);
        auto* forward = window.findChild<QToolButton*>("navigation_forward");
        forward->click();
        QCOMPARE(tabs->currentIndex(), 2);
        controller.page_navigation(Page::Dashboard);
        businesses->setCurrentIndex(2);
        auto* back = window.findChild<QToolButton*>("navigation_back");
        QVERIFY(!back->isEnabled() && !forward->isEnabled());
        controller.page_navigation(Page::NewClient);
        QVERIFY(back->isEnabled());
        auto* customer_tabs = window.client_page()->findChild<QTabWidget*>("customer_tabs");
        auto* notes = window.client_page()->findChild<QPlainTextEdit*>("customer_notes");
        QVERIFY(customer_tabs && notes);
        customer_tabs->setCurrentIndex(customer_tabs->count() - 1);
        notes->setPlainText("Synthetic unsaved draft");
        {
            QDialog modal(&window);
            modal.setModal(true);
            modal.show();
            QTest::mouseClick(&modal, Qt::BackButton);
            QCOMPARE(customer_tabs->currentIndex(), customer_tabs->count() - 1);
        }
        QTest::mouseClick(notes->viewport(), Qt::BackButton);
        QCOMPARE(customer_tabs->currentIndex(), 0);
        forward->click();
        QCOMPARE(customer_tabs->currentIndex(), customer_tabs->count() - 1);
        QCOMPARE(notes->toPlainText(), "Synthetic unsaved draft");
        account.logOut();
        back->click();
        QVERIFY(window.login_page()->isVisible());
        QVERIFY(!back->isEnabled() && !forward->isEnabled());
    }

    void subscription_banner_links_to_pricing_and_can_be_dismissed() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto* dashboard = window.dashboard_page();
        auto* banner = window.findChild<QWidget*>("subscription_banner");
        auto* compare = window.findChild<QPushButton*>("compare_plans_button");
        auto* dismiss = window.findChild<QPushButton*>("dismiss_subscription_banner");
        QVERIFY(banner); QVERIFY(compare); QVERIFY(dismiss);
        QCOMPARE(compare->property("destination").toUrl(), QUrl("https://invokesystems.app/pricing/"));
        QVERIFY(banner->isHidden());
        account.logged_in = true;
        window.show_page(dashboard);
        dashboard->set_account_plan("free");
        QVERIFY(!banner->isHidden());
        dismiss->click();
        QVERIFY(banner->isHidden());
        dashboard->set_account_plan("free");
        QVERIFY(banner->isHidden());
        dashboard->set_logged_in(false);
        dashboard->set_logged_in(true);
        dashboard->set_account_plan("free");
        QVERIFY(!banner->isHidden());
        for (const auto& plan : {"basic", "executive", "paid", "", "unknown"}) {
            dashboard->set_account_plan(plan);
            QVERIFY(banner->isHidden());
        }
        dashboard->set_account_plan("free");
        dashboard->set_offline(true);
        QVERIFY(banner->isHidden());
    }

    void subscription_banner_stays_in_dashboard_viewport() {
        TestAccountManager account;
        account.logged_in = true;
        App::Views::MainWindow window(account);
        auto* dashboard = window.dashboard_page();
        window.show_page(dashboard);
        dashboard->populate_business_list(business_list());
        dashboard->set_account_plan("free");
        window.show();
        auto* banner = dashboard->findChild<QWidget*>("subscription_banner");
        auto* text = dashboard->findChild<QLabel*>("subscription_banner_text");
        auto* compare = dashboard->findChild<QPushButton*>("compare_plans_button");
        auto* scroll = dashboard->findChild<QScrollArea*>();
        QVERIFY(banner); QVERIFY(text); QVERIFY(compare); QVERIFY(scroll);
        for (const auto size : {QSize(800, 600), QSize(1280, 720)}) {
            window.resize(size);
            QTest::qWait(30);
            QCOMPARE(window.size(), size);
            QVERIFY(banner->isVisible());
            const QRect bounds(banner->mapTo(&window, QPoint{}), banner->size());
            QVERIFY(window.rect().contains(bounds));
            QVERIFY(banner->height() < 90);
            QVERIFY(scroll->mapTo(dashboard, QPoint{}).y() >= banner->geometry().bottom());
            const auto position = banner->mapTo(&window, QPoint{});
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            QCoreApplication::processEvents();
            QCOMPARE(banner->mapTo(&window, QPoint{}), position);
            QCOMPARE(text->font().family(), compare->font().family());
            QCOMPARE(text->palette().color(QPalette::WindowText), QColor("#395541"));
            QVERIFY(window.grab().save(QString("dashboard-free-banner-%1.png").arg(size.width())));
        }
        window.show_page(window.account_settings_page());
        QVERIFY(!banner->isVisible());
        window.show_page(dashboard);
        QVERIFY(banner->isVisible());
    }

    void account_plan_banner_uses_authenticated_current_session() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.show();
        auto* banner = window.dashboard_page()->findChild<QWidget*>("subscription_banner");
        QSignalSpy plans(&api, &ApiClient::account_plan_received);
        api.do_login("test@example.invalid", "test-password", false);
        QTRY_VERIFY(banner->isVisible());
        QVERIFY(!server.plan_authorizations.isEmpty());
        QCOMPARE(server.plan_authorizations.last(), QByteArray("Bearer recording-session"));
        server.account_plan = "executive";
        api.get_account_plan();
        QTRY_VERIFY(banner->isHidden());
        server.account_plan = "free";
        api.get_account_plan();
        QTRY_VERIFY(banner->isVisible());
        server.fail_plan = true;
        api.get_account_plan();
        QTRY_VERIFY(banner->isHidden());
        server.fail_plan = false;
        plans.clear();
        api.get_account_plan();
        api.clear_session();
        QTest::qWait(100);
        QVERIFY(banner->isHidden());
        QCOMPARE(plans.size(), 1);
        QVERIFY(plans.first().first().toString().isEmpty());
    }

    void stock_product_id_create_edit_clear_and_legacy_update() {
        const auto& definition = Domain::Records::RecordDefinition::for_resource("stock");
        App::Views::ManagementForm form(definition);
        const QMap<QString, QString> values{{"Name", "Mixer"}, {"Product ID", "  00012-A  "}, {"Price", "50"}, {"Unit", "each"}};
        for (auto* field : form.findChildren<QLineEdit*>("form_input"))
            if (values.contains(field->placeholderText())) field->setText(values.value(field->placeholderText()));
        QSignalSpy submitted(&form, &App::Views::ManagementForm::submit_resource);
        form.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(submitted.size(), 1);
        const auto payload = qvariant_cast<QJsonDocument>(submitted.first().at(1)).object();
        QCOMPARE(payload.value("ProductID").toString(), "00012-A");
        Application::Invoices::OfflineInvoiceSession demo;
        const auto business = demo.save("business", {{"Business name", "Product test"}}, {});
        const auto stock = demo.save("stock", payload, business);
        auto record = demo.stocks.first().toObject();
        QCOMPARE(record.value("ProductID").toString(), "00012-A");
        QCOMPARE(record.value("_id").toString(), stock);
        App::Views::ManagementForm editor(definition, record);
        auto* product = editor.findChild<QLineEdit*>("stock_edit_productid");
        QVERIFY(product); QCOMPARE(product->text(), "00012-A"); product->clear();
        QSignalSpy updated(&editor, &App::Views::ManagementForm::submit_resource);
        editor.findChild<QPushButton*>("stock_edit_save")->click();
        QCOMPARE(updated.size(), 1);
        auto update = qvariant_cast<QJsonDocument>(updated.first().at(1)).object();
        auto legacy = update; legacy.remove("ProductID");
        demo.update_record(business, Domain::Records::RecordUpdate("stock", legacy));
        QCOMPARE(demo.stocks.first().toObject().value("ProductID").toString(), "00012-A");
        demo.update_record(business, Domain::Records::RecordUpdate("stock", update));
        QCOMPARE(demo.stocks.first().toObject().value("ProductID").toString(), "");
        QVERIFY_EXCEPTION_THROWN(Domain::Stock::product_id(123), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(Domain::Stock::product_id(QString(101, 'x')), std::invalid_argument);
    }

    void customer_details_round_trip_and_legacy_compatibility() {
        const auto& definition = Domain::Records::RecordDefinition::for_resource("client");
        App::Views::ManagementForm form(definition);
        auto edit = [&](const char* name, const QString& value) {
            auto* field = form.findChild<QLineEdit*>(name); QVERIFY(field); field->setText(value);
        };
        for (auto* field : form.findChildren<QLineEdit*>("form_input"))
            if (field->placeholderText() == "Name") field->setText("Northside Audio");
        edit("customer_company_name", "Northside Audio Pty Ltd");
        edit("customer_salutation", "Ms"); edit("customer_first_name", "Alex"); edit("customer_last_name", "Taylor");
        edit("customer_mobile", "0400 000 000"); edit("customer_website", "https://example.invalid");
        edit("customer_billing_attention", "Accounts"); edit("customer_billing_street1", "10 Example Street");
        edit("customer_billing_street2", "Level 2"); edit("customer_billing_city", "Sydney");
        edit("customer_billing_state", "NSW"); edit("customer_billing_postcode", "2000"); edit("customer_billing_country", "Australia");
        form.findChild<QPushButton*>("customer_copy_billing")->click();
        QCOMPARE(form.findChild<QLineEdit*>("customer_shipping_street1")->text(), "10 Example Street");
        edit("customer_shipping_street1", "20 Delivery Road");
        QCOMPARE(form.findChild<QLineEdit*>("customer_billing_street1")->text(), "10 Example Street");
        form.findChild<QPushButton*>("customer_add_contact")->click();
        edit("customer_contact_firstname", "Sam"); edit("customer_contact_email", "sam@example.invalid");
        form.findChild<QPlainTextEdit*>("customer_notes")->setPlainText("Deliver after 9am.\nCall before arrival.");
        QSignalSpy submissions(&form, &App::Views::ManagementForm::submit_resource);
        form.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(submissions.size(), 1);
        auto record = qvariant_cast<QJsonDocument>(submissions.first().at(1)).object();
        QCOMPARE(record.value("ContactName").toString(), "Ms Alex Taylor");
        QCOMPARE(record.value("Address").toString(), "Accounts, 10 Example Street, Level 2, Sydney, NSW, 2000, Australia");
        const auto details = record.value("CustomerDetails").toObject();
        QCOMPARE(details.value("Contacts").toArray().size(), 1);
        QVERIFY(!details.contains("CustomFields"));
        record["_id"] = "65b000000000000000000001";
        record["BusinessID"] = "65a000000000000000000001";
        App::Views::ManagementForm reopened(definition, record);
        QSignalSpy updates(&reopened, &App::Views::ManagementForm::submit_resource);
        reopened.findChild<QPushButton*>("client_edit_save")->click();
        QCOMPARE(updates.size(), 1);
        QCOMPARE(qvariant_cast<QJsonDocument>(updates.first().at(1)).object().value("CustomerDetails").toObject(), details);
        // Older clients omit metadata when editing. Such edits must preserve it.
        const QJsonObject legacy{{"Name", "Renamed customer"}, {"Phone", ""}, {"Email", ""}, {"Address", "Original address"}};
        const Domain::Records::RecordUpdate old_update("client", legacy);
        QCOMPARE(old_update.apply_to(record).value("CustomerDetails").toObject(), details);
        App::Views::CustomerForm legacy_updated(nullptr);
        legacy_updated.set_values(old_update.apply_to(record));
        QCOMPARE(legacy_updated.values().value("Address").toString(), "Original address");
        auto changed_contact = old_update.apply_to(record);
        changed_contact["ContactName"] = "New primary contact";
        legacy_updated.set_values(changed_contact);
        QCOMPARE(legacy_updated.values().value("ContactName").toString(), "New primary contact");
        // Legacy addresses and full contact names must not be split or truncated.
        App::Views::CustomerForm older(nullptr);
        older.set_values({{"Name", "Older customer"}, {"ContactName", "Alex van der Meer"}, {"Address", QString(400, 'a')}});
        QCOMPARE(older.values().value("ContactName").toString(), "Alex van der Meer");
        QCOMPARE(older.values().value("Address").toString(), QString(400, 'a'));
        older.set_values({});
        QVERIFY(older.findChild<QLineEdit*>("customer_first_name")->text().isEmpty());
    }

    void customer_details_validation_and_contact_removal() {
        App::Views::CustomerForm form(nullptr);
        QVERIFY_EXCEPTION_THROWN(form.values(), std::invalid_argument);
        form.set_values({{"Name", "Customer"}});
        form.findChild<QPushButton*>("customer_add_contact")->click();
        form.findChild<QLineEdit*>("customer_contact_email")->setText("invalid");
        QVERIFY_EXCEPTION_THROWN(form.values(), std::invalid_argument);
        QCOMPARE(form.findChild<QTabWidget*>("customer_tabs")->currentIndex(), 2);
        form.findChild<QPushButton*>("customer_remove_contact")->click();
        QVERIFY(form.values().value("CustomerDetails").toObject().value("Contacts").toArray().isEmpty());
        form.findChild<QLineEdit*>("customer_website")->setText("file:///local/path");
        QVERIFY_EXCEPTION_THROWN(form.values(), std::invalid_argument);
        form.findChild<QLineEdit*>("customer_website")->clear();
        form.findChild<QPlainTextEdit*>("customer_notes")->setPlainText(QString(10001, 'a'));
        QVERIFY_EXCEPTION_THROWN(form.values(), std::invalid_argument);
        QCOMPARE(form.findChild<QTabWidget*>("customer_tabs")->currentIndex(), 4);
        QVERIFY_EXCEPTION_THROWN(Domain::Clients::customer_details(QJsonArray{}), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(Domain::Clients::customer_details(QJsonObject{{"Type", "other"}}), std::invalid_argument);
        QJsonArray too_many;
        for (int i = 0; i < 21; ++i) too_many.append(QJsonObject{});
        QVERIFY_EXCEPTION_THROWN(Domain::Clients::customer_details(QJsonObject{{"Type", "Business"}, {"Contacts", too_many}}), std::invalid_argument);
    }

    void customer_ui_capture() {
        const auto output = qEnvironmentVariable("INVOICE_CUSTOMER_PREVIEW_DIR");
        if (output.isEmpty()) QSKIP("Set INVOICE_CUSTOMER_PREVIEW_DIR for customer layout previews.");
        QVERIFY(QDir().mkpath(output));
        App::Views::ManagementForm form(Domain::Records::RecordDefinition::for_resource("client"));
        form.client_business_selected({{"_id", "65a000000000000000000001"}});
        form.populate_client_stock(business_items("65a000000000000000000001"));
        form.findChild<QPushButton*>("customer_add_contact")->click();
        auto* tabs = form.findChild<QTabWidget*>("customer_tabs");
        for (auto* edit : form.findChildren<QLineEdit*>("form_input"))
            if (edit->placeholderText() == "Name") edit->setText("Northside Audio");
        form.findChild<QLineEdit*>("customer_company_name")->setText("Northside Audio Pty Ltd");
        form.findChild<QLineEdit*>("customer_first_name")->setText("Alex");
        form.findChild<QLineEdit*>("customer_last_name")->setText("Taylor");
        form.findChild<QLineEdit*>("customer_billing_street1")->setText("10 Example Street");
        form.findChild<QLineEdit*>("customer_billing_city")->setText("Sydney");
        form.findChild<QLineEdit*>("customer_billing_country")->setText("Australia");
        form.show();
        for (const int width : {1100, 640}) {
            form.resize(width, 900);
            for (int tab = 0; tab < tabs->count(); ++tab) {
                tabs->setCurrentIndex(tab); QTest::qWait(60);
                auto* scroll = form.findChild<QScrollArea*>("page_scroll");
                QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
                scroll->verticalScrollBar()->setValue(0);
                const auto prefix = output + QString("/%1-%2").arg(width).arg(tab);
                QVERIFY(form.grab().save(prefix + ".png"));
                scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum()); QTest::qWait(20);
                QVERIFY(form.grab().save(prefix + "-bottom.png"));
            }
        }
    }

    void client_preferences_create_edit_and_reset() {
        const auto& definition = Domain::Records::RecordDefinition::for_resource("client");
        const auto fields = definition.form_fields();
        QVERIFY(!fields.contains("City"));
        QCOMPARE(fields.mid(fields.indexOf("Street address")), QVector<QString>({"Street address", "Postcode", "State or province", "Country"}));
        App::Views::ManagementForm form(definition);
        const QString business = "65a000000000000000000001";
        const QString stock = "65c000000000000000000001";
        form.client_business_selected({{"_id", business}});
        form.populate_client_stock(business_items(business));
        for (auto* input : form.findChildren<QLineEdit*>("form_input")) {
            if (input->placeholderText() == "Name") input->setText("Customer Pty Ltd");




        }
        form.findChild<QLineEdit*>("customer_first_name")->setText("Alex Taylor");
        form.findChild<QLineEdit*>("customer_billing_street1")->setText("10 Example Street, Sydney");
        form.findChild<QLineEdit*>("customer_billing_postcode")->setText("2000");
        form.findChild<QLineEdit*>("customer_billing_state")->setText("NSW");
        auto* currency = form.findChild<QComboBox*>("client_invoice_currency");
        QVERIFY(currency);
        QVERIFY(currency->currentData().toString().isEmpty());
        currency->setCurrentIndex(currency->findData("USD"));
        auto* terms = form.findChild<QComboBox*>("client_payment_terms");
        terms->setCurrentIndex(terms->findData("14"));
        form.findChild<QLineEdit*>("client_stock_price")->setText("9.25");
        QSignalSpy submitted(&form, &App::Views::ManagementForm::submit_resource);
        form.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(submitted.size(), 1);
        auto data = qvariant_cast<QJsonDocument>(submitted.first().at(1)).object();
        QCOMPARE(data.value("Contact name").toString(), "Alex Taylor");
        QCOMPARE(data.value("ContactName").toString(), "Alex Taylor");
        QCOMPARE(data.value("Address").toString(), "10 Example Street, Sydney, NSW, 2000");
        QCOMPARE(data.value("PaymentTerms").toString(), "14");
        QCOMPARE(data.value("InvoiceCurrency").toString(), "USD");
        QCOMPARE(data.value("StockPrices").toObject().value(stock).toDouble(), 9.25);
        form.save_failed("Retry");
        form.populate_client_stock(business_items(business));
        auto* current_price = form.findChild<QTableWidget*>("client_stock_prices")->cellWidget(0, 2)->findChild<QLineEdit*>();
        QCOMPARE(current_price->text(), "9.25");
        form.findChild<QPushButton*>("login_button_")->click();
        QVERIFY(terms->currentData().toString().isEmpty());
        QVERIFY(current_price->text().isEmpty());

        data = definition.canonical_values(data);
        data["_id"] = "65b000000000000000000001";
        data["BusinessID"] = business;
        App::Views::ManagementForm editor(definition, data);
        editor.populate_client_stock(business_items(business));
        QCOMPARE(editor.findChild<QLineEdit*>("customer_first_name")->text(), "Alex Taylor");
        QCOMPARE(editor.findChild<QLineEdit*>("client_stock_price")->text(), "9.25");
        editor.findChild<QLineEdit*>("client_stock_price")->clear();
        auto* edited_currency = editor.findChild<QComboBox*>("client_invoice_currency");
        QCOMPARE(edited_currency->currentData().toString(), "USD");
        edited_currency->setCurrentIndex(edited_currency->findData("AUD"));
        editor.findChild<QComboBox*>("client_payment_terms")->setCurrentIndex(0);
        QSignalSpy edited(&editor, &App::Views::ManagementForm::submit_resource);
        editor.findChild<QPushButton*>("client_edit_save")->click();
        QCOMPARE(edited.size(), 1);
        const auto edited_data = qvariant_cast<QJsonDocument>(edited.first().at(1)).object();
        QVERIFY(edited_data.value("StockPrices").toObject().isEmpty());
        QVERIFY(edited_data.value("PaymentTerms").toString().isEmpty());
        QCOMPARE(edited_data.value("InvoiceCurrency").toString(), "AUD");
    }

    void client_terms_and_stock_prices_follow_selection() {
        App::Views::InvoiceDetailsInput details;
        App::Views::NewInvoiceStock items;
        connect(&details, &App::Views::InvoiceDetailsInput::client_selected, &items, &App::Views::NewInvoiceStock::client_selected);
        const QString business = "65a000000000000000000001";
        const QString stock = "65c000000000000000000001";
        details.business_selected({{"_id", business}, {"PaymentTerms", "30"}});
        auto clients = business_items(business).object();
        auto preferred = clients.value("clients").toArray().first().toObject();
        preferred["PaymentTerms"] = "14";
        preferred["StockPrices"] = QJsonObject{{stock, 8.50}};
        auto inherited = preferred;
        inherited["_id"] = "65b000000000000000000002";
        inherited["Name"] = "Second client";
        inherited.remove("PaymentTerms"); inherited.remove("StockPrices");
        clients["clients"] = QJsonArray{preferred, inherited};
        details.populate_clients(QJsonDocument(clients));
        items.populate_stock_list(QJsonDocument(clients.value("stocks").toArray()));
        auto* picker = details.findChild<QComboBox*>("invoice_client");
        auto* issued = details.findChild<QDateEdit*>("date_created");
        auto* due = details.findChild<QDateEdit*>("date_due");
        issued->setDate(QDate(2028, 2, 20));
        picker->setCurrentIndex(1);
        QCOMPARE(due->date(), QDate(2028, 3, 5));
        items.findChild<QComboBox*>("invoice_item_source")->setCurrentIndex(1);
        auto* price = qobject_cast<QLineEdit*>(items.invoice_body_form_fields.value("price"));
        QCOMPARE(QLocale().toDouble(price->text()), 8.50);
        auto* quantity = qobject_cast<QLineEdit*>(items.invoice_body_form_fields.value("quantity"));
        quantity->setText("2");
        items.findChild<QPushButton*>("invoice_add_item")->click();
        QCOMPARE(items.stock_items.last().toObject().value("Price").toDouble(), 8.50);
        QCOMPARE(QLocale().toDouble(price->text()), 8.50);
        price->setText("7.25"); quantity->setText("1");
        items.findChild<QPushButton*>("invoice_add_item")->click();
        QCOMPARE(items.stock_items.last().toObject().value("Price").toDouble(), 7.25);
        picker->setCurrentIndex(2);
        QCOMPARE(due->date(), QDate(2028, 3, 21));
        QCOMPARE(QLocale().toDouble(price->text()), 12.50);
        price->clear(); quantity->setText("1");
        items.findChild<QPushButton*>("invoice_add_item")->click();
        QCOMPARE(items.stock_items.last().toObject().value("Price").toDouble(), 12.50);
        preferred["StockPrices"] = QJsonObject{{stock, 0.0}};
        items.client_selected(preferred);
        QCOMPARE(QLocale().toDouble(price->text()), 0.0);
    }

    void client_preferences_persist_and_snapshot_offline() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "Terms test"}, {"PaymentTerms", "30"}}, {});
        const auto stock = session.save("stock", {{"Name", "Pipe"}, {"Price", 12.5}, {"Quantity", 20}}, business);
        const auto client = session.save("client", {{"Name", "Customer"}, {"ContactName", "Alex Taylor"},
            {"PaymentTerms", "14"}, {"StockPrices", QJsonObject{{stock, 8.5}}}}, business);
        auto record = session.items(business).value("clients").toArray().first().toObject();
        QCOMPARE(record.value("ContactName").toString(), "Alex Taylor");
        QCOMPARE(Domain::Clients::stock_price(record, session.stocks.first().toObject()), 8.5);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        session.begin_invoice({{"ClientID", client}, {"file_dir", output.path()}, {"date_created", "2028-02-20"}}, business);
        session.complete_invoice({QJsonObject{{"_id", stock}, {"Name", "Pipe"}, {"Price", 8.5}, {"Quantity", 2}}});
        const auto snapshot = session.invoices.last().toObject();
        QCOMPARE(snapshot.value("DateDue").toString(), "2028-03-05");
        QCOMPARE(snapshot.value("Total").toDouble(), 17.0);
        QCOMPARE(snapshot.value("Business").toObject().value("PaymentTerms").toString(), "14");
        QCOMPARE(session.businesses.value(business).toObject().value("PaymentTerms").toString(), "30");
        const auto restored = Domain::Invoices::restore(snapshot);
        QCOMPARE(restored->getClient()->getContactName(), std::string("Alex Taylor"));
        record["PaymentTerms"] = ""; record["StockPrices"] = QJsonObject{};
        record["Phone"] = ""; record["Email"] = ""; record["Address"] = "";
        session.update_record(business, Domain::Records::RecordUpdate("client", record));
        session.begin_invoice({{"ClientID", client}, {"file_dir", output.path()}, {"date_created", "2028-02-20"}}, business);
        session.complete_invoice({QJsonObject{{"Name", "Service"}, {"Price", 12.5}, {"Quantity", 1}}});
        QCOMPARE(session.invoices.last().toObject().value("DateDue").toString(), "2028-03-21");
        const auto other = session.save("business", {{"Business name", "Other"}}, {});
        const auto foreign = session.save("stock", {{"Name", "Other stock"}, {"Price", 1}}, other);
        QVERIFY_EXCEPTION_THROWN(session.save("client", {{"Name", "Invalid"}, {"StockPrices", QJsonObject{{foreign, 1}}}}, business), std::invalid_argument);
        for (const auto& invalid : {QJsonObject{{"PaymentTerms", "7"}}, QJsonObject{{"PaymentTerms", 14}},
            QJsonObject{{"StockPrices", QJsonObject{{stock, -1}}}}, QJsonObject{{"StockPrices", QJsonObject{{stock, "10"}}}},
            QJsonObject{{"StockPrices", QJsonArray{}}}, QJsonObject{{"ContactName", QString(201, 'x')}}})
            QVERIFY_EXCEPTION_THROWN(Domain::Clients::preferences(invalid), std::invalid_argument);
    }

    void business_email_and_postal_address_stay_separate() {
        const auto& definition = Domain::Records::RecordDefinition::for_resource("business");
        const QString postal = "10 Example Avenue, Sydney, NSW, 2000";
        const QString legacy_address = "10 Example Avenue, Sydney, NSW, contact@example.invalid, 2000";
        const QJsonObject original{{"_id", "business-id"}, {"BusinessName", "Example business"},
            {"BusinessAddress", legacy_address}, {"ABN", ""}, {"ACN", ""}, {"Phone", ""}, {"Website", ""}};
        const auto corrected = definition.editor_record(original);
        QCOMPARE(corrected.value("BusinessAddress").toString(), postal);
        QCOMPARE(corrected.value("Email").toString(), "contact@example.invalid");
        QCOMPARE(original.value("BusinessAddress").toString(), legacy_address);
        auto ambiguous = original;
        ambiguous["Email"] = "different@example.invalid";
        QCOMPARE(definition.editor_record(ambiguous), ambiguous);
        ambiguous.remove("Email");
        ambiguous["BusinessAddress"] = legacy_address + ", another@example.invalid";
        QCOMPARE(definition.editor_record(ambiguous), ambiguous);

        App::Views::ManagementForm editor(definition, original);
        QSignalSpy edits(&editor, &App::Views::ManagementForm::submit_resource);
        QCOMPARE(editor.findChild<QLineEdit*>("business_edit_businessaddress")->text(), postal);
        QCOMPARE(editor.findChild<QLineEdit*>("business_edit_email")->text(), "contact@example.invalid");
        QVERIFY(edits.isEmpty());
        editor.findChild<QPushButton*>("business_edit_save")->click();
        QCOMPARE(edits.size(), 1);
        const auto values = qvariant_cast<QJsonDocument>(edits.first().at(1)).object();
        const auto saved = Domain::Records::RecordUpdate("business", values).apply_to(original);
        QCOMPARE(saved.value("Email").toString(), "contact@example.invalid");
        QCOMPARE(saved.value("BusinessAddress").toString(), postal);
        auto old_client = values;
        old_client.remove("Email");
        QCOMPARE(Domain::Records::RecordUpdate("business", old_client).apply_to(saved).value("Email"), saved.value("Email"));

        App::Views::ManagementForm create(definition);
        QSignalSpy creates(&create, &App::Views::ManagementForm::submit_resource);
        const QJsonObject fields{{"Business name", "New business"}, {"Email", "new@example.invalid"},
            {"Street address", "10 Example Avenue"}, {"City", "Sydney"}, {"State or province", "NSW"}, {"Postcode", "2000"}};
        for (auto* input : create.findChildren<QLineEdit*>("form_input"))
            input->setText(fields.value(input->placeholderText()).toString());
        create.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(creates.size(), 1);
        const auto payload = qvariant_cast<QJsonDocument>(creates.first().at(1)).object();
        QCOMPARE(payload.value("Address").toString(), postal);
        QCOMPARE(payload.value("Email").toString(), "new@example.invalid");
    }

    void action_rows_wrap_and_reflow_when_captions_change() {
        App::Views::UiStyle::ActionRow row;
        auto* first = new QPushButton("Back", &row);
        auto* second = new QPushButton("Save", &row);
        App::Views::UiStyle::button(first);
        App::Views::UiStyle::button(second);
        row.addWidget(first);
        row.addWidget(second);
        row.resize(600, 42);
        row.show();
        QTest::qWait(20);
        QCOMPARE(first->y(), second->y());
        row.resize(200, row.height());
        second->setText("Save and add another business");
        QTRY_VERIFY(second->y() >= first->geometry().bottom());
        QVERIFY(row.rect().contains(second->geometry()));
        second->setText("Save");
        QTRY_COMPARE(first->y(), second->y());
        QCOMPARE(row.height(), first->height());
    }

    void business_sections_align_and_navigation_returns_to_top() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        window.resize(640, 600);
        window.show();
        auto* page = window.business_settings_page();
        window.show_page(page);
        QTest::qWait(30);
        auto* first = page->findChild<QLineEdit*>("form_input");
        auto* bank = page->findChild<QLineEdit*>("BankName");
        auto* terms = page->findChild<QComboBox*>("business_payment_terms");
        auto* gst = page->findChild<QCheckBox*>("form_gst_registered");
        QVERIFY(first && bank && terms && gst);
        for (auto* field : QList<QWidget*>{bank, terms, gst}) {
            QCOMPARE(field->mapTo(page, QPoint()).x(), first->mapTo(page, QPoint()).x());
            QCOMPARE(field->width(), first->width());
            QCOMPARE(field->height(), first->height());
        }
        QVERIFY(!gst->text().isEmpty());
        auto* scroll = page->findChild<QScrollArea*>("page_scroll");
        QVERIFY(scroll);
        scroll->ensureWidgetVisible(gst);
        QTest::qWait(20);
        QTest::mouseClick(gst, Qt::LeftButton, Qt::NoModifier, QPoint(gst->width() / 2, gst->height() / 2));
        QVERIFY(gst->isChecked());
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        window.show_page(window.dashboard_page());
        window.show_page(page);
        QTRY_COMPARE(scroll->verticalScrollBar()->value(), 0);
    }

    void invoice_stock_fields_and_long_line_remain_readable() {
        App::Views::NewInvoiceStock page;
        page.resize(640, 600);
        page.show();
        auto* name = page.findChild<QLineEdit*>("invoice_new_stock_name");
        name->setText("Installation with a long item description");
        qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("quantity"))->setText("2");
        qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("price"))->setText("125.50");
        page.findChild<QPushButton*>("invoice_add_item")->click();
        QTest::qWait(30);
        auto* line = page.findChild<QLabel*>("invoice_line_name");
        auto* list = page.findChild<QScrollArea*>("invoice_item_list");
        QVERIFY(line && list);
        QVERIFY(line->height() >= line->heightForWidth(line->width()));
        QCOMPARE(list->verticalScrollBar()->maximum(), 0);
        auto* save = page.findChild<QCheckBox*>("save_invoice_stock");
        auto* notes = page.invoice_body_form_fields.value("notes");
        QCOMPARE(save->width(), notes->width());
        QVERIFY(save->mapTo(&page, QPoint()).y() > notes->mapTo(&page, QPoint()).y() + notes->height());
        save->setChecked(true);
        QTest::qWait(20);
        auto* stock = page.findChild<QSpinBox*>("new_stock_on_hand");
        QVERIFY(stock->isVisible());
        QVERIFY(stock->mapTo(&page, QPoint()).y() > save->mapTo(&page, QPoint()).y() + save->height());
    }

    void ui_audit_capture() {
        const auto output = qEnvironmentVariable("INVOICE_UI_AUDIT_DIR");
        if (output.isEmpty()) QSKIP("Set INVOICE_UI_AUDIT_DIR to render the complete UI audit.");
        QVERIFY(QDir().mkpath(output));
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto business = business_list().object().begin().value().toObject();
        business["BusinessAddress"] = "10 Example Avenue, Sydney, NSW, contact@example.invalid, 2000";
        const auto id = business.value("_id").toString();
        window.dashboard_page()->populate_business_list(business_list());
        window.dashboard_page()->findChild<QComboBox*>("business_selector")->setCurrentIndex(1);
        window.business_invoice_choice_page()->populate_business_list(business_list());
        window.new_invoice_page()->business_selected(business);
        window.new_invoice_page()->populate_clients(business_items(id));
        window.client_page()->client_business_selected(business);
        window.client_page()->populate_client_stock(business_items(id));
        window.new_invoice_stock_page()->business_selected(business);
        window.new_invoice_stock_page()->populate_stock_list(QJsonDocument(business_items(id).object().value("stocks").toArray()));
        window.default_invoice_settings_page()->set_business(business);
        window.items_page()->business_selected(business);
        auto audit_items = business_items(id).object();
        audit_items["businesses"] = QJsonArray{business};
        window.items_page()->populate_items(QJsonDocument(audit_items));
        window.invoices_page()->business_selected(business);
        window.invoices_page()->populate_invoices(QJsonDocument(QJsonObject{{"BusinessID", id}, {"invoices", QJsonArray{
            QJsonObject{{"_id", "audit-invoice"}, {"InvoiceNumber", "INV-000042"}, {"ClientName", "Example client"},
                {"DateCreated", "2026-11-01"}, {"DateDue", "2026-11-30"}, {"Total", 275.0}, {"Paid", false}}}}}));
        const QList<QPair<QString, QWidget*>> pages{
            {"login", window.login_page()}, {"signup", window.signup_page()}, {"landing", window.landing_page()},
            {"dashboard", window.dashboard_page()}, {"business", window.business_settings_page()},
            {"client", window.client_page()}, {"stock", window.stock_settings_page()}, {"account", window.account_settings_page()},
            {"invoice-details", window.new_invoice_page()}, {"invoice-items", window.new_invoice_stock_page()},
            {"invoice-settings", window.default_invoice_settings_page()}, {"invoices", window.invoices_page()},
            {"records", window.items_page()}, {"business-choice", window.business_invoice_choice_page()}};
        window.show();
        for (const auto size : {QSize(1080, 860), QSize(760, 650), QSize(640, 600)}) {
            window.resize(size);
            for (const auto& [name, page] : pages) {
                window.show_page(page);
                for (auto* scroll : page->findChildren<QScrollArea*>()) scroll->verticalScrollBar()->setValue(0);
                QTest::qWait(15);
                const auto prefix = output + "/" + QString::number(size.width()) + "-" + name;
                QVERIFY(window.grab().save(prefix + ".png"));
                for (auto* scroll : page->findChildren<QScrollArea*>()) {
                    if (scroll->verticalScrollBar()->maximum() > 0) {
                        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
                        QTest::qWait(10);
                        QVERIFY(window.grab().save(prefix + "-bottom.png"));
                    }
                }
            }
        }
        auto* items = window.new_invoice_stock_page();
        window.show_page(items);
        items->findChild<QLineEdit*>("invoice_new_stock_name")->setText("Installation with a long item description");
        for (auto* field : items->findChildren<QLineEdit*>()) {
            if (field->placeholderText() == "Quantity") field->setText("2");
            if (field->placeholderText() == "Price each") field->setText("125.50");
        }
        items->findChild<QPushButton*>("invoice_add_item")->click();
        items->findChild<QCheckBox*>("save_invoice_stock")->setChecked(true);
        QTest::qWait(30);
        QVERIFY(window.grab().save(output + "/640-invoice-populated.png"));
        auto* item_page_scroll = items->findChild<QScrollArea*>("page_scroll");
        item_page_scroll->verticalScrollBar()->setValue(item_page_scroll->verticalScrollBar()->maximum());
        QTest::qWait(20);
        QVERIFY(window.grab().save(output + "/640-invoice-save-stock.png"));
        window.show_page(window.business_settings_page());
        auto* gst = window.business_settings_page()->findChild<QCheckBox*>("form_gst_registered");
        gst->setChecked(true);
        QTest::qWait(20);
        auto* business_scroll = window.business_settings_page()->findChild<QScrollArea*>("page_scroll");
        business_scroll->ensureWidgetVisible(gst);
        QVERIFY(window.grab().save(output + "/640-gst-checked.png"));
        window.show_page(window.items_page());
        window.items_page()->findChild<QTabWidget*>()->setCurrentIndex(2);
        window.items_page()->findChild<QTableWidget*>("stock_records")->selectRow(0);
        window.items_page()->findChild<QPushButton*>("edit_record")->click();
        QTest::qWait(20);
        auto* popup = window.items_page()->findChild<QDialog*>("stock_edit_dialog");
        QVERIFY(popup);
        QVERIFY(popup->grab().save(output + "/stock-editor.png"));
        popup->reject();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        for (const auto& [tab, resource] : QList<QPair<int, QString>>{{0, "business"}, {1, "client"}}) {
            window.items_page()->findChild<QTabWidget*>()->setCurrentIndex(tab);
            window.items_page()->findChild<QTableWidget*>(resource + "_records")->selectRow(0);
            window.items_page()->findChild<QPushButton*>("edit_record")->click();
            QTest::qWait(20);
            auto* editor = window.items_page()->findChild<QDialog*>(resource + "_edit_dialog");
            QVERIFY(editor);
            QVERIFY(editor->grab().save(output + "/" + resource + "-editor.png"));
            auto* scroll = editor->findChild<QScrollArea*>("page_scroll");
            QVERIFY(scroll);
            QCOMPARE(scroll->verticalScrollBar()->value(), 0);
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            QVERIFY(editor->grab().save(output + "/" + resource + "-editor-bottom.png"));
            editor->reject();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
    }

    void record_popup_edits_business_and_client_data() {
        QTest::addColumn<QString>("resource");
        QTest::addColumn<int>("tab");
        QTest::newRow("business") << QString("business") << 0;
        QTest::newRow("client") << QString("client") << 1;
    }

    void record_popup_edits_business_and_client() {
        QFETCH(QString, resource);
        QFETCH(int, tab);
        RecordingServer server; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Original business"},
            {"Address", "Original address"}, {"InvoicePrefix", "KEEP-"}, {"InvoiceTerms", "Keep terms"},
            {"GSTRegistered", true}, {"PaymentTerms", "14"}, {"BankName", "Original bank"}}));
        api.get_business_list();
        const auto list = qvariant_cast<QJsonDocument>(businesses.last().first()).object();
        const auto business = list.begin().value().toObject();
        api.business_selected(business);
        api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Original client"}, {"Address", "Client address"}}));
        App::Views::ItemsPage page;
        page.business_selected(business);
        connect(&page, &App::Views::ItemsPage::items_requested, &api, &ApiClient::get_business_items);
        connect(&api, &ApiClient::business_items_received, &page, &App::Views::ItemsPage::populate_items);
        connect(&page, &App::Views::ItemsPage::record_update_requested, &api, &ApiClient::update_record);
        connect(&api, &ApiClient::record_updated, &page, &App::Views::ItemsPage::record_updated);
        connect(&api, &ApiClient::record_update_failed, &page, &App::Views::ItemsPage::record_update_failed);
        QSignalSpy updates(&api, &ApiClient::record_updated);
        QSignalSpy requests(&page, &App::Views::ItemsPage::record_update_requested);
        page.load_items();
        page.resize(950, 650); page.show();
        auto* tabs = page.findChild<QTabWidget*>("business_items_tabs");
        tabs->setCurrentIndex(tab);
        auto* table = qobject_cast<QTableWidget*>(tabs->currentWidget());
        auto* edit = page.findChild<QPushButton*>("edit_record");
        QCOMPARE(edit->text(), "Edit " + (resource == "client" ? "customer" : resource));
        QVERIFY(!edit->isEnabled());
        table->selectRow(0);
        QVERIFY(edit->isEnabled());
        const auto id = table->item(0, 0)->data(Qt::UserRole);
        edit->click();
        const auto prefix = resource + "_edit_";
        QPointer<QDialog> popup = page.findChild<QDialog*>(prefix + "dialog");
        QVERIFY(popup);
        QVERIFY(popup->findChild<App::Views::ManagementForm*>());
        QCOMPARE(popup->windowTitle(), "Edit " + (resource == "client" ? "customer" : resource));
        QVERIFY(!popup->findChild<QLineEdit*>(prefix + "quantity"));
        const auto name = prefix + (resource == "business" ? "businessname" : "name");
        const auto address = resource == "business" ? prefix + "businessaddress" : QString("customer_billing_street1");
        QCOMPARE(popup->findChild<QLineEdit*>(address)->text(), resource == "business" ? "Original address" : "Client address");
        popup->findChild<QLineEdit*>(name)->clear();
        popup->findChild<QPushButton*>(prefix + "save")->click();
        QCOMPARE(requests.size(), 0);
        QVERIFY(!popup->findChild<QLabel*>("record_edit_status")->text().isEmpty());
        popup->findChild<QLineEdit*>(name)->setText("Updated " + resource);
        popup->findChild<QLineEdit*>(address)->setText("New address");
        popup->findChild<QLineEdit*>(prefix + "phone")->setText("0412 345 678");
        if (resource == "client") popup->findChild<QLineEdit*>(prefix + "email")->setText("client@example.invalid");
        else {
            auto* website = popup->findChild<QLineEdit*>(prefix + "website");
            website->setText("file:///invalid-website");
            popup->findChild<QPushButton*>(prefix + "save")->click();
            QCOMPARE(requests.size(), 0);
            website->setText("https://example.invalid");
            QVERIFY(popup->findChild<QCheckBox*>("form_gst_registered")->isChecked());
            auto* terms = popup->findChild<QComboBox*>("business_payment_terms");
            QCOMPARE(terms->currentData().toString(), "14");
            terms->setCurrentIndex(terms->findData("30"));
            QCOMPARE(popup->findChild<QLineEdit*>("BankName")->text(), "Original bank");
            popup->findChild<QLineEdit*>("BankName")->setText("Updated bank");
        }
        const auto preview = qEnvironmentVariable("INVOICE_RECORD_PREVIEW_DIR");
        if (!preview.isEmpty()) {
            QDir().mkpath(preview); QTest::qWait(50);
            QVERIFY(popup->grab().save(preview + "/" + resource + "-edit.png"));
        }
        popup->findChild<QPushButton*>(prefix + "save")->click();
        QCOMPARE(updates.size(), 1);
        QCOMPARE(requests.first()[0].toString(), resource);
        QTRY_VERIFY(popup.isNull());
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 0)->data(Qt::UserRole), id);
        QCOMPARE(table->item(0, 0)->text(), "Updated " + resource);
        if (resource == "business") {
            const auto refreshed = qvariant_cast<QJsonDocument>(businesses.last().first()).object();
            const auto record = refreshed.begin().value().toObject();
            QCOMPARE(record.value("BusinessName").toString(), "Updated business");
            QCOMPARE(record.value("Address").toString(), "New address");
            QCOMPARE(record.value("InvoicePrefix").toString(), "KEEP-");
            QCOMPARE(record.value("InvoiceTerms").toString(), "Keep terms");
            QCOMPARE(record.value("PaymentTerms").toString(), "30");
            QCOMPARE(record.value("BankName").toString(), "Updated bank");
            QVERIFY(record.value("GSTRegistered").toBool());
        }
        // Double-click opens the same editor; cancelling keeps the saved values.
        emit table->cellDoubleClicked(0, 0);
        popup = page.findChild<QDialog*>(prefix + "dialog");
        QVERIFY(popup);
        popup->findChild<QLineEdit*>(name)->setText("Cancelled");
        popup->findChild<QPushButton*>(prefix + "cancel")->click();
        QTRY_VERIFY(popup.isNull());
        QCOMPARE(updates.size(), 1);
        QCOMPARE(table->item(0, 0)->text(), "Updated " + resource);
        tabs->setCurrentIndex(2);
        QCOMPARE(edit->text(), "Edit stock item");
        QVERIFY(!edit->isEnabled());
    }

    void record_updates_preserve_identity_and_business_isolation() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto biz = session.save("business", {{"Business name", "Owner"}, {"InvoicePrefix", "KEEP-"}}, {});
        const auto other = session.save("business", {{"Business name", "Other"}}, {});
        const auto client = session.save("client", {{"Name", "Original"}}, biz);
        QJsonObject changes{{"_id", client}, {"Name", "Updated"}, {"Phone", ""}, {"Email", ""}, {"Address", ""},
            {"UserID", "attacker"}, {"BusinessID", other}};
        QVERIFY_EXCEPTION_THROWN(session.update_record(other, Domain::Records::RecordUpdate("client", changes)), std::invalid_argument);
        session.update_record(biz, Domain::Records::RecordUpdate("client", changes));
        const auto saved = session.clients.first().toObject();
        QCOMPARE(saved.value("_id").toString(), client);
        QCOMPARE(saved.value("BusinessID").toString(), biz);
        QVERIFY(!saved.contains("UserID"));
        changes["Name"] = "";
        QVERIFY_EXCEPTION_THROWN(session.update_record(biz, Domain::Records::RecordUpdate("client", changes)), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(session.update_record(biz, Domain::Records::RecordUpdate("account", changes)), std::invalid_argument);
        QJsonObject business{{"_id", biz}, {"BusinessName", "New business"}, {"ABN", ""}, {"ACN", ""},
            {"Phone", ""}, {"BusinessAddress", ""}, {"Website", ""}, {"InvoicePrefix", "OVERWRITE"}};
        QVERIFY_EXCEPTION_THROWN(session.update_record(other, Domain::Records::RecordUpdate("business", business)), std::invalid_argument);
        session.update_record(biz, Domain::Records::RecordUpdate("business", business));
        QCOMPARE(session.businesses.value(biz).toObject().value("InvoicePrefix").toString(), "KEEP-");
    }

    void record_update_http_failure_retry_and_selection_change() {
        RecordingServer server; QVERIFY(server.start());
        QJsonObject received;
        bool fail = true;
        server.http.route("/client/update", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            received = QJsonDocument::fromJson(request.body()).object();
            return fail ? QHttpServerResponse(QJsonObject{{"error", "Try again"}}, QHttpServerResponse::StatusCode::InternalServerError)
                        : QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        ApiClient api(server.url(), nullptr);
        const QString biz = "65a000000000000000000001";
        api.business_selected({{"_id", biz}});
        QSignalSpy items(&api, &ApiClient::business_items_received);
        QSignalSpy saved(&api, &ApiClient::record_updated);
        QSignalSpy failed(&api, &ApiClient::record_update_failed);
        api.get_business_items(); QTRY_COMPARE(items.size(), 1);
        const QJsonObject changes{{"_id", "65b000000000000000000001"}, {"BusinessID", biz}, {"Name", "Updated"},
            {"Phone", ""}, {"Email", ""}, {"Address", ""}};
        api.update_record("client", changes, 1); QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(received, changes); QCOMPARE(saved.size(), 0);
        fail = false;
        api.update_record("client", changes, 2); QTRY_COMPARE(saved.size(), 1);
        api.get_business_items(); QTRY_COMPARE(items.size(), 2);
        QCOMPARE(server.items_businesses.size(), 2);
        api.update_record("client", changes, 3);
        api.business_selected({{"_id", "different"}});
        QTest::qWait(80);
        QCOMPARE(saved.size(), 1);
    }

    void stock_records_popup_edits_offline_and_refreshes() {
        RecordingServer server; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Stock test"}}));
        api.get_business_list();
        const auto list = qvariant_cast<QJsonDocument>(businesses.last().first()).object();
        const auto business = list.begin().value().toObject();
        api.business_selected(business);
        api.save_resource("stock", QJsonDocument(QJsonObject{{"Name", "Original"}, {"Quantity", 10},
            {"Price", 12.5}, {"Margin", 0.25}, {"Unit", "box"}, {"Keywords", "one, two"}}));
        App::Views::ItemsPage page;
        page.business_selected(business);
        connect(&page, &App::Views::ItemsPage::items_requested, &api, &ApiClient::get_business_items);
        connect(&api, &ApiClient::business_items_received, &page, &App::Views::ItemsPage::populate_items);
        connect(&page, &App::Views::ItemsPage::record_update_requested, &api, &ApiClient::update_record);
        connect(&api, &ApiClient::record_updated, &page, &App::Views::ItemsPage::record_updated);
        connect(&api, &ApiClient::record_update_failed, &page, &App::Views::ItemsPage::record_update_failed);
        QSignalSpy updates(&api, &ApiClient::record_updated);
        QSignalSpy requests(&page, &App::Views::ItemsPage::record_update_requested);
        page.load_items();
        page.resize(900, 650); page.show();
        auto* table = page.findChild<QTableWidget*>("stock_records");
        page.findChild<QTabWidget*>("business_items_tabs")->setCurrentIndex(2);
        table->selectRow(0);
        const auto id = table->item(0, 0)->data(Qt::UserRole);
        page.findChild<QPushButton*>("edit_record")->click();
        QPointer<QDialog> popup = page.findChild<QDialog*>("stock_edit_dialog");
        QVERIFY(popup);
        QCOMPARE(popup->findChild<QLineEdit*>("stock_edit_name")->text(), "Original");
        QCOMPARE(popup->findChild<QLineEdit*>("stock_edit_margin")->text(), "25");
        popup->findChild<QLineEdit*>("stock_edit_productid")->setText("00012-A");
        popup->findChild<QLineEdit*>("stock_edit_name")->setText("Changed");
        popup->findChild<QLineEdit*>("stock_edit_quantity")->setText("2.5");
        popup->findChild<QPushButton*>("stock_edit_save")->click();
        QCOMPARE(requests.size(), 0);
        QVERIFY(!popup->findChild<QLabel*>("record_edit_status")->text().isEmpty());
        popup->findChild<QLineEdit*>("stock_edit_quantity")->setText("14");
        popup->findChild<QLineEdit*>("stock_edit_price")->setText("18.5");
        popup->findChild<QLineEdit*>("stock_edit_margin")->setText("30");
        popup->findChild<QLineEdit*>("stock_edit_keywords")->setText("Copper, pipe");
        const auto preview = qEnvironmentVariable("INVOICE_STOCK_PREVIEW_DIR");
        if (!preview.isEmpty()) {
            QDir().mkpath(preview); QTest::qWait(50);
            QVERIFY(popup->grab().save(preview + "/stock-edit.png"));
        }
        popup->findChild<QPushButton*>("stock_edit_save")->click();
        QCOMPARE(updates.size(), 1);
        QTRY_VERIFY(popup.isNull());
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(table->item(0, 0)->data(Qt::UserRole), id);
        QCOMPARE(table->item(0, 0)->text(), "Changed");
        QCOMPARE(table->item(0, 1)->text(), "14");
        QCOMPARE(table->item(0, 3)->text(), "30%");
        QCOMPARE(table->item(0, 5)->text(), "copper, pipe");
        QCOMPARE(table->item(0, 6)->text(), "00012-A");
        table->selectRow(0);
        page.findChild<QPushButton*>("edit_record")->click();
        popup = page.findChild<QDialog*>("stock_edit_dialog");
        popup->findChild<QLineEdit*>("stock_edit_name")->setText("Cancelled");
        popup->findChild<QPushButton*>("stock_edit_cancel")->click();
        QTRY_VERIFY(popup.isNull());
        QCOMPARE(updates.size(), 1);
        QCOMPARE(table->item(0, 0)->text(), "Changed");
    }

    void stock_popup_retry_and_business_switch() {
        App::Views::ItemsPage page;
        const QString business = "65a000000000000000000001";
        page.business_selected({{"_id", business}});
        page.populate_items(business_items(business));
        page.findChild<QTabWidget*>("business_items_tabs")->setCurrentIndex(2);
        auto* table = page.findChild<QTableWidget*>("stock_records");
        table->selectRow(0);
        page.findChild<QPushButton*>("edit_record")->click();
        QPointer<QDialog> popup = page.findChild<QDialog*>("stock_edit_dialog");
        QSignalSpy saves(&page, &App::Views::ItemsPage::record_update_requested);
        popup->findChild<QLineEdit*>("stock_edit_name")->setText("Retry name");
        popup->findChild<QPushButton*>("stock_edit_save")->click();
        QCOMPARE(saves.size(), 1);
        const auto request = saves.last()[2].toULongLong();
        page.record_update_failed("Connection failed", request);
        QVERIFY(popup->isEnabled());
        QCOMPARE(popup->findChild<QLineEdit*>("stock_edit_name")->text(), "Retry name");
        popup->findChild<QPushButton*>("stock_edit_save")->click();
        QCOMPARE(saves.size(), 2);
        page.business_selected({{"_id", "different"}});
        QTRY_VERIFY(popup.isNull());
        page.record_updated(saves.last()[2].toULongLong());
        QCOMPARE(table->rowCount(), 0);
    }

    void stock_update_rejects_stale_quantity_and_other_business() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto biz = session.save("business", {{"Business name", "Owner"}}, {});
        const auto other = session.save("business", {{"Business name", "Other"}}, {});
        const auto stock = session.save("stock", {{"Name", "Original"}, {"Price", 1}, {"Quantity", 4}, {"Unit", "each"}}, biz);
        QJsonObject changes{{"_id", stock}, {"Name", "Updated"}, {"Quantity", -2}, {"ExpectedQuantity", 4},
            {"Price", 2}, {"Margin", 0.15}, {"Unit", "each"}, {"Keywords", "A, B"}};
        QVERIFY_EXCEPTION_THROWN(session.update_record(other, Domain::Records::RecordUpdate("stock", changes)), std::invalid_argument);
        session.update_record(biz, Domain::Records::RecordUpdate("stock", changes));
        QCOMPARE(session.stocks.size(), 1);
        QCOMPARE(session.stocks.first().toObject().value("Quantity").toInt(), -2);
        QCOMPARE(session.stocks.first().toObject().value("Unit").toString(), "each");
        QVERIFY_EXCEPTION_THROWN(session.update_record(biz, Domain::Records::RecordUpdate("stock", changes)), std::invalid_argument);
        changes["ExpectedQuantity"] = -2;
        changes["Price"] = -1;
        QVERIFY_EXCEPTION_THROWN(session.update_record(biz, Domain::Records::RecordUpdate("stock", changes)), std::invalid_argument);
        QCOMPARE(session.stocks.first().toObject().value("Price").toDouble(), 2.0);
    }

    void stock_update_http_success_failure_and_cache_refresh() {
        RecordingServer server; QVERIFY(server.start());
        QJsonObject received;
        bool fail = true;
        server.http.route("/stock/update", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            received = QJsonDocument::fromJson(request.body()).object();
            return fail ? QHttpServerResponse(QJsonObject{{"error", "Conflict"}}, QHttpServerResponse::StatusCode::Conflict)
                        : QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        ApiClient api(server.url(), nullptr);
        const QString biz = "65a000000000000000000001";
        api.business_selected({{"_id", biz}});
        QSignalSpy items(&api, &ApiClient::business_items_received);
        QSignalSpy saved(&api, &ApiClient::record_updated);
        QSignalSpy failed(&api, &ApiClient::record_update_failed);
        api.get_business_items(); QTRY_COMPARE(items.size(), 1);
        const QJsonObject changes{{"_id", "65c000000000000000000001"}, {"BusinessID", biz}, {"Name", "Updated"},
            {"Quantity", 8}, {"ExpectedQuantity", 10}, {"Price", 10}, {"Margin", 0.2}, {"Unit", "each"}, {"Keywords", "a"}};
        api.update_record("stock", changes, 1); QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(received, changes); QCOMPARE(saved.size(), 0);
        fail = false;
        api.update_record("stock", changes, 2); QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(saved.first().first().toULongLong(), 2);
        api.get_business_items(); QTRY_COMPARE(items.size(), 2);
        QCOMPARE(server.items_businesses.size(), 2);
        api.update_record("stock", changes, 3);
        api.business_selected({{"_id", "different"}});
        QTest::qWait(80);
        QCOMPARE(saved.size(), 1);
    }

    void filename_template_pills_edit_drop_and_copy() {
        App::Views::DefaultInvoiceSettings settings;
        settings.set_business({{"_id", "filename-test"}, {"BusinessName", "Acme Plumbing"},
            {"InvoiceFilenameTemplate", "{business_name}_{invoice_number}"}});
        auto* editor = settings.findChild<QTextEdit*>("default_invoice_filename_template");
        auto* field = static_cast<App::Views::FilenameTemplateEdit*>(editor);
        QCOMPARE(field->pattern(), "{business_name}_{invoice_number}");
        QVERIFY(settings.findChild<QLabel*>("invoice_filename_preview")->text().contains("Acme_Plumbing_INV-000001.pdf"));
        field->set_pattern("");
        settings.findChild<QPushButton*>("filename_token_business_name")->click();
        QTest::keyClicks(field, "_");
        settings.findChild<QPushButton*>("filename_token_invoice_number")->click();
        QCOMPARE(field->pattern(), "{business_name}_{invoice_number}");
        QTest::keyClick(field, Qt::Key_Backspace);
        QCOMPARE(field->pattern(), "{business_name}_");
        field->undo();
        QCOMPARE(field->pattern(), "{business_name}_{invoice_number}");
        field->selectAll();
        field->copy();
        field->set_pattern("");
        field->paste();
        QCOMPARE(field->pattern(), "{business_name}_{invoice_number}");
        // A drop inserts at its position, rather than replacing the entire template.
        field->set_pattern("_suffix");
        field->resize(600, 68);
        field->show();
        QMimeData mime;
        mime.setData(App::Views::FilenameTemplateEdit::token_mime, "invoice_number");
        QDragEnterEvent enter(QPoint(2, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(field->viewport(), &enter);
        QVERIFY(enter.isAccepted());
        QDropEvent drop(QPointF(2, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(field->viewport(), &drop);
        QVERIFY(drop.isAccepted());
        QCOMPARE(field->pattern(), "{invoice_number}_suffix");
        field->set_pattern("");
        settings.findChild<QPushButton*>("filename_token_invoice_number_only")->click();
        QCOMPARE(field->pattern(), "{invoice_number_only}");
        QVERIFY(settings.findChild<QLabel*>("invoice_filename_preview")->text().contains("000001.pdf"));
        QVERIFY(!settings.findChild<QLabel*>("invoice_filename_preview")->text().contains("INV-"));
        field->selectAll(); field->copy(); field->set_pattern(""); field->paste();
        QCOMPARE(field->pattern(), "{invoice_number_only}");
        field->set_pattern("{business_name}_{invoice_number_only}");
        const auto preview = qEnvironmentVariable("INVOICE_FILENAME_PREVIEW_DIR");
        if (!preview.isEmpty()) {
            QDir().mkpath(preview);
            settings.resize(900, 1000); settings.show(); QTest::qWait(40);
            QVERIFY(settings.grab().save(preview + "/filename-settings.png"));
        }
    }

    void filename_templates_persist_and_generate_offline() {
        RecordingServer server; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy lists(&api, &ApiClient::business_list_received);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Acme Plumbing"}}));
        api.get_business_list();
        const auto records = qvariant_cast<QJsonDocument>(lists.last().first()).object();
        auto business = records.begin().value().toObject();
        const auto id = business.value("_id").toString();
        QJsonObject settings{{"BusinessID", id}, {"InvoicePrefix", "JOB-"},
            {"InvoiceFilenameTemplate", "{business_name}_{invoice_number}"}};
        api.save_invoice_settings(settings);
        api.save_invoice_settings({{"BusinessID", id}, {"InvoicePrefix", "JOB-"}});
        business = qvariant_cast<QJsonDocument>(lists.last().first()).object().value(id).toObject();
        QCOMPARE(business.value("InvoiceFilenameTemplate").toString(), "{business_name}_{invoice_number}");
        App::Views::DefaultInvoiceSettings page;
        page.set_business(business, true);
        QSignalSpy saved(&page, &App::Views::DefaultInvoiceSettings::save_requested);
        page.findChild<QPushButton*>("save_invoice_defaults")->click();
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved.first().first().toJsonObject().value("InvoiceFilenameTemplate"), business.value("InvoiceFilenameTemplate"));
        page.save_failed("Retry");
        QVERIFY(page.findChild<QTextEdit*>("default_invoice_filename_template")->isEnabled());
        page.set_business({{"_id", "other"}}, true);
        QCOMPARE(static_cast<App::Views::FilenameTemplateEdit*>(page.findChild<QTextEdit*>("default_invoice_filename_template"))->pattern(), "{invoice_number}");
        QSignalSpy failed(&api, &ApiClient::invoice_settings_failed);
        for (const auto& invalid : {QJsonValue(12), QJsonValue("../file"), QJsonValue("{unknown}"), QJsonValue(QString(201, 'x'))}) {
            settings["InvoiceFilenameTemplate"] = invalid;
            api.save_invoice_settings(settings);
        }
        QCOMPARE(failed.size(), 4);
        Application::Invoices::OfflineInvoiceSession session;
        const auto biz = session.save("business", {{"Business name", "Acme Plumbing"}}, {});
        auto record = session.businesses[biz].toObject();
        record["InvoiceFilenameTemplate"] = "{business_name}_{invoice_number}.pdf";
        session.businesses[biz] = record;
        const auto client = session.save("client", {{"Name", "Customer"}}, biz);
        QTemporaryDir output;
        QJsonObject details{{"ClientID", client}, {"file_dir", output.path()}};
        const QJsonArray lines{QJsonObject{{"Name", "Service"}, {"Quantity", 1}, {"Price", 10}}};
        session.begin_invoice(details, biz);
        QCOMPARE(QFileInfo(session.complete_invoice(lines)).fileName(), "Acme_Plumbing_INV-000001.pdf");
        session.begin_invoice(details, biz);
        QCOMPARE(QFileInfo(session.complete_invoice(lines)).fileName(), "Acme_Plumbing_INV-000002.pdf");
        details["file_name"] = "my override";
        session.begin_invoice(details, biz);
        QCOMPARE(QFileInfo(session.complete_invoice(lines)).fileName(), "my_override.pdf");
        record = session.businesses[biz].toObject();
        record["InvoiceFilenameTemplate"] = "{business_name}_{invoice_number_only}";
        record["InvoicePrefix"] = "2026-";
        session.businesses[biz] = record;
        details.remove("file_name");
        session.begin_invoice(details, biz);
        QCOMPARE(session.invoice_number(), "2026-000004");
        QCOMPARE(QFileInfo(session.complete_invoice(lines)).fileName(), "Acme_Plumbing_000004.pdf");
        using namespace Domain::Invoices;
        QCOMPARE(invoice_filename("{invoice_number_only}", "", "2026000042", "2026"), "000042");
        QCOMPARE(invoice_filename("{invoice_number_only}", "", "000042", ""), "000042");
        QCOMPARE(invoice_filename("{business_name}_{invoice_number}", "Acme / Sydney", "INV:42"), "Acme_Sydney_INV_42");
        QCOMPARE(invoice_filename("", "Acme", "INV-42"), "INV-42");
        QCOMPARE(invoice_filename("CON.pdf", "", ""), "_CON");
        QVERIFY(!invoice_filename("{business_name}", QString(300, 'x'), "").isEmpty());
        QVERIFY(invoice_filename("{business_name}", QString(300, 'x'), "").size() <= 180);
    }

    void online_filename_uses_assigned_number_and_allows_override() {
        RecordingServer server; server.assigned_number = "JOB-000042";
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        const QJsonObject business{{"_id", "65a000000000000000000001"}, {"BusinessName", "Acme Plumbing"},
            {"InvoiceFilenameTemplate", "{business_name}_{invoice_number}"}};
        api.business_selected(business);
        App::Views::InvoiceDetailsInput page;
        page.business_selected(business);
        connect(&api, &ApiClient::invoice_number_assigned, &page, &App::Views::InvoiceDetailsInput::number_assigned);
        QTemporaryDir output;
        QSignalSpy started(&api, &ApiClient::invoice_started);
        QSignalSpy saved(&api, &ApiClient::pdf_generated);
        QJsonObject details{{"ClientID", "65b000000000000000000001"}, {"file_dir", output.path()}};
        const QJsonDocument lines(QJsonArray{QJsonObject{{"Name", "Service"}, {"Quantity", 1}, {"Price", 10}}});
        api.invoice_details(QJsonDocument(details));
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(page.findChild<QLineEdit*>("invoice_file_name")->text(), "Acme_Plumbing_JOB-000042");
        api.stock_list(lines);
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(QFileInfo(saved.first().first().toString()).fileName(), "Acme_Plumbing_JOB-000042.pdf");
        details["file_name"] = "custom";
        api.invoice_details(QJsonDocument(details)); QTRY_COMPARE(started.size(), 2);
        api.stock_list(lines); QTRY_COMPARE(saved.size(), 2);
        QCOMPARE(QFileInfo(saved.last().first().toString()).fileName(), "custom.pdf");
        auto numbers_only = business;
        numbers_only["InvoicePrefix"] = "JOB-";
        numbers_only["InvoiceFilenameTemplate"] = "{invoice_number_only}";
        api.business_selected(numbers_only);
        page.business_selected(numbers_only);
        page.prepare_invoice("JOB-", output.path());
        details.remove("file_name");
        api.invoice_details(QJsonDocument(details)); QTRY_COMPARE(started.size(), 3);
        QCOMPARE(page.findChild<QLineEdit*>("invoice_file_name")->text(), "000042");
        api.stock_list(lines); QTRY_COMPARE(saved.size(), 3);
        QCOMPARE(QFileInfo(saved.last().first().toString()).fileName(), "000042.pdf");
        QVERIFY(!server.invoices.first().contains("file_name"));
        QVERIFY(!server.invoices.first().contains("file_dir"));
    }

    void illegal_filenames_are_rejected_before_starting_invoices() {
        using namespace Domain::Invoices;
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        api.business_selected({{"_id", "65a000000000000000000001"}});
        QSignalSpy failed(&api, &ApiClient::invoice_failed);
        Application::Invoices::OfflineInvoiceSession session;
        const auto biz = session.save("business", {{"Business name", "Acme"}}, {});
        const auto client = session.save("client", {{"Name", "Customer"}}, biz);
        QTemporaryDir output;
        const QStringList invalid{"CON", "nul.pdf", "COM1.extra.pdf", "LPT9", QString::fromUtf8("COM\xc2\xb9.pdf"),
            "../file", "a/b", "a\\b", "a:b", "a<b", "a>b", "a\"b", "a|b", "a?b", "a*b",
            "a\nb", QString("a") + QChar(0) + "b", ".", "..", ".pdf", "invoice.", "invoice ", "   ",
            QString(181, 'x'), QString(100, QChar(0x4e00))};
        for (const auto& name : invalid) {
            QVERIFY2(!filename_error(name).isEmpty(), qPrintable(name));
            QVERIFY2(!filename_template_error(name).isEmpty(), qPrintable(name));
            QJsonObject details{{"ClientID", client}, {"file_dir", output.path()}, {"file_name", name}};
            QVERIFY_EXCEPTION_THROWN(session.begin_invoice(details, biz), std::runtime_error);
            api.invoice_details(QJsonDocument(details));
        }
        QCOMPARE(failed.size(), invalid.size());
        QVERIFY(server.invoices.isEmpty());
        QCOMPARE(session.businesses[biz].toObject().value("InvoiceSequence").toInteger(), 0);
        for (const auto& name : {QString("invoice"), QString("my invoice.PDF"), QString("CON_report"), QString("COM10")})
            QVERIFY2(filename_error(name).isEmpty(), qPrintable(name));
        for (const auto& name : {QString("CON"), QString("a/b"), QString(300, QChar(0x4e00)), QString(300, 'x')})
            QVERIFY(filename_error(invoice_filename("{business_name}", name, "")).isEmpty());
    }

    void business_gst_payment_preferences_and_rounding() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "GST business"},
            {"Are You Registered for GST", true}, {"PaymentTerms", "30"},
            {"BankName", "Example bank"}, {"BankAccountName", "Example business"},
            {"BankBSB", "012-345"}, {"BankAccountNumber", "00123456"}, {"InvoiceTerms", "Original terms"}}, {});
        const auto client = session.save("client", {{"Name", "Customer"}}, business);
        QTemporaryDir output;
        session.begin_invoice({{"ClientID", client}, {"file_dir", output.path()},
            {"date_created", "2026-12-20"}, {"date_due", "2026-12-21"}}, business);
        const QJsonArray lines{QJsonObject{{"Name", "Service"}, {"Quantity", 2}, {"Price", 19.99}},
            QJsonObject{{"Name", "Small line"}, {"Quantity", 1}, {"Price", 0.05}},
            QJsonObject{{"Name", "Another small line"}, {"Quantity", 1}, {"Price", 0.05}}};
        QVERIFY(!session.complete_invoice(lines).isEmpty());
        auto record = session.invoices.first().toObject();
        QCOMPARE(record.value("DateDue").toString(), "2027-01-19");
        QCOMPARE(record.value("Subtotal").toDouble(), 40.08);
        QCOMPARE(record.value("GST").toDouble(), 4.02);
        QCOMPARE(record.value("Total").toDouble(), 44.10);
        QCOMPARE(record.value("Items").toArray(), lines);
        auto changed = session.businesses[business].toObject();
        changed["GSTRegistered"] = false;
        changed["BankBSB"] = "999-999";
        changed["PaymentTerms"] = "COD";
        session.businesses[business] = changed;
        const auto restored = Domain::Invoices::restore(record);
        QVERIFY(restored->getBusiness()->get_gst_registered());
        QCOMPARE(restored->getBusiness()->get_bank_bsb(), std::string("012-345"));
        QCOMPARE(restored->getBusiness()->get_bank_account_number(), std::string("00123456"));
        QCOMPARE(restored->getBusiness()->get_invoice_terms(), std::string("Original terms"));
        QVERIFY(Domain::Invoices::restore(record)->getStockQuantityMap().size() > 0);
        session.begin_invoice({{"ClientID", client}, {"file_dir", output.path()}, {"date_created", "2026-12-20"}}, business);
        session.complete_invoice(lines);
        record = session.invoices.last().toObject();
        QCOMPARE(record.value("GST").toDouble(), 0.0);
        QCOMPARE(record.value("Total").toDouble(), 40.08);
        QCOMPARE(record.value("DateDue").toString(), "2026-12-20");
        Domain::Invoices::Amounts large;
        large.add(123456.78, 3, true);
        QCOMPARE(large.subtotal, 370370.34);
        QCOMPARE(large.gst, 37037.03);
        Domain::Invoices::Amounts half_cent;
        half_cent.add(1.15, 1, true);
        QCOMPARE(half_cent.gst, 0.12);
    }

    void payment_dates_follow_business_and_issue_date() {
        App::Views::InvoiceDetailsInput page;
        auto* issued = page.findChild<QDateEdit*>("date_created");
        auto* due = page.findChild<QDateEdit*>("date_due");
        QVERIFY(issued && due && due->isReadOnly());
        issued->setDate(QDate(2028, 2, 20));
        page.business_selected({{"_id", "A"}, {"PaymentTerms", "14"}});
        QCOMPARE(due->date(), QDate(2028, 3, 5));
        issued->setDate(QDate(2026, 12, 20));
        QCOMPARE(due->date(), QDate(2027, 1, 3));
        page.business_selected({{"_id", "B"}, {"PaymentTerms", "30"}});
        QCOMPARE(due->date(), QDate(2027, 1, 19));
        page.business_selected({{"_id", "C"}});
        QCOMPARE(due->date(), issued->date());
    }

    void invoice_preferences_save_reload_and_validate() {
        RecordingServer server; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Preferences"}}));
        api.get_business_list();
        const auto records = qvariant_cast<QJsonDocument>(businesses.last().first()).object();
        auto business = records.begin().value().toObject();
        const auto id = business.value("_id").toString();
        App::Views::DefaultInvoiceSettings settings;
        settings.set_business(business, true);
        settings.findChild<QCheckBox*>("settings_gst_registered")->setChecked(true);
        settings.findChild<QComboBox*>("business_payment_terms")->setCurrentIndex(2);
        settings.findChild<QLineEdit*>("BankBSB")->setText("012-345");
        settings.findChild<QLineEdit*>("BankAccountNumber")->setText("00123456");
        connect(&settings, &App::Views::DefaultInvoiceSettings::save_requested, &api, &ApiClient::save_invoice_settings);
        connect(&api, &ApiClient::invoice_settings_saved, &settings, &App::Views::DefaultInvoiceSettings::save_succeeded);
        settings.findChild<QPushButton*>("save_invoice_defaults")->click();
        business = qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject();
        QVERIFY(business.value("GSTRegistered").toBool());
        QCOMPARE(business.value("PaymentTerms").toString(), "30");
        QCOMPARE(business.value("BankAccountNumber").toString(), "00123456");
        api.save_invoice_settings({{"BusinessID", id}, {"InvoicePrefix", "INV-"}});
        QCOMPARE(qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject().value("BankBSB").toString(), "012-345");
        settings.set_business({{"_id", "Other"}}, true);
        QVERIFY(!settings.findChild<QCheckBox*>("settings_gst_registered")->isChecked());
        QVERIFY(settings.findChild<QLineEdit*>("BankBSB")->text().isEmpty());
        settings.set_business(business, true);
        QCOMPARE(settings.findChild<QComboBox*>("business_payment_terms")->currentData().toString(), "30");
        QSignalSpy failed(&api, &ApiClient::invoice_settings_failed);
        for (const auto& bad : {QJsonObject{{"PaymentTerms", "7"}}, QJsonObject{{"PaymentTerms", 14}},
             QJsonObject{{"GSTRegistered", "yes"}}, QJsonObject{{"BankBSB", 123}},
             QJsonObject{{"BankName", QString(121, 'x')}}}) {
            auto invalid = bad; invalid["BusinessID"] = id; invalid["InvoicePrefix"] = "INV-";
            api.save_invoice_settings(invalid);
        }
        QCOMPARE(failed.size(), 5);
        settings.findChild<QLineEdit*>("BankBSB")->clear();
        settings.findChild<QPushButton*>("save_invoice_defaults")->click();
        QVERIFY(qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject().value("BankBSB").toString().isEmpty());
    }
    void password_change_returns_to_login_and_clears_account_views() {
        RecordingServer server; QVERIFY(server.start());
        server.http.route("/auth/login", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{{"ok", true}, {"token", "test-token"},
                {"user", QJsonObject{{"_id", "65d000000000000000000001"}, {"email", "person@example.invalid"}}}});
        });
        server.http.route("/auth/change-password", QHttpServerRequest::Method::Post, []() {
            return QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.show();
        QSignalSpy login(&api, &ApiClient::login_succeeded), changed(&api, &ApiClient::password_changed);
        api.do_login("person@example.invalid", "old password", false); QTRY_COMPARE(login.size(), 1);
        auto* form = window.account_settings_page(); window.show_page(form);
        auto fields = form->findChildren<QLineEdit*>("form_input");
        fields[3]->setText("old password"); fields[4]->setText("new password 123"); fields[5]->setText("new password 123");
        form->findChild<QPushButton*>("register_button_")->click(); QTRY_COMPARE(changed.size(), 1);
        QVERIFY(!account.is_logged_in()); QVERIFY(window.login_page()->isVisible());
        QVERIFY(!window.dashboard_page()->has_business()); QVERIFY(!form->saving());
        for (const auto* field : fields) QVERIFY(field->text().isEmpty());
        QCOMPARE(form->findChild<QPushButton*>("register_button_")->text(), QString("Change password"));
    }

    void password_form_validates_confirmation_and_preserves_spaces() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto* form = window.account_settings_page();
        const auto fields = form->findChildren<QLineEdit*>("form_input");
        QCOMPARE(fields.size(), 6);
        for (int i = 0; i < 3; ++i) QVERIFY(fields[i]->isReadOnly());
        for (int i = 3; i < 6; ++i) QCOMPARE(fields[i]->echoMode(), QLineEdit::Password);
        QSignalSpy submitted(form, &App::Views::ManagementForm::password_change_requested);
        auto* save = form->findChild<QPushButton*>("register_button_");
        fields[3]->setText(" old password ");
        fields[4]->setText(" new password 123 ");
        fields[5]->setText("different"); save->click(); QCOMPARE(submitted.size(), 0);
        fields[4]->setText("short"); fields[5]->setText("short"); save->click(); QCOMPARE(submitted.size(), 0);
        fields[4]->setText(QString(40, QChar(0x00e9))); fields[5]->setText(fields[4]->text());
        save->click(); QCOMPARE(submitted.size(), 0); // bcrypt's byte limit, not character limit.
        fields[4]->setText(" new password 123 "); fields[5]->setText(fields[4]->text());
        save->click(); QCOMPARE(submitted.size(), 1); QVERIFY(form->saving());
        QCOMPARE(submitted.first()[0].toString(), QString(" old password "));
        QCOMPARE(submitted.first()[1].toString(), QString(" new password 123 "));
        save->click(); QCOMPARE(submitted.size(), 1);
        form->save_failed("Current password is incorrect"); QVERIFY(!form->saving());
        save->click(); QCOMPARE(submitted.size(), 2);
        form->save_succeeded();
        for (int i = 3; i < 6; ++i) QVERIFY(fields[i]->text().isEmpty());
    }

    void record_deletion_demo_is_scoped_and_preserves_history() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "One"}}, {});
        const auto other = session.save("business", {{"Business name", "Two"}}, {});
        const auto stock = session.save("stock", {{"Name", "Item"}, {"Quantity", 4}, {"Price", 5}}, business);
        const auto customer = session.save("client", {{"Name", "Customer"}, {"StockPrices", QJsonObject{{stock, 3}}}}, business);
        const QJsonObject invoice{{"_id", "saved"}, {"BusinessID", business}, {"Client", QJsonObject{{"Name", "Customer"}}}};
        session.invoices.append(invoice);
        const auto revision = session.revision();
        QVERIFY_EXCEPTION_THROWN(session.delete_record(other, "stock", stock), std::invalid_argument);
        QVERIFY_EXCEPTION_THROWN(session.delete_record(business, "business", business), std::invalid_argument);
        QCOMPARE(session.revision(), revision);
        session.delete_record(business, "stock", stock);
        QVERIFY(session.stocks.isEmpty());
        QVERIFY(session.clients.first().toObject().value("StockPrices").toObject().isEmpty());
        QVERIFY(session.revision() > revision);
        session.delete_record(business, "client", customer);
        QVERIFY(session.clients.isEmpty());
        QCOMPARE(session.invoices, QJsonArray{invoice}); QCOMPARE(session.businesses.size(), 2);
        QVERIFY_EXCEPTION_THROWN(session.delete_record(business, "client", customer), std::invalid_argument);
    }

    void record_deletion_requires_confirmation_and_recovers_from_failure() {
        App::Views::ItemsPage page;
        const QString business = "65a000000000000000000001";
        page.business_selected({{"_id", business}}); page.populate_items(business_items(business));
        page.show();
        auto* tabs = page.findChild<QTabWidget*>("business_items_tabs");
        auto* remove = page.findChild<QPushButton*>("delete_record");
        QVERIFY(remove->isHidden());
        tabs->setCurrentIndex(1);
        auto* table = page.findChild<QTableWidget*>("client_records"); table->selectRow(0);
        QVERIFY(remove->isEnabled());
        QSignalSpy requests(&page, &App::Views::ItemsPage::record_delete_requested);
        QSignalSpy refresh(&page, &App::Views::ItemsPage::items_requested);
        remove->click();
        auto* dialog = page.findChild<QMessageBox*>("delete_record_confirmation"); QVERIFY(dialog);
        QCOMPARE(dialog->defaultButton(), dialog->button(QMessageBox::Cancel));
        dialog->button(QMessageBox::Cancel)->click(); QCOMPARE(requests.size(), 0);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        remove->click(); dialog = page.findChild<QMessageBox*>("delete_record_confirmation"); QVERIFY(dialog);
        dialog->button(QMessageBox::Yes)->click(); QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first()[0].toString(), QString("client"));
        QCOMPARE(requests.first()[1].toJsonObject().value("BusinessID").toString(), business);
        QVERIFY(!remove->isEnabled()); QCOMPARE(table->rowCount(), 1);
        const auto id = requests.first()[2].toULongLong();
        page.record_delete_failed("Try again", id); QVERIFY(remove->isEnabled()); QCOMPARE(table->rowCount(), 1);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        remove->click(); dialog = page.findChild<QMessageBox*>("delete_record_confirmation"); QVERIFY(dialog);
        dialog->button(QMessageBox::Yes)->click(); QCOMPARE(requests.size(), 2);
        page.record_deleted(requests.last()[2].toULongLong()); QCOMPARE(refresh.size(), 1);
        page.business_selected({{"_id", "other"}});
        page.record_delete_failed("Stale error", id);
        QVERIFY(!page.findChild<QLabel*>("items_status")->text().contains("Stale"));
    }

    void record_deletion_http_failure_retry_and_stale_response() {
        RecordingServer server; QVERIFY(server.start());
        QJsonObject received; bool fail = true;
        server.http.route("/stock/delete", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            received = QJsonDocument::fromJson(request.body()).object();
            return fail ? QHttpServerResponse(QJsonObject{{"error", "Try again"}}, QHttpServerResponse::StatusCode::ServiceUnavailable)
                        : QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        ApiClient api(server.url(), nullptr);
        const QString business = "65a000000000000000000001";
        api.business_selected({{"_id", business}});
        QSignalSpy saved(&api, &ApiClient::record_deleted), failed(&api, &ApiClient::record_delete_failed);
        QSignalSpy items(&api, &ApiClient::business_items_received);
        const QJsonObject record{{"_id", "65c000000000000000000001"}, {"BusinessID", business}};
        api.get_business_items(); QTRY_COMPARE(items.size(), 1);
        api.delete_record("business", record, 1); QCOMPARE(failed.size(), 1); QVERIFY(received.isEmpty());
        api.delete_record("stock", record, 2); QTRY_COMPARE(failed.size(), 2); QCOMPARE(received, record);
        QCOMPARE(saved.size(), 0);
        fail = false; api.delete_record("stock", record, 3); QTRY_COMPARE(saved.size(), 1);
        api.get_business_items(); QTRY_COMPARE(items.size(), 2); QCOMPARE(server.items_businesses.size(), 2);
        api.delete_record("stock", record, 4); api.business_selected({{"_id", "other"}});
        QTest::qWait(80); QCOMPARE(saved.size(), 1);
    }

    void account_settings_populates_current_identity_on_each_visit() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto* form = window.account_settings_page();
        const auto fields = form->findChildren<QLineEdit*>("form_input");
        QCOMPARE(fields.size(), 6);

        // The window and form are constructed before sign-in completes.
        auto first_user = std::make_shared<User>("alex@example.com", "never display this");
        first_user->setFirstName("Alex");
        first_user->setLastName("Taylor");
        account.set_authenticated_user(first_user);
        window.show_page(form);
        QCOMPARE(fields[0]->text(), QString("Alex"));
        QCOMPARE(fields[1]->text(), QString("Taylor"));
        QCOMPARE(fields[2]->text(), QString("alex@example.com"));
        QVERIFY(fields[3]->text().isEmpty());
        QCOMPARE(fields[3]->echoMode(), QLineEdit::Password);

        fields[0]->setText("Unsaved edit");
        fields[3]->setText("Unsaved password");
        window.show_page(window.dashboard_page());
        first_user->setLastName("Updated");
        window.show_page(form);
        QCOMPARE(fields[0]->text(), QString("Alex"));
        QCOMPARE(fields[1]->text(), QString("Updated"));
        QVERIFY(fields[3]->text().isEmpty());

        // A different or signed-out user must never see the previous profile.
        account.set_authenticated_user(std::make_shared<User>("second@example.com", ""));
        window.show_page(form);
        QVERIFY(fields[0]->text().isEmpty());
        QVERIFY(fields[1]->text().isEmpty());
        QCOMPARE(fields[2]->text(), QString("second@example.com"));
        account.logOut();
        window.show_page(form);
        for (const auto* field : fields) QVERIFY(field->text().isEmpty());
    }

    void online_finish_downloads_pdf_and_retries_failures() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        QSignalSpy started(&api, &ApiClient::invoice_started);
        QSignalSpy saved(&api, &ApiClient::pdf_generated);
        QSignalSpy failed(&api, &ApiClient::pdf_failed);
        auto details = QJsonObject{{"ClientID", "65b000000000000000000001"}, {"invoice_number", "TEST-001"},
                                  {"file_dir", output.path()}, {"file_name", "remote invoice"}};
        api.invoice_details(QJsonDocument(details));
        QTRY_COMPARE(started.count(), 1);
        QVERIFY(!server.invoices.last().contains("file_dir"));
        QVERIFY(!server.invoices.last().contains("file_name"));
        auto* page = window.new_invoice_stock_page();
        auto* finish = page->findChild<QPushButton*>("invoice_finish");
        QVERIFY(finish);
        finish->click();
        QVERIFY(page->findChild<QLabel*>("invoice_stock_status")->text().contains("at least one item"));
        QCOMPARE(server.pdf_requests, 0);
        page->stock_items = QJsonArray{QJsonObject{{"Name", "Service"}, {"Quantity", 2}, {"Price", 15.5}}};
        finish->click();
        QVERIFY(!finish->isEnabled());
        QTRY_COMPARE(saved.count(), 1);
        QVERIFY(finish->isEnabled());
        const auto path = output.filePath("remote_invoice.pdf");
        QCOMPARE(saved.last().first().toString(), path);
        const auto read_pdf = [&]() {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto expected = server.pdf_body;
        QCOMPARE(read_pdf(), expected);
        QVERIFY(page->findChild<QLabel*>("invoice_stock_status")->text().contains(path));

        server.pdf_type = "application/json";
        server.pdf_status = 500;
        server.pdf_body = R"({"error":"Could not generate the invoice PDF."})";
        finish->click();
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(finish->isEnabled());
        QCOMPARE(read_pdf(), expected); // An error must not replace the existing file.
        QVERIFY(page->findChild<QLabel*>("invoice_stock_status")->text().contains("Could not generate"));

        server.pdf_status = 200; // Older backend returns text instead of a PDF.
        finish->click();
        QTRY_COMPARE(failed.count(), 2);
        QCOMPARE(read_pdf(), expected);
        server.pdf_type = "application/pdf";
        server.pdf_body = expected;
        finish->click();
        QTRY_COMPARE(saved.count(), 2);

        // A local write failure is reported and leaves the form available to retry.
        details["file_name"] = "blocked.pdf";
        QVERIFY(QDir(output.path()).mkdir("blocked.pdf"));
        api.invoice_details(QJsonDocument(details));
        QTRY_COMPARE(started.count(), 2);
        page->stock_items = QJsonArray{QJsonObject{{"Name", "Service"}, {"Quantity", 2}, {"Price", 15.5}}};
        finish->click();
        QTRY_COMPARE(failed.count(), 3);
        QVERIFY(finish->isEnabled());
        QVERIFY(failed.last().first().toString().contains("Could not save PDF"));

        // Invalid names now fail before reserving a number or reaching the export step.
        details["file_name"] = "../escape";
        QSignalSpy start_failed(&api, &ApiClient::invoice_failed);
        QTimer::singleShot(0, &window, []() {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) dialog->accept();
        });
        api.invoice_details(QJsonDocument(details));
        QCOMPARE(start_failed.count(), 1);
        QCOMPARE(started.count(), 2);
        QCOMPARE(server.invoices.size(), 2);
        const auto requests = server.pdf_requests;

        // Switching business while a download is pending must not save the old invoice.
        details["file_name"] = "stale";
        api.invoice_details(QJsonDocument(details));
        QTRY_COMPARE(started.count(), 3);
        api.stock_list(QJsonDocument(page->stock_items));
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000002"}});
        QTRY_COMPARE(server.pdf_requests, requests + 1);
        QTest::qWait(100);
        QVERIFY(!QFileInfo::exists(output.filePath("stale.pdf")));
        QCOMPARE(saved.count(), 2);
    }

    void online_stock_shortage_choices_data() {
        QTest::addColumn<QString>("policy");
        QTest::newRow("zero") << QString("zero");
        QTest::newRow("negative") << QString("negative");
    }

    void online_stock_shortage_choices() {
        QFETCH(QString, policy);
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        QSignalSpy started(&api, &ApiClient::invoice_started);
        QSignalSpy saved(&api, &ApiClient::pdf_generated);
        QSignalSpy failed(&api, &ApiClient::pdf_failed);
        api.invoice_details(QJsonDocument(QJsonObject{{"ClientID", "65b000000000000000000001"},
            {"file_dir", output.path()}, {"file_name", "shortage"}}));
        QTRY_COMPARE(started.count(), 1);
        auto* page = window.new_invoice_stock_page();
        auto* finish = page->findChild<QPushButton*>("invoice_finish");
        const QJsonArray lines{QJsonObject{{"_id", "65c000000000000000000001"},
            {"Name", "Widget"}, {"Quantity", 4}, {"Price", 10}}};
        page->stock_items = lines;
        const auto pdf = server.pdf_body;
        server.pdf_type = "application/json";
        server.pdf_status = 409;
        server.pdf_body = R"({"error":"Insufficient stock","code":"stock_shortage","items":[{"Name":"Widget","Available":2,"Requested":4}]})";
        finish->click();
        QTRY_VERIFY(page->findChild<QMessageBox*>("stock_shortage_dialog"));
        QPointer<QMessageBox> dialog = page->findChild<QMessageBox*>("stock_shortage_dialog");
        QVERIFY(dialog->informativeText().contains("2 available, 4 on this invoice"));
        QVERIFY(!finish->isEnabled());
        QCOMPARE(server.pdf_payloads.last().array(), lines);
        QVERIFY(failed.isEmpty());
        QVERIFY(saved.isEmpty());
        QVERIFY(!QFile::exists(output.filePath("shortage.pdf")));
        dialog->findChild<QPushButton*>("shortage_cancel")->click();
        QTRY_VERIFY(dialog.isNull());
        QVERIFY(finish->isEnabled());
        QCOMPARE(server.pdf_requests, 1);
        QCOMPARE(page->stock_items, lines);

        // Dismissing the prompt must not carry a choice into the next attempt.
        finish->click();
        QTRY_VERIFY(page->findChild<QMessageBox*>("stock_shortage_dialog"));
        dialog = page->findChild<QMessageBox*>("stock_shortage_dialog");
        QCOMPARE(server.pdf_payloads.last().array(), lines);
        server.pdf_type = "application/pdf";
        server.pdf_status = 200;
        server.pdf_body = pdf;
        // Simulate a local write failure after the backend has completed the invoice.
        QVERIFY(QDir(output.path()).mkdir("shortage.pdf"));
        dialog->findChild<QPushButton*>("shortage_" + policy)->click();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(server.pdf_payloads.last().object().value("stockShortagePolicy").toString(), policy);
        QCOMPARE(server.pdf_payloads.last().object().value("items").toArray(), lines);
        QVERIFY(finish->isEnabled());
        QVERIFY(QDir(output.path()).rmdir("shortage.pdf"));
        finish->click();
        QTRY_COMPARE(saved.count(), 1);
        QCOMPARE(server.pdf_payloads.last().object().value("stockShortagePolicy").toString(), policy);
        QFile file(output.filePath("shortage.pdf"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), pdf);
        file.close();

        // Starting a new invoice closes a pending prompt without submitting it.
        page->reset_invoice();
        page->stock_items = lines;
        server.pdf_type = "application/json";
        server.pdf_status = 409;
        server.pdf_body = R"({"code":"stock_shortage","items":[{"Name":"Widget","Available":0,"Requested":4}]})";
        finish->click();
        QTRY_VERIFY(page->findChild<QMessageBox*>("stock_shortage_dialog"));
        dialog = page->findChild<QMessageBox*>("stock_shortage_dialog");
        QCOMPARE(server.pdf_payloads.last().array(), lines);
        const auto requests = server.pdf_requests;
        page->reset_invoice();
        QTRY_VERIFY(dialog.isNull());
        QCOMPARE(server.pdf_requests, requests);
        QVERIFY(page->stock_items.isEmpty());
        QVERIFY(finish->isEnabled());
    }

    void login_feedback_handles_retries_and_service_errors() {
        App::Views::LoginPage page;
        page.show();
        auto* submit = page.findChild<QPushButton*>("login_button_");
        auto* feedback = page.findChild<QLabel*>("login_feedback");
        auto* pulse = page.findChild<QPropertyAnimation*>("credential_rejection_pulse");
        QVERIFY(submit && feedback && pulse);
        QSignalSpy requests(&page, &App::Views::LoginPage::login_requested);
        for (int attempt = 1; attempt <= 2; ++attempt) {
            submit->click();
            QCOMPARE(submit->text(), QString("Signing in…"));
            QVERIFY(!submit->isEnabled());
            QVERIFY(!feedback->isVisible());
            submit->click();
            QCOMPARE(requests.count(), attempt);
            page.show_login_failure("Invalid email or password", true);
            QVERIFY(submit->isEnabled());
            QVERIFY(feedback->isVisible());
            QCOMPARE(feedback->text(), QString("Invalid email or password"));
            QCOMPARE(pulse->currentTime(), 0);
            QVERIFY(feedback->mapTo(&page, QPoint{}).y() < submit->mapTo(&page, QPoint{}).y());
        }
        submit->click();
        page.show_login_failure("Connection refused", false);
        QCOMPARE(pulse->state(), QAbstractAnimation::Stopped);
        QCOMPARE(feedback->text(), QString("Connection refused"));
        QVERIFY(submit->isEnabled());
    }

    void remote_login_carries_session_and_reports_errors() {
        QHttpServer http;
        auto* tcp = new QTcpServer(&http);
        int status = 200;
        QByteArray body = R"({"ok":true,"token":"test-session-token","user":{"_id":"65d000000000000000000001","email":"alice@example.invalid"}})";
        QByteArray business_auth;
        QByteArray logout_auth;
        http.route("/auth/login", QHttpServerRequest::Method::Post, [&]() {
            return QHttpServerResponse("application/json", body, static_cast<QHttpServerResponder::StatusCode>(status));
        });
        http.route("/business/list", QHttpServerRequest::Method::Get, [&](const QHttpServerRequest& request) {
            business_auth = request.value("Authorization");
            return QHttpServerResponse(QJsonObject{});
        });
        http.route("/auth/logout", QHttpServerRequest::Method::Post, [&](const QHttpServerRequest& request) {
            logout_auth = request.value("Authorization");
            return QHttpServerResponse(QJsonObject{{"ok", true}});
        });
        QVERIFY(tcp->listen(QHostAddress::LocalHost, 0));
        QVERIFY(http.bind(tcp));
        Application::Accounts::FrontendAccountSession account;
        ApiClient api(QUrl(QString("http://127.0.0.1:%1").arg(tcp->serverPort())), &account);
        QSignalSpy success(&api, &ApiClient::login_succeeded);
        QSignalSpy failure(&api, &ApiClient::login_failed);
        api.do_login("alice@example.invalid", "test-password", false);
        QTRY_COMPARE(success.count(), 1);
        QVERIFY(account.is_logged_in());
        QCOMPARE(account.getAccount()->getMongoUserID(), std::string("65d000000000000000000001"));
        QVERIFY(account.getAccount()->getPassword().empty());
        api.get_business_list();
        QTRY_COMPARE(business_auth, QByteArray("Bearer test-session-token"));
        api.clear_session();
        QVERIFY(!account.is_logged_in());
        QTRY_COMPARE(logout_auth, QByteArray("Bearer test-session-token"));

        status = 401;
        body = R"({"error":"Invalid email or password"})";
        api.do_login("alice@example.invalid", "incorrect", false);
        QTRY_COMPARE(failure.count(), 1);
        QVERIFY(failure.first().at(1).toBool());
        QCOMPARE(failure.takeFirst().at(0).toString(), QString("Invalid email or password"));
        status = 503;
        body = R"({"error":"The server could not connect to the database."})";
        api.do_login("alice@example.invalid", "test-password", false);
        QTRY_COMPARE(failure.count(), 1);
        QVERIFY(!failure.first().at(1).toBool());
        QCOMPARE(failure.takeFirst().at(0).toString(), QString("The server could not connect to the database."));
        status = 200;
        body = R"({"ok":true})";
        api.do_login("alice@example.invalid", "test-password", false);
        QTRY_COMPARE(failure.count(), 1);
        QVERIFY(failure.takeFirst().at(0).toString().contains("invalid sign-in response"));
        QCOMPARE(success.count(), 1);
        QVERIFY(!account.is_logged_in());
    }

    void initTestCase() {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_directory_.path());
#ifdef Q_OS_WIN
        QFontDatabase::addApplicationFont(qEnvironmentVariable("WINDIR") + "/Fonts/segoeui.ttf");
        QFontDatabase::addApplicationFont(qEnvironmentVariable("WINDIR") + "/Fonts/segoeuib.ttf");
#endif
        QFile stylesheet(":/styles/UI/Global.qss");
        QVERIFY(stylesheet.open(QIODevice::ReadOnly));
        const auto qss = QString::fromUtf8(stylesheet.readAll());
        QVERIFY(!qss.isEmpty());
        qApp->setStyleSheet(qss);
        QVERIFY(!QPixmap(":/icons/invoice_icon.png").isNull());
        QVERIFY(!QPixmap(":/icons/caret-down.xpm").isNull());
        QVERIFY(!QPixmap(":/icons/check.xpm").isNull());
    }

    void demo_invoice_reuses_forms_and_exports_through_service() {
        RecordingServer server;
        QVERIFY(server.start());
        QSignalSpy connections(server.tcp, &QTcpServer::newConnection);
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.resize(800, 800);
        window.show();
        auto* stack = window.findChild<QStackedWidget*>();
        window.login_page()->findChild<QPushButton*>("offline_invoice_button")->click();
        QTRY_VERIFY(api.demo_ready());
        QVERIFY(api.is_offline());
        QVERIFY(!account.is_logged_in());
        QCOMPARE(stack->currentWidget(), window.business_settings_page());
        QVERIFY(window.findChild<QWidget*>("offline_banner")->isVisible());
        QVERIFY(button(*window.dashboard_page(), "Account settings")->isHidden());
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save("offline-business-ui.png"));

        const auto fill = [](App::Views::ManagementForm* form, const QMap<QString, QString>& values) {
            for (auto* field : form->findChildren<QLineEdit*>()) {
                if (values.contains(field->placeholderText()))
                    field->setText(values.value(field->placeholderText()));
            }
            form->findChild<QPushButton*>("register_button_")->click();
        };
        const QMap<QString, QString> address{{"Country", "Australia"}, {"State or province", "NSW"},
            {"City", "Sydney"}, {"Street address", "10 Demo Street"}, {"Postcode", "2000"}};
        auto business = address;
        business.insert("ABN", "12345678901");
        business.insert("ACN", "123456789");
        business.insert("Business name", "Demo business");
        business.insert("Business phone", "0212345678");
        fill(window.business_settings_page(), business);
        QCOMPARE(stack->currentWidget(), window.dashboard_page());
        QVERIFY(window.dashboard_page()->has_business());
        QCoreApplication::processEvents();
        QVERIFY(window.findChild<QWidget*>("offline_banner")->isVisible());
        QVERIFY(window.findChild<QPushButton*>("exit_offline_button")->isVisible());
        QVERIFY(window.grab().save("offline-dashboard-ui.png"));
        controller.page_navigation(Page::AccountSettings);
        QCOMPARE(stack->currentWidget(), window.dashboard_page());
        controller.page_navigation(Page::NewClient);
        auto client = address;
        client.insert("Name", "Demo client");
        client.insert("Phone", "0212345678");
        client.insert("Email", "demo@example.com");
        fill(window.client_page(), client);
        QCOMPARE(stack->currentWidget(), window.dashboard_page());
        controller.page_navigation(Page::StockSettings);
        fill(window.stock_settings_page(), {{"Name", "Demo service"}, {"Quantity", "10"}, {"Price", "25"},
            {"Margin", "0"}, {"Keywords", "demo"}, {"Unit", "hour"}});
        QCOMPARE(stack->currentWidget(), window.dashboard_page());

        QSignalSpy records(&api, &ApiClient::business_items_received);
        api.get_business_items();
        const auto items = qvariant_cast<QJsonDocument>(records.last().at(0)).object();
        QCOMPARE(items.value("clients").toArray().size(), 1);
        QVERIFY(items.value("clients").toArray().first().toObject().value("Address").toString().contains("10 Demo Street"));
        QCOMPARE(items.value("stocks").toArray().size(), 1);
        QCOMPARE(items.value("stocks").toArray().first().toObject().value("Price").toDouble(), 25.0);
        controller.page_navigation(Page::NewInvoice);
        auto* details = window.new_invoice_page();
        auto* clients = details->findChild<QComboBox*>("invoice_client");
        QCOMPARE(clients->count(), 2);
        clients->setCurrentIndex(1);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        details->findChild<QLineEdit*>("invoice_number")->setText("DEMO-001");
        details->findChild<QLineEdit*>("invoice_file_name")->setText("demo invoice");
        details->findChild<QLineEdit*>("invoice_file_dir")->setText(output.path());
        details->findChild<QPushButton*>("invoice_next")->click();
        QCOMPARE(stack->currentWidget(), window.new_invoice_stock_page());
        auto* stock = window.new_invoice_stock_page();
        QCOMPARE(stock->findChild<QComboBox*>("invoice_saved_stock")->count(), 1);
        stock->findChild<QLineEdit*>("invoice_new_stock_name")->setText("New demo item");
        qobject_cast<QLineEdit*>(stock->invoice_body_form_fields.value("quantity"))->setText("2");
        qobject_cast<QLineEdit*>(stock->invoice_body_form_fields.value("price"))->setText("15.50");
        stock->findChild<QPushButton*>("invoice_add_item")->click();
        QCOMPARE(stock->stock_items.size(), 1);
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        QPushButton* finish = nullptr;
        for (auto* candidate : stock->findChildren<QPushButton*>())
            if (candidate->text() == "Finish invoice") finish = candidate;
        QVERIFY(finish);
        finish->click();
        QTRY_COMPARE(pdf.count(), 1);
        QFile file(output.filePath("demo_invoice.pdf"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.read(5), QByteArray("%PDF-"));
        QVERIFY(stock->findChild<QLabel*>("invoice_stock_status")->text().contains("PDF saved"));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save("offline-invoice-ui.png"));
        controller.page_navigation(Page::Dashboard);
        window.dashboard_page()->findChild<QPushButton*>("browse_invoices_button")->click();
        QCOMPARE(stack->currentWidget(), window.invoices_page());
        auto* history = window.invoices_page()->findChild<QTableWidget*>("invoice_records");
        QCOMPARE(history->rowCount(), 1);
        history->selectRow(0);
        window.invoices_page()->findChild<QPushButton*>("invoice_payment")->click();
        QCOMPARE(history->item(0, 5)->text(), "Paid");
        QSignalSpy exports(&api, &ApiClient::invoice_exported);
        QSignalSpy invoices(&api, &ApiClient::invoices_received);
        api.get_invoices();
        const auto id = qvariant_cast<QJsonDocument>(invoices.last().first()).object().value("invoices").toArray().first().toObject().value("_id").toString();
        api.export_saved_invoice(id, output.filePath("archived.pdf"));
        QTRY_COMPARE(exports.count(), 1);
        QVERIFY(QFile::exists(output.filePath("archived.pdf")));
        QTest::qWait(100);
        QCOMPARE(server.pdf_requests, 2);
        QVERIFY(server.saves.isEmpty());
        QVERIFY(server.invoices.isEmpty());

        window.findChild<QPushButton*>("exit_offline_button")->click();
        QVERIFY(!api.is_offline());
        QCOMPARE(stack->currentWidget(), window.landing_page());
        QVERIFY(window.findChild<QWidget*>("offline_banner")->isHidden());
        QVERIFY(!window.dashboard_page()->has_business());
        QVERIFY(stock->stock_items.isEmpty());
        QVERIFY(details->findChild<QLineEdit*>("invoice_number")->text().isEmpty());
        window.landing_page()->findChild<QPushButton*>("offline_invoice_button")->click();
        QTRY_VERIFY(api.demo_ready());
        QVERIFY(!window.dashboard_page()->has_business());
        api.get_business_items();
        const auto empty = qvariant_cast<QJsonDocument>(records.last().at(0)).object();
        QVERIFY(empty.value("clients").toArray().isEmpty());
        QVERIFY(empty.value("stocks").toArray().isEmpty());
    }

    void offline_api_blocks_accounts_and_online_records_and_handles_pdf_failure() {
        RecordingServer server;
        QVERIFY(server.start());
        QSignalSpy connections(server.tcp, &QTcpServer::newConnection);
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy saved(&api, &ApiClient::resource_saved);
        QSignalSpy failed(&api, &ApiClient::resource_save_failed);
        QSignalSpy signup(&api, &ApiClient::signup_failed);
        QSignalSpy login(&api, &ApiClient::login_failed);
        QSignalSpy invoice_error(&api, &ApiClient::invoice_failed);
        QSignalSpy pdf_error(&api, &ApiClient::pdf_failed);
        QSignalSpy pdf(&api, &ApiClient::pdf_generated);
        api.do_login("demo@example.com", "password", false);
        api.do_signup(QJsonDocument(QJsonObject{}));
        api.save_resource("account", QJsonDocument(QJsonObject{}));
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Cannot attach to online business"}}));
        api.invoice_details(QJsonDocument(QJsonObject{{"ClientID", "65b000000000000000000001"}}));
        QCOMPARE(login.count(), 1);
        QCOMPARE(signup.count(), 1);
        QCOMPARE(failed.count(), 2);
        QCOMPARE(invoice_error.count(), 1);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Demo"}}));
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.get_business_list();
        const auto business_list = qvariant_cast<QJsonDocument>(businesses.last().at(0)).object();
        const auto business = business_list.begin().value().toObject();
        api.business_selected(business);
        api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Demo client"}}));
        QSignalSpy records(&api, &ApiClient::business_items_received);
        api.get_business_items();
        const auto client = qvariant_cast<QJsonDocument>(records.last().at(0)).object().value("clients").toArray().first().toObject();
        QTemporaryDir output;
        QVERIFY(output.isValid());
        QJsonObject details{{"ClientID", client.value("_id")}, {"invoice_number", "001"},
            {"file_name", "../escape"}, {"file_dir", output.path()}};
        api.invoice_details(QJsonDocument(details));
        QCOMPARE(invoice_error.count(), 2);
        details["file_name"] = "invoice";
        api.invoice_details(QJsonDocument(details));
        api.stock_list(QJsonDocument(QJsonArray{}));
        QCOMPARE(pdf_error.count(), 1);
        // Make the destination unwritable as a file, without changing folder permissions.
        QVERIFY(QDir().mkdir(output.filePath("invoice.pdf")));
        const QJsonDocument stock(QJsonArray{QJsonObject{{"Name", "Demo"}, {"Quantity", 1}, {"Price", 10}}});
        api.stock_list(stock);
        QTRY_COMPARE(pdf_error.count(), 2);
        QVERIFY(pdf.isEmpty());
        QVERIFY(QDir().rmdir(output.filePath("invoice.pdf")));
        api.stock_list(stock);
        QTRY_COMPARE(pdf.count(), 1);
        QSignalSpy stock_saved(&api, &ApiClient::invoice_stock_saved);
        api.save_invoice_stock(QJsonDocument(QJsonObject{{"Name", "Demo stock"}, {"Quantity", 2},
            {"Price", 12.5}, {"StockOnHand", 8}, {"Margin", 0}, {"Unit", "each"}}), 7);
        QCOMPARE(stock_saved.count(), 1);
        QCOMPARE(stock_saved.first().at(1).toULongLong(), quint64(7));
        api.business_selected(QJsonObject{});
        api.stock_list(stock);
        QCOMPARE(pdf_error.count(), 3);
        api.get_stock_list();
        QTest::qWait(100);
        QCOMPARE(server.pdf_requests, 2);
        api.set_offline(false);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.save_resource("client", QJsonDocument(QJsonObject{{"Name", "Online again"}}));
        QTRY_COMPARE(server.saves.size(), 1);
    }

    void window_shows_only_current_page_and_updates_account_menu() {
        TestAccountManager account;
        App::Views::MainWindow window(account);
        window.resize(800, 800);
        window.show();
        QCoreApplication::processEvents();
        auto* stack = window.findChild<QStackedWidget*>();
        QVERIFY(stack);
        QVERIFY(stack->indexOf(window.landing_page()) >= 0);
        QCOMPARE(stack->currentWidget(), window.login_page());
        QVERIFY(window.landing_page()->isHidden());
        QVERIFY(window.login_page()->layout());
        QVERIFY(window.login_page()->width() >= 700);
        QVERIFY(window.grab().save("login-packaged-style.png"));

        account.logged_in = true;
        window.dashboard_page()->populate_business_list(business_list());
        window.show_page(window.dashboard_page());
        QCoreApplication::processEvents();
        QVERIFY(window.login_page()->isHidden());
        QVERIFY(window.landing_page()->isHidden());
        QCOMPARE(stack->currentWidget(), window.dashboard_page());
        auto* title = window.dashboard_page()->findChild<QLabel*>("titleLabel");
        QVERIFY(title);
        QCOMPARE(title->font().pixelSize(), 30);
        window.dashboard_page()->findChild<QComboBox*>("business_selector")->setCurrentIndex(1);
        QTest::qWait(30);
        window.repaint();
        QVERIFY(window.grab().save("dashboard-packaged-style.png"));

        auto* menu = window.menuBar()->actions().at(0)->menu();
        QVERIFY(menu);
        QVERIFY(!menu->actions().at(0)->isVisible());
        QVERIFY(menu->actions().at(1)->isVisible());
        menu->actions().at(1)->trigger();
        QCoreApplication::processEvents();
        QVERIFY(!account.logged_in);
        QCOMPARE(stack->currentWidget(), window.landing_page());
        QVERIFY(window.dashboard_page()->isHidden());
        QVERIFY(menu->actions().at(0)->isVisible());
        QVERIFY(!menu->actions().at(1)->isVisible());
    }

    void invoice_terms_save_clear_validate_and_switch_business() {
        RecordingServer server; QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.set_offline(true);
        QTRY_VERIFY(api.demo_ready());
        QSignalSpy businesses(&api, &ApiClient::business_list_received);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Terms business"}}));
        api.get_business_list();
        auto records = qvariant_cast<QJsonDocument>(businesses.last().first()).object();
        auto business = records.begin().value().toObject();
        const auto id = business.value("_id").toString();
        App::Views::DefaultInvoiceSettings settings;
        settings.set_business(business, true);
        auto* terms = settings.findChild<QPlainTextEdit*>("default_invoice_terms");
        QVERIFY(terms);
        QVERIFY(terms->toPlainText().isEmpty());
        const QString text = "Payment within 14 days.\nPlease quote your invoice number.";
        terms->setPlainText(text);
        connect(&settings, &App::Views::DefaultInvoiceSettings::save_requested, &api, &ApiClient::save_invoice_settings);
        connect(&api, &ApiClient::invoice_settings_saved, &settings, &App::Views::DefaultInvoiceSettings::save_succeeded);
        QSignalSpy saved(&api, &ApiClient::invoice_settings_saved);
        QSignalSpy failed(&api, &ApiClient::invoice_settings_failed);
        auto* save = settings.findChild<QPushButton*>("save_invoice_defaults");
        save->click();
        QCOMPARE(saved.count(), 1);
        business = qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject();
        QCOMPARE(business.value("InvoiceTerms").toString(), text);
        settings.set_business(QJsonObject{{"_id", "other-business"}}, true);
        QVERIFY(terms->toPlainText().isEmpty());
        settings.set_business(business, true);
        QCOMPARE(terms->toPlainText(), text);
        settings.resize(850, 700);
        settings.show();
        QTest::qWait(30);
        QVERIFY(settings.grab().save("business-invoice-terms.png"));
        terms->setPlainText(QString(4001, 'x'));
        save->click();
        QCOMPARE(saved.count(), 1);
        QVERIFY(terms->isEnabled());
        QVERIFY(settings.findChild<QLabel*>("invoice_defaults_status")->text().contains("4,000"));
        for (const auto& invalid : {QJsonValue(123), QJsonValue(QString(4001, 'x')), QJsonValue(QJsonValue::Null)})
            api.save_invoice_settings({{"BusinessID", id}, {"InvoicePrefix", "INV-"}, {"InvoiceTerms", invalid}});
        QCOMPARE(failed.count(), 3);
        api.save_invoice_settings({{"BusinessID", id}, {"InvoicePrefix", "JOB-"}});
        business = qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject();
        QCOMPARE(business.value("InvoiceTerms").toString(), text);
        terms->clear();
        save->click();
        business = qvariant_cast<QJsonDocument>(businesses.last().first()).object().value(id).toObject();
        QCOMPARE(business.value("InvoiceTerms").toString(), QString{});
        terms->setPlainText(text);
        settings.save_failed("Try again");
        QCOMPARE(terms->toPlainText(), text);
        QVERIFY(terms->isEnabled());
        settings.reset_form();
        QVERIFY(terms->toPlainText().isEmpty());
    }

    void business_invoice_defaults_persist_and_apply() {
        const QJsonObject business{{"_id", "defaults-test-business"}, {"BusinessName", "Example business"}, {"InvoicePrefix", "JOB-"}};
        App::Views::DefaultInvoiceSettings settings;
        settings.set_business(business);
        settings.resize(850, 650); settings.show();
        QVERIFY(settings.grab().save("business-invoice-settings.png"));
        QCOMPARE(settings.invoice_prefix(), "JOB-");
        settings.findChild<QLineEdit*>("default_invoice_file_out_path")->setText(settings_directory_.path());
        settings.findChild<QLineEdit*>("default_invoice_prefix")->clear();
        QSignalSpy requests(&settings, &App::Views::DefaultInvoiceSettings::save_requested);
        settings.findChild<QPushButton*>("save_invoice_defaults")->click();
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.first().first().toJsonObject().value("InvoicePrefix").toString(), "");
        settings.save_succeeded();
        settings.reset_form();
        App::Views::DefaultInvoiceSettings reopened;
        reopened.set_business(QJsonObject{{"_id", "defaults-test-business"}, {"InvoicePrefix", ""}});
        QCOMPARE(reopened.invoice_prefix(), "");
        QCOMPARE(reopened.file_out_path(), settings_directory_.path());
        App::Views::InvoiceDetailsInput invoice;
        invoice.prepare_invoice(reopened.invoice_prefix(), reopened.file_out_path());
        QCOMPARE(invoice.findChild<QLineEdit*>("invoice_file_dir")->text(), settings_directory_.path());
        QCOMPARE(invoice.findChild<QLineEdit*>("invoice_prefix")->text(), "");
        QVERIFY(invoice.findChild<QLineEdit*>("invoice_number")->isReadOnly());
        invoice.number_assigned("000001");
        QCOMPARE(invoice.findChild<QLineEdit*>("invoice_file_name")->text(), "000001");
        invoice.prepare_invoice("", reopened.file_out_path());
        invoice.number_assigned("000002");
        QCOMPARE(invoice.findChild<QLineEdit*>("invoice_file_name")->text(), "000002");
        reopened.set_business(QJsonObject{{"_id", "different-business"}});
        QCOMPARE(reopened.invoice_prefix(), "INV-");
        QVERIFY(reopened.file_out_path().isEmpty());
    }

    void stock_unit_label_is_required() {
        const auto definition = Domain::Records::RecordDefinition::for_resource("stock");
        App::Views::ManagementForm form(definition);
        for (auto* label : form.findChildren<QLabel*>("form_label")) {
            if (label->buddy() &&
                label->buddy()->objectName() == "form_input" &&
                qobject_cast<QLineEdit*>(label->buddy())->placeholderText() == "Unit") {
                QCOMPARE(label->accessibleName(), QString("Unit (required)"));
                QVERIFY(label->property("required").toBool());
                QVERIFY(label->text().contains("color:#b42318"));
                QVERIFY(label->text().contains('*'));
                return;
            }
        }
        QFAIL("Unit label not found");
    }

    void forms_save_add_another_failure_and_country_percentage() {
        App::Views::ManagementForm stock(Domain::Records::RecordDefinition::for_resource("stock"));
        stock.show();
        auto field = [&stock](const QString& name) {
            for (auto* edit : stock.findChildren<QLineEdit*>("form_input"))
                if (edit->placeholderText() == name) return edit;
            return static_cast<QLineEdit*>(nullptr);
        };
        field("Name")->setText("Widget");
        field("Price")->setText("10");
        field("Margin")->setText("25");
        field("Unit")->setText("each");
        QSignalSpy submissions(&stock, &App::Views::ManagementForm::submit_resource);
        QSignalSpy navigation(&stock, &App::Views::ManagementForm::navigate_to);
        stock.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(submissions.count(), 1);
        QCOMPARE(qvariant_cast<QJsonDocument>(submissions.first().at(1)).object().value("Margin").toDouble(), 0.25);
        QVERIFY(stock.saving());
        QVERIFY(navigation.isEmpty());
        stock.save_failed("Please retry");
        QCOMPARE(field("Name")->text(), "Widget");
        stock.findChild<QPushButton*>("save_add_new")->click();
        stock.save_succeeded();
        QVERIFY(navigation.isEmpty());
        QVERIFY(field("Name")->text().isEmpty());
        stock.hide(); stock.show();
        for (auto* label : stock.findChildren<QLabel*>()) QVERIFY(!label->text().contains("Saved."));
        field("Name")->setText("Widget 2");
        field("Price")->setText("5");
        field("Unit")->setText("each");
        stock.findChild<QPushButton*>("register_button_")->click();
        stock.save_succeeded();
        QCOMPARE(navigation.count(), 1);
        App::Views::ManagementForm client("Client", "client", {"Name", "Country"});
        auto* country = client.findChild<QComboBox*>("customer_billing_country_combo");
        QVERIFY(country); QVERIFY(country->isEditable()); QVERIFY(country->count() > 150);
        country->setCurrentIndex(country->findText("Australia"));
        client.findChild<QLineEdit*>("form_input")->setText("Customer");
        QSignalSpy data(&client, &App::Views::ManagementForm::submit_resource);
        client.findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(qvariant_cast<QJsonDocument>(data.first().at(1)).object().value("Address").toString(), "Australia");
    }

    void final_screen_reviews_customer_currency_and_resets_adjustment() {
        App::Views::NewInvoiceStock page;
        page.resize(640, 640);
        page.show();
        page.business_selected({{"_id", "example-business"}, {"BaseCurrency", "AUD"}});
        page.client_selected({{"_id", "example-client"}, {"InvoiceCurrency", "USD"}});
        page.stock_items = QJsonArray{QJsonObject{{"Name", "Synthetic service"}, {"Price", 10}, {"Quantity", 1}}};
        auto* amount = page.findChild<QDoubleSpinBox*>("invoice_adjustment_amount");
        auto* finish = page.findChild<QPushButton*>("invoice_finish");
        auto* review = page.findChild<QLabel*>("invoice_payable_review");
        QVERIFY(amount && finish && review);
        QCOMPARE(amount->prefix(), "USD ");
        amount->setValue(1.25);
        QSignalSpy request(&page, &App::Views::NewInvoiceStock::review_requested);
        QSignalSpy issue(&page, &App::Views::NewInvoiceStock::add_item_list_to_invoice);
        finish->click();
        QCOMPARE(request.size(), 1);
        QCOMPARE(issue.size(), 0);
        QCOMPARE(request.first().at(1).toJsonObject().value("Cents").toString(), "125");
        page.set_review({{"ReviewID","test-review"},{"BaseCurrency","AUD"},{"Currency","USD"},
            {"SubtotalCents","535"},{"GstCents","0"},{"TotalCents","535"},{"AmountDueCents","535"},
            {"BaseTotalEquivalentCents","810"},{"Rate","0.6604"},{"RateDate","2026-12-04"},{"RateSource","RBA fixture"}});
        QVERIFY(review->text().contains("Your customer will be invoiced in USD"));
        QVERIFY(review->text().contains("Amount due: USD 5.35"));
        QCOMPARE(finish->text(), "Issue invoice");
        finish->click();
        QCOMPARE(issue.size(), 1);
        page.reset_invoice();
        QCOMPARE(amount->value(), 0.0);
        QVERIFY(review->text().isEmpty());
        page.client_selected({{"_id","local"}});
        QCOMPARE(amount->prefix(), "AUD ");
    }

    void invoice_register_csv_preserves_recorded_values() {
        App::Views::InvoicesPage page;
        QTemporaryDir folder;
        const auto path = folder.filePath("register.csv");
        page.save_register(path, {QJsonObject{{"DateCreated", "2026-06-30"}, {"InvoiceNumber", "INV,001"},
            {"Paid", false}, {"Subtotal", 10.5}, {"GST", 0}, {"Total", 10.5}, {"Currency", "USD"}},
            QJsonObject{{"DateCreated", "2026-06-30"}, {"InvoiceNumber", "A1"}, {"Paid", false}, {"Currency", "AUD"}},
            QJsonObject{{"DateCreated", "2026-07-01"}, {"InvoiceNumber", "INV-002"}, {"Paid", true}}});
        QFile csv(path);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        QCOMPARE(csv.readAll(), QByteArray("Issue date,Invoice number,Payment status,Recorded subtotal,Recorded GST,Recorded total,Currency\r\n"
            "2026-06-30,\"INV,001\",Unpaid,10.50,0.00,10.50,USD\r\n"
            "2026-06-30,\"A1\",Unpaid,Unrecorded,Unrecorded,Unrecorded,AUD\r\n"
            "2026-07-01,\"INV-002\",Paid,Unrecorded,Unrecorded,Unrecorded,Unrecorded\r\n"));
    }

    void invoice_history_client_sort_requests_first_page_and_preserves_selection() {
        App::Views::InvoicesPage page;
        page.business_selected({{"_id", "business"}});
        auto* sort = page.findChild<QComboBox*>("invoice_sort");
        auto* table = page.findChild<QTableWidget*>("invoice_records");
        auto* next = page.findChild<QPushButton*>("invoice_next_page");
        auto* payment = page.findChild<QPushButton*>("invoice_payment");
        QVERIFY(sort && table && next && payment);
        const QJsonObject zeta{{"_id", "z"}, {"InvoiceNumber", "INV-Z"}, {"ClientName", "Zeta"}, {"Paid", false}};
        const QJsonObject alpha{{"_id", "a"}, {"InvoiceNumber", "INV-A"}, {"ClientName", "Alpha"}, {"Paid", false}};
        const auto show = [&](int offset, QJsonArray invoices, const QString& order) {
            page.populate_invoices(QJsonDocument(QJsonObject{{"BusinessID", "business"}, {"offset", offset},
                {"has_more", true}, {"invoices", invoices}, {"sort", order}}));
        };
        show(50, {zeta, alpha}, {});
        table->selectRow(0);
        QSignalSpy requested(&page, &App::Views::InvoicesPage::invoices_requested);
        sort->setCurrentIndex(1);
        QCOMPARE(requested.count(), 1);
        QCOMPARE(requested.first().at(0).toInt(), 0);
        QCOMPARE(requested.first().at(1).toString(), "client_asc");
        show(0, {alpha, zeta}, QStringLiteral("client_asc"));
        QCOMPARE(table->item(0, 1)->text(), "Alpha");
        QCOMPARE(table->selectionModel()->selectedRows().first().row(), 1);
        next->click();
        QCOMPARE(requested.last().at(0).toInt(), 50);
        QCOMPARE(requested.last().at(1).toString(), "client_asc");
        show(50, {alpha, zeta}, QStringLiteral("client_asc"));
        QSignalSpy changes(&page, &App::Views::InvoicesPage::payment_requested);
        payment->click();
        QCOMPARE(changes.count(), 1);
        QCOMPARE(changes.first().at(0).toString(), "z");
        page.payment_updated(QStringLiteral("z"), true);
        sort->setCurrentIndex(2);
        QCOMPARE(requested.last().at(0).toInt(), 0);
        QCOMPARE(requested.last().at(1).toString(), "client_desc");
        page.set_error(QStringLiteral("Could not load invoices."));
        QCOMPARE(sort->currentIndex(), 1);
        QCOMPARE(table->item(0, 1)->text(), "Alpha");
    }

    void invoice_history_payment_overdue_and_wait_controls() {
        App::Views::InvoicesPage page;
        page.business_selected({{"_id", "business"}});
        QJsonArray invoices;
        for (int index = 0; index < 4; ++index)
            invoices.append(QJsonObject{{"_id", QString::number(index)}, {"InvoiceNumber", QString("INV-%1").arg(index)},
                {"ClientName", "Customer"}, {"DateCreated", QDate::currentDate().addDays(-10).toString(Qt::ISODate)},
                {"DateDue", index == 3 ? "" : QDate::currentDate().addDays(index == 2 ? 0 : -1).toString(Qt::ISODate)},
                {"Paid", index == 1}, {"Total", 25}});
        page.populate_invoices(QJsonDocument(QJsonObject{{"BusinessID", "business"}, {"invoices", invoices}, {"offset", 0}, {"has_more", false}}));
        auto* table = page.findChild<QTableWidget*>("invoice_records");
        auto* payment = page.findChild<QPushButton*>("invoice_payment");
        auto* export_pdf = page.findChild<QPushButton*>("invoice_export");
        auto* reminder = page.findChild<QPushButton*>("invoice_reminder");
        QVERIFY(table && payment && export_pdf && reminder);
        QVERIFY(!reminder->isEnabled());
        table->selectRow(3);
        reminder->click();
        QVERIFY(QApplication::clipboard()->text().contains("invoice INV-3."));
        QVERIFY(!QApplication::clipboard()->text().contains("due on"));
        table->selectRow(0);
        reminder->click();
        QVERIFY(QApplication::clipboard()->text().contains("Hello Customer,"));
        QVERIFY(QApplication::clipboard()->text().contains("invoice INV-0, which was due on"));
        table->selectRow(1);
        QVERIFY(!reminder->isEnabled());
        table->clearSelection();
        QVERIFY(!payment->isEnabled());
        QVERIFY(!export_pdf->isEnabled());
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(0, 5)->text(), "Unpaid - OVERDUE");
        QCOMPARE(table->item(1, 5)->text(), "Paid");
        QCOMPARE(table->item(2, 5)->text(), "Unpaid"); // Due today is not overdue.
        QCOMPARE(table->item(3, 5)->text(), "Unpaid"); // Missing original date is unknown.
        table->selectRow(0);
        QVERIFY(page.findChild<QLabel*>("invoice_selection")->text().contains("Selected invoice: INV-0"));
        QSignalSpy changes(&page, &App::Views::InvoicesPage::payment_requested);
        payment->click();
        QCOMPARE(changes.count(), 1);
        QCOMPARE(changes.first().at(0).toString(), "0");
        QCOMPARE(changes.first().at(1).toBool(), true);
        QVERIFY(!payment->isEnabled());
        page.payment_updated("0", true);
        QCOMPARE(table->item(0, 5)->text(), "Paid");
        QCOMPARE(payment->text(), "Mark as unpaid");
        page.payment_updated("0", false);
        QCOMPARE(table->item(0, 5)->text(), "Unpaid - OVERDUE");
        QVERIFY(export_pdf->isEnabled());
        page.export_wait(1);
        QVERIFY(!export_pdf->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(export_pdf->isEnabled(), 2500);
        if (const auto preview = qEnvironmentVariable("INVOICE_PDF_PREVIEW_DIR"); !preview.isEmpty()) {
            page.resize(1100, 750); page.show(); QTest::qWait(50);
            page.grab().save(preview + "/invoice-history.png");
        }
        page.business_selected({{"_id", "another"}});
        QCOMPARE(table->rowCount(), 0);
        QVERIFY(!payment->isEnabled());
    }

    void invoice_creation_paid_checkbox_is_submitted_and_reset() {
        App::Views::InvoiceDetailsInput page;
        const auto business = business_list().object().begin().value().toObject();
        page.business_selected(business);
        page.populate_clients(business_items(business.value("_id").toString()));
        page.findChild<QComboBox*>("invoice_client")->setCurrentIndex(1);
        auto* paid = page.findChild<QCheckBox*>("invoice_paid");
        QVERIFY(paid);
        QVERIFY(!paid->isChecked());
        auto* theme = page.findChild<QComboBox*>("invoice_theme");
        auto* accent = page.findChild<QPushButton*>("invoice_accent");
        QVERIFY(theme && accent);
        QCOMPARE(theme->currentText(), "PEECE");
        theme->setCurrentText("Accent");
        QVERIFY(!accent->isHidden());
        theme->setCurrentText("Ledger");
        QVERIFY(accent->isHidden());
        paid->setChecked(true);
        QSignalSpy submitted(&page, &App::Views::InvoiceDetailsInput::set_invoice_details);
        page.findChild<QPushButton*>("invoice_next")->click();
        QCOMPARE(submitted.count(), 1);
        QCOMPARE(qvariant_cast<QJsonDocument>(submitted.first().first()).object().value("invoice_theme").toString(), "Ledger");
        QVERIFY(qvariant_cast<QJsonDocument>(submitted.first().first()).object().value("paid").toBool());
        page.reset_form();
        QVERIFY(!paid->isChecked());
    }

    void offline_archive_preserves_details_and_stock() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "Original business"}, {"PaymentTerms", "14"}}, {});
        const auto client = session.save("client", {{"Name", "Original client"}}, business);
        const auto stock = session.save("stock", {{"Name", "Widget"}, {"Quantity", 5}, {"Price", 10}}, business);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        session.begin_invoice({{"ClientID", client}, {"file_dir", output.path()},
            {"date_created", "2026-01-01"}, {"date_due", "2026-01-15"}, {"paid", true}}, business);
        const QJsonArray lines{QJsonObject{{"_id", stock}, {"Name", "Widget"}, {"Quantity", 2}, {"Price", 10}}};
        session.complete_invoice(lines);
        session.complete_invoice(lines);
        QCOMPARE(session.invoices.size(), 1);
        const auto id = session.invoices.first().toObject().value("_id").toString();
        session.clear_invoice();
        QCOMPARE(session.invoice_list(business).value("invoices").toArray().size(), 1);
        QVERIFY(session.invoice_list("another").value("invoices").toArray().isEmpty());
        session.clients = {}; // An archived invoice is independent of current contacts.
        session.set_invoice_paid(business, id, false);
        const auto record = session.saved_invoice(business, id);
        QVERIFY(!record.value("Paid").toBool());
        QCOMPARE(record.value("Client").toObject().value("Name").toString(), "Original client");
        QCOMPARE(record.value("DateDue").toString(), "2026-01-15");
        QVERIFY(Domain::Invoices::restore(record)->getStockQuantityMap().size() > 0);
        QCOMPARE(session.stocks.first().toObject().value("Quantity").toInt(), 3);
        QVERIFY_EXCEPTION_THROWN(session.saved_invoice("another", id), std::invalid_argument);
    }

    void offline_numbers_stock_decrement_and_retry() {
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "A"}}, {});
        const auto client = session.save("client", {{"Name", "Customer"}}, business);
        const auto stock = session.save("stock", {{"Name", "Widget"}, {"Quantity", 5}, {"Price", 10}}, business);
        QTemporaryDir output;
        QJsonObject details{{"ClientID", client}, {"file_dir", output.path()}, {"invoice_prefix", "JOB-"}};
        session.begin_invoice(details, business);
        QCOMPARE(session.invoice_number(), "JOB-000001");
        const QJsonArray lines{QJsonObject{{"_id", stock}, {"Name", "Widget"}, {"Quantity", 2}, {"Price", 10}}};
        QVERIFY(!session.complete_invoice(lines).isEmpty());
        QCOMPARE(session.stocks.first().toObject().value("Quantity").toInt(), 3);
        session.complete_invoice(lines);
        QCOMPARE(session.stocks.first().toObject().value("Quantity").toInt(), 3);
        details["invoice_prefix"] = "";
        session.begin_invoice(details, business);
        QCOMPARE(session.invoice_number(), "000002");
        const QJsonArray too_many{QJsonObject{{"_id", stock}, {"Name", "Widget"}, {"Quantity", 4}, {"Price", 10}}};
        QVERIFY_EXCEPTION_THROWN(session.complete_invoice(too_many), std::runtime_error);
        QCOMPARE(session.stocks.first().toObject().value("Quantity").toInt(), 3);
    }

    void offline_stock_shortage_choices_data() {
        QTest::addColumn<QString>("policy");
        QTest::addColumn<int>("balance");
        QTest::newRow("zero") << QString("zero") << 0;
        QTest::newRow("negative") << QString("negative") << -3;
    }

    void offline_stock_shortage_choices() {
        QFETCH(QString, policy);
        QFETCH(int, balance);
        Application::Invoices::OfflineInvoiceSession session;
        const auto business = session.save("business", {{"Business name", "A"}}, {});
        const auto client = session.save("client", {{"Name", "Customer"}}, business);
        const auto stock = session.save("stock", {{"Name", "Widget"}, {"Quantity", 5}, {"Price", 10}}, business);
        const auto other = session.save("stock", {{"Name", "Other"}, {"Quantity", 10}, {"Price", 1}}, business);
        QTemporaryDir output;
        QVERIFY(output.isValid());
        const QJsonObject details{{"ClientID", client}, {"file_dir", output.path()}};
        session.begin_invoice(details, business);
        const auto before = session.stocks;
        const QJsonObject line{{"_id", stock}, {"Name", "Widget"}, {"Quantity", 4}, {"Price", 10}};
        const QJsonArray lines{line, line, QJsonObject{{"_id", other}, {"Name", "Other"}, {"Quantity", 2}, {"Price", 1}}};
        bool rejected = false;
        try {
            session.complete_invoice(lines);
        } catch (const Domain::Stock::StockShortage& error) {
            rejected = true;
            QCOMPARE(error.items.size(), 1);
            const auto item = error.items.first().toObject();
            QCOMPARE(item.value("_id").toString(), stock);
            QCOMPARE(item.value("Available").toInt(), 5);
            QCOMPARE(item.value("Requested").toInt(), 8);
        }
        QVERIFY(rejected);
        QCOMPARE(session.stocks, before);
        QVERIFY(QDir(output.path()).entryList({"*.pdf"}, QDir::Files).isEmpty());
        QVERIFY_EXCEPTION_THROWN(session.complete_invoice(lines, "invalid"), std::invalid_argument);
        QCOMPARE(session.stocks, before);
        const auto path = session.complete_invoice(lines, policy);
        QVERIFY(!path.isEmpty());
        QCOMPARE(session.stocks.at(0).toObject().value("Quantity").toInt(), balance);
        QCOMPARE(session.stocks.at(1).toObject().value("Quantity").toInt(), 8);
        const auto completed = session.stocks;
        session.complete_invoice(lines, policy);
        session.complete_invoice(lines); // A retry does not need to reconfirm completed stock changes.
        QCOMPARE(session.stocks, completed);
        QVERIFY_EXCEPTION_THROWN(session.complete_invoice(QJsonArray{line}, policy), std::runtime_error);
        QCOMPARE(session.stocks, completed);
        session.begin_invoice(details, business);
        QVERIFY_EXCEPTION_THROWN(session.complete_invoice(QJsonArray{line}), Domain::Stock::StockShortage);
        QCOMPARE(session.stocks, completed);
        session.complete_invoice(QJsonArray{line}, "negative");
        QCOMPARE(session.stocks.at(0).toObject().value("Quantity").toInt(), balance - 4);
    }

    void dashboard_requires_selection_and_preserves_it_on_refresh() {
        Dashboard dashboard;
        auto* selector = dashboard.findChild<QComboBox*>("business_selector");
        QVERIFY(selector);
        QVERIFY(!dashboard.has_business());
        QVERIFY(!selector->isEnabled());
        QVERIFY(!button(dashboard, "Create stock item")->isEnabled());
        QVERIFY(button(dashboard, "Configure business")->isEnabled());
        QVERIFY(button(dashboard, "Account settings")->isEnabled());

        QSignalSpy chosen(&dashboard, &Dashboard::business_chosen);
        dashboard.populate_business_list(business_list());
        QVERIFY(selector->isEnabled());
        QVERIFY(!dashboard.has_business());
        selector->setCurrentIndex(2);
        QCOMPARE(chosen.last().at(0).toJsonObject().value("_id").toString(), "65a000000000000000000002");
        QVERIFY(button(dashboard, "Create stock item")->isEnabled());
        QVERIFY(button(dashboard, "Create new customer")->isEnabled());
        QVERIFY(button(dashboard, "Create new invoice")->isEnabled());

        dashboard.populate_business_list(business_list());
        QCOMPARE(selector->currentData().toJsonObject().value("_id").toString(), "65a000000000000000000002");
        dashboard.resize(720, 420);
        dashboard.show();
        QCoreApplication::processEvents();
        QVERIFY(dashboard.grab().save("dashboard-business-selector.png"));

        dashboard.populate_business_list(QJsonDocument(QJsonObject{}));
        QVERIFY(!dashboard.has_business());
        QVERIFY(chosen.last().at(0).toJsonObject().isEmpty());
        QVERIFY(!button(dashboard, "Create new invoice")->isEnabled());
    }

    void dashboard_shows_business_loading_failure_and_retry() {
        Dashboard dashboard;
        auto* status = dashboard.findChild<QLabel*>("business_loading_status");
        auto* retry = dashboard.findChild<QPushButton*>("retry_businesses_button");
        auto* selector = dashboard.findChild<QComboBox*>("business_selector");
        QVERIFY(status && retry && selector);
        QVERIFY(status->isHidden());
        dashboard.set_loading(true);
        QVERIFY(!status->isHidden());
        QCOMPARE(selector->currentText(), QString("Loading businesses..."));
        dashboard.set_error("Connection timed out");
        QVERIFY(!status->isHidden());
        QVERIFY(status->text().contains("Connection timed out"));
        QVERIFY(!retry->isHidden());
        QVERIFY(!selector->currentText().contains("Create"));
        QSignalSpy requested(&dashboard, &Dashboard::retry_businesses);
        retry->click();
        QCOMPARE(requested.count(), 1);
        dashboard.set_loading(true);
        QVERIFY(retry->isHidden());
        dashboard.populate_business_list(business_list());
        QVERIFY(status->isHidden());
        QVERIFY(retry->isHidden());
        QVERIFY(selector->isEnabled());
    }

    void controls_have_consistent_roles_and_geometry_data() {
        QTest::addColumn<QSize>("window_size");
        QTest::newRow("standard") << QSize(800, 800);
        QTest::newRow("compact") << QSize(640, 640);
        QTest::newRow("desktop") << QSize(1080, 860);
    }

    void controls_have_consistent_roles_and_geometry() {
        QFETCH(QSize, window_size);
        TestAccountManager account;
        App::Views::MainWindow window(account);
        window.resize(window_size);
        window.show();
        const QList<QPair<QString, QWidget*>> pages{
            {"login", window.login_page()}, {"signup", window.signup_page()},
            {"dashboard", window.dashboard_page()}, {"invoice", window.new_invoice_page()},
            {"invoice-items", window.new_invoice_stock_page()}, {"client", window.client_page()},
            {"business", window.business_settings_page()}, {"stock", window.stock_settings_page()},
            {"account", window.account_settings_page()}, {"landing", window.landing_page()},
            {"records", window.items_page()}, {"invoices", window.invoices_page()},
            {"invoice-settings", window.default_invoice_settings_page()},
            {"business-choice", window.business_invoice_choice_page()}};
        for (const auto& [name, page] : pages) {
            window.show_page(page);
            QTest::qWait(30);
            auto* page_scroll = page->findChild<QScrollArea*>("page_scroll");
            QVERIFY(page_scroll);
            QVERIFY2(page_scroll->horizontalScrollBar()->maximum() == 0,
                     qPrintable(name + ": page requires horizontal scrolling"));
            QCOMPARE(page_scroll->verticalScrollBar()->value(), 0);
            auto* card = page->findChild<QWidget*>("page_card");
            if (!card) card = page->findChild<QWidget*>("workspace_content");
            QVERIFY(card);
            QCOMPARE(card->mapTo(page_scroll->widget(), QPoint()).y(), 24);
            int button_height = -1;
            for (auto* button : page->findChildren<QPushButton*>()) {
                QVERIFY2(!button->property("role").toString().isEmpty(), qPrintable(name + ": " + button->text()));
                QVERIFY2(!button->property("controlSize").toString().isEmpty(), qPrintable(name + ": missing button size role"));
                if (!button->isVisible()) continue;
                if (button->property("controlSize") == "link") {
                    QVERIFY(button->height() >= 24 && button->height() <= 36);
                } else if (button->property("controlSize") != "token") {
                    if (button_height < 0) button_height = button->height();
                    QCOMPARE(button->height(), button_height);
                }
                if (auto* scroll = page->findChild<QScrollArea*>(); scroll && scroll->isAncestorOf(button)) {
                    scroll->ensureWidgetVisible(button);
                    QCoreApplication::processEvents();
                    const QRect visible_bounds(button->mapTo(scroll->viewport(), QPoint()), button->size());
                    QVERIFY2(scroll->viewport()->rect().contains(visible_bounds),
                             qPrintable(name + ": unreachable " + button->text()));
                }
                const QRect bounds(button->mapTo(page, QPoint()), button->size());
                QVERIFY2(page->rect().contains(bounds), qPrintable(name + ": clipped " + button->text()));
            }
            if (auto* scroll = page->findChild<QScrollArea*>()) {
                scroll->verticalScrollBar()->setValue(0);
                scroll->horizontalScrollBar()->setValue(0);
            }
            QTest::qWait(30);
            window.repaint();
            QVERIFY(window.grab().save(name + "-" + QTest::currentDataTag() + "-ui.png"));
        }
        auto* dashboard = window.dashboard_page();
        QCOMPARE(button(*dashboard, "Create new invoice")->size(), button(*dashboard, "Create new customer")->size());
        QCOMPARE(button(*dashboard, "Configure business")->size(), button(*dashboard, "Create stock item")->size());
        window.show_page(window.new_invoice_page());
        QCoreApplication::processEvents();
        auto* invoice = window.new_invoice_page();
        const auto height = invoice->findChild<QLineEdit*>("invoice_number")->height();
        QCOMPARE(invoice->findChild<QComboBox*>("invoice_theme")->height(), height);
        QCOMPARE(invoice->findChild<QDateEdit*>("date_created")->height(), height);
        QCOMPARE(invoice->findChild<QPushButton*>("browse_folder_button")->height(), height);
    }

    void resource_saves_follow_dashboard_selection() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        Dashboard dashboard;
        connect(&dashboard, &Dashboard::business_chosen, &api, &ApiClient::business_selected);
        dashboard.populate_business_list(business_list());
        auto* selector = dashboard.findChild<QComboBox*>("business_selector");
        QSignalSpy failed(&api, &ApiClient::resource_save_failed);
        QSignalSpy saved(&api, &ApiClient::resource_saved);
        const QJsonDocument payload(QJsonObject{{"Name", "Example"}, {"BusinessID", "STALE"}});
        api.save_resource("stock", payload);
        QCOMPARE(failed.count(), 1);
        QVERIFY(server.saves.isEmpty());

        selector->setCurrentIndex(1);
        api.save_resource("stock", payload);
        QTRY_COMPARE(saved.count(), 1);
        QCOMPARE(server.saves.last().value("BusinessID").toString(), "65a000000000000000000001");
        selector->setCurrentIndex(2);
        api.save_resource("client", payload);
        QTRY_COMPARE(saved.count(), 2);
        QCOMPARE(server.saves.last().value("BusinessID").toString(), "65a000000000000000000002");
        QCOMPARE(payload.object().value("BusinessID").toString(), "STALE");

        dashboard.populate_business_list(QJsonDocument(QJsonObject{}));
        api.save_resource("client", payload);
        QCOMPARE(failed.count(), 2);
        QCOMPARE(server.saves.count(), 2);
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "New business"}}));
        QTRY_COMPARE(saved.count(), 3);
        QVERIFY(!server.saves.last().contains("BusinessID"));
    }

    void invoices_and_stock_requests_use_session_business() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy failed(&api, &ApiClient::invoice_failed);
        QSignalSpy started(&api, &ApiClient::invoice_started);
        QSignalSpy stock(&api, &ApiClient::stock_list_received);
        api.invoice_details(QJsonDocument(QJsonObject{}));
        QCOMPARE(failed.count(), 1);
        QVERIFY(server.invoices.isEmpty());
        int completed = 0;
        for (const auto& id : {QString("65a000000000000000000001"), QString("65a000000000000000000002")}) {
            api.business_selected(QJsonObject{{"_id", id}});
            api.invoice_details(QJsonDocument(QJsonObject{{"BusinessID", "STALE"}, {"ClientID", "65b000000000000000000001"}}));
            QTRY_VERIFY(!server.invoices.isEmpty() && server.invoices.last().value("BusinessID").toString() == id);
            api.get_stock_list();
            QTRY_VERIFY(!server.stock_businesses.isEmpty() && server.stock_businesses.last() == id);
            // Receipt by the server does not mean the client has handled the reply.
            // Wait before switching businesses, which deliberately discards stale replies.
            ++completed;
            QTRY_COMPARE(started.count(), completed);
            QTRY_COMPARE(stock.count(), completed);
        }
        QTRY_COMPARE(started.count(), 2);
        QTRY_COMPARE(stock.count(), 2);
    }

    void login_clears_previous_business() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy logged_in(&api, &ApiClient::login_succeeded);
        QSignalSpy failed(&api, &ApiClient::resource_save_failed);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.do_login("test@example.com", "test", false);
        QTRY_COMPARE(logged_in.count(), 1);
        api.save_resource("stock", QJsonDocument(QJsonObject{}));
        QCOMPARE(failed.count(), 1);
        QVERIFY(server.saves.isEmpty());
    }

    void new_invoice_discards_previous_stock() {
        App::Views::NewInvoiceStock page;
        const QJsonObject item{{"Name", "Old business stock"}, {"Quantity", 2}, {"Price", 10.0}};
        page.stock_items.append(item);
        emit page.add_item_to_invoice(item);
        page.populate_stock_list(QJsonDocument(QJsonArray{item}));
        page.reset_invoice();
        QVERIFY(page.stock_items.isEmpty());
        QCOMPARE(qobject_cast<QComboBox*>(page.invoice_body_form_fields.value("stock_selector"))->count(), 0);
        for (auto* label : page.findChildren<QLabel*>())
            QVERIFY(label->text() != "Old business stock");
    }

    void dashboard_navigation_clears_both_invoice_steps() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.show();
        auto* dashboard = window.dashboard_page();
        dashboard->populate_business_list(business_list());
        dashboard->findChild<QComboBox*>("business_selector")->setCurrentIndex(1);
        controller.page_navigation(Page::NewInvoice);
        auto* details = window.new_invoice_page();
        auto* clients = details->findChild<QComboBox*>("invoice_client");
        auto* next = details->findChild<QPushButton*>("invoice_next");
        auto* paid = details->findChild<QCheckBox*>("invoice_paid");
        QTRY_COMPARE(clients->count(), 2);
        clients->setCurrentIndex(1);
        QVERIFY(next->isEnabled());
        paid->setChecked(true);
        auto* stock = window.new_invoice_stock_page();
        stock->stock_items = QJsonArray{QJsonObject{{"Name", "Previous item"}, {"Quantity", 1}, {"Price", 2}}};

        controller.page_navigation(Page::Dashboard);

        QCOMPARE(clients->count(), 1);
        QVERIFY(!next->isEnabled());
        QVERIFY(!paid->isChecked());
        QVERIFY(details->findChild<QLineEdit*>("invoice_number")->text().isEmpty());
        QVERIFY(stock->stock_items.isEmpty());

        // Re-entering starts a clean invoice: the previous client is not restored.
        controller.page_navigation(Page::NewInvoice);
        QTRY_COMPARE(clients->count(), 2);
        QCOMPARE(clients->currentIndex(), 0);
        QVERIFY(!next->isEnabled());
    }

    void invoice_clients_populate_and_submit_for_active_business() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.resize(800, 850);
        window.show();
        auto* dashboard = window.dashboard_page();
        dashboard->populate_business_list(business_list());
        auto* businesses = dashboard->findChild<QComboBox*>("business_selector");
        businesses->setCurrentIndex(1);
        controller.page_navigation(Page::Items);
        QTRY_COMPARE(window.items_page()->findChild<QTableWidget*>("client_records")->rowCount(), 1);
        controller.page_navigation(Page::NewInvoice);
        auto* page = window.new_invoice_page();
        auto* title = page->findChild<QLabel*>("new_invoice_title");
        QVERIFY(title);
        QCOMPARE(title->text(), QStringLiteral("New Invoice from Alpha Plumbing"));
        auto* clients = page->findChild<QComboBox*>("invoice_client");
        auto* next = page->findChild<QPushButton*>("invoice_next");
        QTRY_COMPARE(clients->count(), 2);
        QCOMPARE(server.items_businesses.size(), 2); // Refresh inventory and business settings for each new invoice.
        QVERIFY(!next->isEnabled());
        clients->setCurrentIndex(1);
        QVERIFY(next->isEnabled());
        const auto preview = page->findChild<QLabel*>("invoice_client_details")->text();
        QVERIFY(preview.contains("client@example.com"));
        QVERIFY(preview.contains("10 Example Street"));
        QCoreApplication::processEvents();
        QVERIFY(window.grab().save("invoice-client-selection.png"));
        next->click();
        QTRY_COMPARE(server.invoices.size(), 1);
        QCOMPARE(server.invoices.first().value("ClientID").toString(), "65b000000000000000000001");
        QCOMPARE(server.invoices.first().value("BusinessID").toString(), "65a000000000000000000001");
        QVERIFY(!server.invoices.first().contains("website"));
        QVERIFY(!page->findChild<QLineEdit*>("website"));
        QTRY_COMPARE(window.findChild<QStackedWidget*>()->currentWidget(), window.new_invoice_stock_page());
        controller.page_navigation(Page::Dashboard);
        businesses->setCurrentIndex(2);
        QCOMPARE(title->text(), QStringLiteral("New Invoice from Beta Electrical"));
        QCOMPARE(clients->count(), 1);
        QVERIFY(!next->isEnabled());
        QVERIFY(page->findChild<QLabel*>("invoice_client_details")->text().isEmpty());
        page->populate_clients(business_items("65a000000000000000000001"));
        QCOMPARE(title->text(), QStringLiteral("New Invoice from Beta Electrical"));
        QCOMPARE(clients->count(), 1);
        controller.page_navigation(Page::NewInvoice);
        QTRY_COMPARE(clients->count(), 2);
        QCOMPARE(server.items_businesses.last(), "65a000000000000000000002");
        clients->setCurrentIndex(1);
        emit window.logged_out();
        QCOMPARE(title->text(), QStringLiteral("New Invoice"));
        QVERIFY(!next->isEnabled());
        QCOMPARE(clients->count(), 1);
    }

    void new_invoice_title_resets_and_uses_demo_business() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        auto* dashboard = window.dashboard_page();
        auto* title = window.new_invoice_page()->findChild<QLabel*>("new_invoice_title");
        QVERIFY(title);
        QCOMPARE(title->text(), QStringLiteral("New Invoice"));
        dashboard->populate_business_list(business_list());
        dashboard->findChild<QComboBox*>("business_selector")->setCurrentIndex(1);
        QCOMPARE(title->text(), QStringLiteral("New Invoice from Alpha Plumbing"));

        controller.start_offline();
        QTRY_VERIFY(api.demo_ready());
        QCOMPARE(title->text(), QStringLiteral("New Invoice"));
        api.save_resource("business", QJsonDocument(QJsonObject{{"Business name", "Demo & <Co>"}}));
        QTRY_VERIFY(dashboard->has_business());
        controller.page_navigation(Page::NewInvoice);
        QCOMPARE(window.findChild<QStackedWidget*>()->currentWidget(), window.new_invoice_page());
        QCOMPARE(title->textFormat(), Qt::PlainText);
        QCOMPARE(title->text(), QStringLiteral("New Invoice from Demo & <Co>"));
        controller.exit_offline();
        QCOMPARE(title->text(), QStringLiteral("New Invoice"));
    }

    void invoice_clients_empty_error_and_refresh_states() {
        App::Views::InvoiceDetailsInput page;
        page.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        auto* clients = page.findChild<QComboBox*>("invoice_client");
        auto* next = page.findChild<QPushButton*>("invoice_next");
        auto* refresh = page.findChild<QPushButton*>("refresh_invoice_clients");
        auto empty = business_items("65a000000000000000000001").object();
        empty["clients"] = QJsonArray{};
        page.populate_clients(QJsonDocument(empty));
        QVERIFY(!clients->isEnabled());
        QVERIFY(!next->isEnabled());
        QVERIFY(page.findChild<QLabel*>("invoice_client_status")->text().contains("No customers saved"));
        page.populate_clients(business_items("65a000000000000000000001"));
        clients->setCurrentIndex(1);
        QVERIFY(next->isEnabled());
        QSignalSpy requests(&page, &App::Views::InvoiceDetailsInput::clients_requested);
        refresh->click();
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.first().first().toBool(), true);
        QVERIFY(!next->isEnabled());
        page.set_client_error("Database unavailable");
        QVERIFY(refresh->isEnabled());
        QVERIFY(!next->isEnabled());
        QVERIFY(page.findChild<QLabel*>("invoice_client_details")->text().isEmpty());
    }

    void invoice_requires_a_client_before_posting() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        QSignalSpy failed(&api, &ApiClient::invoice_failed);
        api.invoice_details(QJsonDocument(QJsonObject{}));
        QCOMPARE(failed.count(), 1);
        QVERIFY(server.invoices.isEmpty());
    }

    void new_invoice_stock_can_be_temporary_or_saved() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        App::Views::NewInvoiceStock page;
        page.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        connect(&page, &App::Views::NewInvoiceStock::save_invoice_stock, &api, &ApiClient::save_invoice_stock);
        connect(&api, &ApiClient::invoice_stock_saved, &page, &App::Views::NewInvoiceStock::stock_saved);
        connect(&api, &ApiClient::invoice_stock_save_failed, &page, &App::Views::NewInvoiceStock::stock_save_failed);
        auto* name = page.findChild<QLineEdit*>("invoice_new_stock_name");
        auto* quantity = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("quantity"));
        auto* price = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("price"));
        auto* add = page.findChild<QPushButton*>("invoice_add_item");
        auto* save = page.findChild<QCheckBox*>("save_invoice_stock");
        name->setText("Installation labour");
        quantity->setText("0");
        price->setText("75.50");
        add->click();
        QVERIFY(page.stock_items.isEmpty());
        quantity->setText("2");
        add->click();
        QCOMPARE(page.stock_items.size(), 1);
        QVERIFY(server.saves.isEmpty());
        QCOMPARE(page.stock_items.first().toObject().value("Name").toString(), "Installation labour");
        QCOMPARE(page.stock_items.first().toObject().value("Price").toDouble(), 75.5);

        name->setText("Copper fitting");
        quantity->setText("3");
        price->setText("12.50");
        save->setChecked(true);
        page.findChild<QSpinBox*>("new_stock_on_hand")->setValue(100);
        page.findChild<QLineEdit*>("new_stock_unit")->setText("each");
        page.findChild<QLineEdit*>("new_stock_product_id")->setText("00012-A");
        page.resize(800, 950);
        page.show();
        QCoreApplication::processEvents();
        QVERIFY(page.grab().save("invoice-new-stock.png"));
        add->click();
        QVERIFY(!add->isEnabled());
        QCOMPARE(page.stock_items.size(), 1);
        QTRY_COMPARE(page.stock_items.size(), 2);
        QCOMPARE(server.saves.size(), 1);
        QCOMPARE(server.saves.first().value("Quantity").toInt(), 100);
        QCOMPARE(server.saves.first().value("Unit").toString(), "each");
        QCOMPARE(server.saves.first().value("ProductID").toString(), "00012-A");
        QVERIFY(page.findChild<QLineEdit*>("new_stock_product_id")->text().isEmpty());
        QCOMPARE(server.saves.first().value("BusinessID").toString(), "65a000000000000000000001");
        QCOMPARE(page.stock_items.last().toObject().value("Quantity").toInt(), 3);
        QCOMPARE(page.stock_items.last().toObject().value("_id").toString(), "65c000000000000000000002");

        page.findChild<QComboBox*>("invoice_item_source")->setCurrentIndex(1);
        quantity->setText("1");
        add->click(); // Uses the saved price when no override is entered.
        QCOMPARE(page.stock_items.size(), 3);
        QCOMPARE(page.stock_items.last().toObject().value("Price").toDouble(), 12.5);
        QCOMPARE(server.saves.size(), 1);
    }

    void invoice_lines_can_be_removed_data() {
        QTest::addColumn<bool>("offline");
        QTest::newRow("account") << false;
        QTest::newRow("offline") << true;
    }

    void invoice_lines_can_be_removed() {
        QFETCH(bool, offline);
        App::Views::NewInvoiceStock page;
        page.set_offline(offline);
        const QJsonObject saved{{"_id", "65c000000000000000000001"}, {"Name", "Copper pipe"},
                                {"Quantity", 10}, {"Price", 12.5}};
        page.populate_stock_list(QJsonDocument(QJsonArray{saved}));
        page.findChild<QComboBox*>("invoice_item_source")->setCurrentIndex(1);
        auto* quantity = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("quantity"));
        auto* add = page.findChild<QPushButton*>("invoice_add_item");
        auto* finish = page.findChild<QPushButton*>("invoice_finish");
        auto* selector = page.findChild<QComboBox*>("invoice_saved_stock");
        QSignalSpy submitted(&page, &App::Views::NewInvoiceStock::add_item_list_to_invoice);
        QSignalSpy stock_saves(&page, &App::Views::NewInvoiceStock::save_invoice_stock);
        for (int count : {1, 2, 3}) {
            quantity->setText(QString::number(count));
            add->click();
        }
        const auto buttons = page.findChildren<QPushButton*>("invoice_remove_item");
        QCOMPARE(buttons.size(), 3);
        // Duplicate stock lines must be removed by row, not by stock ID or name.
        buttons[1]->click();
        QCOMPARE(page.stock_items.size(), 2);
        QCOMPARE(page.stock_items[0].toObject().value("Quantity").toInt(), 1);
        QCOMPARE(page.stock_items[1].toObject().value("Quantity").toInt(), 3);
        buttons[0]->click();
        QCOMPARE(page.stock_items.size(), 1);
        QCOMPARE(page.stock_items[0].toObject().value("Quantity").toInt(), 3);
        QCOMPARE(selector->count(), 1);
        QCOMPARE(selector->currentData().toJsonObject(), saved);
        QVERIFY(stock_saves.isEmpty());

        finish->click();
        QCOMPARE(submitted.count(), 1);
        QCOMPARE(qvariant_cast<QJsonDocument>(submitted[0][0]).array(), page.stock_items);
        QVERIFY(!buttons[2]->isEnabled());
        buttons[2]->click();
        QCOMPARE(page.stock_items.size(), 1);
        page.pdf_failed("Try again");
        QVERIFY(buttons[2]->isEnabled());
        buttons[2]->click();
        QVERIFY(page.stock_items.isEmpty());
        finish->click();
        QCOMPARE(submitted.count(), 1); // An empty invoice cannot be submitted.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY(page.findChildren<QPushButton*>("invoice_remove_item").isEmpty());

        quantity->setText("1");
        add->click();
        auto* remove = page.findChild<QPushButton*>("invoice_remove_item");
        QVERIFY(remove);
        finish->click();
        page.pdf_generated("invoice.pdf");
        QVERIFY(!remove->isEnabled());
        finish->click();
        page.pdf_failed("Could not save another copy");
        QVERIFY(!remove->isEnabled()); // Finalized invoices remain immutable on retry failure.
        page.reset_invoice();
        QVERIFY(page.stock_items.isEmpty());
        QVERIFY(page.findChildren<QPushButton*>("invoice_remove_item").isEmpty());
        QVERIFY(add->isEnabled());
    }

    void invoice_stock_requires_unit_when_saving() {
        App::Views::NewInvoiceStock page;
        auto* name = page.findChild<QLineEdit*>("invoice_new_stock_name");
        auto* quantity = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("quantity"));
        auto* price = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("price"));
        auto* save = page.findChild<QCheckBox*>("save_invoice_stock");
        auto* unit = page.findChild<QLineEdit*>("new_stock_unit");
        auto* add = page.findChild<QPushButton*>("invoice_add_item");
        name->setText("New item");
        quantity->setText("2");
        price->setText("10");
        save->setChecked(true);
        unit->clear();

        QSignalSpy requests(&page, &App::Views::NewInvoiceStock::save_invoice_stock);
        add->click();
        QCOMPARE(requests.count(), 0);

        unit->setText("box");
        add->click();
        QCOMPARE(requests.count(), 1);
    }

    void invoice_stock_save_failure_and_late_reply_preserve_invoice() {
        App::Views::NewInvoiceStock page;
        auto* name = page.findChild<QLineEdit*>("invoice_new_stock_name");
        auto* quantity = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("quantity"));
        auto* price = qobject_cast<QLineEdit*>(page.invoice_body_form_fields.value("price"));
        auto* save = page.findChild<QCheckBox*>("save_invoice_stock");
        auto* add = page.findChild<QPushButton*>("invoice_add_item");
        name->setText("New item");
        quantity->setText("2");
        price->setText("10");
        save->setChecked(true);
        page.findChild<QLineEdit*>("new_stock_unit")->setText("each");
        QSignalSpy requests(&page, &App::Views::NewInvoiceStock::save_invoice_stock);
        add->click();
        QCOMPARE(requests.count(), 1);
        const auto request_id = requests.first().at(1).toULongLong();
        page.stock_save_failed("Database unavailable", request_id);
        QCOMPARE(name->text(), "New item");
        QCOMPARE(quantity->text(), "2");
        QVERIFY(page.stock_items.isEmpty());
        QVERIFY(add->isEnabled());
        save->setChecked(false);
        add->click();
        QCOMPARE(page.stock_items.size(), 1);
        page.reset_invoice();
        page.stock_saved(qvariant_cast<QJsonDocument>(requests.first().at(0)), request_id);
        QVERIFY(page.stock_items.isEmpty());
    }

    void invoice_stock_api_reports_failures_and_invalidates_cache() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        QSignalSpy items(&api, &ApiClient::business_items_received);
        api.get_business_items();
        QTRY_COMPARE(items.count(), 1);
        QSignalSpy saved(&api, &ApiClient::invoice_stock_saved);
        QSignalSpy failed(&api, &ApiClient::invoice_stock_save_failed);
        const QJsonDocument stock(QJsonObject{{"Name", "New"}, {"Quantity", 2}, {"StockOnHand", 10}, {"Price", 3}});
        server.fail_saves = true;
        api.save_invoice_stock(stock, 1);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.first().at(1).toULongLong(), 1);
        QVERIFY(saved.isEmpty());
        server.fail_saves = false;
        api.save_invoice_stock(stock, 2);
        QTRY_COMPARE(saved.count(), 1);
        api.get_business_items();
        QTRY_COMPARE(items.count(), 2);
        QCOMPARE(server.items_businesses.size(), 2);
    }

    void optional_record_fields_data() {
        QTest::addColumn<bool>("offline");
        QTest::newRow("online") << false;
        QTest::newRow("offline") << true;
    }

    void optional_record_fields() {
        QFETCH(bool, offline);
        RecordingServer server;
        QVERIFY(server.start());
        QSignalSpy connections(server.tcp, &QTcpServer::newConnection);
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        if (offline) {
            controller.start_offline();
            QTRY_VERIFY(api.demo_ready());
        }
        const auto input = [](App::Views::ManagementForm* form, const QString& field) -> QLineEdit* {
            for (auto* edit : form->findChildren<QLineEdit*>("form_input"))
                if (edit->placeholderText() == field) return edit;
            return nullptr;
        };
        const auto submit = [](App::Views::ManagementForm* form) {
            form->findChild<QPushButton*>("register_button_")->click();
        };
        QSignalSpy saved(&api, &ApiClient::resource_saved);
        auto* business = window.business_settings_page();
        QSignalSpy business_data(business, &App::Views::ManagementForm::submit_resource);
        input(business, "Business name")->setText("   ");
        submit(business);
        QVERIFY(business_data.isEmpty());
        input(business, "Business name")->setText("Minimal business");
        input(business, "Website")->setText("file:///invalid-website");
        submit(business);
        QVERIFY(business_data.isEmpty());
        input(business, "Website")->clear();
        submit(business);
        QTRY_COMPARE(saved.count(), 1);
        const auto business_payload = qvariant_cast<QJsonDocument>(business_data.first().at(1)).object();
        for (const auto& field : {"ABN", "ACN", "Business phone", "Website", "Address", "LogoData"})
            QVERIFY(business_payload.value(field).toString().isEmpty());
        if (!offline)
            api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});

        auto* client = window.client_page();
        QSignalSpy client_data(client, &App::Views::ManagementForm::submit_resource);
        submit(client);
        QVERIFY(client_data.isEmpty());
        input(client, "Name")->setText("Minimal client");
        submit(client);
        QTRY_COMPARE(saved.count(), 2);
        const auto client_payload = qvariant_cast<QJsonDocument>(client_data.first().at(1)).object();
        QVERIFY(client_payload.value("Address").toString().isEmpty());
        QVERIFY(client_payload.value("Email").toString().isEmpty());
        QVERIFY(client_payload.value("Phone").toString().isEmpty());
        input(client, "Name")->setText("Partial address client");
        client->findChild<QLineEdit*>("customer_billing_street1")->setText("Sydney");
        client->findChild<QLineEdit*>("customer_billing_postcode")->setText("2000");
        submit(client);
        QTRY_COMPARE(saved.count(), 3);
        QCOMPARE(qvariant_cast<QJsonDocument>(client_data.last().at(1)).object().value("Address").toString(), "Sydney, 2000");

        auto* stock = window.stock_settings_page();
        QSignalSpy stock_data(stock, &App::Views::ManagementForm::submit_resource);
        input(stock, "Name")->setText("Minimal stock");
        submit(stock);
        QVERIFY(stock_data.isEmpty()); // Price and unit are required.
        input(stock, "Price")->setText("12.50");
        submit(stock);
        QVERIFY(stock_data.isEmpty()); // Unit is still required.
        input(stock, "Unit")->setText("each");
        input(stock, "Quantity")->setText("1.5");
        submit(stock);
        QVERIFY(stock_data.isEmpty()); // Optional values must be valid when entered.
        input(stock, "Quantity")->clear();
        input(stock, "Margin")->setText("invalid");
        submit(stock);
        QVERIFY(stock_data.isEmpty());
        input(stock, "Margin")->clear();
        submit(stock);
        QTRY_COMPARE(saved.count(), 4);
        const auto stock_payload = qvariant_cast<QJsonDocument>(stock_data.first().at(1)).object();
        QVERIFY(stock_payload.value("Price").isDouble());
        QCOMPARE(stock_payload.value("Price").toDouble(), 12.5);
        QCOMPARE(stock_payload.value("Quantity").toInt(-1), 0);
        QCOMPARE(stock_payload.value("Margin").toDouble(-1), 0.0);
        QCOMPARE(stock_payload.value("Unit").toString(), "each");
        QVERIFY(stock_payload.value("Keywords").toString().isEmpty());
        if (offline) {
            QSignalSpy records(&api, &ApiClient::business_items_received);
            api.get_business_items();
            const auto items = qvariant_cast<QJsonDocument>(records.last().at(0)).object();
            QCOMPARE(items.value("stocks").toArray().first().toObject().value("Price").toDouble(), 12.5);
            QTemporaryDir output;
            QVERIFY(output.isValid());
            QSignalSpy pdf(&api, &ApiClient::pdf_generated);
            api.invoice_details(QJsonDocument(QJsonObject{
                {"ClientID", items.value("clients").toArray().first().toObject().value("_id")},
                {"invoice_number", "MINIMAL-001"}, {"file_name", "minimal"}, {"file_dir", output.path()}}));
            api.stock_list(QJsonDocument(QJsonArray{QJsonObject{{"Name", "Minimal stock"}, {"Quantity", 1}, {"Price", 12.5}}}));
            QTRY_COMPARE(pdf.count(), 1);
            QFile file(output.filePath("minimal.pdf"));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.read(5), QByteArray("%PDF-"));
            QTest::qWait(50);
            QCOMPARE(server.pdf_requests, 1);
            QVERIFY(server.saves.isEmpty());
        } else {
            QCOMPARE(server.saves.size(), 4);
            QCOMPARE(server.saves.last().value("Price").toDouble(), 12.5);
            QCOMPARE(server.saves.last().value("Quantity").toInt(-1), 0);
            QCOMPARE(server.saves.last().value("Unit").toString(), "each");
            QVERIFY(server.saves.first().value("ABN").toString().isEmpty());
        }
    }

    void business_form_includes_website_and_portable_logo() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("logo.png");
        QImage image(50, 50, QImage::Format_ARGB32);
        image.fill(QColor("#2a9d8f"));
        QVERIFY(image.save(path));
        TestAccountManager account;
        App::Views::MainWindow window(account);
        auto* form = window.business_settings_page();
        form->select_logo(path);
        QCOMPARE(form->findChild<QLineEdit*>("business_logo_path")->text(), path);
        for (auto* input : form->findChildren<QLineEdit*>("form_input"))
            input->setText(input->placeholderText() == "Website" ? "https://example.com" : "Example");
        QSignalSpy submitted(form, &App::Views::ManagementForm::submit_resource);
        form->findChild<QPushButton*>("register_button_")->click();
        QCOMPARE(submitted.count(), 1);
        const auto data = qvariant_cast<QJsonDocument>(submitted.first().at(1)).object();
        QCOMPARE(data.value("Website").toString(), "https://example.com");
        QCOMPARE(data.value("LogoPath").toString(), path);
        const auto bytes = QByteArray::fromBase64(data.value("LogoData").toString().toLatin1());
        QVERIFY(!QImage::fromData(bytes, "PNG").isNull());
        QCOMPARE(form->findChild<QLineEdit*>("business_logo_path")->text(), path);
        form->save_succeeded();
        QVERIFY(form->findChild<QLineEdit*>("business_logo_path")->text().isEmpty());
        const auto oversized = directory.filePath("large.png");
        QFile file(oversized);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(BusinessLogo::maximum_bytes + 1));
        file.close();
        form->select_logo(oversized);
        QVERIFY(form->findChild<QLineEdit*>("business_logo_path")->text().isEmpty());
        QByteArray normalised;
        QString error;
        QVERIFY(!BusinessLogo::normalise("not an image", normalised, error));
        QImage large(1500, 500, QImage::Format_RGB32);
        large.fill(Qt::blue);
        QByteArray source;
        QBuffer buffer(&source);
        buffer.open(QIODevice::WriteOnly);
        QVERIFY(large.save(&buffer, "JPEG"));
        QVERIFY(BusinessLogo::normalise(source, normalised, error));
        QCOMPARE(QImage::fromData(normalised).width(), 1024);
    }

    void business_records_navigation_and_tables() {
        RecordingServer server;
        QVERIFY(server.start());
        TestAccountManager account;
        ApiClient api(server.url(), &account);
        App::Views::MainWindow window(account);
        Application::Controllers::AppController controller(&window, account, &api);
        window.resize(1000, 650);
        window.show();
        auto* dashboard = window.dashboard_page();
        auto* browse = button(*dashboard, "Browse business records");
        QVERIFY(browse);
        QVERIFY(!browse->isEnabled());
        controller.page_navigation(Page::Items);
        QCOMPARE(window.findChild<QStackedWidget*>()->currentWidget(), dashboard);
        dashboard->populate_business_list(business_list());
        dashboard->findChild<QComboBox*>("business_selector")->setCurrentIndex(1);
        QVERIFY(browse->isEnabled());
        browse->click();
        auto* page = window.items_page();
        QCOMPARE(window.findChild<QStackedWidget*>()->currentWidget(), page);
        auto* stock = page->findChild<QTableWidget*>("stock_records");
        QTRY_COMPARE(stock->rowCount(), 1);
        QCOMPARE(stock->item(0, 0)->text(), "Copper pipe");
        QCOMPARE(stock->columnCount(), 7);
        QCOMPARE(stock->item(0, 0)->data(Qt::UserRole).toString(), "65c000000000000000000001");
        for (int column = 0; column < stock->columnCount(); ++column)
            QVERIFY(!stock->item(0, column)->text().contains("65c000"));
        QCOMPARE(stock->item(0, 1)->data(Qt::DisplayRole).toInt(), 10);
        QCOMPARE(stock->item(0, 5)->text(), "pipe, copper");
        QCOMPARE(stock->editTriggers(), QAbstractItemView::NoEditTriggers);
        auto* tabs = page->findChild<QTabWidget*>();
        QCOMPARE(tabs->count(), 3);
        tabs->setCurrentIndex(1);
        tabs->setCurrentIndex(2);
        QApplication::clipboard()->clear();
        QTimer::singleShot(0, stock, [stock]() {
            auto* menu = stock->findChild<QMenu*>();
            if (menu) QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                                       menu->actionGeometry(menu->actions().last()).center());
        });
        emit stock->customContextMenuRequested(stock->visualItemRect(stock->item(0, 0)).center());
        QCOMPARE(QApplication::clipboard()->text(), "65c000000000000000000001");
        QCOMPARE(server.items_businesses.size(), 1);
        QVERIFY(window.grab().save("business-records-stock.png"));
        controller.page_navigation(Page::Dashboard);
        browse->click();
        QCOMPARE(server.items_businesses.size(), 1);
        page->findChild<QPushButton*>("refresh_items")->click();
        QTRY_COMPARE(server.items_businesses.size(), 2);
        QTRY_VERIFY(page->findChild<QPushButton*>("refresh_items")->isEnabled());
        auto empty = business_items("65a000000000000000000001").object();
        empty["clients"] = QJsonArray{};
        empty["stocks"] = QJsonArray{};
        page->populate_items(QJsonDocument(empty));
        QCOMPARE(stock->rowCount(), 0);
        QCOMPARE(tabs->tabText(2), "Stock (0)");
        page->populate_items(business_items("65a000000000000000000002"));
        QCOMPARE(stock->rowCount(), 0);
        emit window.logged_out();
        QVERIFY(!browse->isEnabled());
        QCOMPARE(page->findChild<QTableWidget*>("business_records")->rowCount(), 0);
    }

    void business_records_cache_refresh_save_and_selection() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy received(&api, &ApiClient::business_items_received);
        QSignalSpy saved(&api, &ApiClient::resource_saved);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.get_business_items();
        api.get_business_items();
        QTRY_COMPARE(received.count(), 1);
        QCOMPARE(server.items_businesses.size(), 1);
        api.get_business_items();
        QCOMPARE(received.count(), 2);
        QCOMPARE(server.items_businesses.size(), 1);
        api.get_business_items(true);
        QTRY_COMPARE(received.count(), 3);
        QCOMPARE(server.items_businesses.size(), 2);
        for (const auto& resource : {QString("client"), QString("stock"), QString("business")}) {
            api.save_resource(resource, QJsonDocument(QJsonObject{}));
            QTRY_COMPARE(saved.count(), 1);
            saved.clear();
            const auto previous = received.count();
            api.get_business_items();
            QTRY_COMPARE(received.count(), previous + 1);
        }
        QCOMPARE(server.items_businesses.size(), 5);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000002"}});
        api.get_business_items();
        QTRY_COMPARE(received.count(), 7);
        QCOMPARE(server.items_businesses.last(), "65a000000000000000000002");
        QCOMPARE(qvariant_cast<QJsonDocument>(received.last().at(0)).object().value("BusinessID").toString(), "65a000000000000000000002");
        api.clear_session();
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000002"}});
        api.get_business_items();
        QTRY_COMPARE(received.count(), 8);
        QCOMPARE(server.items_businesses.size(), 7);
    }

    void business_records_failures_are_retryable_and_not_cached() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy received(&api, &ApiClient::business_items_received);
        QSignalSpy failed(&api, &ApiClient::business_items_failed);
        api.get_business_items();
        QCOMPARE(failed.count(), 1);
        QVERIFY(server.items_businesses.isEmpty());
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        server.invalid_items = true;
        api.get_business_items();
        QTRY_COMPARE(failed.count(), 2);
        server.invalid_items = false;
        server.fail_items = true;
        api.get_business_items();
        QTRY_COMPARE(failed.count(), 3);
        QCOMPARE(failed.last().at(0).toString(), "Database unavailable");
        server.fail_items = false;
        api.get_business_items();
        QTRY_COMPARE(received.count(), 1);
        QCOMPARE(server.items_businesses.size(), 3);
    }

    void business_records_pending_requests_cannot_cross_sessions() {
        RecordingServer server;
        QVERIFY(server.start());
        ApiClient api(server.url(), nullptr);
        QSignalSpy received(&api, &ApiClient::business_items_received);
        QSignalSpy failed(&api, &ApiClient::business_items_failed);
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.get_business_items();
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000002"}});
        api.get_business_items();
        api.clear_session();
        api.business_selected(QJsonObject{{"_id", "65a000000000000000000001"}});
        api.get_business_items();
        QTRY_COMPARE(received.count(), 1);
        QCOMPARE(qvariant_cast<QJsonDocument>(received.at(0).at(0)).object().value("BusinessID").toString(), "65a000000000000000000001");
        QVERIFY(failed.isEmpty());
    }
};

QTEST_MAIN(BusinessSessionTests)
#include "BusinessSessionTests.moc"
