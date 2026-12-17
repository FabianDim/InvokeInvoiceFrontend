#pragma once

#include <QMainWindow>
#include <QToolButton>
#include <QTabWidget>
#include <QStackedWidget>
#include <qlayout.h>
#include <QComboBox>
#include "UICode/Views/LoginPage.h"
#include "UICode/Views/LandingPage.h"
#include "Infrastructure/Enums/RouteEnums.h"
#include "UICode/Views/Dashboard.h"
#include "UICode/Views/NewInvoiceCreation.h"
#include "UICode/Views/NewInvoiceStock.h"
#include "UICode/Views/BusinessInvoiceChoice.h"
#include "UICode/Views/ManagementForm.h"
#include "UICode/Views/SignupPage.h"
#include "UICode/Views/ItemsPage.h"
#include "UICode/Views/InvoicesPage.h"
#include "UICode/Views/InvoiceDetailPage.h"
#include "UICode/Widgets/ReminderInbox.h"
#include "UICode/Views/DefaultInvoiceSettings.h"

namespace Invoke {
namespace Domain {
namespace Accounts {
class IAccountManager;
}
} // namespace Domain
} // namespace Invoke
class LandingPage;

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
} // namespace Ui
QT_END_NAMESPACE

namespace App {
namespace Views {
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    explicit MainWindow(Invoke::Domain::Accounts::IAccountManager& acctMgr, QWidget* parent = nullptr);
    ~MainWindow();
    void show_page(QWidget* widget);
    void set_offline(bool offline);
    void clear_navigation();
    void forget_stock_step();
    void reset_business_history();
    bool restoring_navigation() const { return restoring_; }

    LandingPage* landing_page();
    LoginPage* login_page();
    SignupPage* signup_page();
    Dashboard* dashboard_page();
    InvoiceDetailsInput* new_invoice_page();
    NewInvoiceStock* new_invoice_stock_page();
    BusinessInvoiceChoice* business_invoice_choice_page();
    ManagementForm* client_page();
    ManagementForm* business_settings_page();
    ManagementForm* stock_settings_page();
    ManagementForm* account_settings_page();
    ItemsPage* items_page();
    InvoicesPage* invoices_page();
    InvoiceDetailPage* invoice_detail_page() const { return invoice_detail_; }
    ReminderInbox* reminder_inbox() const { return inbox_; }
    void go_back() { move_history(-1); }
    DefaultInvoiceSettings* default_invoice_settings_page();

  signals:
    void history_page_requested(Page page);
    void history_invoice_requested(const QString& id);
    void logged_out();
    void offline_exit_requested();

  private:
    struct Destination {
        QWidget* widget;
        Page route;
        int section;
        QString invoice_id;
        bool operator==(const Destination&) const = default;
    };
    QList<Destination> history_;
    int cursor_ = -1;
    bool restoring_ = false;
    QToolButton* back_;
    QToolButton* forward_;
    void add_page(QWidget* widget, Page route);
    void record_destination();
    void move_history(int direction);
    void update_arrows();
    bool eventFilter(QObject* target, QEvent* event) override;
    Ui::MainWindow* ui;
    bool offline_ = false;
    QWidget* offline_banner_ = nullptr;

    /*App Setup*/

    QComboBox* pageComboBox;
    QStackedWidget* pagesStack;
    LandingPage* landingPage_ = nullptr;
    Dashboard* dashboard_page_ = nullptr;
    LoginPage* login_page_ = nullptr;
    SignupPage* signup_page_ = nullptr;
    BusinessInvoiceChoice* business_invoice_choice_ = nullptr;
    InvoiceDetailsInput* new_invoice_page_ = nullptr;
    NewInvoiceStock* new_invoice_stock_ = nullptr;
    ManagementForm* client_page_ = nullptr;
    ManagementForm* business_settings_page_ = nullptr;
    ManagementForm* stock_settings_page_ = nullptr;
    ManagementForm* account_settings_page_ = nullptr;
    ItemsPage* items_page_ = nullptr;
    InvoicesPage* invoices_page_ = nullptr;
    InvoiceDetailPage* invoice_detail_ = nullptr;
    ReminderInbox* inbox_ = nullptr;
    DefaultInvoiceSettings* default_invoice_settings_page_ = nullptr;
    QVBoxLayout* mainLayout();

    QAction* newAct;
    QAction* openAct;
    QAction* saveAct;

    // Account related actions
    QMenu* accountMenu;
    QAction* logoutAct;
    QAction* loginAct;

    void createMenus();
    void createAccountActions();

    Invoke::Domain::Accounts::IAccountManager& acctMgr;

    /*Landing page*/
};
} // namespace Views
} // namespace App
