#pragma once
#include "Contract.h"
#include <QJsonObject>

#include "pch.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QPointer>
#include <QDeadlineTimer>
#include <QTimer>
#include <QDateTime>
#include "Application/Business/BusinessAccessAction.h"
#include "Application/Invoices/OfflineInvoiceSession.h"
#include "Domain/Accounts/Interfaces/IAccountManager.h"

namespace Infrastructure::Http {
class GoogleDesktopFlow;
namespace ApiContract {
inline constexpr auto client_version = InvoiceApi::version;
}
class ApiClient : public QObject {
    Q_OBJECT
  public:
    explicit ApiClient(const QUrl& baseUrl, Invoke::Domain::Accounts::IAccountManager* mgr, QObject* parent = nullptr);
    void set_offline(bool offline);
    bool demo_ready() const { return offline_ && !demo_token_.isEmpty() && !demo_deadline_.hasExpired() && !demo_lease_.hasExpired(); }
    QString demo_session_id() const { return demo_id_; }
    bool is_offline() const {
        return offline_;
    }

  public slots:
    void get_account_plan();
    void get_register(const QString& from, const QString& through, const QString& path);
    void get_invoices(int offset = 0);
    void set_invoice_paid(const QString& id, bool paid);
    void export_saved_invoice(const QString& id, const QString& path);
    void restore_remembered_session();
    void do_google_auth(bool signup, bool remember);
    void set_website_password_with_google(const QString& new_password);
    bool is_google_account() const { return google_account_; }
    bool google_auth_is_website_password() const { return google_website_password_; }
    void cancel_google_auth();
    bool google_auth_pending() const { return google_auth_pending_; }
    bool google_auth_is_signup() const { return google_auth_signup_; }
    void do_login(const QString& email, const QString& password, bool remember);
    void do_signup(const QJsonDocument& details);
    void verify_email(const QString& email, const QString& code);
    void resend_verification(const QString& email);
    void verification_request(const QString& path, const QJsonObject& payload, bool resend);
    void get_business_list();
    void request_business_access(Application::Business::BusinessAccessAction action, const QString& business_id,
                                 const QString& value);
    void save_invoice_settings(const QJsonObject& settings);
    void get_stock_list();
    void logout_all_sessions();
    void change_password(const QString& current_password, const QString& new_password);
    void delete_record(const QString& resource, const QJsonObject& data, quint64 request_id);
    void update_record(const QString& resource, const QJsonObject& data, quint64 request_id);
    void business_selected(const QJsonObject& biz);
    void invoice_details(const QJsonDocument& invoice);
    void reset_invoice();
    void preview_invoice(const QJsonArray& items, const QJsonObject& adjustment);
    void stock_list(const QJsonDocument& stock);
    void finish_stock_list(const QJsonDocument& stock, const QString& shortage_policy);
    void save_resource(const QString& resource, const QJsonDocument& data);
    void save_invoice_stock(const QJsonDocument& item, quint64 request_id);
    void get_business_items(bool refresh = false);
    void clear_session();
  signals:
    void demo_started();
    void demo_ended(const QString& message);
    void account_plan_received(const QString& plan);
    void password_changed();
    void all_sessions_logged_out();
    void logout_all_sessions_failed(const QString& message);
    void password_change_failed(const QString& message);
    void record_deleted(quint64 request_id);
    void record_delete_failed(const QString& message, quint64 request_id);
    void record_updated(quint64 request_id);
    void record_update_failed(const QString& message, quint64 request_id);
    void register_received(const QString& path, const QJsonArray& rows);
    void invoices_received(const QJsonDocument& records);
    void invoice_history_failed(const QString& message);
    void invoice_payment_updated(const QString& id, bool paid);
    void invoice_payment_failed(const QString& message);
    void invoice_exported(const QString& path);
    void invoice_export_failed(const QString& message);
    void invoice_export_wait(int seconds);
    void business_created(const QString& id);
    void business_list_loading();
    void business_list_failed(const QString& message);
    void invoice_settings_saved();
    void invoice_settings_failed(const QString& message);
    void invoice_number_assigned(const QString& number);
    void business_list_received(const QJsonDocument& list);
    void business_access_lost(const QString& business_id);
    void business_access_finished(Application::Business::BusinessAccessAction action, const QString& business_id,
                                  const QJsonDocument& result, const QString& error);
    void stock_list_received(const QJsonDocument& list);
    void invoice_started();
    void invoice_failed(const QString& message);
    void pdf_generated(const QString& path);
    void invoice_reviewed(const QJsonObject& result);
    void pdf_failed(const QString& message);
    void stock_shortage(const QJsonArray& items);
    void login_succeeded();
    void google_auth_status(bool signup, bool pending, const QString& message);
    void google_website_password_status(bool pending, bool can_cancel, const QString& message);
    void google_website_password_set();
    void google_account_changed(bool google_account);
    void remembered_session_expired();
    void remember_me_notice(const QString& message);
    void login_failed(const QString& message, bool credentials_rejected = false);
    void signup_succeeded();
    void verification_required(const QString& email);
    void verification_succeeded();
    void verification_failed(const QString& message);
    void verification_code_sent();
    void signup_failed(const QString& message);
    void resource_saved(const QString& resource);
    void resource_save_failed(const QString& message);
    void business_items_received(const QJsonDocument& items);
    void business_items_failed(const QString& message);
    void invoice_stock_saved(const QJsonDocument& item, quint64 request_id);
    void invoice_stock_save_failed(const QString& message, quint64 request_id);

