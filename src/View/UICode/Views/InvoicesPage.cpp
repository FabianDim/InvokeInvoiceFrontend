#include <QDateEdit>
#include <QComboBox>
#include <QHBoxLayout>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSaveFile>
#include "View/UICode/Views/InvoicesPage.h"
#include "View/UiStyle.h"
#include <QTableWidget>
#include <QHeaderView>
#include <QPushButton>
#include <QLabel>
#include <QApplication>
#include <QClipboard>
#include <QLocale>
#include <QVBoxLayout>
#include <QFileDialog>
#include <QDate>
#include <QTimer>
#include <QRegularExpression>
#include <QSignalBlocker>

using namespace App::Views;

namespace {
QString recorded_currency(const QJsonObject& record) {
    const auto code = record.value("Currency").toString();
    return code == "AUD" || code == "USD" ? code : QStringLiteral("Unrecorded");
}

QString payment_status(const QJsonObject& record) {
    const auto paid = record.value("Paid");
    if (!paid.isBool()) return "Not recorded";
    if (paid.toBool()) return "Paid";
    const auto due = QDate::fromString(record.value("DateDue").toString(), Qt::ISODate);
    return due.isValid() && due < QDate::currentDate() ? "Unpaid - OVERDUE" : "Unpaid";
}
}


