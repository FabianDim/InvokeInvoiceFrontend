#pragma once
#include "pch.h"
#include "Utils/FormUtils.h"
#include <QGridLayout>
#include <QLineEdit>
#include <qlabel.h>
#include <QPushButton>
#include <QJsonArray>
#include <vector>
#include <Utils/FormUtils.h>
#include <qdatetime.h>
#include <qmetatype.h>
#include <qnamespace.h>
#include <qboxlayout.h>
#include <qcombobox.h>
#include <qdatetimeedit.h>
#include <qgridlayout.h>
#include <qlineedit.h>
#include <qpushbutton.h>
#include <qwidget.h>
#include <qjsonobject.h>
#include <qpointer.h>
#include <QLayout>
#include <QCheckBox>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include "Domain/Stock/StockItem.h"
#include "Infrastructure/Enums/RouteEnums.h"
class StockItem;
class Invoice;
class QDialog;
class QScrollArea;
namespace App::Views {
class NewInvoiceStock : public QWidget {
    Q_OBJECT
  public:
    NewInvoiceStock(QWidget* parent = nullptr);
    QJsonArray stock_items;
    QMap<QString, QWidget*> invoice_body_form_fields;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void create_page_layout();
    QLayout* create_item_entry_form();
    QPushButton* create_invoice_pdf;
    QVector<QWidget*> item_rows_;
    QScrollArea* item_scroll_ = nullptr;
    QWidget* item_header_ = nullptr;
    QLabel* empty_items_ = nullptr;
    void resize_item_list();
    QWidget* entry_widget_;
    QWidget* saved_fields_;
    QComboBox* item_source_;
    QLineEdit* new_name_;
    QCheckBox* save_stock_;
    QSpinBox* stock_on_hand_;
    QDoubleSpinBox* margin_;
    QLineEdit* unit_;
    QLineEdit* keywords_;
    QLineEdit* product_id_;
    QLabel* status_label_;
    QLabel* totals_label_;
    QPushButton* adjustment_toggle_;
    QWidget* adjustment_panel_;
    QComboBox* adjustment_kind_;
    QDoubleSpinBox* adjustment_amount_;
    QLineEdit* adjustment_reason_;
    QLabel* review_label_;
    QLabel* review_details_;
    QPushButton* revise_;
    QString base_currency_, target_currency_, review_id_;
    bool review_pending_ = false;
    void clear_review();
    bool gst_registered_ = false;
    void update_totals();
    QPushButton* back_button_;
    bool saving_stock_ = false;
    bool saving_pdf_ = false;
    bool invoice_finalized_ = false;
    bool offline_ = false;
    quint64 stock_request_ = 0;
    QString business_id_;
    QJsonObject client_;
    void update_stock_price();
    QString shortage_policy_ = "reject";
    QPointer<QDialog> shortage_dialog_;
    void append_item(const QJsonObject& item);
    void update_item_source();
    void set_saving_stock(bool saving);

  public:
  signals:
    void invoice_reset();
    void review_requested(const QJsonArray& items, const QJsonObject& adjustment);
    void find_stock();
    void add_item_to_invoice(const QJsonObject& doc);

    void add_item_list_to_invoice(const QJsonDocument& doc);
    void resolve_stock_shortage(const QJsonDocument& doc, const QString& policy);
    void invoice_navigation(Page page);
    void save_invoice_stock(const QJsonDocument& item, quint64 request_id);

  public slots:
    void set_review(const QJsonObject& result);
    void populate_stock_list(const QJsonDocument& list);
    void reset_invoice();
    void set_offline(bool offline);
    void pdf_generated(const QString& path);
    void pdf_failed(const QString& message);
    void show_stock_shortage(const QJsonArray& items);
    void business_selected(const QJsonObject& business);
    void client_selected(const QJsonObject& client);
    void stock_saved(const QJsonDocument& item, quint64 request_id);
    void stock_save_failed(const QString& message, quint64 request_id);

    // private slots:
    //   void on_add_item_clicked();
};
} // namespace App::Views
