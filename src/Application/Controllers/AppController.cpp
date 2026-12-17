#include "Infrastructure/Logging/Logging.h"
#include "Application/Controllers/AppController.h"
#include "View/UICode/Views/LoginPage.h"
#include "View/UICode/Views/LandingPage.h"
#include "Infrastructure/Enums/RouteEnums.h"
#include "Domain/Accounts/User.h"
#include <QMessageBox>
#include <QStatusBar>

using namespace Application::Controllers;
/*define connections from the front end to the back end and the page navigations.*/
AppController::AppController(App::Views::MainWindow* main,
                             Invoke::Domain::Accounts::IAccountManager& accountManager,
                             Infrastructure::Http::ApiClient* api,
                             QObject* parent)
    : QObject(parent), main_(main), accountManager_(accountManager), api_(api) {
    connect(main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::invoice_reset, main_, &App::Views::MainWindow::forget_stock_step);
    connect(main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::draft_edited, main_, &App::Views::MainWindow::forget_stock_step);
    connect(main_, &App::Views::MainWindow::history_page_requested, this, &AppController::page_navigation);
    connect(main_->dashboard_page(), &App::Views::Dashboard::account_plan_requested, api_, &Infrastructure::Http::ApiClient::get_account_plan);
    connect(api_, &Infrastructure::Http::ApiClient::account_plan_received, main_->dashboard_page(), &App::Views::Dashboard::set_account_plan);
    connect(api_, &Infrastructure::Http::ApiClient::business_created, main_->dashboard_page(), &App::Views::Dashboard::select_after_loading);
    connect(api_, &Infrastructure::Http::ApiClient::business_list_loading, this, [this]() { main_->dashboard_page()->set_loading(true); });
    connect(api_, &Infrastructure::Http::ApiClient::business_list_failed, main_->dashboard_page(), &App::Views::Dashboard::set_error);
    connect(main_->dashboard_page(), &App::Views::Dashboard::retry_businesses, api_, &Infrastructure::Http::ApiClient::get_business_list);
    connect(main_->dashboard_page(), &App::Views::Dashboard::business_access_requested,
            api_, &Infrastructure::Http::ApiClient::request_business_access);
    connect(api_, &Infrastructure::Http::ApiClient::business_access_finished,
            main_->dashboard_page(), &App::Views::Dashboard::business_access_finished);
    connect(main_->default_invoice_settings_page(), &App::Views::DefaultInvoiceSettings::save_requested,
            api_, &Infrastructure::Http::ApiClient::save_invoice_settings);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_settings_saved,
            main_->default_invoice_settings_page(), &App::Views::DefaultInvoiceSettings::save_succeeded);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_settings_failed,
            main_->default_invoice_settings_page(), &App::Views::DefaultInvoiceSettings::save_failed);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_number_assigned,
            main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::number_assigned);
    connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen, this, [this, previous = QString{}](const QJsonObject& business) mutable {
        const auto id = business.value("_id").toString();
        if (previous != id) {
            previous = id;
            main_->reset_business_history();
        }
        main_->default_invoice_settings_page()->set_business(business, api_->is_offline());
    });
    const auto demo_start_complete = [this] {
        for (auto* button : main_->findChildren<QPushButton*>("offline_invoice_button")) {
            button->setEnabled(true); button->setText("Try a demo invoice");
        }
    };
    connect(api_, &Infrastructure::Http::ApiClient::demo_started, this, [this, demo_start_complete] {
        demo_start_complete();
        main_->login_page()->set_status({});
        main_->set_offline(true);
        main_->dashboard_page()->populate_business_list(QJsonDocument(QJsonObject{}));
        page_navigation(Page::BusinessSettings);
    });
    connect(api_, &Infrastructure::Http::ApiClient::demo_ended, this, [this, demo_start_complete](const QString& message) {
        demo_start_complete();
        main_->set_offline(false);
        main_->dashboard_page()->populate_business_list(QJsonDocument(QJsonObject{}));
        main_->clear_navigation();
        page_navigation(Page::Login);
        main_->login_page()->set_status(message);
    });
    connect(main_->landing_page(), &App::Views::LandingPage::offline_requested, this, &AppController::start_offline);
    connect(main_->login_page(), &App::Views::LoginPage::offline_requested, this, &AppController::start_offline);
    connect(main_, &App::Views::MainWindow::offline_exit_requested, this, &AppController::exit_offline);
    connect(api_, &Infrastructure::Http::ApiClient::pdf_generated,
            main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::pdf_generated);
    connect(api_, &Infrastructure::Http::ApiClient::pdf_failed,
            main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::pdf_failed);
    QObject::connect(
        main_->landing_page(), &App::Views::LandingPage::navigate_to, this, &AppController::page_navigation);
    QObject::connect(
        main_->login_page(), &App::Views::LoginPage::login_requested, api_, &Infrastructure::Http::ApiClient::do_login);
    QObject::connect(main_->login_page(), &App::Views::LoginPage::navigate_to, this, &AppController::page_navigation);
    QObject::connect(main_->signup_page(), &App::Views::SignupPage::navigate_to, this, &AppController::page_navigation);
    QObject::connect(main_->landing_page(), &App::Views::LandingPage::navigate_to, this, [this](Page page) {
        if (page == Page::Signup)
            page_navigation(Page::Signup);
    });
    QObject::connect(main_->signup_page(),
                     &App::Views::SignupPage::signup_requested,
                     api_,
                     &Infrastructure::Http::ApiClient::do_signup);
    connect(main_->signup_page(), &App::Views::SignupPage::verification_requested, api_, &Infrastructure::Http::ApiClient::verify_email);
    connect(main_->signup_page(), &App::Views::SignupPage::resend_requested, api_, &Infrastructure::Http::ApiClient::resend_verification);
    connect(api_, &Infrastructure::Http::ApiClient::verification_required, this, [this](const QString& email) {
        main_->login_page()->set_status({});
        main_->signup_page()->show_verification(email);
        page_navigation(Page::Signup);
    });
    connect(api_, &Infrastructure::Http::ApiClient::verification_code_sent, main_->signup_page(), &App::Views::SignupPage::code_sent);
    connect(api_, &Infrastructure::Http::ApiClient::verification_failed, main_->signup_page(), &App::Views::SignupPage::set_status);
    connect(api_, &Infrastructure::Http::ApiClient::verification_succeeded, this, [this]() {
        main_->signup_page()->reset_form();
        page_navigation(Page::Login);
        main_->login_page()->set_status("Email verified. You can now log in.");
    });
    QObject::connect(api_, &Infrastructure::Http::ApiClient::signup_succeeded, this, [this]() {
        page_navigation(Page::Login);
        main_->login_page()->set_status("Account created. You can now log in.");
    });
    QObject::connect(api_,
                     &Infrastructure::Http::ApiClient::signup_failed,
                     main_->signup_page(),
                     [this](const QString& message) { main_->signup_page()->set_status(message); });
    QObject::connect(api_, &Infrastructure::Http::ApiClient::login_succeeded, this, [this]() {
        main_->login_page()->set_status({});
        main_->clear_navigation();
        main_->dashboard_page()->populate_business_list(QJsonDocument(QJsonObject{}));
        api_->get_business_list();
        page_navigation(Page::Dashboard);
    });
    connect(api_, &Infrastructure::Http::ApiClient::remember_me_notice, main_, [this](const QString& message) {
        main_->statusBar()->showMessage(message, 18000);
    });
    const auto clear_session_views = [this]() {
        main_->dashboard_page()->populate_business_list(QJsonDocument(QJsonObject{}));
        main_->items_page()->business_selected({});
        main_->invoices_page()->business_selected({});
        main_->new_invoice_page()->reset_form();
        main_->new_invoice_stock_page()->reset_invoice();
        main_->default_invoice_settings_page()->reset_form();
        for (auto* form : {main_->client_page(), main_->business_settings_page(), main_->stock_settings_page(), main_->account_settings_page()})
            form->set_offline(false);
        main_->clear_navigation();
    };
    connect(api_, &Infrastructure::Http::ApiClient::remembered_session_expired, this, [this, clear_session_views] {
        clear_session_views();
        page_navigation(Page::Login);
        main_->login_page()->set_status("Your remembered sign-in has expired. Sign in again.");
    });
    QObject::connect(main_, &App::Views::MainWindow::logged_out, this, [this, clear_session_views]() {
        api_->clear_session();
        clear_session_views();
    });
    QObject::connect(api_,
                     &Infrastructure::Http::ApiClient::login_failed,
                     main_->login_page(),
                     &App::Views::LoginPage::show_login_failure);
    QObject::connect(api_,
                     &Infrastructure::Http::ApiClient::business_list_received,
                     main_->dashboard_page(),
                     &App::Views::Dashboard::populate_business_list);
    QObject::connect(main_->dashboard_page(),
                     &App::Views::Dashboard::business_chosen,
                     api_,
                     &Infrastructure::Http::ApiClient::business_selected);
    connect(api_, &Infrastructure::Http::ApiClient::business_access_lost, this, [this](const QString& business_id) {
        main_->dashboard_page()->forget_business(business_id);
        main_->clear_navigation();
        page_navigation(Page::Dashboard);
        main_->statusBar()->showMessage(tr("You no longer have access to that business."), 12000);
        api_->get_business_list();
    });
    connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen, main_->invoices_page(), &App::Views::InvoicesPage::business_selected);
    connect(main_->invoices_page(), &App::Views::InvoicesPage::navigate_to, this, &AppController::page_navigation);
    connect(main_->invoices_page(), &App::Views::InvoicesPage::register_requested, api_, &Infrastructure::Http::ApiClient::get_register);
    connect(api_, &Infrastructure::Http::ApiClient::register_received, main_->invoices_page(), &App::Views::InvoicesPage::save_register);
    connect(main_->invoices_page(), &App::Views::InvoicesPage::invoices_requested, api_, &Infrastructure::Http::ApiClient::get_invoices);
    connect(main_->invoices_page(), &App::Views::InvoicesPage::payment_requested, api_, &Infrastructure::Http::ApiClient::set_invoice_paid);
    connect(main_->invoices_page(), &App::Views::InvoicesPage::export_requested, api_, &Infrastructure::Http::ApiClient::export_saved_invoice);
    connect(api_, &Infrastructure::Http::ApiClient::invoices_received, main_->invoices_page(), &App::Views::InvoicesPage::populate_invoices);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_history_failed, main_->invoices_page(), &App::Views::InvoicesPage::set_error);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_payment_updated, main_->invoices_page(), &App::Views::InvoicesPage::payment_updated);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_export_wait, main_->invoices_page(), &App::Views::InvoicesPage::export_wait);
    connect_invoice_details();
    QObject::connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen,
                     main_->items_page(), &App::Views::ItemsPage::business_selected);
    QObject::connect(main_->items_page(), &App::Views::ItemsPage::navigate_to,
                     this, &AppController::page_navigation);
    QObject::connect(main_->default_invoice_settings_page(), &App::Views::DefaultInvoiceSettings::navigate_to,
                     this, &AppController::page_navigation);
    connect(main_->account_settings_page(), &App::Views::ManagementForm::logout_all_sessions_requested,
            api_, &Infrastructure::Http::ApiClient::logout_all_sessions);
    connect(api_, &Infrastructure::Http::ApiClient::logout_all_sessions_failed,
            main_->account_settings_page(), &App::Views::ManagementForm::save_failed);
    connect(api_, &Infrastructure::Http::ApiClient::all_sessions_logged_out, this, [this, clear_session_views] {
        clear_session_views();
        page_navigation(Page::Login);
        main_->login_page()->set_status(tr("Signed out on all devices."));
    });
    connect(main_->account_settings_page(), &App::Views::ManagementForm::password_change_requested, api_, &Infrastructure::Http::ApiClient::change_password);
    connect(api_, &Infrastructure::Http::ApiClient::password_change_failed, main_->account_settings_page(), &App::Views::ManagementForm::save_failed);
    connect(api_, &Infrastructure::Http::ApiClient::password_changed, this, [this, clear_session_views]() {
        clear_session_views();
        page_navigation(Page::Login);
        main_->login_page()->set_status("Password changed. Sign in with your new password.");
    });
    connect(main_->items_page(), &App::Views::ItemsPage::record_delete_requested, api_, &Infrastructure::Http::ApiClient::delete_record);
    connect(api_, &Infrastructure::Http::ApiClient::record_deleted, main_->items_page(), &App::Views::ItemsPage::record_deleted);
    connect(api_, &Infrastructure::Http::ApiClient::record_delete_failed, main_->items_page(), &App::Views::ItemsPage::record_delete_failed);
    connect(main_->items_page(), &App::Views::ItemsPage::record_update_requested, api_, &Infrastructure::Http::ApiClient::update_record);
    connect(api_, &Infrastructure::Http::ApiClient::record_updated, main_->items_page(), &App::Views::ItemsPage::record_updated);
    connect(api_, &Infrastructure::Http::ApiClient::record_update_failed, main_->items_page(), &App::Views::ItemsPage::record_update_failed);
    QObject::connect(main_->items_page(), &App::Views::ItemsPage::items_requested,
                     api_, &Infrastructure::Http::ApiClient::get_business_items);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::business_items_received,
                     main_->items_page(), &App::Views::ItemsPage::populate_items);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::business_items_failed,
                     main_->items_page(), &App::Views::ItemsPage::set_error);
    QObject::connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen,
                     main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::business_selected);
    connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen,
            main_->client_page(), &App::Views::ManagementForm::client_business_selected);
    connect(api_, &Infrastructure::Http::ApiClient::business_items_received,
            main_->client_page(), &App::Views::ManagementForm::populate_client_stock);
    connect(api_, &Infrastructure::Http::ApiClient::business_items_failed,
            main_->client_page(), &App::Views::ManagementForm::client_stock_error);
    connect(main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::client_selected,
            main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::client_selected);
    QObject::connect(main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::clients_requested,
                     api_, &Infrastructure::Http::ApiClient::get_business_items);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::business_items_received,
                     main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::populate_clients);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::business_items_failed,
                     main_->new_invoice_page(), &App::Views::InvoiceDetailsInput::set_client_error);

    QObject::connect(main_->new_invoice_page(),
                     &App::Views::InvoiceDetailsInput::set_invoice_details,
                     api_,
                     &Infrastructure::Http::ApiClient::invoice_details);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::invoice_started, this, [this]() {
        page_navigation(Page::StockInput);
    });
    QObject::connect(api_, &Infrastructure::Http::ApiClient::invoice_failed, this, [this](const QString& message) {
        QMessageBox::warning(main_, "Could not start invoice", message);
    });

    QObject::connect(
        main_->dashboard_page(), &App::Views::Dashboard::dash_navigation, this, &AppController::page_navigation);
    for (auto* form : {main_->client_page(),
                       main_->business_settings_page(),
                       main_->stock_settings_page(),
                       main_->account_settings_page()}) {
        QObject::connect(form, &App::Views::ManagementForm::navigate_to, this, &AppController::page_navigation);
        QObject::connect(
            form, &App::Views::ManagementForm::submit_resource, api_, &Infrastructure::Http::ApiClient::save_resource);
    }
    QObject::connect(api_, &Infrastructure::Http::ApiClient::resource_saved, this, &AppController::resource_saved);
    QObject::connect(api_,
                     &Infrastructure::Http::ApiClient::resource_save_failed,
                     this,
                     [this](const QString& message) {
                         main_->client_page()->save_failed(message);
                         main_->stock_settings_page()->save_failed(message);
                         main_->business_settings_page()->save_failed(message);
                         main_->account_settings_page()->save_failed(message);
                     });
    QObject::connect(main_->new_invoice_page(),
                     &App::Views::InvoiceDetailsInput::invoice_navigation,
                     this,
                     &AppController::page_navigation);
    QObject::connect(main_->new_invoice_stock_page(),
                     &App::Views::NewInvoiceStock::invoice_navigation,
                     this,
                     &AppController::page_navigation);

    QObject::connect(main_->new_invoice_stock_page(),
                     &App::Views::NewInvoiceStock::add_item_list_to_invoice,
                     api_,
                     &Infrastructure::Http::ApiClient::stock_list);
    connect(main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::review_requested,
            api_, &Infrastructure::Http::ApiClient::preview_invoice);
    connect(api_, &Infrastructure::Http::ApiClient::invoice_reviewed,
            main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::set_review);
    connect(main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::resolve_stock_shortage,
            api_, &Infrastructure::Http::ApiClient::finish_stock_list);
    connect(api_, &Infrastructure::Http::ApiClient::stock_shortage,
            main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::show_stock_shortage);
    QObject::connect(main_->new_invoice_stock_page(),
                     &App::Views::NewInvoiceStock::find_stock,
                     api_,
                     &Infrastructure::Http::ApiClient::get_stock_list);
    QObject::connect(api_,
                     &Infrastructure::Http::ApiClient::stock_list_received,
                     main_->new_invoice_stock_page(),
                     &App::Views::NewInvoiceStock::populate_stock_list);
    QObject::connect(main_->dashboard_page(), &App::Views::Dashboard::business_chosen,
                     main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::business_selected);
    QObject::connect(main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::save_invoice_stock,
                     api_, &Infrastructure::Http::ApiClient::save_invoice_stock);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::invoice_stock_saved,
                     main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::stock_saved);
    QObject::connect(api_, &Infrastructure::Http::ApiClient::invoice_stock_save_failed,
                     main_->new_invoice_stock_page(), &App::Views::NewInvoiceStock::stock_save_failed);
}

