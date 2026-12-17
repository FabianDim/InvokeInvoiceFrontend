#include "View/UICode/Views/InvoiceDetailPage.h"
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QJsonArray>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

using App::Views::InvoiceDetailPage;

namespace {
QJsonObject invoice() {
    const QJsonArray contacts{
        QJsonObject{{"FirstName", "Alex"}, {"LastName", "Smith"}, {"Email", "alex+accounts@example.com"}},
        QJsonObject{{"FirstName", "Jo"}, {"Mobile", "0455 555 555"}}};
    const QJsonObject client{{"Name", "Example client"}, {"ContactName", "Sam Jones"}, {"Email", "sam@example.com"},
        {"Address", "12 Sample Road"}, {"Phone", "0466 666 666"},
        {"CustomerDetails", QJsonObject{{"Contacts", contacts}, {"Remarks", "Private staff note"}}}};
    const QJsonObject business{{"_id", "company"}, {"BusinessName", "A & B Studio"}, {"ABN", "12345678901"},
        {"PaymentTerms", "14"}, {"InvoiceTerms", "See our agreement."}, {"BankName", "Example Bank"},
        {"BankAccountName", "A & B Studio"}, {"BankBSB", "000-123"}, {"BankAccountNumber", "00123456"}};
    return {{"_id", "first"}, {"BusinessID", "company"}, {"InvoiceNumber", "REF-42"}, {"Paid", false},
        {"DateCreated", QDate::currentDate().addDays(-15).toString(Qt::ISODate)},
        {"DateDue", QDate::currentDate().addDays(-1).toString(Qt::ISODate)}, {"Currency", "AUD"},
        {"Business", business}, {"Client", client}, {"Subtotal", 25}, {"GST", 2.5}, {"Total", 27.5},
        {"Items", QJsonArray{QJsonObject{{"Name", "Pipe fitting"}, {"Price", 12.50}, {"Quantity", 2}, {"Notes", "Brass"}}}}};
}

struct Detail : InvoiceDetailPage {
    QPushButton* button(const QString& name) { return findChild<QPushButton*>("invoice_detail_" + name); }
    QLabel* label(const QString& name) { return findChild<QLabel*>("invoice_detail_" + name); }
    QComboBox* recipient() { return findChild<QComboBox*>("invoice_detail_recipient"); }
    QTableWidget* items() { return findChild<QTableWidget*>("invoice_detail_items"); }
    QString draft() { return findChild<QPlainTextEdit*>("invoice_detail_message")->toPlainText(); }
    void load(const QJsonObject& data = invoice()) {
        begin("company", "first");
        populate(data);
    }
};
} // namespace

class InvoiceDetailTests : public QObject {
    Q_OBJECT
    QList<QUrl> urls_;
  public:
    Q_INVOKABLE void capture(const QUrl& url) { urls_.append(url); }

  private slots:
    void initTestCase() {
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QDesktopServices::setUrlHandler("mailto", this, "capture");
    }
    void init() { urls_.clear(); }
    void cleanupTestCase() { QDesktopServices::unsetUrlHandler("mailto"); }

