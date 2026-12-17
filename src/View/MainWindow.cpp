#include "Infrastructure/Logging/Logging.h"
#include "View/MainWindow.h"
#include "Domain/Accounts/Interfaces/IAccountManager.h"
#include "Domain/Accounts/User.h"
#include "View/UICode/Views/LandingPage.h" // use forward slashes
#include <QMenuBar>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScopedValueRollback>
#include <QComboBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QAction>
#include <QIcon>
#include <QDebug>
#include <QWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QDesktopServices>
#include <QUrl>
#include "View/UiStyle.h"
#include "View/BrandLogo.h"
#include "Infrastructure/Enums/RouteEnums.h"

namespace {
class NavigationButton final : public QToolButton {
public:
    NavigationButton(int direction, QWidget* parent) : QToolButton(parent), direction_(direction) {}

protected:
    void paintEvent(QPaintEvent* event) override {
        QToolButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(width() / 2.0, height() / 2.0);
        painter.scale(direction_, 1);
        painter.setPen(QPen(palette().buttonText().color(), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath chevron;
        chevron.moveTo(-2.5, -5);
        chevron.lineTo(2.5, 0);
        chevron.lineTo(-2.5, 5);
        painter.drawPath(chevron);
    }

private:
    const int direction_;
};
}

App::Views::MainWindow::MainWindow(Invoke::Domain::Accounts::IAccountManager& acctMgr, QWidget* parent)
    : QMainWindow(parent), newAct(nullptr), openAct(nullptr), saveAct(nullptr), loginAct(nullptr),
      logoutAct(nullptr), acctMgr(acctMgr), pagesStack(new QStackedWidget(this)) {

    auto* central = new QWidget(this);
    auto* vbox = new QVBoxLayout(central);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->setSpacing(0);
    setCentralWidget(central);

    auto* brand_bar = new QFrame(central);
    brand_bar->setObjectName("brand_bar");
    auto* brand_layout = new QHBoxLayout(brand_bar);
    brand_layout->setContentsMargins(28, 12, 28, 12);
    brand_layout->setSpacing(12);
    auto* navigation = new QHBoxLayout;
    navigation->setSpacing(6);
    brand_layout->addLayout(navigation);
    auto navigation_button = [&](const QString& name, const QString& label, int direction) {
        auto* button = new NavigationButton(direction, brand_bar);
        button->setObjectName(name);
        button->setAccessibleName(label);
        button->setToolTip(label);
        button->setFixedSize(36, 36);
        button->setFocusPolicy(Qt::StrongFocus);
        connect(button, &QToolButton::clicked, this, [this, direction] { move_history(direction); });
        navigation->addWidget(button);
        return button;
    };
    back_ = navigation_button("navigation_back", tr("Back"), -1);
    forward_ = navigation_button("navigation_forward", tr("Forward"), 1);
    brand_layout->addWidget(brand_logo(brand_bar));
    brand_layout->addStretch();
    brand_layout->addWidget(UiStyle::label("INVOICE WORKSPACE", brand_bar, "brandCaption"));
    inbox_ = new ReminderInbox(brand_bar);
    brand_layout->addWidget(inbox_);
    vbox->addWidget(brand_bar);

    offline_banner_ = new QWidget(central);
    offline_banner_->setObjectName("offline_banner");
    auto* demo_layout = new QHBoxLayout(offline_banner_);
    auto* demo_label =
        UiStyle::label("Six-hour demo: internet is required. Records are cleared when the demo ends. Export sends invoice details to our PDF service.", offline_banner_, "status");
    demo_label->setWordWrap(true);
    auto* exit_demo = new QPushButton("Exit demo", offline_banner_);
    exit_demo->setObjectName("exit_offline_button");
    UiStyle::button(exit_demo);
    demo_layout->addWidget(demo_label, 1);
    demo_layout->addWidget(exit_demo);
    connect(exit_demo, &QPushButton::clicked, this, &MainWindow::offline_exit_requested);
    vbox->addWidget(offline_banner_);
    offline_banner_->hide();

    // Top control(s)
    // pageComboBox->addItem("Landing Page");
    // vbox->addWidget(pageComboBox);

    // Pages
    auto* business_invoice_choice = business_invoice_choice_page();
    auto* landing = landing_page();
    auto* invoice = new_invoice_page();
    auto* client = client_page();
    auto* business = business_settings_page();
    auto* stock = stock_settings_page();
    auto* account = account_settings_page();
    invoice_detail_ = new InvoiceDetailPage(this);
    add_page(invoice_detail_, Page::InvoiceDetail);

    // Start at login so the account flow always establishes the current user first.
    QWidget* start_page = login_page();
    pagesStack->setCurrentWidget(start_page);
    record_destination();
    qApp->installEventFilter(this);

    vbox->addWidget(pagesStack, /*stretch*/ 1);

    // Menus & actions
    createAccountActions();
    createMenus();
    connect(loginAct, &QAction::triggered, this, [this]() { show_page(login_page()); });
    connect(logoutAct, &QAction::triggered, this, [this]() {
        clear_navigation();
        this->acctMgr.logOut();
        emit logged_out();
        loginAct->setVisible(true);
        logoutAct->setVisible(false);
        show_page(landing_page());
    });
    // Window bits
    setWindowTitle("Invoke Business Management System");
}

App::Views::MainWindow::~MainWindow() { qApp->removeEventFilter(this); }

App::Views::InvoicesPage* App::Views::MainWindow::invoices_page() {
    if (!invoices_page_) {
        invoices_page_ = new InvoicesPage(this);
        add_page(invoices_page_, Page::Invoices);
    }
    return invoices_page_;
}

App::Views::ItemsPage* App::Views::MainWindow::items_page() {
    if (!items_page_) {
        items_page_ = new ItemsPage(this);
        add_page(items_page_, Page::Items);
    }
    return items_page_;
}

void App::Views::MainWindow::createMenus() {
    accountMenu = menuBar()->addMenu(tr("&Account"));
    accountMenu->addAction(loginAct);
    accountMenu->addAction(logoutAct);
    loginAct->setVisible(!offline_ && !acctMgr.is_logged_in());
    logoutAct->setVisible(!offline_ && acctMgr.is_logged_in());
    auto* help_menu = menuBar()->addMenu(tr("&Help"));
    const QUrl help_url("https://invokesystems.app/help/");
    auto* guides = help_menu->addAction(tr("Help && guides"));
    guides->setObjectName("help_guides_action");
    guides->setProperty("destination", help_url);
    connect(guides, &QAction::triggered, this, [help_url] {
        QDesktopServices::openUrl(help_url);
    });
}

void App::Views::MainWindow::createAccountActions() {
    loginAct = new QAction(tr("&Login"), this);
    logoutAct = new QAction(tr("&Logout"), this);
}

// application could pass in the page instance instead of using a switch
void App::Views::MainWindow::set_offline(bool offline) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "MainWindow.set_offline");
    clear_navigation();
    invoice_detail_->clear();
    inbox_->set_context({}, {}, offline);
    offline_ = offline;
    offline_banner_->setVisible(offline);
    setWindowTitle(offline ? "Invoke Business Management System (Demo)" : "Invoke Business Management System");
    accountMenu->menuAction()->setVisible(!offline);
    dashboard_page()->set_offline(offline);
    new_invoice_stock_page()->set_offline(offline);
    new_invoice_page()->reset_form();
    items_page()->business_selected({});
    invoices_page()->business_selected({});
    default_invoice_settings_page()->set_business({}, offline);
    for (auto* form : {client_page(), business_settings_page(), stock_settings_page(), account_settings_page()})
        form->set_offline(offline);
}