  private:
    void clear_session_state(bool revoke_credentials);
    QString remember_store_key() const;
    void write_remembered_session(const QByteArray& credential, const QDateTime& expiry);
    void clear_remembered_storage();
    void revoke_token(const QByteArray& credential);
    void accept_authenticated_identity(const QByteArray& token, const QJsonObject& identity);
    void watch_remembered_expiry();
    QByteArray remembered_token_;
    QDateTime remembered_expiry_;
    QTimer* remembered_timer_ = nullptr;
    bool restoring_ = false;
    QByteArray demo_token_;
    QString demo_id_;
    QString demo_created_, demo_expires_;
    QDeadlineTimer demo_deadline_{0}, demo_lease_{0};
    QElapsedTimer demo_checked_;
    QTimer* demo_timer_ = nullptr;
    bool demo_check_pending_ = false;
    void request_demo_session(bool start);
    bool check_demo();
    void end_demo(const QString& message);
    bool demo_pdf_busy_ = false;
    QDeadlineTimer demo_pdf_deadline_{0};
    void request_demo_pdf(const QJsonObject& record,
                          std::function<void(const QByteArray&)> success,
                          std::function<void(const QString&)> failure);
    QDeadlineTimer invoice_export_deadline_{0};
    bool invoice_export_busy_ = false;
    quint64 invoice_list_generation_ = 0;
    bool offline_ = false;
    Application::Invoices::OfflineInvoiceSession offline_session_;
    bool loginInProgress_ = false;
    bool google_auth_pending_ = false;
    bool google_auth_signup_ = false;
    bool google_website_password_ = false;
    bool google_website_password_saving_ = false;
    bool google_account_ = false;
    void start_google_auth(bool signup, bool remember, const QString& website_password);
    quint64 google_auth_generation_ = 0;
    GoogleDesktopFlow* google_flow_ = nullptr;
    void finish_google_auth(const QString& message);
    void exchange_google_code(const QJsonObject& payload, bool remember);
    bool server_session_active_ = false;
    QPointer<QNetworkReply> login_reply_;
    QPointer<QNetworkReply> logout_reply_;
    Invoke::Domain::Accounts::IAccountManager* account_manager_;
    QNetworkAccessManager* networkManager_;
    QUrl baseUrl_;
    QByteArray session_token_;
    QNetworkRequest make_request(const QUrl& url) const;
    QString current_business_id_;
    QJsonObject current_business_;
    QString invoice_directory_;
    QString invoice_filename_;
    QString invoice_review_id_;
    quint64 invoice_generation_ = 0;
    void invalidate_business_items();
    QJsonDocument business_items_cache_;
    QElapsedTimer business_items_age_;
    QPointer<QNetworkReply> business_items_reply_;
    quint64 business_items_generation_ = 0;
    quint64 session_generation_ = 0;
    quint64 account_plan_generation_ = 0;
    quint64 business_access_generation_ = 0;
    void post_resource(const QString& resource,
                       const QJsonDocument& data,
                       const QJsonDocument& invoice_item = {},
                       quint64 request_id = 0);
};
} // namespace Infrastructure::Http
