#include "View/UICode/Widgets/ReminderInbox.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace App::Views {
namespace {
QString fingerprint(const QByteArray& value) {
    return QString::fromLatin1(QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex());
}

QToolButton* action(QWidget* parent, const QString& name, const QString& text) {
    auto* button = new QToolButton(parent);
    button->setObjectName(name);
    button->setText(text);
    button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setCursor(Qt::PointingHandCursor);
    return button;
}

// Keep the whole two-line summary one focusable control, even for long names.
class InvoiceButton final : public QToolButton {
  public:
    InvoiceButton(QWidget* parent, const QString& title, const QString& details)
        : QToolButton(parent), title_(title), details_(details) {
        setObjectName("reminder_open");
        setAccessibleName(title + ", " + details);
        setToolTip((title + "\n" + details).toHtmlEscaped().replace("\n", "<br>"));
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(62);
    }

  protected:
    void paintEvent(QPaintEvent* event) override {
        QToolButton::paintEvent(event);
        QPainter p(this);
        const int available = qMax(0, width() - 20);
        auto font = p.font();
        font.setWeight(QFont::DemiBold);
        p.setFont(font);
        p.setPen(QColor("#20362e"));
        p.drawText(10, 8, available, 22, Qt::AlignVCenter, p.fontMetrics().elidedText(title_, Qt::ElideRight, available));
        font.setWeight(QFont::Normal);
        font.setPixelSize(12);
        p.setFont(font);
        p.setPen(QColor("#93402b"));
        p.drawText(10, 30, available, 22, Qt::AlignVCenter, p.fontMetrics().elidedText(details_, Qt::ElideRight, available));
    }

  private:
    QString title_, details_;
};
}

ReminderInbox::ReminderInbox(QWidget* parent)
    : QToolButton(parent), panel_(new QFrame(window())), toast_(new QFrame(window())),
      undo_timer_(new QTimer(this)), midnight_(new QTimer(this)) {
    setObjectName("reminder_inbox");
    setFixedSize(64, 36);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setStyleSheet("QToolButton { background: #253b32; border: 1px solid #52695d; border-radius: 18px; }"
                  "QToolButton:hover { background: #354e40; } QToolButton:focus { border: 2px solid #d5ef85; }");
    hide();

    // Child overlays share the main window, so Undo is clickable without closing the inbox.
    panel_->setObjectName("reminder_panel");
    panel_->hide();
    panel_->setStyleSheet(
        "QFrame#reminder_panel { background: #fffefa; border: 1px solid #ced5c8; border-radius: 12px; }"
        "QLabel, QScrollArea, QScrollArea QWidget { background: transparent; border: none; }"
        "QLabel#reminder_heading { color: #20362e; font-size: 17px; font-weight: 600; }"
        "QLabel#reminder_status { color: #52675b; padding: 8px; }"
        "QToolButton { color: #405c4d; font-size: 13px; font-weight: 600; padding: 6px;"
        " border: 1px solid transparent; border-radius: 7px; background: transparent; }"
        "QToolButton#reminder_open { background: #f4f5ef; }"
        "QToolButton:hover, QToolButton#reminder_open:hover { background: #e8efdc; }"
        "QToolButton:focus { border: 1px solid #527033; }");
    auto* shadow = new QGraphicsDropShadowEffect(panel_);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(26, 47, 35, 50));
    panel_->setGraphicsEffect(shadow);
    auto* layout = new QVBoxLayout(panel_);
    layout->setContentsMargins(14, 12, 14, 14);
    layout->setSpacing(10);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    auto* header = new QHBoxLayout;
    heading_ = new QLabel(panel_);
    heading_->setObjectName("reminder_heading");
    header->addWidget(heading_, 1);
    auto* close = action(panel_, "reminder_close", tr("Close"));
    header->addWidget(close);
    layout->addLayout(header);
    status_ = new QLabel(panel_);
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setObjectName("reminder_status");
    layout->addWidget(status_);
    scroll_ = new QScrollArea(panel_);
    scroll_->setObjectName("reminder_list");
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    layout->addWidget(scroll_, 1);

    toast_->setObjectName("reminder_toast");
    toast_->hide();
    toast_->setStyleSheet(
        "QFrame#reminder_toast { background: #20362e; border-radius: 10px; }"
        "QLabel { background: transparent; color: #fffefa; }"
        "QToolButton { background: #d5ef85; color: #20362e; border: 2px solid transparent;"
        " border-radius: 6px; padding: 5px 12px; font-weight: 600; }"
        "QToolButton:hover { background: #e5faad; } QToolButton:focus { border-color: white; }");
    auto* message = new QHBoxLayout(toast_);
    message->setContentsMargins(16, 10, 10, 10);
    message->setSpacing(20);
    message->addWidget(new QLabel(tr("Reminder dismissed"), toast_));
    auto* undo = action(toast_, "reminder_undo", tr("Undo"));
    message->addWidget(undo);
    undo_timer_->setSingleShot(true);
    connect(undo_timer_, &QTimer::timeout, this, &ReminderInbox::clear_undo);
    connect(undo, &QToolButton::clicked, this, [this] {
        if (!pending_undo_.isEmpty()) set_dismissed(pending_undo_, false);
    });

    connect(close, &QToolButton::clicked, this, &ReminderInbox::close_panel);
    connect(this, &QToolButton::clicked, this, [this, close] {
        if (scope_.isEmpty()) return;
        if (panel_->isVisible()) {
            close_panel();
            return;
        }
        row_limit_ = 50;
        panel_->show();
        panel_->raise();
        qApp->installEventFilter(this);
        render_list();
        close->setFocus();
        emit refresh_requested();
    });
    window()->installEventFilter(this);
    midnight_->setSingleShot(true);
    midnight_->setTimerType(Qt::PreciseTimer);
    connect(midnight_, &QTimer::timeout, this, [this] {
        refresh();
        emit refresh_requested();
    });
}

