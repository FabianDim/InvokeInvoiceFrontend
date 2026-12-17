#include <optional>
#include <utility>
#include <algorithm>
#include "Domain/Records/RecordDefinition.h"
#include "Domain/Business/InvoicePreferences.h"
#include "Domain/Invoices/InvoiceFilename.h"
#include "Domain/Invoices/InvoiceRecord.h"
#include "Infrastructure/Logging/HttpLogging.h"
#include "Infrastructure/Http/ApiClient.h"
#include "Domain/Accounts/User.h"
#include "Domain/Stock/StockShortage.h"
#include <QJsonArray>
#include <QUrlQuery>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QGuiApplication>
#include <QCryptographicHash>
#include <QSettings>
#include <QUuid>
#include <qt6keychain/keychain.h>

using namespace Infrastructure::Http;

namespace {
const auto remember_service = QStringLiteral("keychain.invoke.remember-me.v1");
bool remembered_token_valid(const QByteArray& token) {
    static const QRegularExpression pattern(QStringLiteral("^rm1_[a-f0-9]{64}$"));
    return pattern.match(QString::fromLatin1(token)).hasMatch();
}
QDateTime remember_date(const QJsonObject& doc) {
    return QDateTime::fromString(doc.value("rememberUntil").toString(), Qt::ISODateWithMs).toUTC();
}
}

ApiClient::ApiClient(const QUrl& baseUrl, Invoke::Domain::Accounts::IAccountManager* mgr, QObject* parent)
    : QObject(parent), networkManager_(new QNetworkAccessManager(this)), baseUrl_(baseUrl), account_manager_(mgr) {
    remembered_timer_ = new QTimer(this);
    remembered_timer_->setSingleShot(true);
    connect(remembered_timer_, &QTimer::timeout, this, &ApiClient::watch_remembered_expiry);
    demo_timer_ = new QTimer(this);
    demo_timer_->setInterval(1000);
    connect(demo_timer_, &QTimer::timeout, this, [this] {
        if (check_demo() && demo_checked_.elapsed() >= 60000) request_demo_session(false);
    });
    if (auto* application = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
        connect(application, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive) return;
            if (offline_ && check_demo()) request_demo_session(false);
            watch_remembered_expiry();
        });
    connect(this, &ApiClient::login_succeeded, this, []() {
        qCDebug(Infrastructure::Logging::auth) << "event=client.login_succeeded";
    });
    connect(this, &ApiClient::login_failed, this, []() {
        qCWarning(Infrastructure::Logging::auth) << "event=client.login_failed";
    });
    connect(this, &ApiClient::signup_succeeded, this, []() {
        qCDebug(Infrastructure::Logging::auth) << "event=client.signup_succeeded";
    });
    connect(this, &ApiClient::signup_failed, this, []() {
        qCWarning(Infrastructure::Logging::auth) << "event=client.signup_failed";
    });
    connect(this, &ApiClient::business_list_received, this, []() {
        qCDebug(Infrastructure::Logging::http) << "event=client.business_list_received";
    });
    connect(this, &ApiClient::stock_list_received, this, []() {
        qCDebug(Infrastructure::Logging::http) << "event=client.stock_list_received";
    });
    connect(this, &ApiClient::business_items_received, this, []() {
        qCDebug(Infrastructure::Logging::http) << "event=client.business_items_received";
    });
    connect(this, &ApiClient::business_items_failed, this, []() {
        qCWarning(Infrastructure::Logging::http) << "event=client.business_items_failed";
    });
    connect(this, &ApiClient::resource_saved, this, []() {
        qCDebug(Infrastructure::Logging::http) << "event=client.resource_saved";
    });
    connect(this, &ApiClient::resource_save_failed, this, []() {
        qCWarning(Infrastructure::Logging::http) << "event=client.resource_save_failed";
    });
    connect(this, &ApiClient::invoice_stock_saved, this, []() {
        qCDebug(Infrastructure::Logging::http) << "event=client.invoice_stock_saved";
    });
    connect(this, &ApiClient::invoice_stock_save_failed, this, []() {
        qCWarning(Infrastructure::Logging::http) << "event=client.invoice_stock_save_failed";
    });
    connect(this, &ApiClient::invoice_started, this, []() {
        qCDebug(Infrastructure::Logging::pdf) << "event=client.invoice_started";
    });
    connect(this, &ApiClient::invoice_failed, this, []() {
        qCWarning(Infrastructure::Logging::pdf) << "event=client.invoice_failed";
    });
    connect(this, &ApiClient::pdf_generated, this, []() {
        qCDebug(Infrastructure::Logging::pdf) << "event=client.pdf_generated";
    });
    connect(this, &ApiClient::pdf_failed, this, []() {
        qCWarning(Infrastructure::Logging::pdf) << "event=client.pdf_failed";
    });
}

void ApiClient::get_account_plan() {
    const auto generation = ++account_plan_generation_;
    if (offline_ || session_token_.isEmpty()) {
        emit account_plan_received(QString{});
        return;
    }
    const auto session = session_generation_;
    auto url = baseUrl_;
    url.setPath("/account/plan");
    auto* reply = networkManager_->get(make_request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, session] {
        reply->deleteLater();
        if (generation != account_plan_generation_ || session != session_generation_) return;
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        // An unavailable/unknown plan hides the announcement without interrupting work.
        emit account_plan_received(reply->error() == QNetworkReply::NoError ? data.value("plan").toString() : QString{});
    });
}

QNetworkRequest ApiClient::make_request(const QUrl& url) const {
    QNetworkRequest request(url);
    request.setRawHeader("X-Request-ID", Infrastructure::Logging::newRequestId());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setTransferTimeout(30000);
    // Hosted responses can stall on a reused HTTP/2 connection after a 401.
    // Use HTTP/1.1 for API traffic; HTTPS certificate verification is unchanged.
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("X-Invoice-API-Version", ApiContract::client_version);
    if (!session_token_.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + session_token_);
    return request;
}

// The server owns the absolute deadline. The short lease fails closed if the
// app cannot revalidate after suspension or a lost connection. Neither check
// creates a replacement session or extends the original six-hour deadline.
void ApiClient::end_demo(const QString& message) {
    offline_ = false;
    clear_session();
    emit demo_ended(message);
}

bool ApiClient::check_demo() {
    if (!offline_ || demo_token_.isEmpty()) return false;
    if (demo_deadline_.hasExpired()) {
        end_demo("Your six-hour demo has ended. Its temporary records have been cleared. Sign in or start a new demo.");
        return false;
    }
    if (demo_lease_.hasExpired()) {
        end_demo("Your demo could not be verified. Its temporary records have been cleared. Reconnect and start a new demo.");
        return false;
    }
    return true;
}

void ApiClient::request_demo_session(bool start) {
    if (!offline_ || demo_check_pending_) return;
    if (!start && !check_demo()) return;
    auto url = baseUrl_; url.setPath("/demo/session"); url.setQuery(QString{}); url.setFragment(QString{});
    if (url.scheme() != "https" && !(url.scheme() == "http" && url.host() == "127.0.0.1")) {
        end_demo("A secure internet connection is required to start a demo."); return;
    }
    auto request = make_request(url);
    request.setRawHeader("Authorization", QByteArray{});
    if (!start) request.setRawHeader("X-Demo-Session", demo_token_);
    request.setTransferTimeout(15000);
    demo_check_pending_ = true;
    const auto generation = session_generation_;
    QElapsedTimer elapsed; elapsed.start();
    auto* reply = start ? networkManager_->post(request, QByteArray("{}")) : networkManager_->get(request);
    reply->setReadBufferSize(8192);
    connect(reply, &QNetworkReply::readyRead, this, [reply] { if (reply->bytesAvailable() > 4096) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, start, generation, elapsed] {
        reply->deleteLater();
        if (generation != session_generation_ || !offline_) return;
        demo_check_pending_ = false;
        const auto bytes = reply->readAll();
        const auto data = QJsonDocument::fromJson(bytes).object();
        const auto token = start ? data.value("token").toString().toLatin1() : demo_token_;
        const auto id = QString::fromLatin1(QCryptographicHash::hash(token, QCryptographicHash::Sha256).toHex());
        const auto created = data.value("createdAt").toString();
        const auto expires = data.value("expiresAt").toString();
        const auto created_time = QDateTime::fromString(created, Qt::ISODateWithMs);
        const auto expires_time = QDateTime::fromString(expires, Qt::ISODateWithMs);
        const auto remaining = data.value("remainingSeconds").toInteger(-1);
        const auto remaining_ms = remaining > 0 && remaining <= 21600 ? remaining * 1000 - elapsed.elapsed() : 0;
        const bool valid = reply->error() == QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 && bytes.size() <= 4096 &&
            QRegularExpression("^[a-f0-9]{64}$").match(QString::fromLatin1(token)).hasMatch() &&
            data.value("sessionId").toString() == id && created_time.isValid() && expires_time.isValid() &&
            created_time.secsTo(expires_time) == 21600 && remaining > 0 && remaining <= 21600 && remaining_ms > 0 &&
            (start || (id == demo_id_ && created == demo_created_ && expires == demo_expires_));
        if (!valid) {
            end_demo(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 401
                ? "Your demo session has ended. Its temporary records have been cleared. Sign in or start a new demo."
                : "The demo could not be verified. Check your connection and start a new demo. Temporary demo records have been cleared.");
            return;
        }
        if (start) {
            demo_token_ = token; demo_id_ = id; demo_created_ = created; demo_expires_ = expires;
            offline_session_ = Application::Invoices::OfflineInvoiceSession(id);
            demo_deadline_ = QDeadlineTimer(remaining_ms);
        } else {
            // A heartbeat can shorten the local estimate, never renew the demo.
            demo_deadline_ = QDeadlineTimer(qMin(demo_deadline_.remainingTime(), remaining_ms));
        }
        demo_lease_ = QDeadlineTimer(qMin<qint64>(90000, remaining_ms));
        demo_checked_.restart(); demo_timer_->start();
        if (start) emit demo_started();
    });
}