void AppController::connect_invoice_details() {
    using namespace App::Views;
    using Infrastructure::Http::ApiClient;
    auto* detail = main_->invoice_detail_page();
    auto* inbox = main_->reminder_inbox();
    connect(main_->dashboard_page(), &Dashboard::business_chosen, this, [this, detail, inbox](const QJsonObject& business) {
        const auto id = business.value("_id").toString();
        if (invoice_business_id_ != id || id.isEmpty()) detail->clear();
        invoice_business_id_ = id;
        const auto user = accountManager_.is_logged_in() ? accountManager_.getAccount() : nullptr;
        const auto userId = user ? QString::fromStdString(user->getMongoUserID()) : QString{};
        inbox->set_context(userId, id, api_->is_offline());
        if (!id.isEmpty() && (!userId.isEmpty() || api_->is_offline())) api_->get_overdue();
    });
    connect(inbox, &ReminderInbox::refresh_requested, api_, &ApiClient::get_overdue);
    connect(api_, &ApiClient::overdue_received, inbox, &ReminderInbox::populate);
    connect(api_, &ApiClient::overdue_failed, inbox, &ReminderInbox::set_error);
    connect(api_, &ApiClient::pdf_generated, api_, &ApiClient::get_overdue);
    connect(api_, &ApiClient::invoice_payment_updated, inbox, &ReminderInbox::payment_updated);
    connect(api_, &ApiClient::invoice_payment_updated, api_, &ApiClient::get_overdue);
    connect(inbox, &ReminderInbox::invoice_requested, this, &AppController::show_invoice);
    connect(main_->invoices_page(), &InvoicesPage::invoice_requested, this, &AppController::show_invoice);
    connect(main_, &MainWindow::history_invoice_requested, this, &AppController::show_invoice);
    connect(detail, &InvoiceDetailPage::back_requested, main_, &MainWindow::go_back);
    connect(api_, &ApiClient::saved_invoice_received, detail, &InvoiceDetailPage::populate);
    connect(api_, &ApiClient::saved_invoice_failed, detail, [detail](const QString& id, const QString& message) {
        if (detail->invoice_id() == id) detail->set_error(message);
    });
    connect(detail, &InvoiceDetailPage::payment_requested, api_, &ApiClient::set_invoice_paid);
    connect(detail, &InvoiceDetailPage::export_requested, api_, &ApiClient::export_saved_invoice);
    connect(api_, &ApiClient::invoice_payment_updated, detail, &InvoiceDetailPage::payment_updated);
    connect(api_, &ApiClient::invoice_export_wait, detail, &InvoiceDetailPage::export_wait);
    auto* history = main_->invoices_page();
    const auto report_failure = [detail, history](const QString& message, const QString& id) {
        if (!detail->isHidden() && id == detail->invoice_id()) detail->set_error(message);
        else history->set_error(message);
    };
    connect(api_, &ApiClient::invoice_payment_failed, this, report_failure);
    connect(api_, &ApiClient::invoice_export_failed, this, report_failure);
    connect(api_, &ApiClient::invoice_exported, this, [history, detail](const QString& path, const QString& id) {
        if (!detail->isHidden() && id == detail->invoice_id()) detail->export_finished(path);
        else history->export_finished(path);
    });
}