ReminderInbox::~ReminderInbox() {
    qApp->removeEventFilter(this);
    delete panel_.data();
    delete toast_.data();
}

void ReminderInbox::paintEvent(QPaintEvent* event) {
    QToolButton::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#f3f2ec"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawRoundedRect(QRectF(9, 11, 19, 14), 2.5, 2.5);
    p.drawLine(QPointF(10, 12.5), QPointF(18.5, 19));
    p.drawLine(QPointF(18.5, 19), QPointF(27, 12.5));
    const QRect badge(33, 8, 25, 20);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(count() ? "#d5ef85" : "#41594e"));
    p.drawRoundedRect(badge, 10, 10);
    p.setPen(QColor(count() ? "#20362e" : "#fffefa"));
    auto font = p.font();
    font.setBold(true);
    font.setPixelSize(11);
    p.setFont(font);
    p.drawText(badge, Qt::AlignCenter, count() > 99 ? QStringLiteral("99+") : QString::number(count()));
}

void ReminderInbox::set_context(const QString& userId, const QString& businessId, bool demo) {
    const bool valid = !businessId.trimmed().isEmpty() && (demo || !userId.trimmed().isEmpty());
    const auto scope = valid ? fingerprint(QJsonDocument(QJsonArray{userId, businessId}).toJson(QJsonDocument::Compact)) : QString{};
    if (scope == scope_ && demo == demo_) return;
    close_panel();
    clear_undo();
    records_.clear();
    error_.clear();
    dismissed_.clear();
    scope_ = scope;
    demo_ = demo;
    if (valid && !demo) {
        QSettings settings;
        settings.beginGroup("reminders/" + scope_);
        for (const auto& key : settings.childKeys()) dismissed_.insert(key);
    }
    setVisible(valid);
    refresh();
}

void ReminderInbox::populate(const QJsonArray& records) {
    if (scope_.isEmpty()) return;
    records_.clear();
    error_.clear();
    QSet<QString> seen;
    for (const auto& value : records) {
        const auto record = value.toObject();
        const auto id = record.value("_id").toString();
        const auto due = QDate::fromString(record.value("DateDue").toString(), Qt::ISODate);
        const auto paid = record.value("Paid");
        if (id.trimmed().isEmpty() || !due.isValid() || !paid.isBool() || seen.contains(id)) continue;
        seen.insert(id);
        auto title = record.value("InvoiceNumber").toString().simplified();
        if (title.isEmpty()) title = tr("Invoice");
        const auto client = record.value("ClientName").toString().simplified();
        if (!client.isEmpty()) title += QStringLiteral("  ·  ") + client;
        auto details = tr("Due %1").arg(QLocale().toString(due, "d MMM yyyy"));
        const auto amount = record.value("Total");
        const auto currency = record.value("Currency").toString();
        if (amount.isDouble()) {
            const auto total = QLocale().toString(amount.toDouble(), 'f', 2);
            details += QStringLiteral("  ·  ") + ((currency == "AUD" || currency == "USD")
                ? currency + " " + total : tr("%1 (currency unrecorded)").arg(total));
        }
        records_.append(Reminder{id, fingerprint(id.toUtf8()), due, title, details, paid.toBool()});
    }
    std::stable_sort(records_.begin(), records_.end(), [](const Reminder& a, const Reminder& b) { return a.due < b.due; });
    refresh();
}

void ReminderInbox::payment_updated(const QString& id, bool paid) {
    for (auto& record : records_) {
        if (record.id != id) continue;
        record.paid = paid;
        refresh();
        break;
    }
}

void ReminderInbox::set_error(const QString& message) {
    if (scope_.isEmpty()) return;
    error_ = message;
    refresh();
}

