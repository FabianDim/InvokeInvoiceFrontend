#include "View/UICode/Views/ManagementForm.h"
#include <QScrollArea>
#include <QGuiApplication>
#include <QScreen>
#include "Domain/Records/RecordDefinition.h"
#include "Infrastructure/Logging/Logging.h"
#include "View/UICode/Views/ItemsPage.h"
#include "View/UiStyle.h"
#include <QHeaderView>
#include <QTabBar>
#include <QJsonArray>
#include <QVBoxLayout>
#include <QMenu>
#include <QApplication>
#include <QClipboard>
#include <QMessageBox>

using namespace App::Views;

ItemsPage::ItemsPage(QWidget* parent) : QWidget(parent) {
    create_page_layout();
    business_selected(QJsonObject{});
}

void ItemsPage::create_page_layout() {
    auto* content = UiStyle::page_content(this, 1200);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    layout->addWidget(UiStyle::label("Business records", this, "title"));
    business_label_ = UiStyle::label("", this, "subtitle");
    business_label_->setTextFormat(Qt::PlainText);
    business_label_->setWordWrap(true);
    layout->addWidget(business_label_);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName("business_items_tabs");
    tabs_->setTabPosition(QTabWidget::North);
    const auto add_table = [this](const QString& title, const QString& name, const QStringList& headers) {
        auto* table = new QTableWidget(0, headers.size(), tabs_);
        table->setObjectName(name);
        table->setAccessibleName(title);
        table->setHorizontalHeaderLabels(headers);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setAlternatingRowColors(true);
        table->setSortingEnabled(true);
        table->verticalHeader()->hide();
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        table->horizontalHeader()->setStretchLastSection(true);
        table->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(table, &QTableWidget::customContextMenuRequested, this, [this, table](const QPoint& point) {
            auto* cell = table->itemAt(point);
            if (!cell) return;
            const auto id = cell->data(Qt::UserRole).toString();
            if (id.isEmpty()) return;
            QMenu menu(table);
            auto* edit = menu.addAction(table == stock_table_ ? "Edit stock item" : table == clients_table_ ? "Edit customer" : "Edit business");
            edit->setEnabled(refresh_button_->isEnabled());
            QAction* remove = nullptr;
            if (table != business_table_) {
                remove = menu.addAction(table == stock_table_ ? "Delete stock item" : "Delete customer");
                remove->setEnabled(refresh_button_->isEnabled() && !record_editor_ && !deleting_);
            }
            auto* view = menu.addAction("View record ID");
            auto* copy = menu.addAction("Copy record ID");
            auto* selected = menu.exec(table->viewport()->mapToGlobal(point));
            if (selected == edit) edit_record(table, cell->row());
            if (remove && selected == remove) delete_record(table, cell->row());
            if (selected == copy) QApplication::clipboard()->setText(id);
            if (selected == view) {
                QMessageBox dialog(QMessageBox::Information, "Record ID", id, QMessageBox::Ok, this);
                dialog.setTextInteractionFlags(Qt::TextSelectableByMouse);
                dialog.exec();
            }
        });
        connect(table, &QTableWidget::cellDoubleClicked, this, [this, table](int row, int) { edit_record(table, row); });
        connect(table, &QTableWidget::itemSelectionChanged, this, &ItemsPage::update_edit_button);
        tabs_->addTab(table, title);
        return table;
    };
    business_table_ = add_table("Business", "business_records",
                                {"Name", "ABN", "ACN", "Phone", "Email", "Postal address", "Website", "Logo path"});
    clients_table_ = add_table("Customers", "client_records", {"Display name", "Primary contact", "Work phone", "Email", "Billing address", "Type", "Company", "Mobile"});
    stock_table_ = add_table("Stock", "stock_records",
                             {"Name", "Quantity", "Price", "Margin", "Unit", "Keywords", "Product ID"});
    tabs_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    layout->addWidget(tabs_);

    status_label_ = UiStyle::label("", this, "status");
    status_label_->setObjectName("items_status");
    status_label_->setTextFormat(Qt::PlainText);
    status_label_->setWordWrap(true);
    layout->addWidget(status_label_);
    auto* buttons = new UiStyle::ActionRow(this);
    auto* back = new QPushButton("Back to home", this);
    UiStyle::button(back);
    refresh_button_ = new QPushButton("Refresh", this);
    refresh_button_->setObjectName("refresh_items");
    UiStyle::button(refresh_button_, "primary");
    edit_record_button_ = new QPushButton("Edit business", this);
    edit_record_button_->setObjectName("edit_record");
    UiStyle::button(edit_record_button_);
    edit_record_button_->setEnabled(false);
    connect(tabs_, &QTabWidget::currentChanged, this, &ItemsPage::update_edit_button);
    connect(edit_record_button_, &QPushButton::clicked, this, [this]() {
        auto* table = qobject_cast<QTableWidget*>(tabs_->currentWidget());
        if (table) edit_record(table, table->currentRow());
    });
    delete_record_button_ = new QPushButton("Delete customer", this);
    delete_record_button_->setObjectName("delete_record");
    UiStyle::button(delete_record_button_);
    delete_record_button_->setEnabled(false);
    connect(delete_record_button_, &QPushButton::clicked, this, [this]() {
        if (auto* table = qobject_cast<QTableWidget*>(tabs_->currentWidget())) delete_record(table, table->currentRow());
    });
    buttons->addWidget(back);
    buttons->addWidget(edit_record_button_);
    buttons->addWidget(delete_record_button_);
    buttons->addWidget(refresh_button_);
    layout->addWidget(buttons);
    connect(back, &QPushButton::clicked, this, [this]() { emit navigate_to(Page::Dashboard); });
    connect(refresh_button_, &QPushButton::clicked, this, [this]() { load_items(true); });
}

