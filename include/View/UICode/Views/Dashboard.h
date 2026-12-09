#pragma once
#include "pch.h"
#include "Application/Business/BusinessAccessAction.h"
#include <QWidget>
#include <QLabel>
#include <QButtonGroup>
#include <QComboBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <qlayout.h>
#include "Infrastructure/Enums/RouteEnums.h"
#include <qpushbutton.h>

namespace App {
namespace Views {
class BusinessAccessDialog;

class Dashboard : public QWidget {
    Q_OBJECT
  public:
    Dashboard(QWidget* parent = nullptr);
    ~Dashboard() = default;
    bool has_business() const;
    bool active_business_is_member() const;
    void forget_business(const QString& id);
    void set_offline(bool offline);
    void set_logged_in(bool logged_in);

  public slots:
    void set_account_plan(const QString& plan);
    void set_google_account(bool google_account);
    void business_access_finished(Application::Business::BusinessAccessAction action, const QString& business_id,
                                  const QJsonDocument& result, const QString& error);
    void select_after_loading(const QString& id) { pending_business_id_ = id; }
    void set_loading(bool loading);
    void set_error(const QString& message);
    void populate_business_list(const QJsonDocument& list);

  private:
    QWidget* subscription_banner_ = nullptr;
    QLabel* subscription_banner_text_ = nullptr;
    bool free_plan_ = false;
    bool google_account_ = false;
    bool banner_dismissed_ = false;
    void update_subscription_banner();
    QString pending_business_id_;
    bool offline_ = false;
    bool logged_in_ = false;
    void create_page_layout();
    QButtonGroup* button_group_;
    void button_connections();
    void update_business_selection();
    void update_access_controls();
    void reset_access_dialogs(bool include_invitations);
    BusinessAccessDialog* manage_access_;
    BusinessAccessDialog* business_invitations_;
    QPushButton* manage_access_button_;
    QPushButton* invitations_button_;
    QLabel* manage_access_hint_;
    QString access_business_id_;
    QComboBox* business_select_;
    QLabel* loading_label_;
    QPushButton* retry_businesses_button_;
    QPushButton* invoice_button;
    QPushButton* client_button;
    QPushButton* business_button;
    QPushButton* stock_button;
    QPushButton* account_button;
    QPushButton* items_button;
    QPushButton* invoices_button;
    QPushButton* default_invoice_settings_button;

  signals:
    void account_plan_requested();
    void dash_navigation(Page page);
    void business_chosen(const QJsonObject& business);
    void retry_businesses();
    void business_access_requested(Application::Business::BusinessAccessAction action, const QString& business_id,
                                   const QString& value);
  protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;
};
} // namespace Views
} // namespace App
