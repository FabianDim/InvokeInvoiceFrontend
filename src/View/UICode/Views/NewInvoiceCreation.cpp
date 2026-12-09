#include <QColorDialog>
#include "Infrastructure/Logging/Logging.h"
#include "View/UICode/Views/NewInvoiceCreation.h"
#include "View/UiStyle.h"
#include <QComboBox>
#include <QDateEdit>
#include <QFileDialog>
#include <QGridLayout>
#include <QJsonObject>
#include <QLineEdit>
#include <QJsonArray>
#include <QSignalBlocker>
#include <QCheckBox>
#include "Domain/Business/InvoicePreferences.h"
#include "Domain/Business/Clients/ClientPreferences.h"
#include "Domain/Invoices/InvoiceFilename.h"

using namespace App::Views;

InvoiceDetailsInput::InvoiceDetailsInput(QWidget* parent) : QWidget(parent) {
    create_page_layout();
    business_selected(QJsonObject{});
}

void InvoiceDetailsInput::create_page_layout() {
    auto* content = UiStyle::page_content(this);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    title_ = UiStyle::label({}, content, "title");
    title_->setObjectName("new_invoice_title");
    title_->setWordWrap(true);
    layout->addWidget(UiStyle::label("FROM YOUR BUSINESS TO THEIR INBOX", content, "eyebrow"));
    layout->addWidget(title_);

    auto* form = new QGridLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setAlignment(Qt::AlignTop);
    form->setHorizontalSpacing(16);
    form->setVerticalSpacing(10);
    form->setColumnStretch(1, 1);
    auto* client_label = UiStyle::field_label("Customer", content, true);
    client_select_ = new QComboBox(content);
    client_select_->setObjectName("invoice_client");
    client_select_->setProperty("role", "input");
    client_select_->setAccessibleName("Invoice customer");
    client_select_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // Leave space for Refresh beside the picker with wider fallback fonts too.
    client_select_->setMinimumContentsLength(10);
    client_select_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    client_label->setBuddy(client_select_);
    refresh_clients_ = new QPushButton("Refresh", content);
    refresh_clients_->setObjectName("refresh_invoice_clients");
    UiStyle::button(refresh_clients_);
    auto* client_row = new QHBoxLayout;
    client_row->setSpacing(8);
    client_row->addWidget(client_select_, 1);
    client_row->addWidget(refresh_clients_);
    form->addWidget(client_label, 0, 0);
    form->addLayout(client_row, 0, 1);
    client_details_ = UiStyle::label("", content);
    client_details_->setObjectName("invoice_client_details");
    client_details_->setTextFormat(Qt::PlainText);
    client_details_->setWordWrap(true);
    form->addWidget(client_details_, 1, 1);
    client_status_ = UiStyle::label("", content, "status");
    client_status_->setObjectName("invoice_client_status");
    client_status_->setTextFormat(Qt::PlainText);
    client_status_->setWordWrap(true);
    form->addWidget(client_status_, 2, 1);
    const std::vector<FormField> fields = {
        {"invoice_theme", "Invoice theme", FormField::Type::ComboBox, {}},
        {"invoice_prefix", "Invoice prefix", FormField::Type::LineEdit, {.placeholder = "Blank for numbers only"}},
        {"invoice_number", "Invoice number", FormField::Type::LineEdit, {.placeholder = "Assigned automatically"}},
        {"invoice_file_name", "File name", FormField::Type::LineEdit, {.placeholder = "Automatic filename"}},
        {"invoice_file_dir", "Save PDF to", FormField::Type::DirBrowse, {}},
        {"date_created", "Date created", FormField::Type::DateEdit, {.defaultToday = true}},
        {"date_due", "Date due", FormField::Type::DateEdit, {.defaultToday = true}}};

    int row = 3;
    for (const auto& field : fields) {
        const bool required = field.key == "invoice_theme" || field.key == "invoice_file_dir" || field.key == "date_created";
        auto* label = UiStyle::field_label(field.label, content, required);
        form->addWidget(label, row, 0);
        QWidget* input = nullptr;
        if (field.type == FormField::Type::LineEdit) {
            auto* edit = new QLineEdit(content);
            edit->setPlaceholderText(field.opt.placeholder);
            if (field.key == "invoice_number" || field.key == "invoice_prefix") edit->setReadOnly(true);
            input = edit;
        } else if (field.type == FormField::Type::ComboBox) {
            auto* combo = new QComboBox(content);
            combo->addItems({"PEECE", "Accent", "Ledger"});
            input = combo;
        } else if (field.type == FormField::Type::DateEdit) {
            auto* date = new QDateEdit(QDate::currentDate(), content);
            date->setCalendarPopup(true);
            date->setDisplayFormat("dd/MM/yyyy");
            input = date;
        } else if (field.type == FormField::Type::DirBrowse) {
            auto* path = new QLineEdit(content);
            path->setReadOnly(true);
            path->setPlaceholderText("Choose a folder");
            auto* browse = new QPushButton("Browse…", content);
            browse->setObjectName("browse_folder_button");
            UiStyle::button(browse);
            auto* folder_row = new QHBoxLayout;
            folder_row->setSpacing(8);
            folder_row->addWidget(path, 1);
            folder_row->addWidget(browse);
            form->addLayout(folder_row, row, 1);
            connect(browse, &QPushButton::clicked, this, [this, path]() {
                const auto directory = QFileDialog::getExistingDirectory(this, "Save invoice to", path->text());
                if (!directory.isEmpty())
                    path->setText(directory);
            });
            input = path;
        }
        if (input) {
            input->setObjectName(field.key);
            input->setProperty("role", "input");
            input->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            label->setBuddy(input);
            base_invoice_form_fields_[field.key] = input;
            if (field.type != FormField::Type::DirBrowse)
                form->addWidget(input, row, 1);
        }
        ++row;
    }
    auto* theme = qobject_cast<QComboBox*>(base_invoice_form_fields_.value("invoice_theme"));
    auto* accent_label = UiStyle::field_label("Top band colour", content);
    accent_button_ = new QPushButton(accent_color_, content);
    accent_button_->setObjectName("invoice_accent");
    accent_label->setBuddy(accent_button_);
    UiStyle::button(accent_button_);
    form->addWidget(accent_label, row, 0);
    form->addWidget(accent_button_, row++, 1);
    accent_label->hide();
    accent_button_->hide();
    connect(theme, &QComboBox::currentTextChanged, this, [this, accent_label](const QString& name) {
        accent_label->setVisible(name == "Accent");
        accent_button_->setVisible(name == "Accent");
    });
    connect(accent_button_, &QPushButton::clicked, this, [this]() {
        const auto color = QColorDialog::getColor(QColor(accent_color_), this, "Choose top band colour");
        if (color.isValid()) {
            accent_color_ = color.name();
            accent_button_->setText(accent_color_);
            emit draft_edited();
        }
    });
    auto* payment_terms = UiStyle::label("", content);
    payment_terms->setObjectName("invoice_payment_terms");
    form->addWidget(UiStyle::field_label("Payment terms", content), row, 0);
    form->addWidget(payment_terms, row++, 1);
    findChild<QDateEdit*>("date_due")->setReadOnly(true);
    connect(findChild<QDateEdit*>("date_created"), &QDateEdit::dateChanged, this, &InvoiceDetailsInput::update_due_date);
    auto* paid = new UiStyle::FormToggle("Already paid", content);
    paid->setProperty("role", "formToggle");
    paid->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    paid->setObjectName("invoice_paid");
    base_invoice_form_fields_["paid"] = paid;
    form->addWidget(paid, row, 1);
    // Returning to the stock step requires re-submitting changed invoice details.
    connect(client_select_, &QComboBox::activated, this, &InvoiceDetailsInput::draft_edited);
    for (auto* field : base_invoice_form_fields_) {
        if (auto* edit = qobject_cast<QLineEdit*>(field))
            connect(edit, &QLineEdit::textChanged, this, &InvoiceDetailsInput::draft_edited);
        else if (auto* date = qobject_cast<QDateEdit*>(field))
            connect(date, &QDateEdit::dateChanged, this, &InvoiceDetailsInput::draft_edited);
        else if (auto* combo = qobject_cast<QComboBox*>(field))
            connect(combo, &QComboBox::activated, this, &InvoiceDetailsInput::draft_edited);
        else if (auto* toggle = qobject_cast<QCheckBox*>(field))
            connect(toggle, &QCheckBox::clicked, this, &InvoiceDetailsInput::draft_edited);
    }
    layout->addLayout(form);

    auto* buttons = new UiStyle::ActionRow(content);
    auto* back = new QPushButton("Back to dashboard", content);
    next_button_ = new QPushButton("Next", content);
    next_button_->setObjectName("invoice_next");
    UiStyle::button(back);
    UiStyle::button(next_button_, "primary");
    buttons->addWidget(back, 1);
    buttons->addWidget(next_button_, 1);
    layout->addWidget(buttons);
    connect(back, &QPushButton::clicked, this, [this]() { emit invoice_navigation(Page::Dashboard); });
    connect(client_select_, &QComboBox::currentIndexChanged, this, &InvoiceDetailsInput::update_client_selection);
    connect(refresh_clients_, &QPushButton::clicked, this, [this]() { load_clients(true); });
    connect(next_button_, &QPushButton::clicked, this, [this]() {
        const auto client_id = client_select_->currentData().toJsonObject().value("_id").toString();
        if (client_id.isEmpty())
            return;
        const auto text = [this](const QString& key) {
            return qobject_cast<QLineEdit*>(base_invoice_form_fields_.value(key))->text();
        };
        const auto date = [this](const QString& key) {
            return qobject_cast<QDateEdit*>(base_invoice_form_fields_.value(key))->date().toString(Qt::ISODate);
        };
        const auto theme = qobject_cast<QComboBox*>(base_invoice_form_fields_.value("invoice_theme"))->currentText();
        emit set_invoice_details(QJsonDocument(QJsonObject{{"ClientID", client_id},
                                                           {"invoice_number", ""},
                                                           {"invoice_prefix", text("invoice_prefix")},
                                                           {"invoice_theme", theme},
                                                           {"invoice_accent", accent_color_},
                                                           {"file_name", text("invoice_file_name")},
                                                           {"file_dir", text("invoice_file_dir")},
                                                           {"date_created", date("date_created")},
                                                           {"date_due", date("date_due")},
                                                           {"paid", qobject_cast<QCheckBox*>(base_invoice_form_fields_.value("paid"))->isChecked()}}));
    });
}

