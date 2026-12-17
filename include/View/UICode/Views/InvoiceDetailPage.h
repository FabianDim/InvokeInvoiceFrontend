#pragma once

#include <QDate>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QPointer>
#include <QWidget>

class QComboBox;
class QFileDialog;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace App::Views {
class InvoiceDetailPage : public QWidget {
    Q_OBJECT
  public:
    explicit InvoiceDetailPage(QWidget* parent = nullptr);
    QString business_id() const { return business_id_; }
    QString invoice_id() const { return invoice_id_; }

  public slots:
    void begin(const QString& businessId, const QString& id);
    void populate(const QJsonObject& record);
    void set_error(const QString& message);
    void clear();
    void payment_updated(const QString& id, bool paid);
    void export_finished(const QString& path);
    void export_wait(int seconds);

  signals:
    void back_requested();
    void payment_requested(const QString& id, bool paid);
    void export_requested(const QString& id, const QString& path);

  private:
    enum class Pending { None, Load, Payment, Export };
    Pending pending_ = Pending::None;
    QString business_id_, invoice_id_, export_path_;
    QJsonObject record_;
    QDate displayed_day_;
    QDeadlineTimer wait_{0};
    QPointer<QFileDialog> save_dialog_;

    QWidget* details_;
    QLabel *title_, *summary_, *status_, *business_, *customer_, *totals_, *terms_;
    QTableWidget* items_;
    QComboBox* recipient_;
    QLabel *subject_, *delivery_;
    QPlainTextEdit* message_;
    QPushButton *back_, *payment_, *export_, *copy_, *email_;

    void render_items();
    void update_payment();
    void update_draft();
    void update_actions();
    void choose_pdf();
};
} // namespace App::Views
