#include "Infrastructure/Logging/Logging.h"
#include "View/UICode/Views/ManagementForm.h"
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include "View/UiStyle.h"
#include "Utils/BusinessLogo.h"
#include <QFileDialog>
#include <QFile>
#include <QUrl>
#include <QLocale>
#include <QComboBox>
#include <QCheckBox>
#include <QShowEvent>
#include <cmath>

namespace App::Views {
ManagementForm::ManagementForm(const Domain::Records::RecordDefinition& definition, QWidget* parent)
    : ManagementForm("Create " + definition.noun(), definition.resource(), definition.form_fields(), parent) {}

ManagementForm::ManagementForm(const Domain::Records::RecordDefinition& definition, const QJsonObject& record, QWidget* parent)
    : ManagementForm("Edit " + definition.noun(), definition.resource(), definition.form_fields(true), parent, record, true) {}

ManagementForm::ManagementForm(const QString& title,
                               const QString& resource,
                               const QVector<QString>& fields,
                               QWidget* parent,
                               const QJsonObject& record,
                               bool editing)
    : QWidget(parent), resource_(resource), original_record_(record), editing_(editing) {
    if (resource != "account") definition_ = &Domain::Records::RecordDefinition::for_resource(resource);
    const auto editable_record = definition_ ? definition_->editor_record(record) : record;
    auto* content = UiStyle::page_content(this, resource == "client" ? 1060 : 760, !editing_);
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(12);
    if (editing_) layout->setAlignment(Qt::AlignTop);
    auto* heading = new QLabel(resource == "client" ? (editing_ ? "Edit customer" : "Add customer") : title, this);
    heading->setObjectName("titleLabel");
    heading->setProperty("role", "title");
    heading->setAlignment(Qt::AlignLeft);
    if (!editing_) layout->addWidget(
        UiStyle::label(resource_ == "account" ? "YOUR PROFILE" : "BUSINESS ESSENTIALS", content, "eyebrow"));
    layout->addWidget(heading);
    const auto description = resource_ == "account"    ? "Use a new password with at least 12 characters. You will need to sign in again on all devices."
                             : resource_ == "business" ? "The details behind every invoice you send."
                             : resource_ == "client"   ? "Contact details, addresses and pricing, together in one place."
                                                       : "Keep your products and pricing in one place.";
    auto* subtitle = UiStyle::label(description, content, "subtitle");
    if (resource_ == "account") account_subtitle_ = subtitle;
    subtitle->setWordWrap(true);
    if (!editing_) layout->addWidget(subtitle);
    else subtitle->hide();

    form_layout_ = new QFormLayout;
    form_layout_->setFormAlignment(editing_ ? Qt::AlignTop : Qt::AlignCenter);
    form_layout_->setSpacing(10);
    form_layout_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    for (const auto& field : fields) {
        if (resource_ == "client") break;
        if (field == "Country") {
            country_ = new QComboBox(this);
            country_->setObjectName("form_country");
            country_->setProperty("role", "input");
            country_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            country_->setMinimumContentsLength(12);
            country_->addItem("Choose a country", "");
            QStringList countries;
            for (const auto& locale :
                 QLocale::matchingLocales(QLocale::AnyLanguage, QLocale::AnyScript, QLocale::AnyTerritory)) {
                if (locale.territory() != QLocale::AnyTerritory)
                    countries.append(QLocale::territoryToString(locale.territory()));
            }
            countries.removeDuplicates();
            countries.sort(Qt::CaseInsensitive);
            for (const auto& country : countries)
                country_->addItem(country, country);
            auto* label = UiStyle::input_label("Country", this);
            label->setBuddy(country_);
            form_layout_->addRow(label, country_);
            continue;
        }
        if (field == "Are You Registered for GST") {
            gst_registered_ = new UiStyle::FormToggle("Registered for GST", this);
            gst_registered_->setObjectName("form_gst_registered");
            gst_registered_->setProperty("role", "formToggle");
            gst_registered_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            gst_registered_->setToolTip("Apply GST to invoices issued by this business.");
            if (editing_) gst_registered_->setChecked(Domain::Business::gst_registered(record));
            auto* label = UiStyle::label("GST registration", this);
            label->setBuddy(gst_registered_);
            form_layout_->addRow(label, gst_registered_);
            continue;
        }
        auto* input = new QLineEdit(this);
        const auto* definition = definition_ ? definition_->field(field) : nullptr;
        input->setObjectName(editing_ && definition ? resource_ + "_edit_" + definition->key.toLower() : "form_input");
        input->setProperty("role", "input");
        input->setPlaceholderText(field);
        if (resource_ == "client" && field == "Street address")
            input->setToolTip("Include the suburb or locality with the street address.");
        if (resource_ == "account") {
            if (field.contains("password", Qt::CaseInsensitive)) {
                input->setEchoMode(QLineEdit::Password);
                input->setMaxLength(72);
            } else input->setReadOnly(true);
        }
        const bool required = field_required(field) || (resource_ == "stock" && field == "Unit");
        input->setProperty("required", required);
        auto label_text = definition ? definition->label : field;
        if (definition) {
            input->setMaxLength(definition->maximum_length);
            if (editing_) {
                const auto value = editable_record.value(definition->key);
                using Kind = Domain::Records::FieldKind;
                if (definition->kind == Kind::Quantity || definition->kind == Kind::Money || definition->kind == Kind::Percent)
                    input->setText(QLocale().toString(value.toDouble() * (definition->kind == Kind::Percent ? 100 : 1), 'g', 15));
                else if (definition->kind == Kind::Keywords) {
                    QStringList words;
                    for (const auto& word : value.toArray()) words.append(word.toString());
                    input->setText(words.join(", "));
                } else input->setText(value.toString());
            }
        }
        auto* label = UiStyle::input_label(label_text, this, required);
        label->setBuddy(input);
        if (resource_ == "stock" && (field == "Quantity" || field == "Margin"))
            input->setToolTip("Leave blank to use 0.");
        if (resource_ == "stock" && field == "Unit")
            input->setToolTip("How this item is sold, e.g. each, hour, metre or box.");
        if (resource_ == "stock" && field == "Product ID")
            input->setToolTip("Your product code or SKU, e.g. AUDIO-001. Leading zeros are preserved.");
        if (resource_ == "stock" && field == "Margin")
            input->setToolTip("Profit as a percentage of the selling price, for your records only. It does not change the invoice price. Leave blank for 0.");
        label->setObjectName("form_label");
        label->setProperty("role", "field");
        form_layout_->addRow(label, input);
        inputs_.append(input);
        field_names_.append(field);
    }
    layout->addLayout(form_layout_);
    if (resource_ == "client") {
        customer_form_ = new CustomerForm(content, editing_);
        customer_form_->set_values(record);
        client_preferences_ = customer_form_->preferences();
        client_business_id_ = record.value("BusinessID").toString();
        layout->addWidget(customer_form_);
    }
    if (resource_ == "business") {
        invoice_preferences_ = new InvoicePreferencesForm(content, false);
        if (editing_) invoice_preferences_->set_values(record);
        layout->addWidget(invoice_preferences_);
    }
    if (resource_ == "business") {
        logo_path_ = new QLineEdit(content);
        logo_path_->setObjectName("business_logo_path");
        logo_path_->setProperty("role", "input");
        logo_path_->setReadOnly(true);
        logo_path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        logo_path_->setPlaceholderText("No logo selected");
        logo_path_->setToolTip("PNG or JPEG, up to 5 MB.");
        if (editing_) {
            logo_data_ = QByteArray::fromBase64(record.value("LogoData").toString().toLatin1());
            if (!logo_data_.isEmpty()) logo_path_->setText("Current business logo");
        }
        auto* browse = new QPushButton("Choose logo", content);
        auto* remove = new QPushButton("Remove", content);
        UiStyle::button(browse);
        UiStyle::button(remove);
        auto* row = new QHBoxLayout;
        row->setSpacing(8);
        row->addWidget(logo_path_, 1);
        row->addWidget(browse);
        row->addWidget(remove);
        form_layout_->addRow(UiStyle::input_label("Business logo", content), row);
        connect(browse, &QPushButton::clicked, this, [this]() {
            const auto path =
                QFileDialog::getOpenFileName(this, "Choose business logo", {}, "Images (*.png *.jpg *.jpeg)");
            if (!path.isEmpty())
                select_logo(path);
        });
        connect(remove, &QPushButton::clicked, this, [this]() {
            logo_path_->clear();
            logo_data_.clear();
        });
    }

    UiStyle::form(form_layout_);
    auto* buttons = new UiStyle::ActionRow(content);
    auto* save = new QPushButton(editing_ ? "Save changes" : resource_ == "client" ? "Save customer" : resource_ == "account" ? "Change password" : "Save", this);
    auto* back = new QPushButton(editing_ ? "Cancel" : "Back", this);
    save->setObjectName(editing_ ? resource_ + "_edit_save" : "register_button_");
    if (!editing_) back->setProperty("navigationLeaveGuard", true);
    back->setObjectName(editing_ ? resource_ + "_edit_cancel" : "login_button_");
    UiStyle::button(save, "primary");
    UiStyle::button(back);
    buttons->addWidget(back, 1);
    if (resource_ != "client") buttons->addWidget(save, 1);
    if (resource_ != "account" && !editing_) {
        const auto noun = resource_ == "stock" ? "stock item" : resource_;
        auto* another = new QPushButton(resource_ == "client" ? "Save and add another" : "Save and add new " + noun, this);
        another->setObjectName("save_add_new");
        UiStyle::button(another);
        buttons->addWidget(another, 1);
        connect(another, &QPushButton::clicked, this, [this]() {
            add_another_ = true;
            submit_form();
        });
    }
    if (resource_ == "client") {
        buttons->addWidget(save, 1);
        layout->addSpacing(8);
    }
    layout->addWidget(buttons);

    status_label_ = UiStyle::label("", this, "status");
    if (editing_) status_label_->setObjectName("record_edit_status");
    status_label_->setProperty("role", "status");
    status_label_->setWordWrap(true);
    status_label_->setAlignment(Qt::AlignLeft);
    layout->addWidget(status_label_);
    if (resource_ == "account") {
        account_password_save_ = save;
        google_password_cancel_ = new QPushButton(tr("Cancel Google confirmation"), content);
        google_password_cancel_->setObjectName("cancel_google_website_password");
        UiStyle::button(google_password_cancel_);
        layout->addWidget(google_password_cancel_, 0, Qt::AlignLeft);
        google_password_cancel_->hide();
        connect(google_password_cancel_, &QPushButton::clicked, this, &ManagementForm::google_website_password_cancelled);
        layout->addSpacing(20);
        layout->addWidget(UiStyle::label(tr("Account security"), content, "subtitle"));
        auto* note = UiStyle::label(tr("Sign out everywhere, including here. You’ll need to sign in again on each device."), content, "subtitle");
        note->setWordWrap(true);
        layout->addWidget(note);
        logout_all_ = new QPushButton(tr("Sign out on all devices"), content);
        logout_all_->setObjectName("account_logout_all");
        UiStyle::button(logout_all_);
        layout->addWidget(logout_all_, 0, Qt::AlignLeft);
        connect(logout_all_, &QPushButton::clicked, this, [this] {
            if (saving_) return;
            QMessageBox confirmation(QMessageBox::Warning, tr("Sign out on all devices?"),
                tr("This signs you out here and on every other device, including devices that remember your sign-in."),
                QMessageBox::Cancel, this);
            confirmation.setObjectName("account_logout_all_confirmation");
            auto* confirm = confirmation.addButton(tr("Sign out on all devices"), QMessageBox::DestructiveRole);
            confirm->setObjectName("account_logout_all_accept");
            confirmation.setDefaultButton(QMessageBox::Cancel);
            confirmation.setEscapeButton(QMessageBox::Cancel);
            confirmation.exec();
            if (confirmation.clickedButton() != confirm) return;
            set_saving(true);
            set_status(tr("Signing out on all devices…"));
            emit logout_all_sessions_requested();
        });
    }
    for (auto* input : inputs_)
        connect(input, &QLineEdit::textChanged, this, [this]() { if (!saving_) set_status(""); });

    connect(save, &QPushButton::clicked, this, [this]() {
        add_another_ = false;
        submit_form();
    });
    connect(back, &QPushButton::clicked, this, [this]() {
        clear_form();
        add_another_ = false;
        set_status("");
        emit navigate_to(Page::Dashboard);
    });
}

bool ManagementForm::field_required(const QString& field) const {
    if (resource_ == "account") return field.contains("password", Qt::CaseInsensitive);
    if (!definition_) return true;
    const auto* entry = definition_->field(field);
    return entry && entry->required;
}

void ManagementForm::submit_form() {
    if (saving_)
        return;
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "ManagementForm.submit_form");
    if (resource_ == "account") {
        const auto value = [this](const QString& field) { const auto index = field_names_.indexOf(field); return index >= 0 ? inputs_[index]->text() : QString{}; };
        const auto current = value("Current password"), replacement = value("New password");
        if (!google_account_ && current.isEmpty()) { set_status("Enter your current password."); return; }
        if (replacement != value("Confirm password")) { set_status("New passwords do not match."); return; }
        if (replacement.toUcs4().size() < 12 || replacement.toUtf8().size() > 72 || replacement.contains(QChar(0)) || current == replacement) {
            set_status("Use a different new password of at least 12 characters and at most 72 UTF-8 bytes."); return;
        }
        set_saving(true);
        if (google_account_) {
            set_status(tr("Waiting for Google confirmation…"));
            emit google_website_password_requested(replacement);
        } else {
            set_status(tr("Changing password…"));
            emit password_change_requested(current, replacement);
        }
        return;
    }
    for (int index = 0; index < inputs_.size(); ++index) {
        if (field_required(field_names_[index]) && inputs_[index]->text().trimmed().isEmpty()) {
            qCWarning(Infrastructure::Logging::ui)
                << "event=form.rejected reason=required_field_missing field_index=" << index;
            set_status("Please enter " + field_names_[index].toLower() + ".");
            inputs_[index]->setFocus();
            return;
        }
    }
    QJsonObject data;
    if (customer_form_) {
        try { data = customer_form_->values(); }
        catch (const std::exception& error) { set_status(QString::fromUtf8(error.what())); return; }
    }
    for (int index = 0; index < inputs_.size(); ++index) {
        const QString key = field_names_[index];
        data[key] = inputs_[index]->text().trimmed();
    }
    if (!editing_ && resource_ == "business") {
        data["Country"] = country_ ? country_->currentData().toString() : QString{};
        QStringList address;
        const QStringList address_fields = resource_ == "client"
            ? QStringList{"Street address", "Postcode", "State or province", "Country"}
            : QStringList{"Street address", "City", "State or province", "Country", "Postcode"};
        for (const auto& field : address_fields) {
            const auto part = data.value(field).toString();
            if (!part.isEmpty())
                address.append(part);
        }
        data["Address"] = address.join(", ");
    }
    if (resource_ == "stock") {
        // Send numbers as JSON numbers in both modes; MongoDB does not parse JSON strings as numbers.
        for (const auto& field : {"Quantity", "Price", "Margin"}) {
            const auto text = data.value(field).toString();
            bool valid = true;
            const double value = text.isEmpty() ? 0 : QLocale().toDouble(text, &valid);
            const bool quantity = QString(field) == "Quantity";
            const double minimum = editing_ && quantity ? -1'000'000 : 0;
            if (!valid || !std::isfinite(value) || value < minimum ||
                (quantity && (value > 1'000'000 || std::floor(value) != value))) {
                qCWarning(Infrastructure::Logging::ui)
                    << "event=form.rejected reason=invalid_stock_number field=" << field;
                set_status(quantity
                               ? (editing_ ? "Stock on hand must be a whole number between -1,000,000 and 1,000,000."
                                           : "Stock on hand must be a whole number from 0 to 1,000,000, or left blank.")
                               : QString("Enter a valid, non-negative %1.").arg(QString(field).toLower()));
                return;
            }
            // Stored margins are fractions; the form accepts percentages.
            data[field] = QString(field) == "Margin" ? value / 100.0 : value;
        }
    }
    if (resource_ == "business") {
        const auto preferences = invoice_preferences_->values();
        for (auto it = preferences.begin(); it != preferences.end(); ++it) data[it.key()] = it.value();
        data["GSTRegistered"] = gst_registered_ && gst_registered_->isChecked();
        data["Are You Registered for GST"] = data.value("GSTRegistered");
        data["LogoPath"] = logo_path_->text();
        data["LogoData"] = QString::fromLatin1(logo_data_.toBase64());
    }
    if (client_preferences_) {
        if (!editing_) data["ContactName"] = data.value("Contact name").toString();
        try {
            const auto preferences = client_preferences_->values();
            for (auto it = preferences.begin(); it != preferences.end(); ++it) data[it.key()] = it.value();
        } catch (const std::exception& error) {
            set_status(QString::fromUtf8(error.what())); return;
        }
    }
    if (definition_) {
        auto canonical = definition_->canonical_values(data);
        // Legacy/custom creation forms may omit optional fields.
        for (const auto& field : definition_->fields())
            if (canonical.value(field.key).isUndefined()) canonical[field.key] = "";
        if (definition_->tracks_quantity())
            canonical["ExpectedQuantity"] = editing_ ? original_record_.value("Quantity") : QJsonValue(0);
        try {
            const auto values = definition_->edit_values(canonical);
            if (resource_ == "stock") data["ProductID"] = values.value("ProductID");
            if (editing_) {
                data = canonical;
                data["_id"] = original_record_.value("_id");
            } else {
                // Preserve the established creation API field names.
                for (const auto& field : definition_->fields())
                    if (values.value(field.key).isString()) data[field.form_name] = values.value(field.key);
            }
        } catch (const std::exception& error) {
            set_status(QString::fromUtf8(error.what())); return;
        }
    }
    qCDebug(Infrastructure::Logging::ui) << "event=form.validated resource=" << resource_;
    set_saving(true);
    set_status(resource_ == "business" ? "Saving business..." : "Saving...");
    emit submit_resource(resource_, QJsonDocument(data));
}