InvoicesPage::InvoicesPage(QWidget* parent) : QWidget(parent) {
    auto* content = UiStyle::page_content(this, 1200);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);
    layout->addWidget(UiStyle::label("INVOICES AND PAYMENTS", content, "eyebrow"));
    layout->addWidget(UiStyle::label("Your invoices", content, "title"));
    detail_ = UiStyle::label("", content, "body");
    detail_->setTextFormat(Qt::PlainText);
    detail_->setWordWrap(true);
    layout->addWidget(detail_);
    auto* ordering = new QHBoxLayout;
    auto* sort_label = UiStyle::label("Sort by", content);
    sort_ = new QComboBox(content);
    sort_->setObjectName("invoice_sort");
    sort_label->setBuddy(sort_);
    sort_->addItem("Newest first", QString{});
    sort_->addItem("Customer (A to Z)", QStringLiteral("client_asc"));
    sort_->addItem("Customer (Z to A)", QStringLiteral("client_desc"));
    ordering->addWidget(sort_label);
    ordering->addWidget(sort_);
    ordering->addStretch();
    layout->addLayout(ordering);
    connect(sort_, &QComboBox::currentIndexChanged, this, [this](int) { request_page(0); });
    table_ = new QTableWidget(0, 6, content);
    table_->setObjectName("invoice_records");
    table_->setHorizontalHeaderLabels({"Invoice", "Customer", "Issued", "Due date", "Total", "Payment"});
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setStyleSheet(
        "QTableWidget#invoice_records { selection-background-color: #274c3d; selection-color: #ffffff; }"
        "QTableWidget#invoice_records::item:selected { background-color: #274c3d; color: #ffffff; }"
        "QTableWidget#invoice_records::item:selected:!active { background-color: #274c3d; color: #ffffff; }");
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    UiStyle::fit_table(table_);
    layout->addWidget(table_);
    auto* pager = new UiStyle::ActionRow(content);
    previous_ = new QPushButton("Previous", content);
    next_ = new QPushButton("Next", content);
    refresh_ = new QPushButton("Refresh invoices", content);
    previous_->setObjectName("invoice_previous"); next_->setObjectName("invoice_next_page");
    refresh_->setObjectName("refresh_invoices");
    for (auto* button : {previous_, next_, refresh_}) { UiStyle::button(button); pager->addWidget(button); }
    register_ = new QPushButton("Export invoice register", content);
    register_->setObjectName("invoice_register");
    UiStyle::button(register_);
    pager->addWidget(register_);
    connect(register_, &QPushButton::clicked, this, [this]() {
        const auto business = business_id_;
        QDialog dialog(this);
        dialog.setWindowTitle("Export invoice register");
        QFormLayout form(&dialog);
        QLabel note("Completed invoices with a recorded issue date. Both dates are inclusive. Missing amounts and payment status are labelled Unrecorded.");
        note.setWordWrap(true);
        form.addRow(&note);
        const auto today = QDate::currentDate();
        const QDate fy(today.year() - (today.month() < 7 ? 1 : 0), 7, 1);
        QDateEdit from(fy), through(today);
        from.setCalendarPopup(true); through.setCalendarPopup(true);
        from.setDisplayFormat("dd MMM yyyy"); through.setDisplayFormat("dd MMM yyyy");
        form.addRow("Issued from", &from); form.addRow("Through", &through);
        QPushButton previousYear("Previous Australian financial year");
        form.addRow(&previousYear);
        connect(&previousYear, &QPushButton::clicked, &dialog, [&]() {
            from.setDate(fy.addYears(-1)); through.setDate(fy.addDays(-1));
        });
        QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        form.addRow(&buttons);
        auto validate = [&]() { buttons.button(QDialogButtonBox::Save)->setEnabled(from.date() <= through.date()); };
        connect(&from, &QDateEdit::dateChanged, &dialog, validate);
        connect(&through, &QDateEdit::dateChanged, &dialog, validate);
        connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        if (dialog.exec() != QDialog::Accepted || business != business_id_) return;
        const auto start = from.date().toString(Qt::ISODate), end = through.date().toString(Qt::ISODate);
        auto path = QFileDialog::getSaveFileName(this, "Save invoice register", "invoice-register-" + start + "-" + end + ".csv", "CSV files (*.csv)");
        if (path.isEmpty() || business != business_id_ || busy_) return;
        if (!path.endsWith(".csv", Qt::CaseInsensitive)) path += ".csv";
        busy_ = true; update_actions(); UiStyle::message(status_, "Preparing invoice register...");
        emit register_requested(start, end, path);
    });
    layout->addWidget(pager);
    selection_ = UiStyle::label("", content);
    selection_->setObjectName("invoice_selection");
    selection_->setTextFormat(Qt::PlainText);
    selection_->setWordWrap(true);
    selection_->setStyleSheet("background-color: #e9efdf; color: #20362e; border: 1px solid #9caf91; border-radius: 7px; padding: 12px; font-weight: 600;");
    layout->addWidget(selection_);
    auto* actions = new UiStyle::ActionRow(content);
    view_ = new QPushButton("View invoice", content);
    view_->setObjectName("invoice_view");
    UiStyle::button(view_, "primary");
    actions->addWidget(view_);
    connect(view_, &QPushButton::clicked, this, [this] {
        const auto id = selected().value("_id").toString();
        if (!busy_ && !id.isEmpty()) emit invoice_requested(id);
    });
    connect(table_, &QTableWidget::cellActivated, this, [this](int row, int) {
        if (busy_ || row < 0 || row >= records_.size()) return;
        table_->selectRow(row);
        view_->click();
    });
    payment_ = new QPushButton("Mark as paid", content);
    export_ = new QPushButton("Save PDF", content);
    payment_->setObjectName("invoice_payment"); export_->setObjectName("invoice_export");
    UiStyle::button(payment_); UiStyle::button(export_);
    actions->addWidget(payment_); actions->addWidget(export_);
    reminder_ = new QPushButton("Copy payment reminder", content);
    reminder_->setObjectName("invoice_reminder");
    reminder_->setToolTip("Copy a message you can review and send to the customer.");
    UiStyle::button(reminder_);
    actions->addWidget(reminder_);
    connect(reminder_, &QPushButton::clicked, this, [this]() {
        const auto record = selected();
        const auto number = record.value("InvoiceNumber").toString().trimmed();
        if (busy_ || number.isEmpty() || record.value("Paid") != QJsonValue(false)) return;
        const auto customer = record.value("ClientName").toString().simplified();
        const auto due = QDate::fromString(record.value("DateDue").toString(), Qt::ISODate);
        QString message = customer.isEmpty() ? QStringLiteral("Hello,") : QStringLiteral("Hello %1,").arg(customer);
        message += QStringLiteral("\n\nI'm following up on invoice %1").arg(number);
        if (due.isValid()) {
            message += (due < QDate::currentDate() ? QStringLiteral(", which was due on %1")
                                                   : QStringLiteral(", which is due on %1"))
                           .arg(QLocale().toString(due, QLocale::LongFormat));
        }
        message += QStringLiteral(". Could you confirm when we can expect payment? If you've already paid, please let us know.\n\nThank you.");
        QApplication::clipboard()->setText(message);
        UiStyle::message(status_, "Reminder copied. Review it before sending.");
    });
    layout->addWidget(actions);
    status_ = UiStyle::label("", content, "status");
    status_->setObjectName("invoice_records_status");
    status_->setTextFormat(Qt::PlainText); status_->setWordWrap(true);
    layout->addWidget(status_);
    back_ = new QPushButton("Back to dashboard", content);
    back_->setProperty("navigationLeaveGuard", true);
    UiStyle::button(back_); layout->addWidget(back_);
    connect(back_, &QPushButton::clicked, this, [this]() { emit navigate_to(Page::Dashboard); });
    connect(refresh_, &QPushButton::clicked, this, [this]() { request_page(0); });
    connect(previous_, &QPushButton::clicked, this, [this]() { request_page(qMax(0, offset_ - 50)); });
    connect(next_, &QPushButton::clicked, this, [this]() { request_page(offset_ + 50); });
    connect(table_, &QTableWidget::itemSelectionChanged, this, &InvoicesPage::update_actions);
    connect(payment_, &QPushButton::clicked, this, [this]() {
        const auto record = selected();
        if (record.isEmpty() || busy_) return;
        busy_ = true; UiStyle::message(status_, "Saving payment status..."); update_actions();
        emit payment_requested(record.value("_id").toString(), !record.value("Paid").toBool());
    });
    connect(export_, &QPushButton::clicked, this, [this]() {
        const auto record = selected();
        if (record.isEmpty() || busy_ || !wait_.hasExpired()) return;
        auto name = record.value("InvoiceNumber").toString();
        name.replace(QRegularExpression("[^A-Za-z0-9._-]"), "_");
        const auto path = QFileDialog::getSaveFileName(this, "Save invoice PDF", name + ".pdf", "PDF files (*.pdf)");
        if (path.isEmpty() || busy_ || record != selected()) return;
        busy_ = true; UiStyle::message(status_, "Regenerating PDF..."); update_actions();
        emit export_requested(record.value("_id").toString(), path.endsWith(".pdf", Qt::CaseInsensitive) ? path : path + ".pdf");
    });
    auto* timer = new QTimer(this);
    timer->setInterval(1000);
    connect(timer, &QTimer::timeout, this, [this]() {
        // Recompute overdue at midnight without needing a network refresh.
        for (int i = 0; i < records_.size(); ++i) {
            const auto record = records_[i].toObject();
            const auto payment = payment_status(record);
            if (auto* cell = table_->item(i, 5)) {
                cell->setText(payment);
                cell->setForeground(payment == "Unpaid - OVERDUE" ? QColor("#a33524") : palette().text().color());
            }
        }
        update_actions();
    });
    timer->start();
    update_actions();
}

