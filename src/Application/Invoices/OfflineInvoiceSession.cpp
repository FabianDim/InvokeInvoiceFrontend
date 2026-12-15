#include "Domain/Records/RecordDefinition.h"
#include "Infrastructure/Logging/Logging.h"
#include "Application/Invoices/OfflineInvoiceSession.h"
#include <QDir>
#include <QCollator>
#include <QList>
#include <algorithm>
#include <QFileInfo>
#include <QRegularExpression>
#include <cmath>
#include <stdexcept>
#include <QMap>
#include "Domain/Stock/StockShortage.h"
#include "Domain/Invoices/InvoiceRecord.h"
#include "Domain/Invoices/InvoiceFilename.h"

using namespace Application::Invoices;

namespace {
QJsonArray for_business(const QJsonArray& records, const QString& id) {
    QJsonArray result;
    for (const auto& value : records)
        if (value.toObject().value("BusinessID").toString() == id)
            result.append(value);
    return result;
}

double number(const QJsonValue& value, bool optional = false) {
    if (optional && (value.isUndefined() || value.isNull() || (value.isString() && value.toString().trimmed().isEmpty())))
        return 0;
    bool valid = true;
    const auto result = value.isDouble() ? value.toDouble() : value.toString().toDouble(&valid);
    if (!valid || !std::isfinite(result) || result < 0)
        throw std::runtime_error("Enter valid, non-negative stock quantities and prices.");
    return result;
}
} // namespace

QString OfflineInvoiceSession::save(const QString& resource, QJsonObject data, const QString& business_id) {
    ++revision_;
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::offline(), "OfflineInvoiceSession.save");
    if (resource != "business" && resource != "client" && resource != "stock")
        throw std::runtime_error("Offline mode only supports new businesses, clients and stock.");
    if (resource != "business" && !businesses.contains(business_id))
        throw std::runtime_error("Create and select an offline business first.");

    if (data.contains("_id") || (data.contains("DemoSessionId") && data.value("DemoSessionId").toString() != session_id_))
        throw std::invalid_argument("Saved records cannot be imported into a new demo. Create a new record instead.");
    data["DemoSessionId"] = session_id_;
    const auto id = "DEMO-" + session_id_ + "-" + QString::number(++next_id_);
    if (resource == "business") {
        if (!Domain::Business::valid_preferences(data))
            throw std::invalid_argument("Invalid GST, payment terms or bank details.");
        data["GSTRegistered"] = Domain::Business::gst_registered(data);
        data["_id"] = id;
        data["BusinessName"] = data.value("Business name");
        data["Phone"] = data.value("Business phone");
        data["BusinessAddress"] = data.value("Address");
        businesses[id] = data;
    } else {
        data["BusinessID"] = business_id;
        if (resource == "client") {
            const auto preferences = Domain::Clients::preferences(data);
            Domain::Clients::validate_stock_prices(preferences.value("StockPrices").toObject(), for_business(stocks, business_id));
            for (auto it = preferences.begin(); it != preferences.end(); ++it) data[it.key()] = it.value();
            data["_id"] = id;
            clients.append(data);
        } else {
            data["_id"] = id;
            data["ProductID"] = Domain::Stock::product_id(data.value("ProductID"));
            data["Quantity"] = number(data.value("Quantity"), true);
            data["Price"] = number(data.value("Price"));
            data["Margin"] = number(data.value("Margin"), true);
            if (data.value("Unit").toString().trimmed().isEmpty())
                data["Unit"] = "each";
            QJsonArray keywords;
            for (const auto& word : data.value("Keywords").toString().split(',', Qt::SkipEmptyParts))
                keywords.append(word.trimmed());
            data["Keywords"] = keywords;
            stocks.append(data);
        }
    }
    return id;
}