void ItemsPage::business_selected(const QJsonObject& business) {
    ::Infrastructure::Logging::Operation operation(::Infrastructure::Logging::ui(), "ItemsPage.business_selected");
    const auto id = business.value("_id").toString();
    can_edit_business_ = business.value("AccessRole").toString() != "member";
    if (!can_edit_business_ && record_editor_ && record_editor_->objectName() == "business_edit_dialog")
        record_editor_->reject();
    business_label_->setText(id.isEmpty() ? "Choose a business on the home page."
                                        : business.value("BusinessName").toString("Business"));
    if (id != business_id_ || id.isEmpty()) {
        ++record_edit_request_;
        ++record_delete_request_;
        deleting_ = false;
        if (delete_confirmation_) delete_confirmation_->reject();
        if (record_editor_) record_editor_->reject();
        business_id_ = id;
        for (auto* table : {business_table_, clients_table_, stock_table_}) {
            table->setRowCount(0);
            UiStyle::fit_table(table);
        }
        tabs_->setTabText(0, "Business");
        tabs_->setTabText(1, "Customers");
        tabs_->setTabText(2, "Stock");
        UiStyle::message(status_label_, {});
        tabs_->setCurrentIndex(0);
    }
    refresh_button_->setEnabled(!id.isEmpty());
    update_edit_button();
}

void ItemsPage::load_items(bool refresh) {
    ::Infrastructure::Logging::Operation operation(::Infrastructure::Logging::ui(), "ItemsPage.load_items");
    if (business_id_.isEmpty() || deleting_)
        return;
    UiStyle::message(status_label_, "Loading business records...");
    refresh_button_->setEnabled(false);
    update_edit_button();
    emit items_requested(refresh);
}

void ItemsPage::populate_table(QTableWidget* table, const QJsonArray& items, const QStringList& fields) {
    table->setSortingEnabled(false);
    table->setRowCount(items.size());
    for (int row = 0; row < items.size(); ++row) {
        const auto record = items.at(row).toObject();
        for (int column = 0; column < fields.size(); ++column) {
            const auto key = fields.at(column);
            const auto value = key.startsWith("CustomerDetails.")
                ? record.value("CustomerDetails").toObject().value(key.mid(16)) : record.value(key);
            auto* cell = new QTableWidgetItem;
            if (value.isArray()) {
                QStringList values;
                for (const auto& entry : value.toArray())
                    values.append(entry.toString());
                cell->setText(values.join(", "));
            } else {
                cell->setData(Qt::DisplayRole, value.toVariant());
            }
            if (fields.at(column) == "Margin")
                cell->setText(QString::number(value.toDouble() * 100, 'g', 8) + "%");
            cell->setData(Qt::UserRole, record.value("_id").toString());
            cell->setData(Qt::UserRole + 1, record);
            cell->setToolTip(cell->text());
            table->setItem(row, column, cell);
        }
    }
    table->setSortingEnabled(true);
    UiStyle::fit_table(table);
    table->resizeColumnsToContents();
    for (int column = 0; column < table->columnCount(); ++column)
        table->setColumnWidth(column, qBound(100, table->columnWidth(column), 300));
}