void App::Views::MainWindow::show_page(QWidget* widget) {
    if (!widget)
        return;
    qCDebug(Infrastructure::Logging::ui) << "event=ui.page.shown page="
                                         << (widget ? widget->metaObject()->className() : "null");
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "MainWindow.show_page");
    dashboard_page()->set_logged_in(acctMgr.is_logged_in());
    loginAct->setVisible(!offline_ && !acctMgr.is_logged_in());
    logoutAct->setVisible(!offline_ && acctMgr.is_logged_in());
    if (widget == account_settings_page_) {
        const auto user = !offline_ && acctMgr.is_logged_in() ? acctMgr.getAccount() : nullptr;
        account_settings_page_->set_account_details(user ? QString::fromStdString(user->getFirstName()) : QString{},
                                                    user ? QString::fromStdString(user->getLastName()) : QString{},
                                                    user ? QString::fromStdString(user->getEmail()) : QString{});
    }
    pagesStack->setCurrentWidget(widget);
    record_destination();
    // A navigation starts a fresh view of the page, even if the user previously
    // scrolled to the bottom of a long form. Repeat after layout/focus settles.
    for (auto* scroll : widget->findChildren<QScrollArea*>()) {
        scroll->verticalScrollBar()->setValue(0);
        scroll->horizontalScrollBar()->setValue(0);
        QTimer::singleShot(0, scroll, [scroll]() {
            scroll->verticalScrollBar()->setValue(0);
            scroll->horizontalScrollBar()->setValue(0);
        });
    }
}

