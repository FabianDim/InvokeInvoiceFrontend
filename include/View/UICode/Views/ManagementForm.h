#pragma once
#include "View/UICode/Views/InvoicePreferencesForm.h"
#include "View/UICode/Views/ClientPreferencesForm.h"
#include "View/UICode/Views/CustomerForm.h"
#include "Domain/Records/RecordDefinition.h"

#include <QWidget>
#include <QVector>
#include <QString>
#include <QJsonDocument>
#include "Infrastructure/Enums/RouteEnums.h"

class QFormLayout;
class QLineEdit;
class QLabel;
class QComboBox;
class QCheckBox;
class QPushButton;

namespace App::Views {
class ManagementForm : public QWidget {
    Q_OBJECT
  public:
    ManagementForm(const QString& title, const QString& resource, const QVector<QString>& fields, QWidget* parent = nullptr,
                   const QJsonObject& record = {}, bool editing = false);
    explicit ManagementForm(const Domain::Records::RecordDefinition& definition, QWidget* parent = nullptr);
    ManagementForm(const Domain::Records::RecordDefinition& definition, const QJsonObject& record, QWidget* parent = nullptr);

  signals:
    void logout_all_sessions_requested();
    void password_change_requested(const QString& current_password, const QString& new_password);
    void google_website_password_requested(const QString& new_password);
    void google_website_password_cancelled();
    void navigate_to(Page page);
    void submit_resource(const QString& resource, const QJsonDocument& data);

  public slots:
    void set_status(const QString& message);
    void set_google_account(bool enabled);
    void set_google_password_status(bool pending, bool can_cancel, const QString& message);
    void set_account_details(const QString& first_name, const QString& last_name, const QString& email);
    void set_offline(bool offline);
    void select_logo(const QString& path);
    void save_succeeded();
    void save_failed(const QString& message);
    bool saving() const { return saving_; }
    void client_business_selected(const QJsonObject& business);
    void populate_client_stock(const QJsonDocument& items);
    void client_stock_error(const QString& message);

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    const Domain::Records::RecordDefinition* definition_ = nullptr;
    QJsonObject original_record_;
    bool editing_ = false;
    bool field_required(const QString& field) const;
    void submit_form();
    QFormLayout* form_layout_ = nullptr;
    QLabel* status_label_ = nullptr;
    QVector<QLineEdit*> inputs_;
    QVector<QString> field_names_;
    QString resource_;
    QLineEdit* logo_path_ = nullptr;
    QByteArray logo_data_;
    QComboBox* country_ = nullptr;
    QPushButton* logout_all_ = nullptr;
    QPushButton* account_password_save_ = nullptr;
    QPushButton* google_password_cancel_ = nullptr;
    QLabel* account_subtitle_ = nullptr;
    bool google_account_ = false;
    QCheckBox* gst_registered_ = nullptr;
    InvoicePreferencesForm* invoice_preferences_ = nullptr;
    ClientPreferencesForm* client_preferences_ = nullptr;
    CustomerForm* customer_form_ = nullptr;
    QString client_business_id_;
    bool saving_ = false;
    bool add_another_ = false;
    void set_saving(bool saving);
    void clear_form();
};
} // namespace App::Views