void ReminderInbox::refresh() {
    const auto today = QDate::currentDate();
    visible_.clear();
    for (int i = 0; i < records_.size(); ++i) {
        const auto& record = records_.at(i);
        if (!record.paid && record.due < today && !dismissed_.contains(record.key)) visible_.append(i);
    }
    const auto description = tr("Overdue invoices (%1)").arg(count());
    setAccessibleName(description);
    setToolTip(description);
    heading_->setText(description);
    update();
    if (panel_->isVisible()) render_list();
    midnight_->stop();
    if (!scope_.isEmpty()) {
        const auto now = QDateTime::currentDateTime();
        midnight_->start(static_cast<int>(now.msecsTo(now.date().addDays(1).startOfDay())) + 100);
    }
}

void ReminderInbox::render_list() {
    const int offset = scroll_->verticalScrollBar()->value();
    if (auto* old = scroll_->takeWidget()) {
        old->hide();
        old->deleteLater(); // A dismiss click can still be on the stack.
    }
    status_->setText(error_.isEmpty() ? tr("No overdue reminders.") : error_);
    status_->setVisible(!error_.isEmpty() || !count());
    scroll_->setVisible(count() > 0);
    if (count()) {
        auto* list = new QWidget;
        auto* layout = new QVBoxLayout(list);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        layout->setAlignment(Qt::AlignTop);
        for (int i = 0; i < qMin(count(), row_limit_); ++i) {
            const auto& record = records_.at(visible_.at(i));
            auto* row = new QHBoxLayout;
            auto* open = new InvoiceButton(list, record.title, record.details);
            auto* dismiss = action(list, "reminder_dismiss", tr("Dismiss"));
            dismiss->setAccessibleName(tr("Dismiss reminder for %1").arg(record.title));
            dismiss->setToolTip(tr("Hide this reminder on this device. The invoice stays unpaid."));
            row->addWidget(open, 1);
            row->addWidget(dismiss);
            layout->addLayout(row);
            connect(open, &QToolButton::clicked, this, [this, id = record.id] {
                close_panel();
                emit invoice_requested(id);
            });
            connect(dismiss, &QToolButton::clicked, this, [this, key = record.key] { set_dismissed(key, true); });
        }
        if (row_limit_ < count()) {
            auto* more = action(list, "reminder_more", tr("Show more"));
            layout->addWidget(more);
            connect(more, &QToolButton::clicked, this, [this] {
                row_limit_ += 50;
                render_list();
            });
        }
        scroll_->setWidget(list);
        scroll_->verticalScrollBar()->setValue(offset);
    }
    position_overlays();
}

void ReminderInbox::set_dismissed(const QString& key, bool dismissed) {
    if (!demo_) {
        QSettings settings;
        const auto path = "reminders/" + scope_ + "/" + key;
        if (dismissed) settings.setValue(path, true);
        else settings.remove(path);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            set_error(tr("Could not save this reminder change on your device."));
            return;
        }
    }
    if (dismissed) {
        dismissed_.insert(key);
        pending_undo_ = key;
        toast_->show();
        undo_timer_->start(8000);
    } else {
        dismissed_.remove(key);
        clear_undo();
    }
    refresh();
}

void ReminderInbox::clear_undo() {
    undo_timer_->stop();
    toast_->hide();
    pending_undo_.clear();
}

void ReminderInbox::position_overlays() {
    const auto bounds = window()->rect().adjusted(12, 12, -12, -12);
    if (panel_->isVisible()) {
        const auto anchor = mapTo(window(), QPoint(width(), height() + 10));
        const int w = qMin(410, bounds.width());
        const int h = 70 + (error_.isEmpty() ? 0 : 58) + (count() ? 68 * qMin(5, count()) : 48);
        panel_->setGeometry(qBound(bounds.left(), anchor.x() - w, bounds.right() - w + 1), anchor.y(),
                            w, qMin(h, bounds.bottom() - anchor.y() + 1));
    }
    if (toast_->isVisible()) {
        toast_->adjustSize();
        toast_->move(bounds.left() + 6, bounds.bottom() - toast_->height() - 6);
        toast_->raise();
    }
}

void ReminderInbox::close_panel() {
    qApp->removeEventFilter(this);
    panel_->hide();
    if (auto* old = scroll_->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    status_->clear();
}

bool ReminderInbox::eventFilter(QObject* target, QEvent* event) {
    if (target == window() && event->type() == QEvent::Resize) position_overlays();
    if (!panel_ || !panel_->isVisible()) return false;
    if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        close_panel();
        setFocus();
        return true;
    }
    if (event->type() == QEvent::MouseButtonPress) {
        auto* widget = qobject_cast<QWidget*>(target);
        if (widget && widget != this && widget != panel_ && !panel_->isAncestorOf(widget)
            && widget != toast_ && !toast_->isAncestorOf(widget)) close_panel();
    }
    if ((target == window() && event->type() == QEvent::WindowDeactivate) ||
        (target == this && event->type() == QEvent::EnabledChange && !isEnabled())) close_panel();
    return false;
}
} // namespace App::Views
