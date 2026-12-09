#include "View/UICode/Views/BusinessAccessDialog.h"
#include "View/UiStyle.h"
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpression>
#include <QTableWidget>

using namespace App::Views;

namespace {
bool looks_like_email(const QString& email) {
    static const QRegularExpression rule(QStringLiteral(R"(^[^\s@]+@[^\s@]+\.[^\s@]+$)"));
    return email.size() <= 254 && rule.match(email).hasMatch();
}
}

BusinessAccessDialog::BusinessAccessDialog(bool manage, QWidget* parent)
    : QDialog(parent), manage_(manage), pending_action_(manage ? Action::ListAccess : Action::ListInvitations) {
    setObjectName(manage ? "manage_business_access_dialog" : "business_invitations_dialog");
    setWindowTitle(manage ? tr("Manage business access") : tr("Business invitations"));
    setWindowModality(Qt::WindowModal);
    resize(650, 420);
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(22, 22, 22, 22);
    body->setSpacing(12);

    heading_ = UiStyle::label({}, this, "title");
    heading_->setWordWrap(true);
    body->addWidget(heading_);
    auto* help = UiStyle::label(manage
        ? tr("Invitations appear in the app, not by email. Ask the person to sign in with the verified address you enter and open Business invitations within 14 days.")
        : tr("These invitations match the verified email address on your account."), this, "subtitle");
    help->setWordWrap(true);
    body->addWidget(help);
    summary_ = UiStyle::label({}, this, "status");
    summary_->setObjectName("business_access_summary");
    summary_->setWordWrap(true);
    body->addWidget(summary_);

    if (manage) {
        auto* invite_row = new QHBoxLayout;
        email_ = new QLineEdit(this);
        email_->setObjectName("business_invite_email");
        email_->setAccessibleName(tr("Email address to invite"));
        email_->setPlaceholderText(tr("name@example.com"));
        email_->setMaxLength(254);
        auto* label = UiStyle::input_label(tr("Email address"), this);
        label->setBuddy(email_);
        invite_ = new QPushButton(tr("Create invitation"), this);
        invite_->setObjectName("business_invite_send");
        UiStyle::button(invite_, "accent");
        invite_row->addWidget(label);
        invite_row->addWidget(email_, 1);
        invite_row->addWidget(invite_);
        body->addLayout(invite_row);
        connect(email_, &QLineEdit::textChanged, this, &BusinessAccessDialog::update_controls);
        connect(invite_, &QPushButton::clicked, this, [this] {
            if (invite_->isEnabled()) perform(Action::Invite, email_->text().trimmed());
        });
    }

    table_ = new QTableWidget(0, manage ? 2 : 1, this);
    table_->setObjectName("business_access_rows");
    table_->setAccessibleName(manage ? tr("People with active or pending access") : tr("Pending invitations"));
    table_->setHorizontalHeaderLabels(manage ? QStringList{tr("Email"), tr("Status")} : QStringList{tr("Business")});
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    if (manage) table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    body->addWidget(table_, 1);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &BusinessAccessDialog::update_controls);

    status_ = UiStyle::label({}, this, "status");
    status_->setObjectName("business_access_status");
    status_->setWordWrap(true);
    body->addWidget(status_);
    auto* actions = new UiStyle::ActionRow(this);
    refresh_ = new QPushButton(tr("Refresh"), this);
    refresh_->setObjectName("business_access_refresh");
    row_action_ = new QPushButton(manage ? tr("Remove selected") : tr("Accept invitation"), this);
    row_action_->setObjectName("business_access_row_action");
    auto* close = new QPushButton(tr("Close"), this);
    for (auto* button : {refresh_, row_action_, close}) {
        UiStyle::button(button);
        actions->addWidget(button);
    }
    body->addWidget(actions);
    connect(refresh_, &QPushButton::clicked, this, [this] { refresh(); });
    connect(row_action_, &QPushButton::clicked, this, &BusinessAccessDialog::handle_row_action);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    update_controls();
}

void BusinessAccessDialog::open_for(const QString& business_id, const QString& business_name) {
    if (isVisible()) {
        raise();
        activateWindow();
        return;
    }
    if (busy_) {
        open();
        return;
    }
    reset();
    business_id_ = business_id;
    heading_->setText(manage_ ? tr("Manage access for %1").arg(business_name) : tr("Business invitations"));
    open();
    refresh();
}

void BusinessAccessDialog::reset() {
    busy_ = false;
    ready_ = false;
    business_id_.clear();
    table_->setRowCount(0);
    if (email_) email_->clear();
    UiStyle::message(summary_, {});
    UiStyle::message(status_, {});
    update_controls();
}