// Demo requests never carry account credentials or local output paths.
void ApiClient::request_demo_pdf(const QJsonObject& record,
                                 std::function<void(const QByteArray&)> success,
                                 std::function<void(const QString&)> failure) {
    if (!check_demo()) return;
    if (demo_pdf_busy_) { failure("A demo PDF is already being generated."); return; }
    if (!demo_pdf_deadline_.hasExpired()) {
        failure(QString("Please wait %1 seconds before exporting another demo PDF.")
            .arg((demo_pdf_deadline_.remainingTime() + 999) / 1000));
        return;
    }
    QUrl url = baseUrl_;
    url.setPath(InvoiceApi::demo_pdf_path);
    url.setQuery(QString{});
    url.setFragment(QString{});
    if (url.scheme() != "https" && !(url.scheme() == "http" && url.host() == "127.0.0.1")) {
        failure("Demo PDF export requires a secure HTTPS service."); return;
    }
    auto payload = record;
    // Archive identities are local to the demo and unnecessary for rendering.
    payload.remove("_id");
    payload.remove("BusinessID");
    if (payload.value("DemoSessionId").toString() != demo_id_) {
        failure("This invoice belongs to a different demo session."); return;
    }
    auto request = make_request(url);
    request.setRawHeader("Authorization", QByteArray{});
    request.setRawHeader("X-Demo-Session", demo_token_);
    request.setRawHeader("Accept", "application/pdf");
    const auto body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (body.size() > InvoiceApi::demo_body_limit) { failure("This demo invoice is too large to export."); return; }
    const auto session = session_generation_;
    const auto business = current_business_id_;
    demo_pdf_busy_ = true;
    auto* reply = networkManager_->post(request, body);
    auto data = std::make_shared<QByteArray>();
    auto oversized = std::make_shared<bool>(false);
    constexpr qint64 limit = InvoiceApi::demo_pdf_limit;
    reply->setReadBufferSize(64 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, [reply, data, oversized]() {
        data->append(reply->readAll());
        if (data->size() > limit) { *oversized = true; reply->abort(); }
    });
    connect(reply, &QNetworkReply::finished, this,
        [this, reply, data, oversized, session, business, success, failure]() {
            reply->deleteLater();
            if (session != session_generation_) return;
            demo_pdf_busy_ = false;
            if (!check_demo()) return;
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 401) {
                end_demo("Your demo session has ended. Its temporary records have been cleared. Sign in or start a new demo."); return;
            }
            if (!offline_ || business != current_business_id_) return;
            data->append(reply->readAll());
            if (*oversized || data->size() > limit) { failure("The demo PDF response was too large."); return; }
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429) {
                const int seconds = qBound(1, reply->rawHeader("Retry-After").toInt(), 3600);
                demo_pdf_deadline_ = QDeadlineTimer(seconds * 1000);
                failure(QString("Demo PDF export is busy. Please try again in %1 seconds.").arg(seconds));
                return;
            }
            if (reply->error() != QNetworkReply::NoError) {
                failure(QJsonDocument::fromJson(*data).object().value("error")
                    .toString("Could not reach the demo PDF service. Check your internet connection and try again."));
                return;
            }
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
                !reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("application/pdf") ||
                !data->startsWith("%PDF-")) {
                failure("The demo service did not return a PDF. Please try again later."); return;
            }
            success(*data);
        });
}

void ApiClient::invalidate_business_items() {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(),
                                                 "ApiClient.invalidate_business_items");
    ++business_items_generation_;
    business_items_cache_ = QJsonDocument{};
    business_items_age_.invalidate();
    if (business_items_reply_) {
        qCDebug(Infrastructure::Logging::http) << "event=business_cache.request_aborted";
        business_items_reply_->abort();
        business_items_reply_ = nullptr;
    }
}

void ApiClient::set_offline(bool offline) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.set_offline");
    qCInfo(Infrastructure::Logging::app) << "event=mode.changed offline=" << offline;
    if (offline && offline_) return; // Starting again cannot renew an active workspace.
    offline_ = offline;
    clear_session();
    if (offline) request_demo_session(true);
}

void ApiClient::clear_session() { clear_session_state(true); }

void ApiClient::clear_session_state(bool revoke_credentials) {
    const auto old_demo = demo_token_;
    demo_token_.clear(); demo_id_.clear(); demo_created_.clear(); demo_expires_.clear();
    demo_deadline_ = QDeadlineTimer(0); demo_lease_ = QDeadlineTimer(0);
    demo_check_pending_ = false; demo_checked_.invalidate(); demo_timer_->stop();
    ++account_plan_generation_;
    emit account_plan_received(QString{});
    demo_pdf_busy_ = false;
    demo_pdf_deadline_ = QDeadlineTimer(0);
    ++invoice_list_generation_;
    ++detail_generation_;
    ++overdue_generation_;
    invoice_export_busy_ = false;
    invoice_export_deadline_ = QDeadlineTimer(0);
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.clear_session");
    ++invoice_generation_;
    invoice_directory_.clear();
    invoice_filename_.clear();
    const auto old_token = session_token_;
    session_token_.clear();
    if (account_manager_)
        account_manager_->logOut();
    offline_session_ = Application::Invoices::OfflineInvoiceSession{};
    loginInProgress_ = false;
    restoring_ = false;
    const auto previous_remembered = std::exchange(remembered_token_, QByteArray{});
    remembered_expiry_ = {};
    remembered_timer_->stop();
    clear_remembered_storage();
    // Disconnect before aborting: no late online response may populate a demo.
    for (auto* reply : networkManager_->findChildren<QNetworkReply*>()) {
        if (reply->property("invokeRevokingSession").toBool()) continue;
        qCDebug(Infrastructure::Logging::http)
            << "event=client.request.cancelled request_id=" << reply->request().rawHeader("X-Request-ID");
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    business_items_reply_ = nullptr;
    ++session_generation_;
    current_business_id_.clear();
    current_business_ = {};
    invalidate_business_items();
    if (!old_demo.isEmpty()) {
        auto url = baseUrl_; url.setPath("/demo/logout"); url.setQuery(QString{}); url.setFragment(QString{});
        auto request = make_request(url); request.setRawHeader("Authorization", QByteArray{});
        request.setRawHeader("X-Demo-Session", old_demo);
        auto* reply = networkManager_->post(request, QByteArray("{}"));
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    }
    if (revoke_credentials) {
        if (!old_token.isEmpty()) revoke_token(old_token);
        if (!previous_remembered.isEmpty()) revoke_token(previous_remembered);
    }
}

void ApiClient::get_register(const QString& from, const QString& through, const QString& path) {
    const auto business = current_business_id_;
    if (business.isEmpty()) { emit invoice_history_failed("Choose a business first."); return; }
    if (offline_) {
        if (!check_demo()) { emit invoice_history_failed("The demo session has ended."); return; }
        QJsonArray rows;
        for (const auto& value : offline_session_.invoices) {
            const auto row = value.toObject();
            const auto date = row.value("DateCreated").toString();
            if (row.value("BusinessID").toString() == business && date >= from && date <= through &&
                QDate::fromString(date, Qt::ISODate).isValid()) rows.append(row);
        }
        emit register_received(path, rows);
        return;
    }
    QUrl url = baseUrl_;
    url.setPath("/invoices/list");
    url.setQuery(QUrlQuery{{"BusinessID", business}, {"format", "register"}, {"from", from}, {"through", through}});
    const auto session = session_generation_;
    const auto generation = ++invoice_list_generation_;
    auto* reply = networkManager_->get(make_request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, business, session, generation, path]() {
        reply->deleteLater();
        if (session != session_generation_ || business != current_business_id_ || generation != invoice_list_generation_) return;
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError || result.value("BusinessID").toString() != business ||
            !result.value("register").isArray()) {
            emit invoice_history_failed(result.value("error").toString("Could not load the invoice register."));
            return;
        }
        emit register_received(path, result.value("register").toArray());
    });
}