void ManagementForm::clear_form() {
    if (customer_form_) customer_form_->set_values({});
    if (logo_path_) {
        logo_path_->clear();
        logo_data_.clear();
    }

    for (auto* input : inputs_)
        input->clear();
    if (country_)
        country_->setCurrentIndex(0);
    if (gst_registered_)
        gst_registered_->setChecked(false);
    if (invoice_preferences_) invoice_preferences_->set_values({});
    if (client_preferences_) client_preferences_->set_values({});
}

void ManagementForm::client_business_selected(const QJsonObject& business) {
    if (!client_preferences_) return;
    const auto id = business.value("_id").toString();
    if (id != client_business_id_) {
        if (!editing_) clear_form();
        client_preferences_->set_stock({});
        client_business_id_ = id;
    }
}

void ManagementForm::populate_client_stock(const QJsonDocument& items) {
    if (!client_preferences_ || saving_ || client_business_id_.isEmpty() ||
        items.object().value("BusinessID").toString() != client_business_id_) return;
    client_preferences_->set_stock(items.object().value("stocks").toArray());
}

void ManagementForm::client_stock_error(const QString& message) {
    if (client_preferences_) client_preferences_->set_error(message);
}

void ManagementForm::set_google_account(bool enabled) {
    if (resource_ != "account") return;
    google_account_ = enabled;
    const auto current = field_names_.indexOf("Current password");
    if (current >= 0) form_layout_->setRowVisible(inputs_[current], !enabled);
    account_password_save_->setText(enabled ? tr("Set website password with Google") : tr("Change password"));
    account_subtitle_->setText(enabled
        ? tr("Use your Invoke email and a website password for billing. Confirm with Google to set or replace it. This signs out your other devices and this app.")
        : tr("Use a new password with at least 12 characters. You will need to sign in again on all devices."));
}