void BusinessAccessDialog::refresh(bool preserve_message) {
    if (busy_) return;
    if (!preserve_message) UiStyle::message(status_, tr("Loading…"));
    ready_ = false;
    perform(manage_ ? Action::ListAccess : Action::ListInvitations);
}

void BusinessAccessDialog::perform(Action action, const QString& value) {
    if (busy_) return;
    if (action != Action::ListAccess && action != Action::ListInvitations)
        UiStyle::message(status_, tr("Saving…"));
    pending_action_ = action;
    busy_ = true;
    update_controls();
    emit request(action, business_id_, value);
}

QString BusinessAccessDialog::selected_id() const {
    const auto rows = table_->selectionModel()->selectedRows();
    if (rows.size() != 1) return {};
    const auto* item = table_->item(rows.first().row(), 0);
    return item ? item->data(Qt::UserRole).toString() : QString{};
}

void BusinessAccessDialog::handle_row_action() {
    if (!row_action_->isEnabled()) return;
    const auto id = selected_id();
    if (id.isEmpty()) return;
    if (manage_) {
        const auto row = table_->selectionModel()->selectedRows().first().row();
        const auto email = table_->item(row, 0)->text();
        QMessageBox confirm(QMessageBox::Question, tr("Remove access"),
            tr("Remove access for %1?").arg(email),
            QMessageBox::Yes | QMessageBox::Cancel, this);
        confirm.setTextFormat(Qt::PlainText);
        confirm.setDefaultButton(QMessageBox::Cancel);
        if (confirm.exec() != QMessageBox::Yes || id != selected_id()) return;
    }
    perform(manage_ ? Action::Remove : Action::Accept, id);
}

void BusinessAccessDialog::update_controls() {
    refresh_->setEnabled(!busy_);
    table_->setEnabled(ready_ && !busy_);
    row_action_->setEnabled(ready_ && !busy_ && !selected_id().isEmpty());
    if (email_) {
        const bool has_seat = ready_ && used_ < limit_;
        email_->setEnabled(has_seat && !busy_);
        invite_->setEnabled(has_seat && !busy_ && looks_like_email(email_->text().trimmed()));
    }
}

void BusinessAccessDialog::fill_rows(const QJsonArray& rows, const QString& state) {
    for (const auto& row : rows) {
        const auto entry = row.toObject();
        const auto id = entry.value("_id").toString();
        const auto name = entry.value(manage_ ? "Email" : "BusinessName").toString();
        if (id.isEmpty() || name.isEmpty()) continue;
        const int index = table_->rowCount();
        table_->insertRow(index);
        auto* item = new QTableWidgetItem(name);
        item->setData(Qt::UserRole, id);
        table_->setItem(index, 0, item);
        if (manage_) {
            const auto label = entry.value("Suspended").toBool() ? tr("Paused by plan") : state;
            table_->setItem(index, 1, new QTableWidgetItem(label));
        }
    }
}

void BusinessAccessDialog::complete(Action action, const QString& business_id,
                                    const QJsonDocument& payload, const QString& error) {
    if (!busy_ || action != pending_action_ || business_id != business_id_) return;
    busy_ = false;
    if (!error.isEmpty()) {
        UiStyle::message(status_, error);
        update_controls();
        return;
    }
    if (action == Action::ListAccess || action == Action::ListInvitations) {
        table_->setRowCount(0);
        const auto data = payload.object();
        if (manage_) {
            limit_ = data.value("limit").toInt();
            used_ = data.value("used").toInt();
            UiStyle::message(summary_, limit_ == 0
                ? tr("Your current plan doesn’t include adding people. Invites are available on Basic and Executive. You can still remove existing access.")
                : tr("%1 of %2 invited seats used across your businesses. Pending invitations count; the owner does not.").arg(used_).arg(limit_));
            fill_rows(data.value("members").toArray(), tr("Active"));
            fill_rows(data.value("invitations").toArray(), tr("Pending"));
            if (table_->rowCount() == 0 && (status_->text().isEmpty() || status_->text() == tr("Loading…")))
                UiStyle::message(status_, tr("No one has been invited."));
        } else {
            fill_rows(payload.array(), {});
            if (table_->rowCount() == 0 && (status_->text().isEmpty() || status_->text() == tr("Loading…")))
                UiStyle::message(status_, tr("No pending invitations."));
        }
        if (status_->text() == tr("Loading…")) UiStyle::message(status_, {});
        ready_ = true;
        update_controls();
        return;
    }
    if (action == Action::Invite) {
        email_->clear();
        UiStyle::message(status_, tr("Invitation created. Let the person know to open Business invitations in the app."));
    } else if (action == Action::Remove) {
        UiStyle::message(status_, tr("Access removed."));
    } else {
        UiStyle::message(status_, tr("Invitation accepted. Choose the business on your dashboard."));
    }
    refresh(true);
}