void OfflineInvoiceSession::update_record(const QString& business_id, const Domain::Records::RecordUpdate& update) {
    ++revision_;
    if (!businesses.contains(business_id)) throw std::invalid_argument("Choose a business first.");
    const auto& definition = update.definition();
    const auto id = update.data().value("_id").toString();
    if (definition.resource() == "client")
        Domain::Clients::validate_stock_prices(update.values().value("StockPrices").toObject(), for_business(stocks, business_id));
    if (definition.is_business()) {
        if (id != business_id) throw std::invalid_argument("Choose the selected business record.");
        businesses[business_id] = update.apply_to(businesses.value(business_id).toObject());
        return;
    }
    auto& records = definition.tracks_quantity() ? stocks : clients;
    for (int index = 0; index < records.size(); ++index) {
        const auto record = records[index].toObject();
        if (record.value("BusinessID").toString() == business_id && record.value("_id").toString() == id) {
            records[index] = update.apply_to(record);
            return;
        }
    }
    throw std::invalid_argument("This record is no longer available for this business.");
}

void OfflineInvoiceSession::delete_record(const QString& business_id, const QString& resource, const QString& id) {
    if (resource != "client" && resource != "stock") throw std::invalid_argument("Only customers and stock items can be deleted.");
    if (!businesses.contains(business_id) || id.isEmpty()) throw std::invalid_argument("Choose a record from the selected business.");
    auto& records = resource == "client" ? clients : stocks;
    for (int index = 0; index < records.size(); ++index) {
        const auto record = records[index].toObject();
        if (record.value("BusinessID").toString() != business_id || record.value("_id").toString() != id) continue;
        records.removeAt(index);
        if (resource == "stock") {
            for (int customer = 0; customer < clients.size(); ++customer) {
                auto value = clients[customer].toObject();
                if (value.value("BusinessID").toString() != business_id) continue;
                auto prices = value.value("StockPrices").toObject();
                prices.remove(id); value["StockPrices"] = prices; clients[customer] = value;
            }
        }
        clear_invoice(); // Invalidates any staged export using the removed record.
        return;
    }
    throw std::invalid_argument("This record is no longer available for this business.");
}

QJsonObject OfflineInvoiceSession::items(const QString& business_id) const {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::offline(), "OfflineInvoiceSession.items");
    return {{"BusinessID", business_id},
            {"businesses", businesses.contains(business_id) ? QJsonArray{businesses.value(business_id)} : QJsonArray{}},
            {"clients", for_business(clients, business_id)}, {"stocks", for_business(stocks, business_id)}};
}

void OfflineInvoiceSession::clear_invoice() {
    ++revision_;
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::offline(), "OfflineInvoiceSession.clear_invoice");
    completed_ = false;
    completed_id_.clear();
    completed_items_ = {};
    invoice_details_ = {};
    invoice_business_ = {};
    invoice_client_ = {};
}

void OfflineInvoiceSession::begin_invoice(QJsonObject details, const QString& business_id) {
    Domain::Invoices::validate_details(details);
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::offline(), "OfflineInvoiceSession.begin_invoice");
    clear_invoice();
    if (!businesses.contains(business_id))
        throw std::runtime_error("Create and select an offline business first.");
    for (const auto& value : for_business(clients, business_id)) {
        if (value.toObject().value("_id") == details.value("ClientID"))
            invoice_client_ = value.toObject();
    }
    if (invoice_client_.isEmpty())
        throw std::runtime_error("Create and select a client for this offline business first.");
    const auto directory = details.value("file_dir").toString();
    auto business_record = businesses.value(business_id).toObject();
    details["date_created"] = details.value("date_created").toString(QDate::currentDate().toString(Qt::ISODate));
    details["date_due"] = Domain::Business::due_date(details.value("date_created").toString(),
        Domain::Clients::payment_terms(invoice_client_, business_record.value("PaymentTerms").toString("COD")));
    const auto sequence = business_record.value("InvoiceSequence").toInteger() + 1;
    if (details.value("invoice_number").toString().trimmed().isEmpty()) {
        const auto prefix = details.value("invoice_prefix").toString(business_record.value("InvoicePrefix").toString("INV-"));
        details["invoice_number"] = prefix + QString::number(sequence).rightJustified(6, '0');
    }
    auto name = details.value("file_name").toString();
    if (name.isEmpty()) name = Domain::Invoices::invoice_filename(business_record.value("InvoiceFilenameTemplate").toString(),
        business_record.value("BusinessName").toString(), details.value("invoice_number").toString(),
        details.value("invoice_prefix").toString(business_record.value("InvoicePrefix").toString("INV-")));
    const auto filename_error = Domain::Invoices::filename_error(name);
    if (!filename_error.isEmpty()) throw std::runtime_error(filename_error.toStdString());
    if (directory.isEmpty() || !QFileInfo(directory).isDir() || !QFileInfo(directory).isWritable())
        throw std::runtime_error("Choose an existing, writable folder for the PDF.");
    if (details.value("invoice_number").toString().trimmed().isEmpty())
        throw std::runtime_error("Enter an invoice number.");
    name.replace(' ', '_');
    if (!name.endsWith(".pdf", Qt::CaseInsensitive))
        name += ".pdf";
    details["output_path"] = QDir(directory).filePath(name);
    business_record["InvoiceSequence"] = sequence;
    businesses[business_id] = business_record;
    invoice_details_ = details;
    invoice_business_ = businesses.value(business_id).toObject();
    invoice_business_["PaymentTerms"] = Domain::Clients::payment_terms(invoice_client_, business_record.value("PaymentTerms").toString("COD"));
}

