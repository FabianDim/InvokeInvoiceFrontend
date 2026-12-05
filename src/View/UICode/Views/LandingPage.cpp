#include "View/UICode/Views/LandingPage.h"
#include "View/UiStyle.h"
#include "View/BrandLogo.h"

namespace App::Views {
LandingPage::LandingPage(Invoke::Domain::Accounts::IAccountManager&, QWidget* parent) : QWidget(parent) {
    title_widget_ = UiStyle::page_content(this);
    button_layout_ = new QWidget(title_widget_);
    inner_layout_ = new QVBoxLayout(title_widget_);
    createPageLayout();
    connect(register_button_, &QPushButton::clicked, this, &LandingPage::on_register_clicked);
    connect(login_button_, &QPushButton::clicked, this, &LandingPage::on_login_clicked);
}

void LandingPage::createPageLayout() {
    inner_layout_->setContentsMargins(0, 0, 0, 0);
    inner_layout_->setSpacing(16);
    inner_layout_->addWidget(brand_logo(title_widget_, 208), 0, Qt::AlignLeft);
    auto* title = UiStyle::label("Invoke Business Management System", title_widget_, "title");
    title->setObjectName("titleLabel");
    title->setAlignment(Qt::AlignLeft);
    title->setWordWrap(true);
    auto* subtitle = UiStyle::label("Manage invoices, stock and clients in one place.", title_widget_, "subtitle");
    subtitle->setAlignment(Qt::AlignLeft);
    subtitle->setWordWrap(true);
    inner_layout_->addWidget(title);
    inner_layout_->addWidget(subtitle);

    login_button_ = new QPushButton("Login", button_layout_);
    register_button_ = new QPushButton("Register", button_layout_);
    UiStyle::button(login_button_, "primary");
    UiStyle::button(register_button_);
    auto* buttons = new UiStyle::ActionRow(button_layout_);
    auto* button_container = new QVBoxLayout(button_layout_);
    button_container->setContentsMargins(0, 0, 0, 0);
    button_container->addWidget(buttons);
    buttons->addWidget(login_button_, 1);
    buttons->addWidget(register_button_, 1);
    inner_layout_->addWidget(button_layout_);
    auto* offline = new QPushButton("Try a demo invoice", this);
    offline->setObjectName("offline_invoice_button");
    UiStyle::button(offline);
    inner_layout_->addWidget(offline);
    auto* demo_hint = UiStyle::label("Try it for six hours without an account. Internet is required. Temporary records are cleared when the demo ends. PDF export sends invoice details to our service.", this, "subtitle");
    demo_hint->setWordWrap(true);
    demo_hint->setAlignment(Qt::AlignLeft);
    inner_layout_->addWidget(demo_hint);
    connect(offline, &QPushButton::clicked, this, &LandingPage::offline_requested);
}

void LandingPage::on_register_clicked() { emit navigate_to(Page::Signup); }
void LandingPage::on_login_clicked() { emit navigate_to(Page::Login); }
} // namespace App::Views