void InvoiceDetailsInput::business_selected(const QJsonObject& business) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.business_selected");
    filename_business_ = business;
    const auto id = business.value("_id").toString();
    const auto name = business.value("BusinessName").toString().trimmed();
    title_->setText(id.isEmpty() || name.isEmpty() ? tr("New Invoice") : tr("New Invoice from %1").arg(name));
    if (id != business_id_ || id.isEmpty()) {
        business_id_ = id;
        client_select_->clear();
        client_select_->addItem("Choose a customer");
        client_select_->setEnabled(false);
        UiStyle::message(client_status_, id.isEmpty() ? "Choose a business on the dashboard first." : "");
        update_client_selection();
    }
    update_client_selection();
    refresh_clients_->setEnabled(!id.isEmpty());
}

void InvoiceDetailsInput::update_due_date() {
    const auto issued = findChild<QDateEdit*>("date_created")->date();
    findChild<QDateEdit*>("date_due")->setDate(issued.addDays(payment_terms_ == "14" ? 14 : payment_terms_ == "30" ? 30 : 0));
    findChild<QLabel*>("invoice_payment_terms")->setText(payment_terms_ == "COD" ? "COD (due on invoice date)" : payment_terms_ + " days");
}

void InvoiceDetailsInput::load_clients(bool refresh) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.load_clients");
    if (business_id_.isEmpty())
        return;
    client_select_->clear();
    client_select_->addItem("Loading customers...");
    client_select_->setEnabled(false);
    refresh_clients_->setEnabled(false);
    UiStyle::message(client_status_, "Loading customers...");
    update_client_selection();
    emit clients_requested(refresh);
}

