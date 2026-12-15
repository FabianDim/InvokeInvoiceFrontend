#pragma once
namespace Domain::Records { class RecordUpdate; }

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QUuid>

namespace Application::Invoices {
// A demo owns only newly entered records. It has no database or HTTP dependency.
class OfflineInvoiceSession {
  public:
    explicit OfflineInvoiceSession(QString session_id = QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex()))
        : session_id_(std::move(session_id)) {}
    QJsonObject businesses;
    QJsonArray clients;
    QJsonArray stocks;
    QJsonArray invoices;
    QJsonObject invoice_list(const QString& business_id, int offset = 0, const QString& sort = {}) const;
    QJsonObject saved_invoice(const QString& business_id, const QString& id) const;
    void set_invoice_paid(const QString& business_id, const QString& id, bool paid);

    QString save(const QString& resource, QJsonObject data, const QString& business_id);
    void update_record(const QString& business_id, const Domain::Records::RecordUpdate& update);
    void delete_record(const QString& business_id, const QString& resource, const QString& id);
    QJsonObject items(const QString& business_id) const;
    void clear_invoice();
    void begin_invoice(QJsonObject details, const QString& business_id);
    // Complete a staged copy; ApiClient commits it only after hosted PDF export succeeds.
    QString complete_invoice(const QJsonArray& stock, const QString& shortage_policy = "reject");
    QJsonObject completed_invoice() const { return saved_invoice(invoice_business_.value("_id").toString(), completed_id_); }
    quint64 revision() const { return revision_; }
    void records_changed() { ++revision_; }
    QString invoice_number() const { return invoice_details_.value("invoice_number").toString(); }

  private:
    QString session_id_;
    quint64 revision_ = 0;
    quint64 next_id_ = 0;
    QJsonArray completed_items_;
    bool completed_ = false;
    QString completed_id_;
    QJsonObject invoice_details_;
    QJsonObject invoice_business_;
    QJsonObject invoice_client_;
};
} // namespace Application::Invoices