    void displays_saved_details_and_personalises_each_message() {
        Detail page;
        page.resize(550, 450);
        page.load();
        page.show();
        QTRY_VERIFY(page.findChild<QScrollArea*>("page_scroll")->verticalScrollBar()->isVisible());
        QVERIFY(page.label("summary")->text().contains("OVERDUE"));
        QVERIFY(page.label("summary")->text().contains("AUD 27.50"));
        QVERIFY(page.label("business")->text().contains("ABN 12345678901"));
        QVERIFY(page.label("customer")->text().contains("12 Sample Road"));
        QVERIFY(page.label("terms")->text().contains("14 days"));
        QVERIFY(page.label("terms")->text().contains("See our agreement."));
        QCOMPARE(page.items()->rowCount(), 1);
        QVERIFY(page.items()->item(0, 0)->text().contains("Brass"));
        QCOMPARE(page.items()->item(0, 1)->text(), "2");
        QCOMPARE(page.items()->item(0, 2)->text(), "AUD 12.50");
        QCOMPARE(page.items()->item(0, 3)->text(), "AUD 25.00");
        QVERIFY(page.label("totals")->text().contains("GST: AUD 2.50"));
        QCOMPARE(page.recipient()->count(), 3);
        QVERIFY(page.draft().startsWith("Hello Sam Jones,"));
        QVERIFY(page.draft().contains("REF-42"));
        QVERIFY(page.draft().contains(QDate::currentDate().addDays(-1).toString("dd MMM yyyy")));
        QVERIFY(page.draft().contains("was due"));
        QVERIFY(page.label("subject")->text().contains("Overdue"));
        page.recipient()->setCurrentIndex(1);
        QVERIFY(page.draft().startsWith("Hello Alex Smith,"));
        QVERIFY(!page.draft().contains("Sam Jones"));
        QVERIFY(!page.draft().contains("Private staff note"));
        page.button("copy")->click();
        const auto copied = QApplication::clipboard()->text();
        QCOMPARE(copied, page.draft());
        for (const auto* value : {"Example Bank", "A & B Studio", "000-123", "00123456"}) {
            QVERIFY(page.label("terms")->text().contains(value));
            QVERIFY(copied.contains(value));
        }
        page.recipient()->setCurrentIndex(2);
        QVERIFY(page.draft().startsWith("Hello Jo,"));
        QVERIFY(!page.button("email")->isEnabled());
        QVERIFY(page.button("copy")->isEnabled());
        QVERIFY(urls_.isEmpty());
    }

    void mailto_opens_only_the_selected_recipient_and_round_trips_text() {
        Detail page;
        auto record = invoice();
        record["InvoiceNumber"] = QStringLiteral("A#42 &bcc=other@example.com ? %1 + \u00e9\r\nNote");
        page.load(record);
        page.recipient()->setCurrentIndex(1);
        QVERIFY(urls_.isEmpty());
        page.button("email")->click();
        QCOMPARE(urls_.size(), 1);
        const auto url = urls_.first();
        QCOMPARE(url.scheme(), "mailto");
        QCOMPARE(url.path(QUrl::FullyDecoded), "alex+accounts@example.com");
        QVERIFY(!url.hasFragment());
        const QUrlQuery query(url);
        QCOMPARE(query.queryItems().size(), 2);
        const auto subject = query.queryItemValue("subject", QUrl::FullyDecoded);
        QCOMPARE(subject, page.label("subject")->text());
        QVERIFY(!subject.contains('\r') && !subject.contains('\n'));
        QVERIFY(subject.contains(QStringLiteral("A#42 &bcc=other@example.com ? %1 + \u00e9 Note")));
        QCOMPARE(query.queryItemValue("body", QUrl::FullyDecoded), page.draft().replace("\n", "\r\n"));
        page.recipient()->setCurrentIndex(0);
        page.button("email")->click();
        QCOMPARE(urls_.size(), 2);
        QCOMPARE(urls_.last().path(), "sam@example.com");
    }

