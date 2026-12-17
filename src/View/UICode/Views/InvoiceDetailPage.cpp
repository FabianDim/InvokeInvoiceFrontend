#include "View/UICode/Views/InvoiceDetailPage.h"
#include "Domain/Invoices/InvoiceAmounts.h"
#include "Domain/Invoices/InvoiceFilename.h"
#include <QTabBar>
#include "View/UICode/Views/CustomerForm.h"
#include "View/UiStyle.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileDialog>
#include <QJsonArray>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QUrl>

using namespace App::Views;

namespace {
const QString unknown = QStringLiteral("Not recorded");

QString field(const QJsonObject& object, const char* key) {
    // Stored names and invoice numbers also appear in the subject and greeting.
    static const QRegularExpression controls(R"([\p{Cc}\p{Cf}])");
    return object.value(key).toString().replace(controls, " ").simplified();
}

QString person(const QJsonObject& contact) {
    return (field(contact, "Salutation") + " " + field(contact, "FirstName") + " " +
            field(contact, "LastName")).simplified();
}

bool valid_email(const QString& address) {
    // A single mailbox only. In particular, do not accept already encoded
    // input, query delimiters, recipient lists or header line breaks.
    static const QRegularExpression mailbox(
        R"(\A[A-Za-z0-9_+'-]+(?:\.[A-Za-z0-9_+'-]+)*@(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)+[A-Za-z]{2,63}\z)");
    return address.size() <= 254 && address.indexOf('@') <= 64 && mailbox.match(address).hasMatch();
}

QDate date(const QJsonObject& record, const char* key) {
    if (record.value("LegacyCopy").toBool()) return {};
    const auto text = record.value(key).toString();
    const auto value = QDate::fromString(text, Qt::ISODate);
    return value.toString(Qt::ISODate) == text ? value : QDate{};
}

QString currency(const QJsonObject& record) {
    const auto code = record.value("Currency").toString(record.value("Pricing").toObject().value("Currency").toString());
    return code == "AUD" || code == "USD" ? code : QString{};
}

QString amount(const QJsonValue& value, const QString& code) {
    if (!value.isDouble() || !std::isfinite(value.toDouble()) || value.toDouble() < 0) return unknown;
    const auto number = QString::number(value.toDouble(), 'f', 2);
    return code.isEmpty() ? number + " (currency unrecorded)" : code + " " + number;
}

QString bank_details(const QJsonObject& record) {
    // A legacy copy contains today's business settings, not the invoice's bank details.
    if (record.value("LegacyCopy").toBool()) return {};
    const auto business = record.value("Business").toObject();
    QStringList lines;
    const auto append = [&](const char* key, const QString& label) {
        const auto text = field(business, key);
        if (!text.isEmpty()) lines << label + text;
    };
    append("BankName", "Bank: ");
    append("BankAccountName", "Account name: ");
    append("BankBSB", "BSB: ");
    append("BankAccountNumber", "Account number: ");
    return lines.join('\n');
}

QLabel* text_label(QWidget* parent, const QString& name, const char* role = "body") {
    auto* label = UiStyle::label({}, parent, role);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

QPushButton* action(UiStyle::ActionRow* row, const QString& name, const QString& caption, const char* role = "secondary") {
    auto* button = new QPushButton(caption, row);
    button->setObjectName(name);
    UiStyle::button(button, role);
    row->addWidget(button);
    return button;
}
} // namespace

InvoiceDetailPage::InvoiceDetailPage(QWidget* parent) : QWidget(parent) {
    auto* content = UiStyle::page_content(this, 1040);
    auto* page = new QVBoxLayout(content);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(12);
    page->addWidget(UiStyle::label("INVOICE HISTORY", content, "eyebrow"));
    title_ = text_label(content, "invoice_detail_title", "title");
    summary_ = text_label(content, "invoice_detail_summary", "field");
    page->addWidget(title_);
    page->addWidget(summary_);

    auto* actions = new UiStyle::ActionRow(content);
    back_ = action(actions, "invoice_detail_back", "Back");
    back_->setProperty("navigationLeaveGuard", true);
    payment_ = action(actions, "invoice_detail_payment", "Mark as paid");
    export_ = action(actions, "invoice_detail_export", "Save PDF", "primary");
    page->addWidget(actions);
    status_ = text_label(content, "invoice_detail_status", "status");
    page->addWidget(status_);

    details_ = new QWidget(content);
    auto* layout = new QVBoxLayout(details_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    page->addWidget(details_);

    auto* parties = new CustomerColumns(details_);
    const auto party = [&](const QString& heading, const QString& name) {
        auto* card = new QWidget(parties);
        auto* stack = new QVBoxLayout(card);
        stack->setContentsMargins(0, 0, 0, 0);
        stack->setSpacing(6);
        stack->addWidget(UiStyle::label(heading, card, "eyebrow"));
        auto* text = text_label(card, name, "field");
        stack->addWidget(text);
        stack->addStretch();
        parties->add(card);
        return text;
    };
    business_ = party("FROM", "invoice_detail_business");
    customer_ = party("BILL TO", "invoice_detail_customer");
    layout->addWidget(parties);

    layout->addWidget(UiStyle::label("Line items", details_, "sectionTitle"));
    items_ = new QTableWidget(0, 4, details_);
    items_->setObjectName("invoice_detail_items");
    items_->setAccessibleName("Invoice line items");
    items_->setHorizontalHeaderLabels({"Item", "Qty", "Unit price", "Net (ex GST)"});
    items_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    items_->setAlternatingRowColors(true);
    items_->setShowGrid(false);
    items_->verticalHeader()->hide();
    items_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    items_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    items_->horizontalHeader()->setMinimumSectionSize(72);
    layout->addWidget(items_);
    totals_ = text_label(details_, "invoice_detail_totals", "field");
    terms_ = text_label(details_, "invoice_detail_terms");
    layout->addWidget(totals_);
    layout->addWidget(terms_);

    layout->addSpacing(8);
    layout->addWidget(UiStyle::label("Message the customer", details_, "sectionTitle"));
    auto* recipient_label = UiStyle::label("Recipient", details_);
    recipient_ = new QComboBox(details_);
    recipient_->setObjectName("invoice_detail_recipient");
    recipient_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    recipient_label->setBuddy(recipient_);
    layout->addWidget(recipient_label);
    layout->addWidget(recipient_);
    subject_ = text_label(details_, "invoice_detail_subject", "field");
    layout->addWidget(subject_);
    message_ = new QPlainTextEdit(details_);
    message_->setObjectName("invoice_detail_message");
    message_->setAccessibleName("Email draft");
    message_->setReadOnly(true);
    message_->setMinimumHeight(180);
    layout->addWidget(message_);
    auto* draft_actions = new UiStyle::ActionRow(details_);
    copy_ = action(draft_actions, "invoice_detail_copy", "Copy message");
    email_ = action(draft_actions, "invoice_detail_email", "Open email draft", "primary");
    layout->addWidget(draft_actions);
    delivery_ = text_label(details_, "invoice_detail_delivery");
    layout->addWidget(delivery_);

    connect(back_, &QPushButton::clicked, this, &InvoiceDetailPage::back_requested);
    connect(payment_, &QPushButton::clicked, this, [this]() {
        pending_ = Pending::Payment;
        update_actions();
        UiStyle::message(status_, "Saving payment status...");
        emit payment_requested(invoice_id_, !record_.value("Paid").toBool());
    });
    connect(export_, &QPushButton::clicked, this, &InvoiceDetailPage::choose_pdf);
    connect(recipient_, &QComboBox::currentIndexChanged, this, &InvoiceDetailPage::update_draft);
    connect(copy_, &QPushButton::clicked, this, [this]() {
        QApplication::clipboard()->setText(message_->toPlainText());
        delivery_->setText("Message copied. Review it before sending.");
    });
    connect(email_, &QPushButton::clicked, this, [this]() {
        const auto address = recipient_->currentData().toJsonObject().value("Email").toString();
        if (!valid_email(address)) return;
        const auto body = message_->toPlainText().replace("\n", "\r\n");
        const auto url = QUrl::fromEncoded("mailto:" + QUrl::toPercentEncoding(address, "@") +
            "?subject=" + QUrl::toPercentEncoding(subject_->text()) + "&body=" + QUrl::toPercentEncoding(body),
            QUrl::StrictMode);
        delivery_->setText(url.isValid() && QDesktopServices::openUrl(url)
            ? "Review the draft in your email app. Attach the saved PDF there if needed."
            : "Could not open an email app. Copy the message and paste it into your email instead.");
    });
    auto* clock = new QTimer(this);
    connect(clock, &QTimer::timeout, this, [this]() {
        if (record_.isEmpty()) return;
        if (displayed_day_ != QDate::currentDate()) update_payment();
        else if (!wait_.hasExpired() || !export_->isEnabled()) update_actions();
    });
    clock->start(1000);
    clear();
}

void InvoiceDetailPage::clear() {
    pending_ = Pending::None;
    business_id_.clear();
    invoice_id_.clear();
    export_path_.clear();
    record_ = {};
    if (save_dialog_) save_dialog_->reject();
    details_->hide();
    title_->setText("Invoice details");
    for (auto* label : {summary_, status_, business_, customer_, totals_, terms_, subject_, delivery_})
        label->clear();
    summary_->hide();
    status_->hide();
    items_->setRowCount(0);
    message_->clear();
    const QSignalBlocker block(recipient_);
    recipient_->clear();
    update_actions();
    findChild<QScrollArea*>("page_scroll")->verticalScrollBar()->setValue(0);
}

void InvoiceDetailPage::begin(const QString& businessId, const QString& id) {
    clear();
    if (businessId.trimmed().isEmpty() || id.trimmed().isEmpty()) {
        UiStyle::message(status_, "Choose an invoice from the current business.");
        return;
    }
    business_id_ = businessId;
    invoice_id_ = id;
    pending_ = Pending::Load;
    UiStyle::message(status_, "Loading invoice...");
}

void InvoiceDetailPage::populate(const QJsonObject& record) {
    const auto business = record.value("Business").toObject();
    const auto client = record.value("Client").toObject();
    if (pending_ != Pending::Load || record.value("_id") != invoice_id_ || record.value("BusinessID") != business_id_ ||
        (business.contains("_id") && business.value("_id") != business_id_) ||
        (record.contains("ClientID") && record.value("ClientID") != client.value("_id")) ||
        (client.contains("BusinessID") && client.value("BusinessID") != business_id_)) return;
    pending_ = Pending::None;
    record_ = record;
    const auto number = field(record, "InvoiceNumber");
    title_->setText(number.isEmpty() ? "Invoice number not recorded" : "Invoice " + number);
    UiStyle::message(status_, record.value("LegacyCopy").toBool()
        ? "Older invoice. These are current contact details. Original dates and payment instructions were not saved." : "");
    const auto party = [](const QJsonObject& data, const char* name) {
        QStringList lines{field(data, name).isEmpty() ? unknown : field(data, name)};
        for (const auto* key : {"ContactName", "Address", "Email", "Phone", "Website", "ABN", "ACN"}) {
            const auto value = field(data, key);
            if (!value.isEmpty()) lines << (QString(key) == "ABN" || QString(key) == "ACN" ? QString(key) + " " : QString{}) + value;
        }
        return lines.join('\n');
    };
    business_->setText(party(business, "BusinessName"));
    customer_->setText(party(client, "Name"));
    render_items();

    QStringList terms;
    if (!record.value("LegacyCopy").toBool()) {
        auto payment = field(business, "PaymentTerms");
        if (payment == "14" || payment == "30") payment += " days";
        if (!payment.isEmpty()) terms << "Payment terms: " + payment;
        const auto bank = bank_details(record);
        if (!bank.isEmpty()) terms << bank;
        const auto instructions = business.value("InvoiceTerms").toString().trimmed();
        if (!instructions.isEmpty()) terms << "Invoice terms: " + instructions;
    }
    UiStyle::message(terms_, terms.join('\n'));

    const QSignalBlocker block(recipient_);
    const auto add_recipient = [&](const QString& name, const QJsonObject& data, const QString& role) {
        const auto email = data.value("Email").toString();
        QStringList label;
        if (!role.isEmpty()) label << role;
        if (!name.isEmpty()) label << name;
        for (const auto* key : {"Email", "Phone", "Mobile"}) {
            const auto value = field(data, key);
            if (!value.isEmpty()) label << value;
        }
        if (label.isEmpty()) return;
        recipient_->addItem(label.join("  |  "), QJsonObject{{"Name", name}, {"Email", email}});
    };
    const auto details = client.value("CustomerDetails").toObject();
    auto contacts = details.value("Contacts").toArray();
    // Keep the printed address visible, but start each draft with the current primary.
    for (qsizetype i = 0; i < contacts.size(); ++i) {
        const auto contact = contacts.at(i).toObject();
        if (!contact.value("Primary").toBool()) continue;
        add_recipient(person(contact), contact, "Primary");
        contacts.removeAt(i);
        break;
    }
    auto archived = field(client, "ContactName");
    if (archived.isEmpty()) archived = person(details);
    if (archived.isEmpty()) archived = field(client, "Name");
    add_recipient(archived, client, recipient_->count() ? "On invoice" : "Primary");
    for (const auto& value : contacts)
        add_recipient(person(value.toObject()), value.toObject(), {});
    details_->show();
    update_payment();
}

void InvoiceDetailPage::render_items() {
    const auto items = record_.value("Items").toArray();
    const auto code = currency(record_);
    items_->setRowCount(items.size());
    for (int row = 0; row < items.size(); ++row) {
        const auto line = items.at(row).toObject();
        const auto price = line.value("Price").toDouble(-1);
        const auto quantity = line.value("Quantity").toInt(-1);
        const auto valid_price = price >= 0 && price <= 1e9;
        const auto valid_quantity = quantity >= 1 && quantity <= 1'000'000;
        auto name = field(line, "Name");
        if (name.isEmpty()) name = unknown;
        for (const auto* key : {"ProductID", "Unit", "Notes"}) {
            const auto detail = field(line, key);
            if (!detail.isEmpty()) name += " | " + detail;
        }
        const QStringList cells{name, valid_quantity ? QString::number(quantity) : unknown,
            valid_price ? amount(price, code) : unknown,
            valid_price && valid_quantity ? amount(Domain::Invoices::money(price * quantity), code) : unknown};
        for (int col = 0; col < cells.size(); ++col) {
            auto* cell = new QTableWidgetItem(cells[col]);
            cell->setToolTip("<qt>" + cells[col].toHtmlEscaped() + "</qt>");
            if (col) cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            items_->setItem(row, col, cell);
        }
    }
    UiStyle::fit_table(items_, 8);
    items_->setVisible(!items.isEmpty());
    QStringList totals;
    if (items.isEmpty()) totals << "No line items recorded.";
    const auto pricing = record_.value("Pricing").toObject();
    const auto adjustment = pricing.value("AdjustmentCents").toString().toLongLong();
    if (adjustment > 0) {
        const auto kind = pricing.value("AdjustmentKind").toString();
        const QString label = kind == "discount" ? "Discount: -" : kind == "surcharge" ? "Surcharge: +" : "Adjustment: ";
        const auto reason = field(pricing, "AdjustmentReason");
        totals << label + amount(adjustment / 100.0, code) + (reason.isEmpty() ? "" : " (" + reason + ")");
    }
    totals << "Subtotal: " + amount(record_.value("Subtotal"), code) + "     GST: " + amount(record_.value("GST"), code)
              + "     Total: " + amount(record_.value("Total"), code);
    const auto base = pricing.value("BaseCurrency").toString();
    if ((base == "USD" || base == "AUD") && !code.isEmpty() && base != code && !field(pricing, "Rate").isEmpty()) {
        totals << ("1 " + base + " = " + field(pricing, "Rate") + " " + code + "  " +
                   field(pricing, "RateSource") + "  " + field(pricing, "RateDate")).trimmed();
    }
    totals_->setText(totals.join('\n'));
}

void InvoiceDetailPage::update_payment() {
    displayed_day_ = QDate::currentDate();
    const auto paid = record_.value("Paid");
    const auto due = date(record_, "DateDue");
    const auto issued = date(record_, "DateCreated");
    const bool overdue = paid == QJsonValue(false) && due.isValid() && due < displayed_day_;
    const QString status = !paid.isBool() ? "Payment status not recorded" : paid.toBool() ? "Paid" : overdue ? "Unpaid - OVERDUE" : "Unpaid";
    const auto format = [](const QDate& value) { return value.isValid() ? value.toString("dd MMM yyyy") : unknown; };
    summary_->setStyleSheet(overdue
        ? "background: #fff0e6; color: #963526; padding: 12px; border-radius: 7px;"
        : "background: #eaf0df; color: #274c3d; padding: 12px; border-radius: 7px;");
    UiStyle::message(summary_, status + "     Invoice total: " + amount(record_.value("Total"), currency(record_)) +
        "\nIssued: " + format(issued) + "     Due: " + format(due));
    update_draft();
}

void InvoiceDetailPage::update_draft() {
    const auto contact = recipient_->currentData().toJsonObject();
    const auto name = contact.value("Name").toString();
    const auto number = field(record_, "InvoiceNumber");
    const auto business = field(record_.value("Business").toObject(), "BusinessName");
    const auto paid = record_.value("Paid");
    const auto due = date(record_, "DateDue");
    const bool unpaid = paid == QJsonValue(false);
    const bool overdue = unpaid && due.isValid() && due < QDate::currentDate();
    QString subject = paid.toBool() ? "Payment received for invoice " : overdue ? "Overdue invoice " : "Invoice ";
    subject += number;
    if (!business.isEmpty()) subject += " from " + business;
    if (!name.isEmpty()) subject += " for " + name;
    QString body = name.isEmpty() ? "Hello," : "Hello " + name + ",";
    body += "\n\n";
    if (paid.toBool()) body += "Thank you for your payment. ";
    body += "Invoice " + number;
    const auto total = amount(record_.value("Total"), currency(record_));
    if (total != unknown) body += " for " + total;
    if (paid.toBool()) body += " is marked as paid.";
    else if (!unpaid) body += " is listed here for your records.";
    else {
        if (due.isValid()) {
            body += overdue ? " was due on " : " is due on ";
            body += due.toString("dd MMM yyyy") + ".";
        } else body += " is marked as unpaid.";
        if (overdue) body += " Could you please confirm when we can expect payment? If you've already paid, please let us know.";
        const auto bank = bank_details(record_);
        if (!bank.isEmpty()) body += "\n\nPayment details\n" + bank + "\nReference: " + number;
    }
    body += "\n\nKind regards";
    if (!business.isEmpty()) body += ",\n" + business;
    const bool available = !number.isEmpty() && recipient_->currentIndex() >= 0;
    subject_->setText(available ? subject : "");
    message_->setPlainText(available ? body : "");
    if (!available) delivery_->setText("Choose a contact and an invoice with a recorded number to prepare a draft.");
    else if (!valid_email(contact.value("Email").toString()))
        delivery_->setText("No usable email address for this contact. Copy the message or choose another contact.");
    else delivery_->setText("Review the draft in your email app before sending. Attach the saved PDF there if needed.");
    update_actions();
}

void InvoiceDetailPage::update_actions() {
    const bool ready = pending_ == Pending::None && !record_.isEmpty() && !save_dialog_;
    back_->setEnabled(pending_ != Pending::Payment && pending_ != Pending::Export);
    payment_->setEnabled(ready && record_.value("Paid").isBool());
    payment_->setText(record_.value("Paid").toBool() ? "Mark as unpaid" : "Mark as paid");
    export_->setEnabled(ready && wait_.hasExpired());
    export_->setText(wait_.hasExpired() ? "Save PDF" : QString("Save PDF (%1s)").arg((wait_.remainingTime() + 999) / 1000));
    recipient_->setEnabled(ready && recipient_->count() > 1);
    copy_->setEnabled(ready && !message_->toPlainText().isEmpty());
    email_->setEnabled(copy_->isEnabled() && valid_email(recipient_->currentData().toJsonObject().value("Email").toString()));
}

void InvoiceDetailPage::choose_pdf() {
    auto* dialog = new QFileDialog(this, "Save invoice PDF");
    save_dialog_ = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setNameFilter("PDF files (*.pdf)");
    dialog->setDefaultSuffix("pdf");
    dialog->selectFile(Domain::Invoices::invoice_filename({}, {}, field(record_, "InvoiceNumber")) + ".pdf");
    update_actions();
    connect(dialog, &QDialog::finished, this, [this, dialog](int result) {
        if (dialog != save_dialog_) return;
        save_dialog_.clear();
        update_actions();
        if (result != QDialog::Accepted || !export_->isEnabled()) return;
        const auto path = dialog->selectedFiles().value(0);
        if (path.isEmpty()) return;
        if (!path.endsWith(".pdf", Qt::CaseInsensitive)) {
            UiStyle::message(status_, "Choose a file name ending in .pdf.");
            return;
        }
        export_path_ = path;
        pending_ = Pending::Export;
        update_actions();
        UiStyle::message(status_, "Saving invoice PDF...");
        emit export_requested(invoice_id_, path);
    });
    dialog->open();
}

void InvoiceDetailPage::set_error(const QString& message) {
    if (pending_ == Pending::None) return;
    pending_ = Pending::None;
    export_path_.clear();
    UiStyle::message(status_, message);
    update_actions();
}

void InvoiceDetailPage::payment_updated(const QString& id, bool paid) {
    if (pending_ != Pending::Payment || id != invoice_id_) return;
    pending_ = Pending::None;
    record_["Paid"] = paid;
    update_payment();
    UiStyle::message(status_, paid ? "Invoice marked as paid." : "Invoice marked as unpaid.");
}

void InvoiceDetailPage::export_finished(const QString& path) {
    if (pending_ != Pending::Export || export_path_ != path) return;
    pending_ = Pending::None;
    export_path_.clear();
    UiStyle::message(status_, "PDF saved to " + path);
    update_actions();
}

void InvoiceDetailPage::export_wait(int seconds) {
    wait_ = QDeadlineTimer(qint64(qMax(0, seconds)) * 1000);
    update_actions();
}
