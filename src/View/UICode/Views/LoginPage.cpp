#include "Infrastructure/Logging/Logging.h"
#include "View/UICode/Views/LoginPage.h"
#include <QDebug>
#include <QFormLayout>
#include <QLabel>
#include <QDesktopServices>
#include <QUrl>
#include <QRegularExpressionValidator>
#include <QProgressBar>
#include <QPropertyAnimation>
#include <QGraphicsOpacityEffect>
#include <QStyle>
#include "View/UiStyle.h"
using namespace App::Views;

LoginPage::LoginPage(QWidget* parent) : QWidget(parent) {
    parent_widget_ = UiStyle::page_content(this, 560);
    form_layout_ = new QWidget(parent_widget_);
    button_layout_ = new QWidget(form_layout_);
    remember_me_layout_ = new QWidget(form_layout_);
    inner_layout_ = new QVBoxLayout(parent_widget_);

    createPageLayout();
}

void LoginPage::createPageLayout() {
    inner_layout_->setContentsMargins(0, 0, 0, 0);
    inner_layout_->setSpacing(14);
    auto* title = new QLabel("Welcome back", parent_widget_);
    title->setObjectName("titleLabel");
    title->setProperty("role", "title");
    title->setAlignment(Qt::AlignLeft);
    auto* subtitle = new QLabel("Sign in to continue to your invoice workspace.", parent_widget_);
    subtitle->setObjectName("subtitleLabel");
    subtitle->setProperty("role", "subtitle");
    subtitle->setWordWrap(true);
    subtitle->setAlignment(Qt::AlignLeft);
    email_input_ = new QLineEdit(form_layout_);
    password_input_ = new QLineEdit(form_layout_);
    email_input_->setProperty("role", "input");
    password_input_->setProperty("role", "input");
    login_button_ = new QPushButton("Login", button_layout_);
    status_label_ = UiStyle::label("", button_layout_, "status");
    status_label_->setObjectName("sign_in_feedback_text");
    status_label_->hide();
    login_button_->setObjectName("login_button_");
    UiStyle::button(login_button_, "primary");
    status_label_->setProperty("role", "status");
    status_label_->setWordWrap(true);
    email_input_->setPlaceholderText("you@example.com");
    password_input_->setPlaceholderText("Your password");
    password_input_->setEchoMode(QLineEdit::Password);
    password_input_->setMaxLength(72);

    connect(login_button_, &QPushButton::clicked, this, &LoginPage::on_login_clicked);

    connect(password_input_, &QLineEdit::returnPressed, login_button_, &QPushButton::click);

    auto* form = new QFormLayout(form_layout_);
    form->setSpacing(10);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setRowWrapPolicy(QFormLayout::WrapAllRows);

    remember_me_ = new QCheckBox("Trust this device for 30 days");
    remember_me_->setChecked(true);
    auto* email_label = UiStyle::input_label("Email", form_layout_, true);
    email_label->setBuddy(email_input_);
    auto* password_label = UiStyle::input_label("Password", form_layout_, true);
    password_label->setBuddy(password_input_);
    form->addRow(email_label, email_input_);
    form->addRow(password_label, password_input_);

    UiStyle::form(form, true);
    auto* buttons = new UiStyle::ActionRow(button_layout_);
    auto* button_container = new QVBoxLayout(button_layout_);
    button_container->setContentsMargins(0, 0, 0, 0);
    button_container->addWidget(buttons);
    buttons->addWidget(login_button_, 1);
    auto* signup_button = new QPushButton("Create an account", button_layout_);
    UiStyle::button(signup_button);
    buttons->addWidget(signup_button, 1);
    connect(signup_button, &QPushButton::clicked, this, [this]() { emit navigate_to(Page::Signup); });

    auto* remember = new QHBoxLayout(remember_me_layout_);
    remember->setContentsMargins(0, 0, 0, 0);
    remember->addWidget(remember_me_);
    remember->addStretch();
    auto* forgot = new QPushButton("Forgot your password?", remember_me_layout_);
    forgot->setObjectName("forgot_password_button");
    UiStyle::button(forgot, "link");
    forgot->setProperty("controlSize", "link");
    forgot->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    remember->addWidget(forgot);
    connect(forgot, &QPushButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl("https://invokesystems.app/reset-password/"));
    });

    inner_layout_->addWidget(UiStyle::label("YOUR BUSINESS, IN GOOD ORDER", parent_widget_, "eyebrow"));
    inner_layout_->addWidget(title);
    inner_layout_->addWidget(subtitle);
    inner_layout_->addWidget(form_layout_);
    inner_layout_->addWidget(remember_me_layout_);
    inner_layout_->addWidget(button_layout_);
    verification_ = new QWidget(parent_widget_);
    auto* verification_layout = new QVBoxLayout(verification_);
    verification_layout->setContentsMargins(0, 0, 0, 0);
    verification_layout->setSpacing(10);
    verification_hint_ = UiStyle::label("", verification_, "subtitle");
    verification_hint_->setWordWrap(true);
    verification_layout->addWidget(verification_hint_);
    code_input_ = new QLineEdit(verification_);
    code_input_->setObjectName("sign_in_code");
    code_input_->setMaxLength(6);
    code_input_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,6}"), code_input_));
    code_input_->setPlaceholderText("6-digit code");
    auto* code_label = UiStyle::input_label("Verification code", verification_, true);
    code_label->setBuddy(code_input_);
    verification_layout->addWidget(code_label);
    verification_layout->addWidget(code_input_);
    verify_button_ = new QPushButton("Verify and continue", verification_);
    verify_button_->setObjectName("verify_sign_in_button");
    UiStyle::button(verify_button_, "primary");
    verification_layout->addWidget(verify_button_);
    connect(verify_button_, &QPushButton::clicked, this, [this]() {
        if (code_input_->text().size() != 6) { show_error("Enter the six-digit code."); return; }
        set_busy(true);
        emit verify_requested(code_input_->text());
    });
    connect(code_input_, &QLineEdit::returnPressed, verify_button_, &QPushButton::click);
    auto* restart = new QPushButton("Back to sign in / request a new email code", verification_);
    UiStyle::button(restart, "link");
    verification_layout->addWidget(restart);
    connect(restart, &QPushButton::clicked, this, [this]() { emit verification_cancelled(); reset_verification(); });
    verification_->hide();
    inner_layout_->addWidget(verification_);
    sign_in_progress_ = new QProgressBar(parent_widget_);
    sign_in_progress_->setObjectName("sign_in_progress");
    sign_in_progress_->setAccessibleName("Signing in. Please wait.");
    sign_in_progress_->setRange(0, 0); sign_in_progress_->setTextVisible(false);
    sign_in_progress_->setFixedHeight(5); sign_in_progress_->hide();
    inner_layout_->addWidget(sign_in_progress_);
    status_container_ = new QWidget(parent_widget_);
    status_container_->setObjectName("sign_in_feedback");
    auto* feedback_row = new QHBoxLayout(status_container_);
    feedback_row->setContentsMargins(12, 10, 12, 10); feedback_row->setSpacing(10);
    status_icon_ = new QLabel(status_container_);
    status_icon_->setObjectName("sign_in_feedback_icon");
    status_icon_->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(20, 20));
    status_icon_->setFixedSize(20, 20); status_icon_->hide();
    feedback_row->addWidget(status_icon_); feedback_row->addWidget(status_label_, 1);
    auto* opacity = new QGraphicsOpacityEffect(status_container_);
    status_container_->setGraphicsEffect(opacity);
    feedback_animation_ = new QPropertyAnimation(opacity, "opacity", this);
    feedback_animation_->setObjectName("sign_in_feedback_animation");
    feedback_animation_->setDuration(320); feedback_animation_->setStartValue(0.35); feedback_animation_->setEndValue(1.0);
    status_container_->hide(); inner_layout_->addWidget(status_container_);
    auto* offline = new QPushButton("Try a demo invoice", this);
    offline->setObjectName("offline_invoice_button");
    UiStyle::button(offline);
    inner_layout_->addWidget(offline);
    auto* demo_hint = UiStyle::label(
        "Try it for six hours without an account. Internet is required. Temporary records are cleared when the demo ends. PDF export sends invoice details to our service.", this, "subtitle");
    demo_hint->setWordWrap(true);
    demo_hint->setAlignment(Qt::AlignLeft);
    inner_layout_->addWidget(demo_hint);
    connect(offline, &QPushButton::clicked, this, &LoginPage::offline_requested);

}