App::Views::LandingPage* App::Views::MainWindow::landing_page() {
    if (!landingPage_) {
        landingPage_ = new App::Views::LandingPage(acctMgr, this);
        add_page(landingPage_, Page::Landing);
    }
    return landingPage_;
}

App::Views::LoginPage* App::Views::MainWindow::login_page() {
    if (!login_page_) {
        login_page_ = new App::Views::LoginPage(this);
        add_page(login_page_, Page::Login);
    }
    return login_page_;
}

App::Views::SignupPage* App::Views::MainWindow::signup_page() {
    if (!signup_page_) {
        signup_page_ = new App::Views::SignupPage(this);
        add_page(signup_page_, Page::Signup);
    }
    return signup_page_;
}

App::Views::Dashboard* App::Views::MainWindow::dashboard_page() {
    if (!dashboard_page_) {
        dashboard_page_ = new App::Views::Dashboard(this);
        add_page(dashboard_page_, Page::Dashboard);
    }
    return dashboard_page_;
}

App::Views::DefaultInvoiceSettings* App::Views::MainWindow::default_invoice_settings_page() {
    if (!default_invoice_settings_page_) {
        default_invoice_settings_page_ = new DefaultInvoiceSettings(this);
        add_page(default_invoice_settings_page_, Page::DefaultInvoiceSettings);
    }
    return default_invoice_settings_page_;
}

App::Views::InvoiceDetailsInput* App::Views::MainWindow::new_invoice_page() {
    if (!new_invoice_page_) {
        new_invoice_page_ = new App::Views::InvoiceDetailsInput(this);
        add_page(new_invoice_page_, Page::NewInvoice);
    }
    return new_invoice_page_;
}

App::Views::NewInvoiceStock* App::Views::MainWindow::new_invoice_stock_page() {
    if (!new_invoice_stock_) {
        new_invoice_stock_ = new App::Views::NewInvoiceStock(this);
        add_page(new_invoice_stock_, Page::StockInput);
    }
    return new_invoice_stock_;
}

App::Views::BusinessInvoiceChoice* App::Views::MainWindow::business_invoice_choice_page() {
    if (!business_invoice_choice_) {
        business_invoice_choice_ = new App::Views::BusinessInvoiceChoice(this);
        add_page(business_invoice_choice_, Page::InvoiceBusinessChoice);
    }
    return business_invoice_choice_;
}

App::Views::ManagementForm* App::Views::MainWindow::client_page() {
    if (!client_page_) {
        client_page_ = new ManagementForm(Domain::Records::RecordDefinition::for_resource("client"), this);
        add_page(client_page_, Page::NewClient);
    }
    return client_page_;
}

App::Views::ManagementForm* App::Views::MainWindow::business_settings_page() {
    if (!business_settings_page_) {
        business_settings_page_ = new ManagementForm(Domain::Records::RecordDefinition::for_resource("business"), this);
        add_page(business_settings_page_, Page::BusinessSettings);
    }
    return business_settings_page_;
}

App::Views::ManagementForm* App::Views::MainWindow::stock_settings_page() {
    if (!stock_settings_page_) {
        stock_settings_page_ = new ManagementForm(Domain::Records::RecordDefinition::for_resource("stock"), this);
        add_page(stock_settings_page_, Page::StockSettings);
    }
    return stock_settings_page_;
}

App::Views::ManagementForm* App::Views::MainWindow::account_settings_page() {
    if (!account_settings_page_) {
        account_settings_page_ =
            new ManagementForm("Account Settings", "account", {"First name", "Last name", "Email", "Current password", "New password", "Confirm password"}, this);
        add_page(account_settings_page_, Page::AccountSettings);
    }
    return account_settings_page_;
}

void App::Views::MainWindow::add_page(QWidget* widget, Page route) {
    widget->setProperty("navigationRoute", static_cast<int>(route));
    pagesStack->addWidget(widget);
    auto section_changed = [this, widget] {
        if (pagesStack->currentWidget() == widget) record_destination();
    };
    if (auto* tabs = widget->findChild<QTabWidget*>())
        connect(tabs, &QTabWidget::currentChanged, this, section_changed);
    if (route == Page::Signup)
        connect(signup_page_, &SignupPage::section_changed, this, section_changed);
}