QString OfflineInvoiceSession::complete_invoice(const QJsonArray& stock, const QString& shortage_policy) {
    if (!Domain::Stock::valid_shortage_policy(shortage_policy))
        throw std::invalid_argument("Invalid stock shortage choice.");
    if (completed_ && stock != completed_items_)
        throw std::runtime_error("This invoice is complete. Start a new invoice to change its items.");
    auto updated_stock = stocks;
    QMap<QString, int> quantities;
    for (const auto& value : stock) {
        const auto item = value.toObject();
        const auto id = item.value("_id").toString();
        if (id.isEmpty()) continue;
        const auto quantity = number(item.value("Quantity"));
        if (quantity < 1 || quantity > 1'000'000 || std::floor(quantity) != quantity || quantities.value(id) > 1'000'000 - quantity)
            throw std::runtime_error("Invalid stock quantity.");
        quantities[id] += static_cast<int>(quantity);
    }
    QJsonArray shortages;
    if (!completed_) for (auto it = quantities.constBegin(); it != quantities.constEnd(); ++it) {
        bool found = false;
        for (int index = 0; index < updated_stock.size(); ++index) {
            auto record = updated_stock[index].toObject();
            if (record.value("_id").toString() != it.key() || record.value("BusinessID") != invoice_business_.value("_id")) continue;
            const auto available = record.value("Quantity").toDouble();
            auto balance = available - it.value();
            if (balance < 0) {
                shortages.append(QJsonObject{{"_id", it.key()}, {"Name", record.value("Name")},
                                              {"Available", available}, {"Requested", it.value()}});
                if (shortage_policy == "zero") balance = 0;
            }
            record["Quantity"] = balance;
            updated_stock[index] = record;
            found = true;
            break;
        }
        if (!found) throw std::runtime_error("Stock item does not belong to this business.");
    }
    if (!shortages.isEmpty() && shortage_policy == "reject")
        throw Domain::Stock::StockShortage(shortages);
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::offline(), "OfflineInvoiceSession.complete_invoice");
    if (invoice_details_.isEmpty() || stock.isEmpty())
        throw std::runtime_error("Complete the invoice details and add at least one item.");
    auto invoice = std::make_shared<Invoice>();
    // Explicitly exclude any signed-in account from the demo's business model.
    auto business = std::make_shared<BusinessRepository>(nullptr);
    business->setBizID(invoice_business_.value("_id").toString().toStdString());
    business->setBizName(invoice_business_.value("BusinessName").toString().toStdString());
    business->setAbn(invoice_business_.value("ABN").toString().toStdString());
    business->setAcn(invoice_business_.value("ACN").toString().toStdString());
    business->setPhone(invoice_business_.value("Phone").toString().toStdString());
    business->setAddress(invoice_business_.value("Address").toString().toStdString());
    business->set_website_url(invoice_business_.value("Website").toString().toStdString());
    business->set_invoice_terms(invoice_business_.value("InvoiceTerms").toString().toStdString());
    business->set_business_logo_data(invoice_business_.value("LogoData").toString().toStdString());
    Domain::Business::load_preferences(*business, invoice_business_);
    invoice->setBusiness(business);
    auto client = std::make_shared<Client>();
    client->setClientID(invoice_client_.value("_id").toString().toStdString());
    client->setName(invoice_client_.value("Name").toString().toStdString());
    client->setContactName(invoice_client_.value("ContactName").toString().toStdString());
    client->setAddress(invoice_client_.value("Address").toString().toStdString());
    client->setEmail(invoice_client_.value("Email").toString().toStdString());
    client->setPhoneNumber(invoice_client_.value("Phone").toString().toStdString());
    invoice->setClient(client);
    invoice->setCliInvoiceID(invoice_details_.value("invoice_number").toString().toStdString());
    invoice->setCurrentDate(invoice_details_.value("date_created").toString().toStdString());
    invoice->setDueDate(invoice_details_.value("date_due").toString().toStdString());
    invoice->setIsPaid(completed_ ? saved_invoice(invoice_business_.value("_id").toString(), completed_id_).value("Paid").toBool()
                                  : invoice_details_.value("paid").toBool());
    invoice->setTemplate(InvoiceTemplateEnum::PEECE);
    const auto path = invoice_details_.value("output_path").toString();
    invoice->set_file_name(path.toStdString());
    for (const auto& value : stock) {
        const auto data = value.toObject();
        const auto quantity = number(data.value("Quantity"));
        if (quantity < 1 || quantity > 1'000'000 || std::floor(quantity) != quantity || data.value("Name").toString().trimmed().isEmpty())
            throw std::runtime_error("Each invoice item needs a name and a positive whole quantity.");
        auto item = std::make_shared<StockItem>();
        item->set_description(data.value("Name").toString().toStdString());
        item->setStdPrice(number(data.value("Price")));
        invoice->addStockItem(item, static_cast<int>(quantity));
    }
    ++revision_;
    stocks = updated_stock;
    if (!completed_) {
        auto record = Domain::Invoices::record(*invoice, stock);
        record["invoice_theme"] = invoice_details_.value("invoice_theme").toString("PEECE");
        record["invoice_accent"] = invoice_details_.value("invoice_accent").toString("#d95a18");
        completed_id_ = "DEMO-INVOICE-" + session_id_ + "-" + QString::number(++next_id_);
        record["DemoSessionId"] = session_id_;
        record["_id"] = completed_id_;
        record["BusinessID"] = invoice_business_.value("_id");
        invoices.append(record);
    }
    completed_items_ = stock;
    completed_ = true;
    return path;
}