void ItemsPage::populate_items(const QJsonDocument& items) {
    ::Infrastructure::Logging::Operation operation(::Infrastructure::Logging::ui(), "ItemsPage.populate_items");
    const auto data = items.object();
    if (business_id_.isEmpty() || data.value("BusinessID").toString() != business_id_)
        return;
    const auto businesses = data.value("businesses").toArray();
    const auto clients = data.value("clients").toArray();
    const auto stock = data.value("stocks").toArray();
    if (!businesses.isEmpty()) business_label_->setText(businesses.first().toObject().value("BusinessName").toString());
    populate_table(business_table_, businesses, {"BusinessName", "ABN", "ACN", "Phone", "Email", "BusinessAddress", "Website", "LogoPath"});
    populate_table(clients_table_, clients, {"Name", "ContactName", "Phone", "Email", "Address", "CustomerDetails.Type", "CustomerDetails.CompanyName", "CustomerDetails.Mobile"});
    populate_table(stock_table_, stock, {"Name", "Quantity", "Price", "Margin", "Unit", "Keywords", "ProductID"});
    tabs_->setTabText(0, QString("Business (%1)").arg(businesses.size()));
    tabs_->setTabText(1, QString("Customers (%1)").arg(clients.size()));
    tabs_->setTabText(2, QString("Stock (%1)").arg(stock.size()));
    UiStyle::message(status_label_, "Records loaded. Empty tabs have no saved records. Use Refresh to check for changes.");
    refresh_button_->setEnabled(true);
    update_edit_button();
}

void ItemsPage::set_error(const QString& message) {
    ::Infrastructure::Logging::Operation operation(::Infrastructure::Logging::ui(), "ItemsPage.set_error");
    UiStyle::message(status_label_, "Could not load records: " + message + " Use Refresh to try again.");
    refresh_button_->setEnabled(!business_id_.isEmpty());
    update_edit_button();
}

void ItemsPage::update_edit_button() {
    if (auto* table = qobject_cast<QTableWidget*>(tabs_->currentWidget()))
        tabs_->setFixedHeight(table->height() + tabs_->tabBar()->sizeHint().height() + 4);
    auto* table = qobject_cast<QTableWidget*>(tabs_->currentWidget());
    edit_record_button_->setText(table == stock_table_ ? "Edit stock item" : table == clients_table_ ? "Edit customer" : "Edit business");
    const bool available = !business_id_.isEmpty() && refresh_button_->isEnabled() && !deleting_ &&
        table && !table->selectedItems().isEmpty();
    edit_record_button_->setEnabled(available && (table != business_table_ || can_edit_business_));
    if (delete_record_button_) {
        delete_record_button_->setVisible(table != business_table_);
        delete_record_button_->setText(table == stock_table_ ? "Delete stock item" : "Delete customer");
        delete_record_button_->setEnabled(available && table != business_table_ && !record_editor_);
    }
}

