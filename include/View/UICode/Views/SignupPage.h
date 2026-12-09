#pragma once

#include <QWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QJsonDocument>
#include <QTimer>
#include "Infrastructure/Enums/RouteEnums.h"

namespace App::Views {
class SignupPage : public QWidget {
    Q_OBJECT
  public:
    explicit SignupPage(QWidget* parent = nullptr);

    bool verification_visible() const { return !verification_form_->isHidden(); }
    void restore_section(bool verification);
  public slots:
    void set_status(const QString& message);
    void set_google_status(bool pending, const QString& message);
    void show_verification(const QString& email);
    void code_sent();
    void reset_form();

  signals:
    void section_changed();
    void google_requested();
    void signup_requested(const QJsonDocument& details);
    void verification_requested(const QString& email, const QString& code);
    void resend_requested(const QString& email);
    void navigate_to(Page page);

  private:
    void create_page_layout();
    void submit_signup();
    void reset_code_request();
    qint16 max_password_size = 30;
    qint16 max_email_size = 254;
    QLineEdit* first_name_input_;
    QLineEdit* last_name_input_;
    QLineEdit* email_input_;
    QLineEdit* password_input_;
    QLineEdit* confirm_password_input_;
    QLabel* status_label_;
    QLabel* title_label_;
    QLabel* subtitle_label_;
    QLabel* eyebrow_label_;
    QWidget* signup_actions_;
    QWidget* signup_form_;
    QWidget* verification_form_;
    QLineEdit* verification_email_;
    QLineEdit* code_input_;
    QPushButton* create_button_;
    QPushButton* google_button_;
    bool google_pending_ = false;
    QPushButton* verify_button_;
    QPushButton* resend_button_;
    QTimer* resend_timer_;
    int resend_remaining_ = 0;
    bool verification_pending_ = false;
    QString code_requested_for_;
};
} // namespace App::Views
