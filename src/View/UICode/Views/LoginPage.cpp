#include "Infrastructure/Logging/Logging.h"
#include "View/UICode/Views/LoginPage.h"
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QStyle>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include <QFormLayout>
#include <QLabel>
#include <QDesktopServices>
#include <QUrl>
#include "View/UiStyle.h"
#include "View/GoogleSignInButton.h"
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
    status_label_->setObjectName("login_feedback");
    auto* opacity = new QGraphicsOpacityEffect(status_label_);
    opacity->setOpacity(1.0);
    status_label_->setGraphicsEffect(opacity);
    rejection_pulse_ = new QPropertyAnimation(opacity, "opacity", this);
    rejection_pulse_->setObjectName("credential_rejection_pulse");
    rejection_pulse_->setDuration(360);
    rejection_pulse_->setStartValue(0.65);
    rejection_pulse_->setEndValue(1.0);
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

    remember_me_ = new QCheckBox(tr("Remember me for one month on this device"));
    remember_me_->setChecked(false);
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

    google_button_ = new QPushButton(tr("Sign in with Google"), button_layout_);
    google_button_->setObjectName("google_login_button");
    UiStyle::button(google_button_);
    set_google_button(google_button_, false, tr("Sign in with Google"), tr("Cancel Google sign-in"));
    button_container->addWidget(google_button_);
    connect(google_button_, &QPushButton::clicked, this, [this] {
        emit google_requested(remember_me_->isChecked());
    });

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
    inner_layout_->addWidget(status_label_);
    inner_layout_->addWidget(button_layout_);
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
    if (!login_button_->isEnabled()) return;
    set_status({});
    login_button_->setText(tr("Signing in…"));
    login_button_->setEnabled(false);
    google_button_->setEnabled(false);
    QString email = email_input_->text();
    QString password = password_input_->text();
    const QString trimmed_email = email.trimmed();
    qCDebug(Infrastructure::Logging::auth) << "event=ui.login.submitted";
    emit login_requested(trimmed_email, password, remember_me_->isChecked());

    password_input_->selectAll();
}

void LoginPage::set_status(const QString& message) {
    rejection_pulse_->stop();
    static_cast<QGraphicsOpacityEffect*>(status_label_->graphicsEffect())->setOpacity(1.0);
    login_button_->setText(tr("Login"));
    login_button_->setEnabled(true);
    google_button_->setEnabled(true);
    status_label_->setStyleSheet({});
    UiStyle::message(status_label_, message);
    status_label_->setVisible(!message.isEmpty());
}

void LoginPage::set_google_status(bool pending, const QString& message) {
    set_status(message);
    set_google_button(google_button_, pending, tr("Sign in with Google"), tr("Cancel Google sign-in"));
    login_button_->setEnabled(!pending);
}

void LoginPage::show_login_failure(const QString& message, bool credentials_rejected) {
    set_status(message);
    status_label_->setStyleSheet(credentials_rejected
        ? "background: #f9ece7; color: #813929; border-left: 3px solid #ac5542; padding: 7px;"
        : "background: #f4efdf; color: #655126; border-left: 3px solid #90783b; padding: 7px;");
    if (!credentials_rejected || !style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this)) return;
#ifdef Q_OS_WIN
    BOOL animations = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) && !animations) return;
#endif
    rejection_pulse_->start();
}