void App::Views::MainWindow::record_destination() {
    if (restoring_) return;
    auto* widget = pagesStack->currentWidget();
    if (!widget || !widget->property("navigationRoute").isValid()) return;
    const auto route = static_cast<Page>(widget->property("navigationRoute").toInt());
    auto* tabs = widget->findChild<QTabWidget*>();
    int section = 0;
    if (tabs) section = tabs->currentIndex();
    else if (route == Page::Signup && signup_page_->verification_visible()) section = 1;
    const Destination destination{widget, route, section,
        route == Page::InvoiceDetail ? invoice_detail_->invoice_id() : QString{}};
    if (cursor_ >= 0 && history_[cursor_] == destination) return;
    history_.resize(cursor_ + 1);
    history_.append(destination);
    ++cursor_;
    update_arrows();
}

void App::Views::MainWindow::clear_navigation() {
    history_.clear();
    cursor_ = -1;
    update_arrows();
}

void App::Views::MainWindow::forget_stock_step() {
    for (int i = history_.size() - 1; i >= 0; --i) {
        if (history_[i].route != Page::StockInput) continue;
        history_.removeAt(i);
        if (i <= cursor_) --cursor_;
    }
    update_arrows();
}

void App::Views::MainWindow::update_arrows() {
    bool can_leave = true;
    if (auto* page = pagesStack->currentWidget()) {
        for (auto* button : page->findChildren<QPushButton*>()) {
            if (button->property("navigationLeaveGuard").toBool() && !button->isEnabled()) {
                can_leave = false;
                break;
            }
        }
    }
    back_->setEnabled(can_leave && cursor_ > 0);
    if (inbox_) inbox_->setEnabled(can_leave);
    forward_->setEnabled(can_leave && cursor_ >= 0 && cursor_ + 1 < history_.size());
}

void App::Views::MainWindow::move_history(int direction) {
    const int next = cursor_ + direction;
    if (!(direction < 0 ? back_ : forward_)->isEnabled()) return;
    if (restoring_ || cursor_ < 0 || next < 0 || next >= history_.size() ||
        QApplication::activeModalWidget() || QApplication::activePopupWidget()) return;
    const auto target = history_[next];
    const bool public_page = target.route == Page::Login || target.route == Page::Landing || target.route == Page::Signup;
    if (!public_page && !offline_ && !acctMgr.is_logged_in()) {
        clear_navigation();
        emit history_page_requested(Page::Login);
        return;
    }
    {
        QScopedValueRollback<bool> replay(restoring_, true);
        if (target.route == Page::InvoiceDetail)
            emit history_invoice_requested(target.invoice_id);
        else if (pagesStack->currentWidget() != target.widget)
            emit history_page_requested(target.route);
        if (pagesStack->currentWidget() == target.widget && next < history_.size() && history_[next] == target) {
            if (auto* tabs = target.widget->findChild<QTabWidget*>()) tabs->setCurrentIndex(target.section);
            else if (target.route == Page::Signup) signup_page_->restore_section(target.section == 1);
            cursor_ = next;
        }
    }
    record_destination();
    update_arrows();
}

bool App::Views::MainWindow::eventFilter(QObject* target, QEvent* event) {
    if (event->type() == QEvent::EnabledChange && target->property("navigationLeaveGuard").toBool()) {
        auto* guard = qobject_cast<QWidget*>(target);
        if (guard && guard->window() == this) update_arrows();
    }
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease ||
        event->type() == QEvent::MouseButtonDblClick) {
        const auto* widget = qobject_cast<QWidget*>(target);
        const auto button = static_cast<QMouseEvent*>(event)->button();
        if (widget && widget->window() == this && !QApplication::activeModalWidget() &&
            !QApplication::activePopupWidget() && (button == Qt::BackButton || button == Qt::ForwardButton)) {
            if (event->type() == QEvent::MouseButtonPress) move_history(button == Qt::BackButton ? -1 : 1);
            event->accept();
            return true;
        }
    }
    return QMainWindow::eventFilter(target, event);
}

void App::Views::MainWindow::reset_business_history() {
    clear_navigation();
    if (pagesStack->currentWidget() == dashboard_page_) record_destination();
}
