#include "View/UICode/Views/SignupPage.h"
#include "Infrastructure/Logging/Logging.h"
#include "Infrastructure/Enums/RouteEnums.h"
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVBoxLayout>
#include <QRegularExpressionValidator>
#include "View/UiStyle.h"

namespace App::Views {
SignupPage::SignupPage(QWidget* parent) : QWidget(parent) {
    create_page_layout();
}

void SignupPage::create_page_layout() {
    auto* content = UiStyle::page_content(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto* title = new QLabel("Create your account", this);
    title->setObjectName("titleLabel");
    title->setProperty("role", "title");
    title->setAlignment(Qt::AlignLeft);
    layout->addWidget(UiStyle::label("A FRESH START", content, "eyebrow"));
    layout->addWidget(title);

    auto* subtitle = new QLabel("Set up your workspace and start creating invoices.", this);
    subtitle->setObjectName("subtitleLabel");
    subtitle->setProperty("role", "subtitle");
    subtitle->setWordWrap(true);
    subtitle->setAlignment(Qt::AlignLeft);
    layout->addWidget(subtitle);

    signup_form_ = new QWidget(content);
    auto* form = new QFormLayout(signup_form_);
    form->setSpacing(10);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto add_field = [form, this](const QString& label, QLineEdit*& target, bool password = false) {
        target = new QLineEdit(this);
        target->setObjectName("form_input");
        target->setProperty("role", "input");
        target->setPlaceholderText(label);
        if (password)
            target->setEchoMode(QLineEdit::Password);
        form->addRow(UiStyle::label(label, this), target);
    };
    add_field("First name", first_name_input_);
    add_field("Last name", last_name_input_);
    add_field("Email", email_input_);
    add_field("Password", password_input_, true);
    add_field("Confirm password", confirm_password_input_, true);
    UiStyle::form(form);
    layout->addWidget(signup_form_);

    auto* buttons = new UiStyle::ActionRow(content);
    auto* create = create_button_ = new QPushButton("Create account", this);
    create->setObjectName("register_button_");
    auto* back = new QPushButton("Back to login", this);
    back->setObjectName("login_button_");
    UiStyle::button(create, "primary");
    UiStyle::button(back);
    buttons->addWidget(back, 1);
    buttons->addWidget(create, 1);
    layout->addWidget(buttons);

    auto* existing = new QPushButton("Verify an existing account", this);
    UiStyle::button(existing);
    layout->addWidget(existing);
    connect(existing, &QPushButton::clicked, this, [this]() {
        show_verification(email_input_->text().trimmed().toLower());
        set_status("Enter your email and code, or request a new code.");
    });
    verification_form_ = new QWidget(content);
    auto* verification_layout = new QVBoxLayout(verification_form_);
    verification_layout->setContentsMargins(0, 0, 0, 0);
    verification_layout->addWidget(UiStyle::label("Verify your email", this, "title"));
    verification_layout->addWidget(UiStyle::label("Enter the six-digit code from your email. Codes expire after 10 minutes.", this));
    verification_email_ = new QLineEdit(this);
    verification_email_->setObjectName("verification_email");
    verification_email_->setPlaceholderText("Email");
    verification_email_->setMaxLength(254);
    code_input_ = new QLineEdit(this);
    code_input_->setObjectName("verification_code");
    code_input_->setPlaceholderText("Six-digit code");
    code_input_->setMaxLength(6);
    code_input_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{6}"), code_input_));
    verification_layout->addWidget(verification_email_);
    verification_layout->addWidget(code_input_);
    verify_button_ = new QPushButton("Verify email", this);
    verify_button_->setObjectName("verify_email_button");
    resend_button_ = new QPushButton("Resend code", this);
    resend_button_->setObjectName("resend_code_button");
    UiStyle::button(verify_button_, "primary");
    UiStyle::button(resend_button_);
    verification_layout->addWidget(verify_button_);
    verification_layout->addWidget(resend_button_);
    layout->addWidget(verification_form_);
    verification_form_->hide();
    connect(verify_button_, &QPushButton::clicked, this, [this]() {
        if (verification_email_->text().trimmed().isEmpty() || !code_input_->hasAcceptableInput()) {
            set_status("Enter your email and six-digit code."); return;
        }
        set_status("Verifying your email...");
        verify_button_->setEnabled(false); resend_button_->setEnabled(false);
        emit verification_requested(verification_email_->text().trimmed().toLower(), code_input_->text());
    });
    connect(code_input_, &QLineEdit::returnPressed, verify_button_, &QPushButton::click);
    connect(resend_button_, &QPushButton::clicked, this, [this]() {
        if (verification_email_->text().trimmed().isEmpty()) { set_status("Enter your email address."); return; }
        set_status("Requesting a new code...");
        verify_button_->setEnabled(false); resend_button_->setEnabled(false);
        emit resend_requested(verification_email_->text().trimmed().toLower());
    });
    resend_timer_ = new QTimer(this);
    resend_timer_->setInterval(1000);
    connect(resend_timer_, &QTimer::timeout, this, [this]() {
        if (--resend_remaining_ <= 0) {
            resend_timer_->stop(); resend_button_->setText("Resend code"); resend_button_->setEnabled(true);
        } else resend_button_->setText(QString("Resend code (%1s)").arg(resend_remaining_));
    });

    status_label_ = UiStyle::label("", this, "status");
    status_label_->hide();
    status_label_->setProperty("role", "status");
    status_label_->setWordWrap(true);
    status_label_->setAlignment(Qt::AlignLeft);
    layout->addWidget(status_label_);
    password_input_->setMaxLength(max_password_size);
    email_input_->setMaxLength(max_email_size);

    connect(create, &QPushButton::clicked, this, &SignupPage::submit_signup);
    connect(back, &QPushButton::clicked, this, [this]() { reset_form(); emit navigate_to(Page::Login); });
}

void SignupPage::submit_signup() {
    qCDebug(Infrastructure::Logging::auth) << "event=ui.signup.submitted";
    const QString first = first_name_input_->text().trimmed();
    const QString last = last_name_input_->text().trimmed();
    const QString email = email_input_->text().trimmed();
    const QString password = password_input_->text();
    if (password.length() > max_password_size) {
        qCWarning(Infrastructure::Logging::auth) << "event=ui.signup.rejected reason=password_length";
        set_status(QString("Password is too long. Keep it below %1 characters.").arg(max_password_size));
        return;
    }
    if (email.length() > max_email_size) {
        qCWarning(Infrastructure::Logging::auth) << "event=ui.signup.rejected reason=email_length";
        set_status(QString("Email is too long. Keep it below %1 characters.").arg(max_email_size));
        return;
    }
    if (first.isEmpty() || last.isEmpty() || email.isEmpty() || password.isEmpty()) {
        qCWarning(Infrastructure::Logging::auth) << "event=ui.signup.rejected reason=missing_fields";
        set_status("Complete all fields to create your account.");
        return;
    }
    if (password != confirm_password_input_->text()) {
        qCWarning(Infrastructure::Logging::auth) << "event=ui.signup.rejected reason=password_confirmation";
        set_status("Passwords do not match.");
        return;
    }
    set_status("Creating your account...");
    create_button_->setEnabled(false);
    emit signup_requested(
        QJsonDocument(QJsonObject{{"firstName", first}, {"lastName", last}, {"email", email}, {"password", password}}));
}

void SignupPage::set_status(const QString& message) {
    create_button_->setEnabled(true);
    verify_button_->setEnabled(true);
    resend_button_->setEnabled(resend_remaining_ == 0);
    UiStyle::message(status_label_, message);
    status_label_->setVisible(!message.isEmpty());
}
void SignupPage::show_verification(const QString& email) {
    signup_form_->hide(); create_button_->hide(); verification_form_->show();
    verification_email_->setText(email); code_input_->clear();
    password_input_->clear(); confirm_password_input_->clear();
    set_status("Check your email for a verification code, or request a new code.");
    code_input_->setFocus();
}
void SignupPage::code_sent() {
    set_status("If your account needs verification and the resend limit allows it, a code has been sent. Check your inbox and spam folder. Use the latest code within 10 minutes. At most five emails can be sent per hour.");
    resend_remaining_ = 60;
    resend_button_->setEnabled(false); resend_button_->setText("Resend code (60s)");
    resend_timer_->start();
}
void SignupPage::reset_form() {
    resend_timer_->stop(); resend_remaining_ = 0;
    resend_button_->setText("Resend code");
    signup_form_->show(); create_button_->show(); verification_form_->hide();
    password_input_->clear(); confirm_password_input_->clear(); code_input_->clear();
    set_status("");
}
} // namespace App::Views