void ApiClient::get_invoices(int offset, const QString& sort) {
    const auto business = current_business_id_;
    if (business.isEmpty()) {
        emit invoice_history_failed("Choose a business first.");
        return;
    }
    if (offset < 0) {
        emit invoice_history_failed("Invalid invoice page.");
        return;
    }
    if (offline_) {
        if (!check_demo()) return;
        emit invoices_received(QJsonDocument(offline_session_.invoice_list(business, offset, sort)));
        return;
    }
    QUrl url = baseUrl_;
    url.setPath("/invoices/list");
    QUrlQuery query{{"BusinessID", business}, {"offset", QString::number(offset)}};
    if (!sort.isEmpty()) query.addQueryItem("sort", sort);
    url.setQuery(query);
    const auto generation = ++invoice_list_generation_;
    const auto session = session_generation_;
    auto* reply = networkManager_->get(make_request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, business, generation, session, sort]() {
        reply->deleteLater();
        if (business != current_business_id_ || generation != invoice_list_generation_ ||
            session != session_generation_)
            return;
        const auto data = QJsonDocument::fromJson(reply->readAll());
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403 &&
            current_business_.value("AccessRole").toString() == "member") {
            business_selected({});
            emit business_access_lost(business);
            return;
        }
        if (reply->error() != QNetworkReply::NoError || !data.object().value("invoices").isArray() ||
            data.object().value("BusinessID").toString() != business) {
            emit invoice_history_failed(data.object().value("error").toString("Could not load invoices."));
            return;
        }
        if (!sort.isEmpty() && data.object().value("sort").toString() != sort) {
            emit invoice_history_failed("The server does not support this invoice sort yet.");
            return;
        }
        emit invoices_received(data);
    });
}

void ApiClient::get_saved_invoice(const QString& id) {
    const auto business = current_business_id_;
    const auto generation = ++detail_generation_;
    if (business.isEmpty() || id.isEmpty()) {
        emit saved_invoice_failed(id, "Select an invoice for the current business.");
        return;
    }
    if (offline_) {
        if (!check_demo()) return;
        try {
            auto record = offline_session_.saved_invoice(business, id);
            auto customer = record.value("Client").toObject();
            // Extra recipients are local address-book data, never part of a demo PDF request.
            QJsonArray contacts;
            for (const auto& value : offline_session_.clients) {
                const auto row = value.toObject();
                if (row.value("BusinessID").toString() != business || row.value("_id") != customer.value("_id"))
                    continue;
                const auto details = row.value("CustomerDetails").toObject();
                const auto email = row.value("Email").toString().trimmed();
                auto name = row.value("ContactName").toString().trimmed();
                if (name.isEmpty())
                    name = (details.value("FirstName").toString() + " " + details.value("LastName").toString()).trimmed();
                if (customer.value("Name").toString().trimmed().isEmpty()) customer["Name"] = row.value("Name");
                if (customer.value("Email").toString().trimmed().isEmpty()) customer["Email"] = email;
                if (customer.value("ContactName").toString().trimmed().isEmpty()) customer["ContactName"] = name;
                if (!email.isEmpty() && email.compare(customer.value("Email").toString().trimmed(), Qt::CaseInsensitive) != 0)
                    contacts.append(QJsonObject{{"FirstName", name.isEmpty() ? row.value("Name").toString() : name},
                                                {"LastName", ""}, {"Email", email}, {"Primary", true}});
                for (const auto& entry : details.value("Contacts").toArray()) {
                    if (!entry.isObject()) continue;
                    const auto contact = entry.toObject();
                    contacts.append(QJsonObject{{"FirstName", contact.value("FirstName").toString()},
                        {"LastName", contact.value("LastName").toString()}, {"Email", contact.value("Email").toString()}});
                }
                break;
            }
            customer["CustomerDetails"] = QJsonObject{{"Contacts", contacts}};
            record["Client"] = customer;
            emit saved_invoice_received(record);
        } catch (const std::exception& e) {
            emit saved_invoice_failed(id, QString::fromUtf8(e.what()));
        }
        return;
    }
    auto url = baseUrl_;
    url.setPath("/invoices/details");
    url.setQuery(QUrlQuery{{"BusinessID", business}, {"InvoiceID", id}});
    auto* reply = networkManager_->get(make_request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, business, id, generation] {
        reply->deleteLater();
        if (generation != detail_generation_ || business != current_business_id_) return;
        const auto record = QJsonDocument::fromJson(reply->readAll()).object();
        const auto client = record.value("Client").toObject();
        if (reply->error() != QNetworkReply::NoError || record.value("BusinessID").toString() != business ||
            record.value("_id").toString() != id || record.value("Business").toObject().value("_id").toString() != business ||
            client.value("_id").toString().isEmpty() || (client.contains("BusinessID") && client["BusinessID"] != business) ||
            (record.contains("ClientID") && record["ClientID"] != client["_id"])) {
            emit saved_invoice_failed(id, "Could not load this invoice for the selected business. Go back and refresh your invoices.");
            return;
        }
        emit saved_invoice_received(record);
    });
}

void ApiClient::get_overdue() {
    const auto generation = ++overdue_generation_;
    if (current_business_id_.isEmpty()) return;
    const auto today = QDate::currentDate();
    if (offline_) {
        if (!check_demo()) return;
        QJsonArray records;
        for (const auto& value : offline_session_.invoices) {
            const auto row = value.toObject();
            const auto due = QDate::fromString(row.value("DateDue").toString(), Qt::ISODate);
            if (row.value("BusinessID").toString() == current_business_id_ && row.value("Paid") == QJsonValue(false)
                && due.isValid() && due < today)
                records.append(Domain::Invoices::summary(row));
        }
        emit overdue_received(records);
        return;
    }
    overdue_page(today, {}, generation);
}

// The inbox has its own pagination and request lifetime, independent of the visible history page.
void ApiClient::overdue_page(const QDate& before, QJsonArray rows, quint64 generation) {
    const auto business = current_business_id_;
    auto url = baseUrl_;
    url.setPath("/invoices/list");
    url.setQuery(QUrlQuery{{"BusinessID", business}, {"format", "overdue"},
                           {"before", before.toString(Qt::ISODate)}, {"offset", QString::number(rows.size())}});
    auto* reply = networkManager_->get(make_request(url));
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, business, generation, before, rows = std::move(rows)]() mutable {
        reply->deleteLater();
        if (generation != overdue_generation_ || business != current_business_id_) return;
        const auto page = QJsonDocument::fromJson(reply->readAll()).object();
        const auto batch = page.value("invoices").toArray();
        const bool more = page.value("has_more").toBool();
        if (reply->error() != QNetworkReply::NoError || page.value("BusinessID").toString() != business ||
            page.value("format").toString() != "overdue" || page.value("offset").toInt(-1) != rows.size() ||
            !page.value("invoices").isArray() || !page.value("has_more").isBool() || (more && batch.isEmpty())) {
            emit overdue_failed("Could not refresh overdue invoices. Reopen the inbox to retry.");
            return;
        }
        for (const auto& value : batch) {
            const auto row = value.toObject();
            const auto due = QDate::fromString(row.value("DateDue").toString(), Qt::ISODate);
            if (row.value("BusinessID").toString() != business || row.value("_id").toString().isEmpty() ||
                row.value("Paid") != QJsonValue(false) || !due.isValid() || due >= before) {
                emit overdue_failed("The overdue invoice list could not be verified.");
                return;
            }
            rows.append(row);
        }
        if (more) overdue_page(before, std::move(rows), generation);
        else emit overdue_received(rows);
    });
}