    void changed_primary_defaults_to_current_address_and_preserves_the_invoice_contact() {
        auto record = invoice();
        auto client = record.value("Client").toObject();
        auto details = client.value("CustomerDetails").toObject();
        auto contacts = details.value("Contacts").toArray();
        contacts.append(QJsonObject{{"FirstName", "Pat"}, {"LastName", "Taylor"},
                                    {"Email", "pat+new@example.com"}, {"Primary", true}});
        details["Contacts"] = contacts;
        client["CustomerDetails"] = details;
        record["Client"] = client;
        Detail page;
        page.load(record);
        QVERIFY(page.label("customer")->text().contains("sam@example.com"));
        QCOMPARE(page.recipient()->count(), 4);
        QVERIFY(page.recipient()->currentText().startsWith("Primary"));
        QVERIFY(page.recipient()->currentText().contains("pat+new@example.com"));
        QVERIFY(page.recipient()->itemText(1).startsWith("On invoice"));
        QVERIFY(page.recipient()->itemText(1).contains("sam@example.com"));
        QVERIFY(urls_.isEmpty());
        const auto verify_draft = [&](const QString& name, const QString& address) {
            QVERIFY(page.draft().startsWith("Hello " + name + ","));
            QVERIFY(page.label("subject")->text().contains(name));
            const auto previous = urls_.size();
            page.button("email")->click();
            QCOMPARE(urls_.size(), previous + 1);
            QCOMPARE(urls_.last().path(QUrl::FullyDecoded), address);
            const QUrlQuery query(urls_.last());
            QCOMPARE(query.queryItemValue("subject", QUrl::FullyDecoded), page.label("subject")->text());
            QCOMPARE(query.queryItemValue("body", QUrl::FullyDecoded), page.draft().replace("\n", "\r\n"));
        };
        verify_draft("Pat Taylor", "pat+new@example.com");
        page.recipient()->setCurrentIndex(1);
        verify_draft("Sam Jones", "sam@example.com");
        page.recipient()->setCurrentIndex(2);
        verify_draft("Alex Smith", "alex+accounts@example.com");
        page.load(record);
        verify_draft("Pat Taylor", "pat+new@example.com");
    }

    void invalid_recipients_never_open_a_composer() {
        Detail page;
        for (const auto* address : {"", "bad", "victim@example.com?cc=other@example.com",
                 "sam@example.com,other@example.com", "sam@example.com\r\nBcc:other@example.com",
                 "sam%0aBcc%3a@example.com", "mailto:sam@example.com", "sam@example.com&body=test"}) {
            auto record = invoice();
            record["Client"] = QJsonObject{{"Name", "<b>Customer</b>"}, {"Email", address}};
            page.load(record);
            QVERIFY(!page.button("email")->isEnabled());
            QVERIFY(page.button("copy")->isEnabled());
            page.button("email")->click();
            QCOMPARE(page.label("customer")->textFormat(), Qt::PlainText);
            QVERIFY(page.draft().contains("<b>Customer</b>"));
        }
        QVERIFY(urls_.isEmpty());
    }

    void stale_loads_and_action_results_cannot_replace_or_reveal_another_invoice() {
        Detail page;
        const auto data = invoice();
        page.load(data);
        page.recipient()->setCurrentIndex(1);
        page.begin("other", "second");
        QCOMPARE(page.business_id(), "other");
        QCOMPARE(page.invoice_id(), "second");
        auto mismatched = data;
        page.populate(mismatched);
        mismatched["_id"] = "second";
        page.populate(mismatched);
        mismatched["BusinessID"] = "other";
        page.populate(mismatched); // Nested business still refers to the first company.
        page.payment_updated("first", true);
        page.export_finished("old.pdf");
        QVERIFY(page.button("back")->isEnabled());
        QVERIFY(!page.button("payment")->isEnabled());
        QVERIFY(!page.button("export")->isEnabled());
        QVERIFY(!page.button("copy")->isEnabled());
        QVERIFY(page.draft().isEmpty());
        QVERIFY(page.label("terms")->text().isEmpty());
        QVERIFY(page.label("customer")->text().isEmpty());
        QCOMPARE(page.items()->rowCount(), 0);
        QCOMPARE(page.recipient()->count(), 0);
        page.set_error("No access");
        page.populate({{"BusinessID", "other"}, {"_id", "second"}, {"InvoiceNumber", "Late"}});
        QCOMPARE(page.label("status")->text(), "No access");
        QVERIFY(!page.button("copy")->isEnabled());
        page.clear();
        page.populate(data);
        QVERIFY(page.invoice_id().isEmpty() && page.business_id().isEmpty());
        QVERIFY(page.draft().isEmpty());
        QVERIFY(!page.button("email")->isEnabled());
    }