void AppController::show_invoice(const QString& id) {
    if (id.isEmpty() || invoice_business_id_.isEmpty() || !main_->dashboard_page()->has_business() ||
        (!api_->is_offline() && !accountManager_.is_logged_in())) return;
    auto* detail = main_->invoice_detail_page();
    detail->begin(invoice_business_id_, id);
    main_->show_page(detail);
    api_->get_saved_invoice(id);
}

void AppController::start_offline() {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "AppController.start_offline");
    if (accountManager_.is_logged_in())
        accountManager_.logOut();
    for (auto* button : main_->findChildren<QPushButton*>("offline_invoice_button")) {
        button->setEnabled(false); button->setText("Starting demo...");
    }
    api_->set_offline(true);
}

void AppController::exit_offline() {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "AppController.exit_offline");
    api_->set_offline(false);
    main_->set_offline(false);
    main_->dashboard_page()->populate_business_list(QJsonDocument(QJsonObject{}));
    main_->clear_navigation();
    page_navigation(Page::Landing);
}

void AppController::resource_saved(const QString& resource) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "AppController.resource_saved");
    auto* form = resource == "business" ? main_->business_settings_page()
        : resource == "client" ? main_->client_page()
        : resource == "stock" ? main_->stock_settings_page() : main_->account_settings_page();
    form->save_succeeded();
    if (resource == "business") api_->get_business_list();
    if (main_->items_page()->isVisible()) main_->items_page()->load_items();

}