void ApiClient::set_invoice_paid(const QString& id, bool paid) {
    const auto business = current_business_id_;
    if (offline_) {
        if (!check_demo()) return;
        try {
            offline_session_.set_invoice_paid(business, id, paid);
            emit invoice_payment_updated(id, paid);
        } catch (const std::exception& error) {
            emit invoice_payment_failed(QString::fromUtf8(error.what()), id);
        }
        return;
    }
    QUrl url = baseUrl_;
    url.setPath("/invoices/payment");
    const auto session = session_generation_;
    auto* reply =
        networkManager_->post(make_request(url),
                              QJsonDocument(QJsonObject{{"BusinessID", business}, {"InvoiceID", id}, {"Paid", paid}})
                                  .toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, business, session, id, paid]() {
        reply->deleteLater();
        if (business != current_business_id_ || session != session_generation_)
            return;
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError || !data.value("ok").toBool()) {
            emit invoice_payment_failed(data.value("error").toString("Could not update payment status."), id);
            return;
        }
        emit invoice_payment_updated(id, paid);
    });
}

void ApiClient::export_saved_invoice(const QString& id, const QString& path) {
    if (invoice_export_busy_) {
        emit invoice_export_failed("An invoice PDF is already being generated.", id);
        return;
    }
    if (!invoice_export_deadline_.hasExpired()) {
        emit invoice_export_wait(static_cast<int>((invoice_export_deadline_.remainingTime() + 999) / 1000));
        emit invoice_export_failed("Please wait before generating another invoice PDF.", id);
        return;
    }
    if (path.isEmpty() || !QFileInfo(path).dir().exists()) {
        emit invoice_export_failed("Choose an existing output folder.", id);
        return;
    }
    const auto save = [this, path, id](const QByteArray& data) {
        QSaveFile file(path);
        if (!data.startsWith("%PDF-") || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size() ||
            !file.commit()) {
            emit invoice_export_failed("Could not save the PDF. Check the output folder and try again.", id);
            return;
        }
        emit invoice_exported(path, id);
    };
    invoice_export_deadline_ = QDeadlineTimer(10000);
    emit invoice_export_wait(10);
    if (offline_) {
        if (!check_demo()) return;
        try {
            request_demo_pdf(offline_session_.saved_invoice(current_business_id_, id), save,
                             [this, id](const QString& error) { emit invoice_export_failed(error, id); });
        } catch (const std::exception& error) {
            emit invoice_export_failed(QString::fromUtf8(error.what()), id);
        }
        return;
    }
    const auto business = current_business_id_;
    const auto session = session_generation_;
    QUrl url = baseUrl_;
    url.setPath("/invoices/pdf");
    url.setQuery(QUrlQuery{{"BusinessID", business}, {"InvoiceID", id}});
    auto request = make_request(url);
    request.setRawHeader("Accept", "application/pdf");
    invoice_export_busy_ = true;
    auto* reply = networkManager_->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, business, session, save, id]() {
        reply->deleteLater();
        invoice_export_busy_ = false;
        if (business != current_business_id_ || session != session_generation_)
            return;
        const auto data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429) {
                const auto wait = qBound(1, reply->rawHeader("Retry-After").toInt(), 3600);
                invoice_export_deadline_ = QDeadlineTimer(wait * 1000);
                emit invoice_export_wait(wait);
            }
            emit invoice_export_failed(
                QJsonDocument::fromJson(data).object().value("error").toString("Could not regenerate the invoice."), id);
            return;
        }
        if (!reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("application/pdf")) {
            emit invoice_export_failed("The backend did not return a PDF.", id);
            return;
        }
        save(data);
    });
}

void ApiClient::get_business_items(bool refresh) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.get_business_items");
    if (offline_) {
        if (!check_demo()) return;
        emit business_items_received(QJsonDocument(offline_session_.items(current_business_id_)));
        return;
    }
    if (current_business_id_.isEmpty()) {
        emit business_items_failed("Choose a business on the home page first.");
        return;
    }
    if (refresh)
        invalidate_business_items();
    // Cache only the active business in memory for five minutes. Switching
    // businesses, signing out, or saving records discards the snapshot.
    if (!business_items_cache_.isNull() && business_items_age_.isValid() && business_items_age_.elapsed() < 300000) {
        qCDebug(Infrastructure::Logging::http) << "event=business_cache.hit age_ms=" << business_items_age_.elapsed();
        emit business_items_received(business_items_cache_);
        return;
    }
    if (business_items_reply_) {
        qCDebug(Infrastructure::Logging::http) << "event=business_cache.request_coalesced";
        return;
    }
    const auto business_id = current_business_id_;
    const auto generation = business_items_generation_;
    QUrl url = baseUrl_;
    url.setPath("/business/items");
    QUrlQuery query;
    query.addQueryItem("BusinessID", business_id);
    url.setQuery(query);
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    auto* reply = networkManager_->get(request);
    Infrastructure::Logging::traceReply(reply);
    business_items_reply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, business_id, generation]() {
        Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
        reply->deleteLater();
        // An old request must never repopulate a new business or account.
        if (generation != business_items_generation_ || business_id != current_business_id_) {
            qCDebug(Infrastructure::Logging::http) << "event=client.response.discarded reason=stale_generation";
            return;
        }
        business_items_reply_ = nullptr;
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 403 &&
            current_business_.value("AccessRole").toString() == "member") {
            business_selected({});
            emit business_access_lost(business_id);
            return;
        }
        QJsonParseError error{};
        const auto data = QJsonDocument::fromJson(reply->readAll(), &error);
        if (reply->error() != QNetworkReply::NoError) {
            emit business_items_failed(data.object().value("error").toString(reply->errorString()));
            return;
        }
        const auto object = data.object();
        if (error.error != QJsonParseError::NoError || !data.isObject() ||
            object.value("BusinessID").toString() != business_id || !object.value("businesses").isArray() ||
            !object.value("clients").isArray() || !object.value("stocks").isArray()) {
            emit business_items_failed("The server returned invalid business records.");
            return;
        }
        qCDebug(Infrastructure::Logging::http)
            << "event=business_cache.updated businesses=" << object.value("businesses").toArray().size()
            << "clients=" << object.value("clients").toArray().size()
            << "stocks=" << object.value("stocks").toArray().size();
        business_items_cache_ = data;
        business_items_age_.start();
        emit business_items_received(data);
    });
}

void Infrastructure::Http::ApiClient::get_business_list() {
    emit business_list_loading();
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.get_business_list");
    if (offline_) {
        if (!check_demo()) return;
        emit business_list_received(QJsonDocument(offline_session_.businesses));
        return;
    }
    const auto session = session_generation_;
    QUrl url = baseUrl_;
    url.setPath("/business/list");
    auto request = make_request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    try {
        auto reply = networkManager_->get(request);
        Infrastructure::Logging::traceReply(reply);
        // Drain chunks as they arrive rather than retaining a large logo-bearing
        // response inside the network reply until finished().
        auto data = std::make_shared<QByteArray>();
        reply->setReadBufferSize(64 * 1024);
        connect(reply, &QNetworkReply::readyRead, this, [reply, data]() {
            data->append(reply->readAll());
        });
        auto lastReported = std::make_shared<qint64>(-1);
        connect(reply, &QNetworkReply::downloadProgress, this, [reply, lastReported](qint64 received, qint64 total) {
            if (*lastReported < 0 || received - *lastReported >= 256 * 1024 || received == total) {
                Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
                qCDebug(Infrastructure::Logging::http) << "event=business_list.progress received=" << received << "total=" << total;
                *lastReported = received;
            }
        });
        // Bound the whole load, including a connection that stops completing
        // replies without triggering Qt's inactivity timeout.
        auto* deadline = new QTimer(reply);
        deadline->setObjectName("business_list_deadline");
        deadline->setSingleShot(true);
        connect(deadline, &QTimer::timeout, reply, [reply, data]() {
            Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
            qCWarning(Infrastructure::Logging::http) << "event=business_list.deadline received=" << data->size()
                << "buffered=" << reply->bytesAvailable()
                << "content_length=" << reply->header(QNetworkRequest::ContentLengthHeader).toLongLong()
                << "http2=" << reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool();
            reply->setProperty("business_list_timed_out", true);
            reply->abort();
        });
        deadline->start(45000);
        connect(reply, &QNetworkReply::finished, this, [=]() {
            deadline->stop();
            Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
            if (reply->error() == QNetworkReply::NoError && session == session_generation_) {
                data->append(reply->readAll());
                QJsonParseError error;
                const auto jsonResponse = QJsonDocument::fromJson(*data, &error);
                if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
                    error.error != QJsonParseError::NoError || !jsonResponse.isObject()) {
                    emit business_list_failed("The server returned an invalid business list. Please retry.");
                } else {
                    qCDebug(Infrastructure::Logging::http) << "event=business_list.loaded count=" << jsonResponse.object().size();
                    emit business_list_received(jsonResponse);
                }
            } else if (session == session_generation_) {
                emit business_list_failed(reply->property("business_list_timed_out").toBool()
                    ? "The request timed out. Check your connection and retry." : reply->errorString());
            }
            reply->deleteLater(); // Clean up the reply object
        });
    } catch (const std::exception& e) {
        qCWarning(Infrastructure::Logging::http) << "event=business_list.request.exception";
        emit business_list_failed("Could not request your businesses. Please retry.");
    }
}