void InvoiceDetailsInput::populate_clients(const QJsonDocument& items) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.populate_clients");
    const auto data = items.object();
    if (business_id_.isEmpty() || data.value("BusinessID").toString() != business_id_)
        return;
    const auto previous_id = client_select_->currentData().toJsonObject().value("_id").toString();
    {
        const QSignalBlocker blocker(client_select_);
        client_select_->clear();
        client_select_->addItem("Choose a customer");
        QVector<QJsonObject> clients;
        for (const auto& value : data.value("clients").toArray()) {
            const auto client = value.toObject();
            if (!client.value("_id").toString().isEmpty())
                clients.append(client);
        }
        std::sort(clients.begin(), clients.end(), [](const QJsonObject& a, const QJsonObject& b) {
            return a.value("Name").toString().localeAwareCompare(b.value("Name").toString()) < 0;
        });
        for (const auto& client : clients) {
            const auto id = client.value("_id").toString();
            client_select_->addItem(client.value("Name").toString("Customer"), client);
            if (id == previous_id)
                client_select_->setCurrentIndex(client_select_->count() - 1);
        }
    }
    const bool has_clients = client_select_->count() > 1;
    client_select_->setEnabled(has_clients);
    refresh_clients_->setEnabled(true);
    UiStyle::message(client_status_,
        has_clients ? "" : "No customers saved for this business. Create a customer from the dashboard first.");
    update_client_selection();
}

