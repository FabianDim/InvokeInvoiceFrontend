#pragma once

#include <QDate>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QToolButton>

class QFrame;
class QLabel;
class QScrollArea;
class QTimer;

namespace App::Views {
class ReminderInbox final : public QToolButton {
    Q_OBJECT
  public:
    explicit ReminderInbox(QWidget* parent);
    ~ReminderInbox() override;
    int count() const { return static_cast<int>(visible_.size()); }

  public slots:
    void set_context(const QString& userId, const QString& businessId, bool demo);
    void populate(const QJsonArray& records);
    void set_error(const QString& message);
    void payment_updated(const QString& id, bool paid);

  signals:
    void invoice_requested(const QString& id);
    void refresh_requested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* target, QEvent* event) override;

  private:
    struct Reminder {
        QString id;
        QString key;
        QDate due;
        QString title;
        QString details;
        bool paid;
    };

    void refresh();
    void render_list();
    void position_overlays();
    void close_panel();
    void set_dismissed(const QString& key, bool dismissed);
    void clear_undo();

    QString scope_;
    bool demo_ = false;
    QList<Reminder> records_;
    QList<int> visible_;
    QSet<QString> dismissed_;
    QString pending_undo_;
    QString error_;
    QPointer<QFrame> panel_;
    QPointer<QFrame> toast_;
    QLabel* heading_;
    QLabel* status_;
    QScrollArea* scroll_;
    QTimer* undo_timer_;
    QTimer* midnight_;
    int row_limit_ = 50;
};
} // namespace App::Views