QJsonObject InvoicesPage::selected() const {
    const auto rows = table_->selectionModel()->selectedRows();
    const auto row = rows.isEmpty() ? -1 : rows.first().row();
    if (row < 0 || row >= records_.size()) return {};
    const auto record = records_.at(row).toObject();
    const auto* cell = table_->item(row, 0);
    const auto id = record.value("_id").toString();
    if (id.isEmpty() || !cell || cell->data(Qt::UserRole).toString() != id ||
        (record.contains("BusinessID") && record.value("BusinessID") != business_id_)) return {};
    return record;
}

void InvoicesPage::business_selected(const QJsonObject& business) {
    const auto id = business.value("_id").toString();
    if (id == business_id_ && !id.isEmpty()) return;
    business_id_ = id; records_ = {}; offset_ = 0; more_ = false; busy_ = false;
    displayed_sort_ = 0;
    const QSignalBlocker sort_blocker(sort_);
    sort_->setCurrentIndex(displayed_sort_);
    table_->setRowCount(0); UiStyle::fit_table(table_); UiStyle::message(status_, {}); detail_->clear(); update_actions();
}

void InvoicesPage::load_invoices() {
    request_page(offset_);
}

void InvoicesPage::request_page(int offset) {
    if (business_id_.isEmpty() || busy_) return;
    busy_ = true; UiStyle::message(status_, "Loading invoices..."); update_actions();
    emit invoices_requested(offset, sort_->currentData().toString());
}