QJsonObject OfflineInvoiceSession::invoice_list(const QString& business_id, int offset, const QString& sort) const {
    QList<QJsonObject> records;
    for (const auto& value : for_business(invoices, business_id))
        records.append(Domain::Invoices::summary(value.toObject()));
    if (sort != "client_asc") std::reverse(records.begin(), records.end());
    if (!sort.isEmpty()) {
        QCollator collator{QLocale(QLocale::English)};
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        const bool ascending = sort == "client_asc";
        std::stable_sort(records.begin(), records.end(), [&](const QJsonObject& left, const QJsonObject& right) {
            const auto order = collator.compare(left.value("ClientName").toString(), right.value("ClientName").toString());
            return ascending ? order < 0 : order > 0;
        });
    }
    QJsonArray page;
    for (int i = offset; i < records.size() && i < offset + 50; ++i) page.append(records.at(i));
    return {{"BusinessID", business_id}, {"invoices", page}, {"offset", offset},
            {"has_more", offset + 50 < records.size()}, {"sort", sort}};
}

QJsonObject OfflineInvoiceSession::saved_invoice(const QString& business_id, const QString& id) const {
    for (const auto& value : for_business(invoices, business_id))
        if (value.toObject().value("_id").toString() == id) return value.toObject();
    throw std::invalid_argument("Invoice not found for this business.");
}

void OfflineInvoiceSession::set_invoice_paid(const QString& business_id, const QString& id, bool paid) {
    ++revision_;
    for (int i = 0; i < invoices.size(); ++i) {
        auto record = invoices.at(i).toObject();
        if (record.value("_id").toString() != id || record.value("BusinessID").toString() != business_id) continue;
        record["Paid"] = paid;
        invoices[i] = record;
        return;
    }
    throw std::invalid_argument("Invoice not found for this business.");
}