void ManagementForm::set_google_password_status(bool pending, bool can_cancel, const QString& message) {
    if (resource_ != "account") return;
    set_saving(pending);
    google_password_cancel_->setVisible(pending);
    google_password_cancel_->setEnabled(can_cancel);
    set_status(message);
}

void ManagementForm::set_account_details(const QString& first_name, const QString& last_name, const QString& email) {
    if (resource_ != "account" || saving_)
        return;
    const QJsonObject details{{"First name", first_name}, {"Last name", last_name}, {"Email", email}};
    for (int index = 0; index < inputs_.size(); ++index)
        inputs_[index]->setText(details.value(field_names_[index]).toString());
}

void ManagementForm::set_saving(bool saving) {
    saving_ = saving;
    for (auto* button : findChildren<QPushButton*>())
        button->setEnabled(!saving);
    for (auto* input : inputs_)
        input->setEnabled(!saving);
    if (country_)
        country_->setEnabled(!saving);
    if (gst_registered_)
        gst_registered_->setEnabled(!saving);
    if (invoice_preferences_) invoice_preferences_->setEnabled(!saving);
    if (client_preferences_) client_preferences_->setEnabled(!saving);
    if (customer_form_) customer_form_->setEnabled(!saving);
}

void ManagementForm::save_succeeded() {
    if (!saving_)
        return;
    set_saving(false);
    if (editing_) { set_status("Saved."); return; }
    clear_form();
    set_status("");
    if (resource_ != "account" && !add_another_)
        emit navigate_to(Page::Dashboard);
    else
        set_status(resource_ == "account" ? "Account saved." : "Saved. You can add another " + (resource_ == "client" ? "customer" : resource_) + ".");
}

