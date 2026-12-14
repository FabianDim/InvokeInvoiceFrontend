#include "View/UICode/Views/SignupPage.h"
#include "Infrastructure/Logging/Logging.h"
#include "Infrastructure/Enums/RouteEnums.h"
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVBoxLayout>
#include <QRegularExpressionValidator>
#include "View/UiStyle.h"
#include "View/GoogleSignInButton.h"

namespace App::Views {
SignupPage::SignupPage(QWidget* parent) : QWidget(parent) {
    create_page_layout();
}

void SignupPage::create_page_layout() {
    auto* content = UiStyle::page_content(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);

    auto* title = title_label_ = new QLabel("Create your account", this);
    title->setObjectName("titleLabel");
    title->setProperty("role", "title");
    title->setAlignment(Qt::AlignLeft);
    eyebrow_label_ = UiStyle::label("A FRESH START", content, "eyebrow");
    layout->addWidget(eyebrow_label_);
    layout->addWidget(title);

    auto* subtitle = subtitle_label_ = new QLabel("Set up your workspace and start creating invoices.", this);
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
        auto* caption = UiStyle::input_label(label, this, true);
        caption->setBuddy(target);
        form->addRow(caption, target);
    };
    add_field("First name", first_name_input_);
    add_field("Last name", last_name_input_);
    add_field("Email", email_input_);
    add_field("Password", password_input_, true);
    add_field("Confirm password", confirm_password_input_, true);
    UiStyle::form(form);
    layout->addWidget(signup_form_);

    signup_actions_ = new QWidget(content);
    signup_actions_->setObjectName("signup_actions");
    auto* buttons = new QVBoxLayout(signup_actions_);
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(12);
    auto* create = create_button_ = new QPushButton("Create account", this);
    create->setObjectName("register_button_");
    auto* back = new QPushButton("Back to login", this);
    back->setObjectName("login_button_");
    UiStyle::button(create, "primary");
    UiStyle::button(back);
    buttons->addWidget(create);
    google_button_ = new QPushButton(tr("Sign up with Google"), signup_actions_);
    google_button_->setObjectName("google_signup_button");
    UiStyle::button(google_button_);
    auto* google_hint = UiStyle::label(tr("Or create a new Invoke account using Google."), signup_actions_, "subtitle");
    google_hint->setWordWrap(true);
    buttons->addWidget(google_hint);
    set_google_button(google_button_, false, tr("Sign up with Google"), tr("Cancel Google sign-up"));
    buttons->addWidget(google_button_);
    connect(google_button_, &QPushButton::clicked, this, &SignupPage::google_requested);
    layout->addWidget(signup_actions_);

    auto* existing = new QPushButton("Verify an existing account", this);
    existing->setObjectName("existing_verification_button");
    UiStyle::button(existing);
    buttons->addWidget(existing);
    connect(existing, &QPushButton::clicked, this, [this]() {
        if (google_pending_) return;
        show_verification(email_input_->text().trimmed().toLower());
    });
    verification_form_ = new QWidget(content);
    auto* verification_layout = new QVBoxLayout(verification_form_);
    verification_layout->setContentsMargins(0, 0, 0, 0);
    verification_layout->setSpacing(10);
    verification_email_ = new QLineEdit(this);
    verification_email_->setObjectName("verification_email");
    verification_email_->setPlaceholderText("Email");
    verification_email_->setAccessibleName("Email address");
    verification_email_->setMaxLength(254);
    code_input_ = new QLineEdit(this);
    code_input_->setObjectName("verification_code");
    code_input_->setPlaceholderText("Six-digit code");
    code_input_->setAccessibleName("Verification code");
    code_input_->setMaxLength(6);
    code_input_->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{6}"), code_input_));
    auto* email_label = UiStyle::input_label("Email address", this, true);
    email_label->setBuddy(verification_email_);
    verification_layout->addWidget(email_label);
    verification_layout->addWidget(verification_email_);
    verify_button_ = new QPushButton("Verify email", this);
    verify_button_->setObjectName("verify_email_button");
    resend_button_ = new QPushButton("Send code", this);
    resend_button_->setObjectName("resend_code_button");
    UiStyle::button(verify_button_, "primary");
    UiStyle::button(resend_button_);
    verification_layout->addWidget(resend_button_);
    auto* code_label = UiStyle::input_label("Verification code", this, true);
    code_label->setBuddy(code_input_);
    verification_layout->addWidget(code_label);
    verification_layout->addWidget(code_input_);
    verification_layout->addWidget(verify_button_);
    layout->addWidget(verification_form_);
    verification_form_->hide();
    connect(verify_button_, &QPushButton::clicked, this, [this]() {
        if (verification_email_->text().trimmed().isEmpty() || !code_input_->hasAcceptableInput()) {
            set_status("Enter your email and six-digit code."); return;
        }
        set_status("Verifying your email...");
        verification_pending_ = true;
        verification_email_->setEnabled(false); code_input_->setEnabled(false);
        verify_button_->setEnabled(false); resend_button_->setEnabled(false);
        emit verification_requested(verification_email_->text().trimmed().toLower(), code_input_->text());
    });
    connect(code_input_, &QLineEdit::returnPressed, verify_button_, &QPushButton::click);
    connect(resend_button_, &QPushButton::clicked, this, [this]() {
        if (verification_email_->text().trimmed().isEmpty()) { set_status("Enter your email address."); return; }
        set_status(code_requested_for_.isEmpty() ? "Sending a code..." : "Requesting another code...");
        verification_pending_ = true;
        verification_email_->setEnabled(false); code_input_->setEnabled(false);
        verify_button_->setEnabled(false); resend_button_->setEnabled(false);
        emit resend_requested(verification_email_->text().trimmed().toLower());
    });
    resend_timer_ = new QTimer(this);
    resend_timer_->setInterval(1000);
    connect(resend_timer_, &QTimer::timeout, this, [this]() {
        if (--resend_remaining_ <= 0) {
            resend_timer_->stop(); resend_button_->setText("Resend code");
            resend_button_->setEnabled(!verification_pending_);
        } else resend_button_->setText(QString("Resend code (%1s)").arg(resend_remaining_));
    });