void Infrastructure::Http::ApiClient::do_signup(const QJsonDocument& details) {
    if (offline_) { emit signup_failed("Exit offline mode to create an account."); return; }
    auto url = baseUrl_; url.setPath("/auth/signup");
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const auto generation = session_generation_;
    const auto email = details.object().value("email").toString().trimmed().toLower();
    auto* reply = networkManager_->post(request, details.toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, email, generation]() {
        reply->deleteLater();
        if (generation != session_generation_) return;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (response.value("verificationRequired").toBool()) emit verification_required(email);
        if (reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) {
            if (response.value("verificationRequired").toBool()) emit verification_code_sent();
            else emit signup_succeeded(); // Compatibility with an older backend.
        } else emit signup_failed(response.value("error").toString("Could not create your account. Please try again."));
    });
}

void ApiClient::verify_email(const QString& email, const QString& code) {
    verification_request("/auth/verify-email", {{"email", email}, {"code", code}}, false);
}
void ApiClient::resend_verification(const QString& email) {
    verification_request("/auth/resend-verification", {{"email", email}}, true);
}
void ApiClient::verification_request(const QString& path, const QJsonObject& payload, bool resend) {
    if (offline_) { emit verification_failed("Exit offline mode to verify your email."); return; }
    auto url = baseUrl_; url.setPath(path);
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const auto generation = session_generation_;
    auto* reply = networkManager_->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, resend]() {
        reply->deleteLater();
        if (generation != session_generation_) return;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) {
            if (resend) emit verification_code_sent(); else emit verification_succeeded();
        } else emit verification_failed(response.value("error").toString("Could not verify your email. Please try again."));
    });
}

void Infrastructure::Http::ApiClient::get_stock_list() {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.get_stock_list");
    if (offline_) {
        if (!check_demo()) return;
        emit stock_list_received(QJsonDocument(offline_session_.items(current_business_id_).value("stocks").toArray()));
        return;
    }
    if (current_business_id_.isEmpty()) {
        emit stock_list_received(QJsonDocument(QJsonArray{}));
        return;
    }
    const auto business_id = current_business_id_;
    QUrl url = baseUrl_;
    url.setPath("/stock/list");
    QUrlQuery query;
    query.addQueryItem("BusinessID", business_id);
    url.setQuery(query);
    auto request = make_request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    try {
        auto reply = networkManager_->get(request);
        Infrastructure::Logging::traceReply(reply);
        connect(reply, &QNetworkReply::finished, this, [=]() {
            Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
            if (reply->error() == QNetworkReply::NoError && current_business_id_ == business_id) {
                const auto data = reply->readAll();
                emit stock_list_received(QJsonDocument::fromJson(data));
            } else {
                qCWarning(Infrastructure::Logging::http) << "event=client.response.ignored_or_failed";
            }
            reply->deleteLater();
        });
    } catch (const std::exception& e) {
        qCWarning(Infrastructure::Logging::http) << "event=stock_list.request.exception";
    }
}

void Infrastructure::Http::ApiClient::business_selected(const QJsonObject& biz) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.business_selected");
    if (offline_ && (!check_demo() || (!biz.value("_id").toString().isEmpty() &&
        !offline_session_.businesses.contains(biz.value("_id").toString())))) return;
    current_business_ = biz;
    const auto id = biz.value("_id").toString();
    if (id != current_business_id_) {
        ++detail_generation_;
        ++overdue_generation_;
        ++invoice_list_generation_;
        ++invoice_generation_;
        ++business_access_generation_;
        invoice_directory_.clear();
        invoice_filename_.clear();
        qCDebug(Infrastructure::Logging::http) << "event=business.changed invoice_reset=true";
        current_business_id_ = id;
        if (offline_)
            offline_session_.clear_invoice();
        invalidate_business_items();
    }
}

void Infrastructure::Http::ApiClient::reset_invoice() {
    ++invoice_generation_;
    invoice_directory_.clear();
    invoice_filename_.clear();
    offline_session_.clear_invoice();
}

void Infrastructure::Http::ApiClient::invoice_details(const QJsonDocument& invoice) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.invoice_details");
    const auto generation = ++invoice_generation_;
    invoice_review_id_.clear();
    invoice_directory_.clear();
    invoice_filename_.clear();
    if (offline_) {
        if (!check_demo()) return;
        try {
            offline_session_.begin_invoice(invoice.object(), current_business_id_);
            emit invoice_number_assigned(offline_session_.invoice_number());
            emit invoice_started();
        } catch (const std::exception& error) {
            emit invoice_failed(QString::fromUtf8(error.what()));
        }
        return;
    }
    if (current_business_id_.isEmpty()) {
        emit invoice_failed("Choose a business on the dashboard first.");
        return;
    }
    auto payload = invoice.object();
    if (payload.value("ClientID").toString().isEmpty()) {
        emit invoice_failed("Choose a client for this invoice first.");
        return;
    }
    payload["BusinessID"] = current_business_id_;
    const auto directory = payload.take("file_dir").toString();
    const auto filename = payload.take("file_name").toString();
    if (!filename.isEmpty()) {
        const auto error = Domain::Invoices::filename_error(filename);
        if (!error.isEmpty()) {
            emit invoice_failed(error);
            return;
        }
    }
    const auto business = current_business_;
    if (business.value("CurrencyPricing").toBool() && business.value("BaseCurrency").toString().isEmpty()) {
        emit invoice_failed("Choose the currency of your existing catalog prices in Business invoice settings, then start the invoice again.");
        return;
    }
    QUrl url = baseUrl_;
    url.setPath("/invoices/invoice_start");
    auto request = make_request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    try {
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        try {
            auto reply = networkManager_->post(request, QJsonDocument(payload).toJson());
            Infrastructure::Logging::traceReply(reply);
            connect(reply, &QNetworkReply::finished, this, [=]() {
                Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
                reply->deleteLater();
                if (generation != invoice_generation_) {
                    qCDebug(Infrastructure::Logging::http) << "event=client.response.discarded reason=stale_generation";
                    return;
                }
                if (reply->error() == QNetworkReply::NoError) {
                    invoice_directory_ = directory;
                    const auto assigned =
                        QJsonDocument::fromJson(reply->readAll()).object().value("invoice_number").toString();
                    invoice_filename_ =
                        filename.trimmed().isEmpty()
                            ? Domain::Invoices::invoice_filename(business.value("InvoiceFilenameTemplate").toString(),
                                                                 business.value("BusinessName").toString(),
                                                                 assigned,
                                                                 business.value("InvoicePrefix").toString("INV-"))
                            : filename;
                    emit invoice_number_assigned(assigned);
                    emit invoice_started();
                } else {
                    const auto response = QJsonDocument::fromJson(reply->readAll());
                    emit invoice_failed(response.object().value("error").toString(reply->errorString()));
                }
            });
        } catch (const std::exception& e) {
            qCWarning(Infrastructure::Logging::http) << "event=invoice.request.exception";
        }
    } catch (const std::exception& e) {
        qCWarning(Infrastructure::Logging::http) << "event=invoice.request.exception";
    }
}

void Infrastructure::Http::ApiClient::preview_invoice(const QJsonArray& items, const QJsonObject& adjustment) {
    invoice_review_id_.clear();
    const auto generation = invoice_generation_;
    auto url = baseUrl_;
    url.setPath("/invoices/preview");
    auto request = make_request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setTransferTimeout(10000);
    auto* reply = networkManager_->post(request, QJsonDocument(QJsonObject{{"items", items}, {"adjustment", adjustment}}).toJson());
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        reply->deleteLater();
        if (generation != invoice_generation_) return;
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() != QNetworkReply::NoError || result.value("ReviewID").toString().isEmpty()) {
            emit pdf_failed(result.value("error").toString("Invoice review is unavailable. Retry before issuing."));
            return;
        }
        invoice_review_id_ = result.value("ReviewID").toString();
        emit invoice_reviewed(result);
    });
}

