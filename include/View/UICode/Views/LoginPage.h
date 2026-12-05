#pragma once

#include "pch.h"
#include <QWidget>
#include <qlayout.h>
#include <QPushButton>
#include <QLineEdit>
#include <QCheckBox>
#include "Infrastructure/Enums/RouteEnums.h"

class QLabel;
class QProgressBar;
class QPropertyAnimation;

namespace App {
namespace Views {
class LoginPage : public QWidget {
    Q_OBJECT
  public:
    LoginPage(QWidget* parent = nullptr);
    ~LoginPage() = default;

  public slots:
    void set_status(const QString& message);
    void show_error(const QString& message);
    void show_verification(const QString& step);
    void set_busy(bool busy);
    void reset_verification();

  signals:
    void offline_requested();
    void login_requested(const QString& email, const QString& password, bool remember);
    void navigate_to(Page page);
    void verify_requested(const QString& code);
    void verification_cancelled();

  private:
    void createPageLayout();
    void on_login_clicked();
    QWidget* parent_widget_;
    QWidget* button_layout_;
    QWidget* form_layout_;
    QWidget* remember_me_layout_;
    QVBoxLayout* inner_layout_;

    QCheckBox* remember_me_;

    QLineEdit* email_input_;
    QLineEdit* password_input_;

    QPushButton* login_button_;
    QLabel* status_label_;
    QWidget* status_container_;
    QLabel* status_icon_;
    QProgressBar* sign_in_progress_;
    QPropertyAnimation* feedback_animation_;
    QWidget* verification_;
    QLabel* verification_hint_;
    QLineEdit* code_input_;
    QPushButton* verify_button_;
};
} // namespace Views
} // namespace App