void LoginPage::on_login_clicked() {
    QString email = email_input_->text();
    QString password = password_input_->text();
    const QString trimmed_email = email.trimmed();
    qCDebug(Infrastructure::Logging::auth) << "event=ui.login.submitted";
    set_busy(true);
    emit login_requested(trimmed_email, password, remember_me_->isChecked());

    password_input_->selectAll();
}

void LoginPage::set_status(const QString& message) {
    feedback_animation_->stop();
    static_cast<QGraphicsOpacityEffect*>(status_container_->graphicsEffect())->setOpacity(1.0);
    status_icon_->hide();
    UiStyle::message(status_label_, message);
    status_container_->setVisible(!message.isEmpty());
}
void LoginPage::show_error(const QString& message) {
    set_busy(false); set_status(message);
    status_icon_->setVisible(!message.isEmpty());
    if (!message.isEmpty()) feedback_animation_->start();
}
void LoginPage::show_verification(const QString& step) {
    if (step != "email") return;
    password_input_->clear(); code_input_->clear();
    form_layout_->hide(); remember_me_layout_->hide(); button_layout_->hide(); verification_->show();
    verification_hint_->setText("Enter the sign-in code sent to your email. It expires in 10 minutes. Check your spam folder if needed.");
    set_status(""); set_busy(false); code_input_->setFocus();
}
void LoginPage::set_busy(bool busy) {
    login_button_->setEnabled(!busy); verify_button_->setEnabled(!busy);
    login_button_->setText(busy ? "Signing in..." : "Login");
    verify_button_->setText(busy ? "Checking code..." : "Verify and continue");
    email_input_->setEnabled(!busy); password_input_->setEnabled(!busy); code_input_->setEnabled(!busy);
    sign_in_progress_->setVisible(busy);
    if (busy) set_status("");
}
void LoginPage::reset_verification() {
    code_input_->clear(); password_input_->clear(); verification_->hide();
    form_layout_->show(); remember_me_layout_->show(); button_layout_->show(); set_status(""); set_busy(false);
}