void InvoicesPage::populate_invoices(const QJsonDocument& document) {
    const auto data = document.object();
    if (data.value("BusinessID").toString() != business_id_) return;
    busy_ = false; records_ = data.value("invoices").toArray();
    displayed_sort_ = sort_->currentIndex();
    offset_ = data.value("offset").toInt(); more_ = data.value("has_more").toBool();
    UiStyle::message(status_, records_.isEmpty() ? "No completed invoices on this page." : QString("Showing invoices %1-%2").arg(offset_ + 1).arg(offset_ + records_.size()));
    render();
}

void InvoicesPage::render() {
    const auto rows = table_->selectionModel()->selectedRows();
    const auto* previous = rows.isEmpty() ? nullptr : table_->item(rows.first().row(), 0);
    const auto old_id = previous ? previous->data(Qt::UserRole).toString() : QString{};
    const QSignalBlocker blocker(table_);
    table_->setRowCount(0); table_->setRowCount(records_.size());
    UiStyle::fit_table(table_);
    int selected_row = -1;
    for (int row = 0; row < records_.size(); ++row) {
        const auto record = records_[row].toObject();
        const auto date = [&](const char* key) { const auto parsed = QDate::fromString(record.value(key).toString(), Qt::ISODate);
            return parsed.isValid() ? parsed.toString("dd/MM/yyyy") : QString("Not recorded"); };
        const auto payment = payment_status(record);
        const auto client_name = record.value("ClientName").toString();
        const auto currency = recorded_currency(record);
        auto total = QStringLiteral("Not recorded");
        if (record.value("Total").isDouble()) {
            total = QString::number(record.value("Total").toDouble(), 'f', 2);
            total = currency == "Unrecorded" ? total + " (currency unrecorded)" : currency + " " + total;
        }
        const QStringList cells{record.value("InvoiceNumber").toString(), client_name.isEmpty() ? "Not recorded" : client_name,
            date("DateCreated"), date("DateDue"), total,
            payment};
        for (int col = 0; col < cells.size(); ++col) {
            auto* item = new QTableWidgetItem(cells[col]);
            if (col == 0) item->setData(Qt::UserRole, record.value("_id").toString());
            if (col == 5 && payment == "Unpaid - OVERDUE") item->setForeground(QColor("#a33524"));
            table_->setItem(row, col, item);
        }
        if (record.value("_id").toString() == old_id) selected_row = row;
    }
    if (selected_row >= 0) table_->selectRow(selected_row);
    update_actions();
}