void ItemsPage::edit_record(QTableWidget* table, int row) {
    if (business_id_.isEmpty() || deleting_ || delete_confirmation_ || !refresh_button_->isEnabled() || !table->item(row, 0)) return;
    if (table == business_table_ && !can_edit_business_) return;
    if (record_editor_) { record_editor_->raise(); return; }
    const auto record = table->item(row, 0)->data(Qt::UserRole + 1).toJsonObject();
    const QString resource = table == stock_table_ ? "stock" : table == clients_table_ ? "client" : "business";
    const auto& definition = Domain::Records::RecordDefinition::for_resource(resource);
    if (record.value("_id").toString().isEmpty()) return;
    auto* dialog = new QDialog(this);
    record_editor_ = dialog;
    ++record_edit_request_;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(resource + "_edit_dialog");
    dialog->setWindowTitle("Edit " + definition.noun());
    dialog->setWindowModality(Qt::WindowModal);
    const auto available = dialog->screen()->availableGeometry();
    dialog->resize(qMin(resource == "client" ? 1060 : 760, available.width()),
                   qMin(resource == "client" || definition.is_business() ? 850 : 540, available.height() - 60));
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* form = new ManagementForm(definition, record, dialog);
    if (resource == "client") {
        QJsonArray stock;
        for (int index = 0; index < stock_table_->rowCount(); ++index)
            stock.append(stock_table_->item(index, 0)->data(Qt::UserRole + 1).toJsonObject());
        form->client_business_selected({{"_id", business_id_}});
        form->populate_client_stock(QJsonDocument(QJsonObject{{"BusinessID", business_id_}, {"stocks", stock}}));
    }
    layout->addWidget(form);
    connect(form, &ManagementForm::navigate_to, dialog, &QDialog::reject);
    const auto business = business_id_;
    connect(form, &ManagementForm::submit_resource, this, [this, dialog, business](const QString& resource, const QJsonDocument& values) {
        auto data = values.object();
        data["BusinessID"] = business;
        dialog->setEnabled(false);
        emit record_update_requested(resource, data, ++record_edit_request_);
    });
    dialog->open();
    // Fit short editors to their fields; long business forms keep a scrollbar.
    auto* scroll = form->findChild<QScrollArea*>("page_scroll");
    scroll->widget()->layout()->activate();
    dialog->resize(dialog->width(), qMin(scroll->widget()->sizeHint().height(), available.height() - 60));
}

void ItemsPage::record_updated(quint64 request_id) {
    if (request_id != record_edit_request_) return;
    if (record_editor_) record_editor_->accept();
    load_items(true);
}

void ItemsPage::record_update_failed(const QString& message, quint64 request_id) {
    if (request_id != record_edit_request_ || !record_editor_) return;
    record_editor_->setEnabled(true);
    record_editor_->findChild<ManagementForm*>()->save_failed(message);
}

void ItemsPage::delete_record(QTableWidget* table, int row) {
    if (table == business_table_ || business_id_.isEmpty() || deleting_ || record_editor_ || delete_confirmation_ ||
        !refresh_button_->isEnabled() || !table->item(row, 0)) return;
    const auto record = table->item(row, 0)->data(Qt::UserRole + 1).toJsonObject();
    const auto id = record.value("_id").toString();
    if (id.isEmpty()) return;
    const auto business = business_id_;
    const QString resource = table == stock_table_ ? "stock" : "client";
    auto* dialog = new QMessageBox(QMessageBox::Warning, resource == "stock" ? "Delete stock item" : "Delete customer",
        "Delete \"" + record.value("Name").toString() + "\"? This cannot be undone. Existing invoice history will be kept.",
        QMessageBox::Yes | QMessageBox::Cancel, this);
    dialog->setTextFormat(Qt::PlainText);
    dialog->setObjectName("delete_record_confirmation");
    dialog->button(QMessageBox::Yes)->setText("Delete");
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->setEscapeButton(QMessageBox::Cancel);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    delete_confirmation_ = dialog;
    const auto generation = record_delete_request_;
    connect(dialog, &QDialog::finished, this, [=, this](int result) {
        delete_confirmation_ = nullptr;
        if (result != QMessageBox::Yes || generation != record_delete_request_ || business != business_id_) return;
        deleting_ = true;
        refresh_button_->setEnabled(false);
        update_edit_button();
        UiStyle::message(status_label_, "Deleting record...");
        emit record_delete_requested(resource, QJsonObject{{"_id", id}, {"BusinessID", business}}, ++record_delete_request_);
    });
    dialog->open();
}

void ItemsPage::record_deleted(quint64 request_id) {
    if (request_id != record_delete_request_ || !deleting_) return;
    deleting_ = false;
    load_items(true);
}

void ItemsPage::record_delete_failed(const QString& message, quint64 request_id) {
    if (request_id != record_delete_request_ || !deleting_) return;
    deleting_ = false;
    UiStyle::message(status_label_, message);
    refresh_button_->setEnabled(!business_id_.isEmpty());
    update_edit_button();
}