    status_label_ = UiStyle::label("", this, "status");
    status_label_->hide();
    status_label_->setProperty("role", "status");
    status_label_->setWordWrap(true);
    status_label_->setAlignment(Qt::AlignLeft);
    layout->addWidget(status_label_);
    layout->addWidget(back);
    password_input_->setMaxLength(max_password_size);
    email_input_->setMaxLength(max_email_size);

    connect(create, &QPushButton::clicked, this, &SignupPage::submit_signup);
    connect(back, &QPushButton::clicked, this, [this]() { reset_form(); emit navigate_to(Page::Login); });
    connect(verification_email_, &QLineEdit::textEdited, this, [this](const QString& email) {
        if (email.trimmed().toLower() != code_requested_for_) {
            reset_code_request();
            code_input_->clear();
            set_status("");
        }
    });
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
    google_button_->setEnabled(false);
    emit signup_requested(
        QJsonDocument(QJsonObject{{"firstName", first}, {"lastName", last}, {"email", email}, {"password", password}}));
}

void SignupPage::set_status(const QString& message) {
    verification_pending_ = false;
    verification_email_->setEnabled(true); code_input_->setEnabled(true);
    create_button_->setEnabled(!google_pending_);
    google_button_->setEnabled(true);
    verify_button_->setEnabled(true);
    resend_button_->setEnabled(resend_remaining_ == 0);
    UiStyle::message(status_label_, message);
    status_label_->setVisible(!message.isEmpty());
}
void SignupPage::set_google_status(bool pending, const QString& message) {
    google_pending_ = pending;
    set_google_button(google_button_, pending, tr("Sign up with Google"), tr("Cancel Google sign-up"));
    set_status(message);
}

void SignupPage::show_verification(const QString& email) {
    eyebrow_label_->setText("EMAIL VERIFICATION");
    title_label_->setText("Verify your email");
    reset_code_request();
    signup_form_->hide(); signup_actions_->hide(); verification_form_->show();
    verification_email_->setText(email); code_input_->clear();
    password_input_->clear(); confirm_password_input_->clear();
    set_status("");
    emit section_changed();
    if (email.isEmpty()) verification_email_->setFocus();
    else resend_button_->setFocus();
}
void SignupPage::code_sent() {
    code_requested_for_ = verification_email_->text().trimmed().toLower();
    subtitle_label_->setText("Enter the six-digit code from your email. Each code expires after 10 minutes.");
    set_status("If your account needs verification, a code will arrive shortly. Check your inbox and spam folder, and use the latest code. If it doesn't arrive, try again later.");
    resend_remaining_ = 60;
    resend_button_->setEnabled(false); resend_button_->setText("Resend code (60s)");
    resend_timer_->start();
    code_input_->setFocus();
}
void SignupPage::reset_code_request() {
    code_requested_for_.clear();
    resend_timer_->stop(); resend_remaining_ = 0;
    resend_button_->setText("Send code");
    resend_button_->setEnabled(!verification_pending_);
    subtitle_label_->setText("Send a code to your account email, then enter it below. Codes expire after 10 minutes.");
}
void SignupPage::reset_form() {
    reset_code_request();
    eyebrow_label_->setText("A FRESH START");
    title_label_->setText("Create your account");
    subtitle_label_->setText("Set up your workspace and start creating invoices.");
    signup_form_->show(); signup_actions_->show(); verification_form_->hide();
    password_input_->clear(); confirm_password_input_->clear(); code_input_->clear();
    set_status("");
    emit section_changed();
}
void SignupPage::restore_section(bool verification) {
    if (verification == verification_visible()) return;
    if (verification) show_verification(verification_email_->text());
    else reset_form();
}
} // namespace App::Views