    void payment_is_confirmed_before_changing_the_draft() {
        Detail page;
        page.load();
        QSignalSpy payment(&page, &InvoiceDetailPage::payment_requested);
        QSignalSpy back(&page, &InvoiceDetailPage::back_requested);
        page.button("payment")->click();
        page.button("payment")->click();
        QCOMPARE(payment.size(), 1);
        QCOMPARE(payment.first().first().toString(), "first");
        QVERIFY(payment.first().last().toBool());
        page.payment_updated("different", true);
        QVERIFY(page.button("back")->property("navigationLeaveGuard").toBool());
        QVERIFY(!page.button("back")->isEnabled());
        QVERIFY(!page.button("copy")->isEnabled());
        QVERIFY(!page.button("export")->isEnabled());
        page.set_error("Could not save");
        QVERIFY(page.button("back")->isEnabled());
        QVERIFY(page.draft().contains("was due"));
        page.button("payment")->click();
        page.payment_updated("first", true);
        QVERIFY(page.draft().contains("marked as paid"));
        QVERIFY(!page.draft().contains("expect payment"));
        QVERIFY(!page.draft().contains("00123456"));
        QVERIFY(!page.label("subject")->text().contains("overdue", Qt::CaseInsensitive));
        QVERIFY(!page.label("summary")->text().contains("OVERDUE"));
        page.button("payment")->click();
        QVERIFY(!payment.last().last().toBool());
        page.payment_updated("first", false);
        QVERIFY(page.draft().contains("was due"));
        page.button("back")->click();
        QCOMPARE(back.size(), 1);
    }

    void missing_fields_and_legacy_copies_do_not_invent_amounts_or_due_dates() {
        Detail page;
        auto record = invoice();
        record["DateDue"] = QDate::currentDate().toString(Qt::ISODate);
        record["Currency"] = "unknown";
        page.load(record);
        QVERIFY(page.label("summary")->text().contains("27.50 (currency unrecorded)"));
        QVERIFY(page.draft().contains("is due on"));
        QVERIFY(!page.label("summary")->text().contains("OVERDUE"));
        record["LegacyCopy"] = true;
        record.remove("Total");
        record.remove("Paid");
        record.remove("GST");
        record.remove("Items");
        page.load(record);
        QVERIFY(page.label("summary")->text().contains("Payment status not recorded"));
        QVERIFY(page.label("summary")->text().contains("Due: Not recorded"));
        QVERIFY(page.label("totals")->text().contains("GST: Not recorded"));
        QVERIFY(page.label("totals")->text().contains("Total: Not recorded"));
        QVERIFY(!page.draft().contains("00123456"));
        QVERIFY(!page.draft().contains("due"));
        QVERIFY(!page.button("payment")->isEnabled());
        record.remove("InvoiceNumber");
        page.load(record);
        QVERIFY(!page.button("copy")->isEnabled());
        QVERIFY(!page.button("email")->isEnabled());
    }

    void pdf_dialog_is_bound_to_the_invoice_and_reports_only_its_own_export() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        Detail page;
        page.load();
        page.show();
        QSignalSpy exports(&page, &InvoiceDetailPage::export_requested);
        page.button("export")->click();
        auto* first = page.findChild<QFileDialog*>();
        QVERIFY(first);
        page.begin("company", "second");
        QVERIFY(!first->isVisible());
        QVERIFY(exports.isEmpty());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        page.load();
        page.button("export")->click();
        auto* dialog = page.findChild<QFileDialog*>();
        QVERIFY(dialog);
        const auto path = directory.filePath("copy.pdf");
        dialog->selectFile(path);
        static_cast<QDialog*>(dialog)->accept();
        QTRY_COMPARE(exports.size(), 1);
        QCOMPARE(exports.first().first().toString(), "first");
        QCOMPARE(exports.first().last().toString(), path);
        QVERIFY(!page.button("back")->isEnabled());
        page.export_wait(10);
        page.export_finished("other.pdf");
        QVERIFY(!page.button("back")->isEnabled());
        page.export_finished(path);
        QVERIFY(page.button("back")->isEnabled());
        QVERIFY(page.label("status")->text().contains(path));
        QVERIFY(!page.button("export")->isEnabled());
        page.export_wait(0);
        QVERIFY(page.button("export")->isEnabled());
    }
};

QTEST_MAIN(InvoiceDetailTests)
#include "InvoiceDetailTests.moc"