/**
 * @brief Navigate between pages using the enum
 *
 * Uses a switch statement to navigate between pages using the
 * page enum. Frontend pages can call the enum from anywhere.
 *
 * @param page An enum containing the name of all the pages
 * @return Void
 * @pre All the pages should be built in the main page
 */
void AppController::page_navigation(Page page) {
    qCDebug(Infrastructure::Logging::ui) << "event=ui.navigation.requested page=" << static_cast<int>(page) << "offline=" << api_->is_offline();
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "AppController.page_navigation");
    if (page == Page::DefaultInvoiceSettings &&
        (!main_->dashboard_page()->has_business() || main_->dashboard_page()->active_business_is_member()))
        return;
    if (api_->is_offline() && (page == Page::AccountSettings || page == Page::Login || page == Page::Signup)) {
        qCDebug(Infrastructure::Logging::ui) << "event=ui.navigation.blocked reason=offline_mode";
        return;
    }
    if (api_->is_offline() && page == Page::Landing) {
        exit_offline();
        return;
    }
    if ((page == Page::NewInvoice || page == Page::NewClient || page == Page::StockSettings ||
         page == Page::StockInput || page == Page::Items || page == Page::Invoices) && !main_->dashboard_page()->has_business()) {
        qCDebug(Infrastructure::Logging::ui) << "event=ui.navigation.redirected reason=missing_business";
        main_->show_page(main_->dashboard_page());
        return;
    }
    switch (page) {
    case Page::Landing:
        main_->show_page(main_->landing_page());
        break;
    case Page::Login:
        main_->show_page(main_->login_page());
        break;
    case Page::Signup:
        main_->show_page(main_->signup_page());
        break;
    case Page::Dashboard:
        // Returning to the dashboard abandons the invoice flow: both steps and the
        // controller's draft are cleared, so the next invoice starts empty.
        if (!main_->restoring_navigation()) {
            api_->reset_invoice();
            main_->new_invoice_page()->reset_form(false);
            main_->new_invoice_stock_page()->reset_invoice();
        }
        main_->show_page(main_->dashboard_page());
        break;
    case Page::Items:
        main_->show_page(main_->items_page());
        main_->items_page()->load_items();
        break;
    case Page::Invoices:
        main_->show_page(main_->invoices_page());
        main_->invoices_page()->load_invoices();
        break;
    case Page::NewInvoice:
        if (main_->restoring_navigation()) {
            main_->show_page(main_->new_invoice_page());
            break;
        }
        main_->new_invoice_stock_page()->reset_invoice();
        main_->show_page(main_->new_invoice_page());
        main_->new_invoice_page()->prepare_invoice(main_->default_invoice_settings_page()->invoice_prefix(),
            main_->default_invoice_settings_page()->file_out_path());
        main_->new_invoice_page()->load_clients(true);
        break;
    case Page::StockInput:
        api_->get_stock_list();
        main_->show_page(main_->new_invoice_stock_page());
        break;
    case Page::NewClient:
        main_->show_page(main_->client_page());
        api_->get_business_items(true);
        break;
    case Page::BusinessSettings:
        main_->show_page(main_->business_settings_page());
        break;
    case Page::StockSettings:
        main_->show_page(main_->stock_settings_page());
        break;
    case Page::AccountSettings:
        main_->show_page(main_->account_settings_page());
        break;
    case Page::DefaultInvoiceSettings:
        main_->show_page(main_->default_invoice_settings_page());
        break;
    case Page::InvoiceBusinessChoice:
        main_->show_page(main_->dashboard_page());
        break;
    default:
        break;
    }
}
