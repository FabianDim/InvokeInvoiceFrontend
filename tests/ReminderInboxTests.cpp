#include "View/UICode/Widgets/ReminderInbox.h"
#include <QFrame>
#include <QJsonObject>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using App::Views::ReminderInbox;

namespace {
QJsonObject invoice(const QString& id, int days = -1, bool paid = false) {
    return {{"_id", id}, {"ClientName", "Example Client"}, {"InvoiceNumber", "INV-305"},
            {"DateDue", QDate::currentDate().addDays(days).toString(Qt::ISODate)}, {"Paid", paid},
            {"Total", 314.15}, {"Currency", "AUD"}};
}

struct Fixture {
    QWidget window;
    ReminderInbox inbox{&window};

    Fixture() {
        window.resize(820, 600);
        inbox.move(730, 20);
        window.show();
        inbox.set_context("owner-1", "company-1", false);
        QCoreApplication::processEvents();
    }

    QToolButton* button(const QString& name) { return window.findChild<QToolButton*>(name); }
    QFrame* panel() { return window.findChild<QFrame*>("reminder_panel"); }
    QFrame* toast() { return window.findChild<QFrame*>("reminder_toast"); }
};
}

class ReminderInboxTests : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        QCoreApplication::setOrganizationName("InvokeTests");
        QCoreApplication::setApplicationName("ReminderInboxTests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_.path());
    }

    void cleanup() {
        QSettings settings;
        settings.clear();
        settings.sync();
    }

    void overdue_only_and_payment_changes() {
        Fixture f;
        auto missing = invoice("missing");
        missing.remove("Paid");
        auto invalid = invoice("invalid");
        invalid["DateDue"] = "not a date";
        auto undated = invoice("undated");
        undated.remove("DateDue");
        f.inbox.populate({invoice("today", 0), invoice("tomorrow", 1), invoice("paid", -1, true),
                          invoice("past"), invoice("past"), invoice(""), missing, invalid, undated});
        QCOMPARE(f.inbox.count(), 1);
        f.inbox.payment_updated("past", true);
        QCOMPARE(f.inbox.count(), 0);
        f.inbox.click();
        QVERIFY(f.window.findChild<QLabel*>("reminder_status")->isVisible());
        f.inbox.payment_updated("paid", false);
        QCOMPARE(f.inbox.count(), 1);
        QVERIFY(f.button("reminder_open"));
        QVERIFY(f.button("reminder_open")->accessibleName().contains("AUD"));
    }

    void opening_oldest_invoice_does_not_dismiss_it() {
        Fixture f;
        f.inbox.populate({invoice("new"), invoice("old", -15)});
        QSignalSpy refresh(&f.inbox, &ReminderInbox::refresh_requested);
        QSignalSpy opened(&f.inbox, &ReminderInbox::invoice_requested);
        f.inbox.click();
        QCOMPARE(refresh.size(), 1);
        QVERIFY(f.panel()->isVisible());
        QVERIFY(f.button("reminder_open"));
        QTest::mouseClick(f.button("reminder_open"), Qt::LeftButton);
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.first().first().toString(), QString("old"));
        QVERIFY(!f.panel()->isVisible());
        QCOMPARE(f.inbox.count(), 2);
    }

    void undo_works_inside_and_outside_the_panel() {
        Fixture f;
        f.inbox.populate({invoice("one")});
        f.inbox.click();
        for (const bool close : {false, true}) {
            QVERIFY(f.button("reminder_dismiss"));
            QTest::mouseClick(f.button("reminder_dismiss"), Qt::LeftButton);
            QCOMPARE(f.inbox.count(), 0);
            QVERIFY(f.panel()->isVisible());
            QVERIFY(f.toast()->isVisible());
            QCOMPARE(f.toast()->parentWidget(), &f.window);
            QVERIFY(f.toast()->x() < 40);
            QVERIFY(f.toast()->y() > f.window.height() / 2);
            if (close) QTest::keyClick(f.button("reminder_close"), Qt::Key_Escape);
            QVERIFY(f.button("reminder_undo"));
            QTest::mouseClick(f.button("reminder_undo"), Qt::LeftButton);
            QVERIFY(!f.toast()->isVisible());
            QCOMPARE(f.panel()->isVisible(), !close);
            QCOMPARE(f.inbox.count(), 1);
        }
        Fixture reopened;
        reopened.inbox.populate({invoice("one")});
        QCOMPARE(reopened.inbox.count(), 1);
    }

    void dismissal_is_private_and_scoped_to_user_business_and_invoice() {
        const QJsonArray records{invoice("private-one"), invoice("private-two")};
        {
            Fixture f;
            f.inbox.populate(records);
            f.inbox.click();
            QVERIFY(f.button("reminder_dismiss"));
            f.button("reminder_dismiss")->click();
            QCOMPARE(f.inbox.count(), 1);
            f.inbox.set_context("other-owner", "company-1", false);
            QVERIFY(!f.panel()->isVisible());
            QVERIFY(!f.toast()->isVisible());
            QCOMPARE(f.inbox.count(), 0);
            f.inbox.populate(records);
            QCOMPARE(f.inbox.count(), 2);
            f.inbox.set_context("owner-1", "company-2", false);
            f.inbox.populate(records);
            QCOMPARE(f.inbox.count(), 2);
        }
        QSettings settings;
        const auto keys = settings.allKeys();
        QCOMPARE(keys.size(), 1);
        QVERIFY(keys.first().contains(QRegularExpression("^reminders/[a-f0-9]{64}/[a-f0-9]{64}$")));
        QCOMPARE(settings.value(keys.first()).toString(), QString("true"));

        Fixture reopened;
        reopened.inbox.populate(records);
        QCOMPARE(reopened.inbox.count(), 1);
        reopened.inbox.set_context({}, {}, false);
        reopened.inbox.populate(records);
        QVERIFY(reopened.inbox.isHidden());
        QCOMPARE(reopened.inbox.count(), 0);
    }

    void demo_is_temporary_and_failures_are_readable() {
        Fixture f;
        f.inbox.set_context({}, "demo", true);
        f.inbox.populate({invoice("one")});
        f.inbox.click();
        QVERIFY(f.button("reminder_dismiss"));
        f.button("reminder_dismiss")->click();
        f.inbox.populate({invoice("one")});
        QCOMPARE(f.inbox.count(), 0);
        QVERIFY(QSettings().allKeys().isEmpty());
        f.inbox.set_context({}, {}, false);
        f.inbox.set_context({}, "demo", true);
        f.inbox.populate({invoice("one")});
        QCOMPARE(f.inbox.count(), 1);
        f.inbox.set_error("Refresh failed");
        f.inbox.click();
        auto* status = f.window.findChild<QLabel*>("reminder_status");
        QVERIFY(status->isVisible());
        QCOMPARE(status->text(), QString("Refresh failed"));
        f.inbox.populate({invoice("one")});
        QVERIFY(!status->isVisible());
    }

    void long_lists_are_scrollable() {
        Fixture f;
        QJsonArray records;
        for (int i = 0; i < 55; ++i) records.append(invoice(QString::number(i)));
        f.inbox.populate(records);
        f.inbox.click();
        QCOMPARE(f.inbox.count(), 55);
        auto* list = f.window.findChild<QScrollArea*>("reminder_list");
        QVERIFY(list);
        QTRY_VERIFY(list->verticalScrollBar()->isVisible());
        QVERIFY(f.button("reminder_more"));
        f.button("reminder_more")->click();
        QCOMPARE(list->findChildren<QToolButton*>("reminder_open").size(), 55);
    }

  private:
    QTemporaryDir directory_;
};

QTEST_MAIN(ReminderInboxTests)
#include "ReminderInboxTests.moc"