void ManagementForm::save_failed(const QString& message) {
    if (!saving_)
        return;
    set_saving(false);
    set_status(message);
}

void ManagementForm::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!saving_)
        set_status("");
}

void ManagementForm::select_logo(const QString& path) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::ui(), "ManagementForm.select_logo");
    if (!logo_path_)
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > BusinessLogo::maximum_bytes) {
        qCWarning(Infrastructure::Logging::ui) << "event=logo.rejected reason=unreadable_or_oversized";
        set_status("Choose a readable PNG or JPEG logo no larger than 5 MB.");
        return;
    }
    QByteArray png;
    QString error;
    if (!BusinessLogo::normalise(file.read(BusinessLogo::maximum_bytes + 1), png, error)) {
        qCWarning(Infrastructure::Logging::ui) << "event=logo.rejected reason=invalid_image";
        set_status(error);
        return;
    }
    logo_data_ = png;
    qCDebug(Infrastructure::Logging::ui) << "event=logo.normalized bytes=" << png.size();
    logo_path_->setText(path);
    set_status("Logo selected.");
}

void ManagementForm::set_status(const QString& message) {
    UiStyle::message(status_label_, message);
    status_label_->setVisible(!message.isEmpty());
}
} // namespace App::Views

void App::Views::ManagementForm::set_offline(bool offline) {
    set_saving(false);
    if (logout_all_) logout_all_->setVisible(!offline);
    if (customer_form_) customer_form_->set_values({});
    if (client_preferences_) {
        if (auto* picker = client_preferences_->findChild<QComboBox*>("client_invoice_currency"))
            picker->setEnabled(!offline);
        client_preferences_->set_values({});
        client_preferences_->set_stock({});
        client_business_id_.clear();
    }
    if (country_)
        country_->setCurrentIndex(0);
    if (gst_registered_)
        gst_registered_->setChecked(false);
    if (invoice_preferences_) invoice_preferences_->set_values({});
    for (auto* input : inputs_)
        input->clear();
    if (logo_path_)
        logo_path_->clear();
    logo_data_.clear();
    findChild<QPushButton*>("register_button_")->setText(offline ? "Use in demo" : resource_ == "client" ? "Save customer" : resource_ == "account" ? "Change password" : "Save");
    set_status(offline ? "This record is only kept for the current demo." : "");
}