void Infrastructure::Http::ApiClient::stock_list(const QJsonDocument& stock) {
    finish_stock_list(stock, "reject");
}

void Infrastructure::Http::ApiClient::finish_stock_list(const QJsonDocument& stock, const QString& shortage_policy) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.stock_list");
    if (!stock.isArray() || !Domain::Stock::valid_shortage_policy(shortage_policy)) {
        emit pdf_failed("Invalid invoice item list or stock shortage choice.");
        return;
    }
    if (offline_) {
        if (!check_demo()) return;
        try {
            auto staged = offline_session_;
            const auto revision = staged.revision();
            const auto generation = invoice_generation_;
            const auto path = staged.complete_invoice(stock.array(), shortage_policy);
            const auto record = staged.completed_invoice();
            request_demo_pdf(record,
                [this, staged, revision, generation, path](const QByteArray& data) {
                    if (generation != invoice_generation_) return;
                    if (offline_session_.revision() != revision) {
                        emit pdf_failed("Demo records changed during export. Please try again.");
                        return;
                    }
                    QSaveFile file(path);
                    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                        emit pdf_failed("Could not save the PDF. Check the output folder and try again.");
                        return;
                    }
                    offline_session_ = staged;
                    invalidate_business_items();
                    emit pdf_generated(path);
                }, [this, generation](const QString& error) {
                    if (generation == invoice_generation_) emit pdf_failed(error);
                });
        } catch (const Domain::Stock::StockShortage& error) {
            emit stock_shortage(error.items);
        } catch (const std::exception& error) {
            emit pdf_failed(QString::fromUtf8(error.what()));
        }
        return;
    }
    qCDebug(Infrastructure::Logging::pdf) << "event=pdf.download.requested item_count=" << stock.array().size();
    auto filename = invoice_filename_;
    const auto filename_error = Domain::Invoices::filename_error(filename);
    if (!filename_error.isEmpty()) {
        qCWarning(Infrastructure::Logging::pdf) << "event=pdf.export.rejected reason=invalid_filename";
        emit pdf_failed(filename_error);
        return;
    }
    if (invoice_directory_.isEmpty() || !QFileInfo(invoice_directory_).isDir() ||
        !QFileInfo(invoice_directory_).isWritable()) {
        qCWarning(Infrastructure::Logging::pdf) << "event=pdf.export.rejected reason=unwritable_directory";
        emit pdf_failed("The PDF folder is unavailable. Choose an existing, writable folder in the invoice details.");
        return;
    }
    filename.replace(' ', '_');
    if (!filename.endsWith(".pdf", Qt::CaseInsensitive))
        filename += ".pdf";
    const auto path = QDir(invoice_directory_).filePath(filename);
    const auto generation = invoice_generation_;
    QUrl url = baseUrl_;
    url.setPath("/invoices/stock-list");
    auto request = make_request(url);
    request.setRawHeader("Accept", "application/pdf");
    const auto payload =
        shortage_policy == "reject" && invoice_review_id_.isEmpty()
            ? stock
            : QJsonDocument(QJsonObject{{"items", stock.array()}, {"ReviewID", invoice_review_id_}, {"stockShortagePolicy", shortage_policy}});
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto* reply = networkManager_->post(request, payload.toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, path, generation]() {
        Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
        reply->deleteLater();
        if (generation != invoice_generation_) {
            qCDebug(Infrastructure::Logging::http) << "event=client.response.discarded reason=stale_generation";
            return;
        }
        const auto data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            const auto response = QJsonDocument::fromJson(data).object();
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 409 &&
                response.value("code").toString() == "stock_shortage" && !response.value("items").toArray().isEmpty()) {
                emit stock_shortage(response.value("items").toArray());
                return;
            }
            const auto error = response.value("error").toString();
            emit pdf_failed(error.isEmpty() ? "Could not download the PDF: " + reply->errorString() : error);
            return;
        }
        if (!reply->header(QNetworkRequest::ContentTypeHeader).toString().startsWith("application/pdf") ||
            !data.startsWith("%PDF-")) {
            qCWarning(Infrastructure::Logging::pdf) << "event=pdf.download.invalid_content";
            emit pdf_failed("The backend did not return a PDF. Please update the backend and try again.");
            return;
        }
        // Commit atomically so a failed download or disk write cannot replace an existing PDF.
        qCDebug(Infrastructure::Logging::pdf) << "event=pdf.local_write.started bytes=" << data.size();
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
            qCWarning(Infrastructure::Logging::pdf)
                << "event=pdf.local_write.failed code=" << static_cast<int>(file.error());
            emit pdf_failed("Could not save PDF to " + path + ": " + file.errorString());
            return;
        }
        qCDebug(Infrastructure::Logging::pdf) << "event=pdf.local_write.completed bytes=" << data.size();
        invalidate_business_items();
        emit pdf_generated(path);
    });
}
void Infrastructure::Http::ApiClient::save_resource(const QString& resource, const QJsonDocument& data) {
    post_resource(resource, data);
}

void ApiClient::save_invoice_stock(const QJsonDocument& item, quint64 request_id) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.save_invoice_stock");
    auto data = item.object();
    // Invoice quantity and inventory on hand have different meanings.
    data["Quantity"] = data.value("StockOnHand");
    data.remove("StockOnHand");
    data.remove("Notes");
    post_resource("stock", QJsonDocument(data), item, request_id);
}

void ApiClient::post_resource(const QString& resource,
                              const QJsonDocument& data,
                              const QJsonDocument& invoice_item,
                              quint64 request_id) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.post_resource");
    if (offline_) {
        if (!check_demo()) return;
        try {
            const auto id = offline_session_.save(resource, data.object(), current_business_id_);
            if (resource == "business")
                emit business_created(id);
            emit resource_saved(resource);
            if (!invoice_item.isNull()) {
                auto saved = invoice_item.object();
                saved["_id"] = id;
                emit invoice_stock_saved(QJsonDocument(saved), request_id);
            }
        } catch (const std::exception& error) {
            if (invoice_item.isNull())
                emit resource_save_failed(QString::fromUtf8(error.what()));
            else
                emit invoice_stock_save_failed(QString::fromUtf8(error.what()), request_id);
        }
        return;
    }
    qCDebug(Infrastructure::Logging::http) << "event=resource.save.requested resource=" << resource;
    const auto business_id = current_business_id_;
    const auto session = session_generation_;
    QJsonObject payload = data.object();
    if (resource == "client" || resource == "stock") {
        if (current_business_id_.isEmpty()) {
            if (invoice_item.isNull())
                emit resource_save_failed("Choose a business on the dashboard first.");
            else
                emit invoice_stock_save_failed("Choose a business on the dashboard first.", request_id);
            return;
        }
        payload["BusinessID"] = current_business_id_;
    }
    QUrl url = baseUrl_;
    url.setPath("/data/" + resource);
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto* reply = networkManager_->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply,
            &QNetworkReply::finished,
            this,
            [this, reply, resource, business_id, session, invoice_item, request_id]() {
                Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
                reply->deleteLater();
                if (session != session_generation_) {
                    qCDebug(Infrastructure::Logging::http) << "event=client.response.discarded reason=stale_generation";
                    return;
                }
                const auto body = reply->readAll();
                if (reply->error() == QNetworkReply::NoError) {
                    if (business_id == current_business_id_)
                        invalidate_business_items();
                    if (resource == "business")
                        emit business_created(QJsonDocument::fromJson(body).object().value("_id").toString());
                    emit resource_saved(resource);
                    if (!invoice_item.isNull() && business_id == current_business_id_) {
                        auto saved = invoice_item.object();
                        saved["_id"] = QJsonDocument::fromJson(body).object().value("_id");
                        emit invoice_stock_saved(QJsonDocument(saved), request_id);
                    }
                } else {
                    QJsonParseError error{};
                    const auto response = QJsonDocument::fromJson(body, &error);
                    const auto message = response.object().value("error").toString(reply->errorString());
                    if (invoice_item.isNull())
                        emit resource_save_failed(message);
                    else if (business_id == current_business_id_)
                        emit invoice_stock_save_failed(message, request_id);
                }
            });
}
QString ApiClient::remember_store_key() const {
    // Isolate credentials for different hosted or local backends.
    auto origin = baseUrl_;
    origin.setPath(QString{}); origin.setFragment(QString{}); origin.setQuery(QString{});
    return QString::fromLatin1(QCryptographicHash::hash(origin.toEncoded(), QCryptographicHash::Sha256).toHex());
}