void InvoiceDetailsInput::update_client_selection() {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.update_client_selection");
    const auto client = client_select_->currentData().toJsonObject();
    payment_terms_ = Domain::Clients::payment_terms(client, filename_business_.value("PaymentTerms").toString("COD"));
    update_due_date();
    emit client_selected(client);
    QStringList details;
    const auto base = filename_business_.value("BaseCurrency").toString();
    const auto target = client.value("InvoiceCurrency").toString();
    if (!base.isEmpty() && !target.isEmpty() && target != base)
        details.append("Customer invoice currency: " + target + ". Enter item prices in " + base + ".");
    for (const auto& key : {"ContactName", "Address", "Email", "Phone"}) {
        if (!client.value(key).toString().isEmpty())
            details.append(client.value(key).toString());
    }
    UiStyle::message(client_details_, details.join("\n"));
    next_button_->setEnabled(!client.value("_id").toString().isEmpty());
}

void InvoiceDetailsInput::set_client_error(const QString& message) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.set_client_error");
    client_select_->clear();
    client_select_->addItem("Customers unavailable");
    client_select_->setEnabled(false);
    UiStyle::message(client_status_, "Could not load customers: " + message + " Use Refresh customers to try again.");
    refresh_clients_->setEnabled(!business_id_.isEmpty());
    update_client_selection();
}

void InvoiceDetailsInput::reset_form(bool clear_business) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "InvoiceDetailsInput.reset_form");
    accent_color_ = "#d95a18";
    accent_button_->setText(accent_color_);
    for (auto* field : base_invoice_form_fields_) {
        if (auto* paid = qobject_cast<QCheckBox*>(field)) paid->setChecked(false);
        if (auto* edit = qobject_cast<QLineEdit*>(field))
            edit->clear();
        else if (auto* date = qobject_cast<QDateEdit*>(field))
            date->setDate(QDate::currentDate());
        else if (auto* combo = qobject_cast<QComboBox*>(field))
            combo->setCurrentIndex(0);
    }
    const auto business = clear_business ? QJsonObject{} : filename_business_;
    business_selected(QJsonObject{});
    if (!clear_business) business_selected(business);
}

void InvoiceDetailsInput::prepare_invoice(const QString& prefix, const QString& directory) {
    findChild<QLineEdit*>("invoice_prefix")->setText(prefix);
    findChild<QLineEdit*>("invoice_number")->clear();
    findChild<QLineEdit*>("invoice_file_name")->clear();
    findChild<QLineEdit*>("invoice_file_dir")->setText(directory);
}
void InvoiceDetailsInput::number_assigned(const QString& number) {
    findChild<QLineEdit*>("invoice_number")->setText(number);
    if (findChild<QLineEdit*>("invoice_file_name")->text().trimmed().isEmpty())
        findChild<QLineEdit*>("invoice_file_name")->setText(Domain::Invoices::invoice_filename(
            filename_business_.value("InvoiceFilenameTemplate").toString(),
            filename_business_.value("BusinessName").toString(), number, filename_business_.value("InvoicePrefix").toString("INV-")));
}