void InvoicesPage::update_actions() {
    const auto record = selected();
    if (record.isEmpty()) {
        selection_->setText("Select an invoice and choose View invoice, or double-click a row to see the details.");
    } else {
        const auto payment = payment_status(record);
        selection_->setText(QString("Selected invoice: %1\n%2 | %3")
            .arg(record.value("InvoiceNumber").toString(), record.value("ClientName").toString("Customer not recorded"), payment));
    }
    view_->setEnabled(!busy_ && !record.value("_id").toString().isEmpty());
    back_->setEnabled(!busy_);
    reminder_->setEnabled(!busy_ && record.value("Paid") == QJsonValue(false) &&
                          !record.value("InvoiceNumber").toString().trimmed().isEmpty());
    register_->setEnabled(!busy_ && !business_id_.isEmpty());
    refresh_->setEnabled(!busy_ && !business_id_.isEmpty());
    previous_->setEnabled(!busy_ && offset_ > 0); next_->setEnabled(!busy_ && more_);
    payment_->setEnabled(!busy_ && !record.isEmpty());
    payment_->setText(record.value("Paid").toBool() ? "Mark as unpaid" : "Mark as paid");
    export_->setEnabled(!busy_ && !record.isEmpty() && wait_.hasExpired());
    export_->setText(wait_.hasExpired() ? "Save PDF" : QString("Save PDF (%1s)").arg((wait_.remainingTime() + 999) / 1000));
    table_->setEnabled(!busy_);
    sort_->setEnabled(!busy_ && !business_id_.isEmpty());
    detail_->setText(record.value("LegacyCopy").toBool()
        ? "Older invoice: original dates and contact details were not archived. Its PDF uses current contact details; overdue status is unavailable without a due date."
        : "Saved invoices retain their original details. PDF regeneration does not change stock. A 10-second wait applies between exports.");
}

void InvoicesPage::set_error(const QString& message) {
    busy_ = false;
    const QSignalBlocker sort_blocker(sort_);
    sort_->setCurrentIndex(displayed_sort_);
    UiStyle::message(status_, message);
    update_actions();
}
void InvoicesPage::payment_updated(const QString& id, bool paid) {
    for (int i = 0; i < records_.size(); ++i) {
        auto record = records_[i].toObject();
        if (record.value("_id").toString() == id) {
            busy_ = false;
            record["Paid"] = paid;
            records_[i] = record;
            UiStyle::message(status_, QString("Invoice %1 marked as %2.").arg(record.value("InvoiceNumber").toString(), paid ? "paid" : "unpaid"));
            render();
            return;
        }
    }
}
void InvoicesPage::export_finished(const QString& path) { busy_ = false; UiStyle::message(status_, "PDF saved to " + path); update_actions(); }
void InvoicesPage::export_wait(int seconds) { wait_ = QDeadlineTimer(seconds * 1000); update_actions(); }

void InvoicesPage::save_register(const QString& path, const QJsonArray& rows) {
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) { set_error("Could not open the register file."); return; }
    QByteArray csv = "Issue date,Invoice number,Payment status,Recorded subtotal,Recorded GST,Recorded total,Currency\r\n";
    for (const auto& value : rows) {
        const auto row = value.toObject();
        auto number = row.value("InvoiceNumber").toString();
        if (number.trimmed().isEmpty()) number = "Unrecorded";
        if (QString("=+-@").contains(number.trimmed().front()) || number.front().isSpace()) number.prepend('\'');
        number.replace('"', "\"\"");
        const auto amount = [&](const char* key) {
            const auto field = row.value(key);
            return field.isDouble() ? QString::number(field.toDouble(), 'f', 2) : QStringLiteral("Unrecorded");
        };
        const auto paid = row.value("Paid");
        const QStringList cells{row.value("DateCreated").toString(), "\"" + number + "\"",
            paid.isBool() ? (paid.toBool() ? "Paid" : "Unpaid") : "Unrecorded",
            amount("Subtotal"), amount("GST"), amount("Total"), recorded_currency(row)};
        csv += cells.join(',').toUtf8() + "\r\n";
    }
    if (output.write(csv) != csv.size() || !output.commit()) { set_error("Could not save the complete register."); return; }
    busy_ = false; update_actions();
    UiStyle::message(status_, QString("Exported %1 invoice(s) to %2").arg(rows.size()).arg(path));
}