void ApiClient::watch_remembered_expiry() {
    if (!remembered_expiry_.isValid()) return;
    const auto remaining = QDateTime::currentDateTimeUtc().msecsTo(remembered_expiry_);
    if (remaining <= 0) {
        clear_session();
        emit remembered_session_expired();
        return;
    }
    // Recheck after clock changes and avoid QTimer's signed-millisecond limit.
    remembered_timer_->start(static_cast<int>(std::min<qint64>(remaining, 60000)));
}

void ApiClient::revoke_token(const QByteArray& credential) {
    if (credential.isEmpty()) return;
    auto url = baseUrl_; url.setPath("/auth/logout");
    auto request = make_request(url);
    request.setRawHeader("Authorization", "Bearer " + credential);
    auto* reply = networkManager_->post(request, QByteArray("{}"));
    reply->setProperty("invokeRevokingSession", true);
    connect(reply, &QNetworkReply::finished, this, [this, reply, remembered = remembered_token_valid(credential)] {
        reply->deleteLater();
        if (remembered && reply->error() != QNetworkReply::NoError)
            emit remember_me_notice(tr("This device is signed out, but the server could not confirm revocation of the remembered sign-in."));
    });
}

void ApiClient::clear_remembered_storage() {
    const auto key = remember_store_key();
    QSettings settings;
    // The marker is not a credential. Clear before deleting so a failed
    // keychain deletion or a late write cannot turn into another auto-login.
    const auto marker = settings.value("remember/" + key).toString();
    if (marker.isEmpty()) return;
    settings.remove("remember/" + key);
    settings.sync();
    auto* job = new QKeychain::DeletePasswordJob(remember_service, this);
    job->setKey(key + marker);
    job->setInsecureFallback(false);
    job->start();
}

void ApiClient::write_remembered_session(const QByteArray& credential, const QDateTime& expiry) {
    const auto key = remember_store_key();
    const auto marker = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto generation = session_generation_;
    auto* job = new QKeychain::WritePasswordJob(remember_service, this);
    job->setKey(key + marker);
    job->setInsecureFallback(false);
    job->setBinaryData(QJsonDocument(QJsonObject{{"marker", marker}, {"token", QString::fromLatin1(credential)},
        {"rememberUntil", expiry.toString(Qt::ISODateWithMs)}}).toJson(QJsonDocument::Compact));
    connect(job, &QKeychain::Job::finished, this, [this, job, credential, expiry, key, marker, generation](QKeychain::Job*) {
        if (generation != session_generation_) {
            if (job->error() == QKeychain::NoError) {
                auto* discard = new QKeychain::DeletePasswordJob(remember_service, this);
                discard->setKey(key + marker);
                discard->setInsecureFallback(false);
                discard->start();
            }
            revoke_token(credential);
            return;
        }
        if (job->error() != QKeychain::NoError || QDateTime::currentDateTimeUtc() >= expiry) {
            revoke_token(credential);
            emit remember_me_notice(tr("Signed in for this session. Remember Me could not use your device's secure storage."));
            return;
        }
        QSettings settings;
        settings.setValue("remember/" + key, marker);
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            clear_remembered_storage();
            revoke_token(credential);
            emit remember_me_notice(tr("Signed in for this session. Remember Me could not save your sign-in."));
            return;
        }
        remembered_token_ = credential;
        remembered_expiry_ = expiry;
        watch_remembered_expiry();
    });
    job->start();
}

void ApiClient::restore_remembered_session() {
    if (offline_ || loginInProgress_ || restoring_ || !session_token_.isEmpty()) return;
    const auto key = remember_store_key();
    const auto marker = QSettings().value("remember/" + key).toString();
    if (marker.isEmpty()) return;
    restoring_ = true;
    const auto generation = session_generation_;
    auto* read = new QKeychain::ReadPasswordJob(remember_service, this);
    read->setKey(key + marker);
    read->setInsecureFallback(false);
    connect(read, &QKeychain::Job::finished, this, [this, read, marker, generation](QKeychain::Job*) {
        if (generation != session_generation_) return;
        if (read->error() != QKeychain::NoError) {
            if (read->error() == QKeychain::EntryNotFound) clear_remembered_storage();
            restoring_ = false;
            return; // A locked/unavailable keychain is not a revoked login.
        }
        const auto saved = QJsonDocument::fromJson(read->binaryData()).object();
        const auto token = saved.value("token").toString().toLatin1();
        const auto expiry = remember_date(saved);
        if (saved.value("marker").toString() != marker || !remembered_token_valid(token) || !expiry.isValid() ||
            expiry <= QDateTime::currentDateTimeUtc()) {
            clear_remembered_storage();
            restoring_ = false;
            return;
        }
        // Also retain it for explicit local sign-out/cancellation while the request is in flight.
        remembered_token_ = token;
        auto url = baseUrl_; url.setPath("/auth/resume");
        auto request = make_request(url);
        request.setTransferTimeout(8000);
        request.setRawHeader("Authorization", "Bearer " + token);
        auto* reply = networkManager_->post(request, QByteArray("{}"));
        connect(reply, &QNetworkReply::finished, this, [this, reply, expiry, generation] {
            reply->deleteLater();
            if (generation != session_generation_) return;
            restoring_ = false;
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 401) {
                clear_remembered_storage();
                remembered_token_.clear();
                return;
            }
            if (reply->error() != QNetworkReply::NoError) {
                emit remember_me_notice(tr("Could not restore your sign-in. You can sign in manually or reopen the app to retry."));
                return; // Keep the entry through a network or server outage.
            }
            const auto data = QJsonDocument::fromJson(reply->readAll()).object();
            const auto identity = data.value("user").toObject();
            const auto access = data.value("token").toString().toLatin1();
            if (!data.value("ok").toBool() || access.isEmpty() || identity.value("_id").toString().isEmpty() ||
                remember_date(data) != expiry || expiry <= QDateTime::currentDateTimeUtc()) {
                clear_remembered_storage();
                remembered_token_.clear();
                return;
            }
            remembered_expiry_ = expiry;
            watch_remembered_expiry();
            accept_authenticated_identity(access, identity);
        });
    });
    read->start();
}

void ApiClient::accept_authenticated_identity(const QByteArray& token, const QJsonObject& identity) {
    session_token_ = token;
    auto user = std::make_shared<User>(identity.value("email").toString().toStdString(), "");
    user->setMongoUserID(identity.value("_id").toString().toStdString());
    user->setFirstName(identity.value("firstName").toString().toStdString());
    user->setLastName(identity.value("lastName").toString().toStdString());
    if (account_manager_) account_manager_->set_authenticated_user(std::move(user));
    emit login_succeeded();
}

void Infrastructure::Http::ApiClient::do_login(const QString& email, const QString& password, bool remember) {
    Infrastructure::Logging::Operation operation(Infrastructure::Logging::http(), "ApiClient.do_login");
    if (offline_) {
        if (!check_demo()) return;
        emit login_failed("Exit offline mode to log in.");
        return;
    }
    if (loginInProgress_) {
        qCDebug(Infrastructure::Logging::auth) << "event=login.ignored reason=already_pending";
        return;
    }
    clear_session();
    loginInProgress_ = true;
    const auto session = session_generation_;

    QUrl url = baseUrl_;
    url.setPath("/auth/login");
    qCDebug(Infrastructure::Logging::http) << "Sending login request to";
    auto request = make_request(url);

    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setTransferTimeout(30000);

    QJsonObject json;
    json["email"] = email;
    json["password"] = password;
    json["remember"] = remember;
    if (remember) json["rememberVersion"] = 1;
    auto* reply = networkManager_->post(request, QJsonDocument(json).toJson());
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, email, session, remember]() {
        Infrastructure::Logging::RequestContext context(reply->request().rawHeader("X-Request-ID"));
        reply->deleteLater();
        if (session != session_generation_) return;
        loginInProgress_ = false;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError) {
            const auto token = response.value("token").toString().toLatin1();
            const auto identity = response.value("user").toObject();
            if (!response.value("ok").toBool() || token.isEmpty() || identity.value("_id").toString().isEmpty()) {
                emit login_failed("The server returned an invalid sign-in response. Please update the backend.");
                reply->deleteLater();
                return;
            }
            accept_authenticated_identity(token, identity);
            if (remember) {
                const auto credential = response.value("rememberToken").toString().toLatin1();
                const auto expiry = remember_date(response);
                if (remembered_token_valid(credential) && expiry.isValid() && expiry > QDateTime::currentDateTimeUtc())
                    write_remembered_session(credential, expiry);
                else emit remember_me_notice(tr("Signed in for this session. The server could not enable Remember Me."));
            }
        } else {
            if (response.value("code").toString() == "email_verification_required") {
                emit verification_required(email.trimmed().toLower());
                return;
            }
            auto message = response.value("error").toString();
            if (message.isEmpty()) {
                message = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 401
                              ? "Invalid email or password"
                              : reply->errorString();
            }
            const bool credentials_rejected =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 401 &&
                response.value("error").toString() == QStringLiteral("Invalid email or password");
            emit login_failed(message, credentials_rejected);
        }
    });
}

