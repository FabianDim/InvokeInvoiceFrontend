#pragma once

#include "Application/Business/BusinessAccessAction.h"
#include <QDialog>
#include <QJsonDocument>

class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace App::Views {
class BusinessAccessDialog final : public QDialog {
    Q_OBJECT
  public:
    explicit BusinessAccessDialog(bool manage, QWidget* parent = nullptr);
    void open_for(const QString& business_id = {}, const QString& business_name = {});
    void reset();
    void complete(Application::Business::BusinessAccessAction action, const QString& business_id,
                  const QJsonDocument& payload, const QString& error);

  signals:
    void request(Application::Business::BusinessAccessAction action, const QString& business_id, const QString& value);

  private:
    using Action = Application::Business::BusinessAccessAction;
    void refresh(bool preserve_message = false);
    void perform(Action action, const QString& value = {});
    void update_controls();
    void fill_rows(const QJsonArray& rows, const QString& state);
    QString selected_id() const;
    void handle_row_action();
    const bool manage_;
    QString business_id_;
    Action pending_action_;
    bool busy_ = false;
    bool ready_ = false;
    int limit_ = 0;
    int used_ = 0;
    QLabel* heading_;
    QLabel* summary_;
    QLabel* status_;
    QLineEdit* email_ = nullptr;
    QPushButton* invite_ = nullptr;
    QPushButton* refresh_;
    QPushButton* row_action_;
    QTableWidget* table_;
};
}