// Server listening at: "http://127.0.0.1:1234"
// Sending login reques "http://127.0.0.1:1234/auth/login"

void ApiClient::save_invoice_settings(const QJsonObject& settings) {
    if (!Domain::Invoices::valid_filename_setting(settings)) {
        emit invoice_settings_failed(
            "Enter a valid filename template of at most 200 characters using the available pills.");
        return;
    }
    if (!Domain::Business::valid_preferences(settings)) {
        emit invoice_settings_failed("Choose COD, 14 or 30 days and bank details of at most 120 characters per field.");
        return;
    }
    const auto business_id = settings.value("BusinessID").toString();
    const auto terms = settings.value("InvoiceTerms");
    if (!terms.isUndefined() && (!terms.isString() || terms.toString().size() > 4000)) {
        emit invoice_settings_failed("Terms and conditions must be text of at most 4,000 characters.");
        return;
    }
    if (offline_) {
        if (!check_demo()) return;
        if (!offline_session_.businesses.contains(business_id) || !settings.value("InvoicePrefix").isString() ||
            settings.value("InvoicePrefix").toString().size() > 40) {
            emit invoice_settings_failed("Choose a business and a prefix of at most 40 characters.");
            return;
        }
        auto business = offline_session_.businesses.value(business_id).toObject();
        business["InvoicePrefix"] = settings.value("InvoicePrefix");
        if (!terms.isUndefined())
            business["InvoiceTerms"] = terms;
        for (const auto* key : {"GSTRegistered",
                                "PaymentTerms",
                                "BankName",
                                "BankAccountName",
                                "BankBSB",
                                "BankAccountNumber",
                                "InvoiceFilenameTemplate"})
            if (settings.contains(key))
                business[key] = settings.value(key);
        offline_session_.businesses[business_id] = business;
        offline_session_.records_changed();
        emit invoice_settings_saved();
        get_business_list();
        return;
    }
    auto url = baseUrl_;
    url.setPath("/business/invoice-settings");
    const auto generation = session_generation_;
    auto* reply = networkManager_->post(make_request(url), QJsonDocument(settings).toJson());
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, business_id]() {
        reply->deleteLater();
        if (generation != session_generation_ || business_id != current_business_id_)
            return;
        if (reply->error() != QNetworkReply::NoError) {
            emit invoice_settings_failed(
                QJsonDocument::fromJson(reply->readAll()).object().value("error").toString(reply->errorString()));
            return;
        }
        invalidate_business_items();
        emit invoice_settings_saved();
        get_business_list();
    });
}

void Infrastructure::Http::ApiClient::update_record(const QString& resource, const QJsonObject& data, quint64 request_id) {
    const auto failed = [this, resource, request_id](const QString& message) {
        emit record_update_failed(message, request_id);
    };
    const auto business = current_business_id_;
    if (business.isEmpty() || data.value("BusinessID").toString() != business ||
        data.value("_id").toString().isEmpty()) {
        failed("Choose a record from the selected business.");
        return;
    }
    std::optional<Domain::Records::RecordUpdate> update;
    try {
        update.emplace(resource, data);
    } catch (const std::exception& error) {
        failed(QString::fromUtf8(error.what()));
        return;
    }
    if (resource == "business" && data.value("_id").toString() != business) {
        failed("Choose the selected business record."); return;
    }
    const auto saved = [this, resource, request_id, values = update->values()]() {
        invalidate_business_items();
        if (resource == "business") {
            for (auto it = values.begin(); it != values.end(); ++it) current_business_[it.key()] = it.value();
            current_business_["Address"] = current_business_.value("BusinessAddress");
        }
        emit record_updated(request_id);
        if (resource == "business") get_business_list();
    };
    if (offline_) {
        if (!check_demo()) return;
        try {
            offline_session_.update_record(business, *update);
            saved();
        } catch (const std::exception& error) {
            failed(QString::fromUtf8(error.what()));
        }
        return;
    }
    const auto session = session_generation_;
    auto url = baseUrl_;
    url.setPath("/" + resource + "/update");
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto* reply = networkManager_->post(request, QJsonDocument(data).toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [=, this]() {
        reply->deleteLater();
        if (session != session_generation_ || business != current_business_id_)
            return;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) {
            saved();
        } else
            failed(response.value("error").toString("Could not save record. Please try again."));
    });
}

void ApiClient::logout_all_sessions() {
    if (offline_ || session_token_.isEmpty()) {
        emit logout_all_sessions_failed(tr("Sign in to sign out on all devices."));
        return;
    }
    auto url = baseUrl_; url.setPath("/auth/logout-all");
    const auto session = session_generation_;
    auto* reply = networkManager_->post(make_request(url), QByteArray("{}"));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, session] {
        reply->deleteLater();
        if (session != session_generation_) return;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (status == 200 && reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) {
            clear_session_state(false); // The backend already revoked both credentials.
            emit all_sessions_logged_out();
        } else {
            const auto fallback = status == 404
                ? tr("This server does not support signing out on all devices yet.")
                : tr("Could not confirm sign-out on all devices. Please try again.");
            emit logout_all_sessions_failed(response.value("error").toString(fallback));
        }
    });
}

void ApiClient::change_password(const QString& current_password, const QString& new_password) {
    if (offline_ || session_token_.isEmpty()) { emit password_change_failed("Sign in to change your password."); return; }
    if (current_password.isEmpty() || current_password.toUtf8().size() > 72 || current_password.contains(QChar(0)) ||
        new_password.toUcs4().size() < 12 || new_password.toUtf8().size() > 72 || new_password.contains(QChar(0)) || new_password == current_password) {
        emit password_change_failed("Use a different new password of at least 12 characters and at most 72 UTF-8 bytes."); return;
    }
    auto url = baseUrl_; url.setPath("/auth/change-password");
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const auto session = session_generation_;
    auto* reply = networkManager_->post(request, QJsonDocument(QJsonObject{{"currentPassword", current_password}, {"newPassword", new_password}}).toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, session]() {
        reply->deleteLater();
        if (session != session_generation_) return;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) {
            clear_session();
            emit password_changed();
        } else emit password_change_failed(response.value("error").toString("Could not change password. Please try again."));
    });
}

void ApiClient::delete_record(const QString& resource, const QJsonObject& data, quint64 request_id) {
    const auto failed = [this, request_id](const QString& message) { emit record_delete_failed(message, request_id); };
    const auto business = current_business_id_;
    if ((resource != "client" && resource != "stock") || business.isEmpty() ||
        data.value("BusinessID").toString() != business || data.value("_id").toString().isEmpty()) {
        failed("Choose a customer or stock item from the selected business."); return;
    }
    const auto saved = [this, request_id]() {
        reset_invoice();
        invalidate_business_items();
        emit record_deleted(request_id);
    };
    if (offline_) {
        if (!check_demo()) return;
        try { offline_session_.delete_record(business, resource, data.value("_id").toString()); saved(); }
        catch (const std::exception& error) { failed(QString::fromUtf8(error.what())); }
        return;
    }
    const auto session = session_generation_;
    auto url = baseUrl_; url.setPath("/" + resource + "/delete");
    auto request = make_request(url);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    const QJsonObject identity{{"_id", data.value("_id")}, {"BusinessID", business}};
    auto* reply = networkManager_->post(request, QJsonDocument(identity).toJson(QJsonDocument::Compact));
    Infrastructure::Logging::traceReply(reply);
    connect(reply, &QNetworkReply::finished, this, [=, this]() {
        reply->deleteLater();
        if (session != session_generation_ || business != current_business_id_) return;
        const auto response = QJsonDocument::fromJson(reply->readAll()).object();
        if (reply->error() == QNetworkReply::NoError && response.value("ok").toBool()) saved();
        else failed(response.value("error").toString("Could not delete record. Please try again."));
    });
}
