#include "Infrastructure/Http/ApiClient.h"

#include <QJsonParseError>
#include <QRegularExpression>
#include <QUrlQuery>

using Infrastructure::Http::ApiClient;
using Action = Application::Business::BusinessAccessAction;

namespace {
bool is_id(const QString& id) {
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-fA-F]{24}$"));
    return pattern.match(id).hasMatch();
}

QString access_error(Action action, int status) {
    if (status == 401) return QObject::tr("Your sign-in expired. Sign in again and retry.");
    if (status == 403) return QObject::tr("This account cannot make that access change.");
    if (status == 404) return QObject::tr("This access action is not available or the invitation no longer exists.");
    if (status == 422 || status == 400) return QObject::tr("Check the invitation details and try again.");
    if (status == 429) return QObject::tr("Too many requests. Wait a moment and try again.");
    if (status == 409) return action == Action::Invite
        ? QObject::tr("A seat is not available or this email already has access. Refresh to check.")
        : QObject::tr("This invitation or access has changed. Refresh and try again.");
    return QObject::tr("Could not complete the access request. Try again.");
}
}

void ApiClient::request_business_access(Action action, const QString& business_id, const QString& value) {
    const bool manage = action == Action::ListAccess || action == Action::Invite || action == Action::Remove;
    if (offline_ || session_token_.isEmpty() ||
        (manage && (!is_id(business_id) || business_id != current_business_id_ ||
          current_business_.value("AccessRole").toString() != "owner"))) {
        emit business_access_finished(action, business_id, {}, tr("Sign in and choose a business you own."));
        return;
    }
    QUrl url = baseUrl_;
    QJsonObject data;
    switch (action) {
    case Action::ListAccess:
        url.setPath("/business/access");
        url.setQuery(QUrlQuery{{"BusinessID", business_id}});
        break;
    case Action::Invite:
        if (value.isEmpty() || value.size() > 254) {
            emit business_access_finished(action, business_id, {}, tr("Enter a valid email address."));
            return;
        }
        url.setPath("/business/access/invite");
        data = {{"BusinessID", business_id}, {"Email", value}};
        break;
    case Action::Remove:
        if (!is_id(value)) {
            emit business_access_finished(action, business_id, {}, tr("Select a person or invitation to remove."));
            return;
        }
        url.setPath("/business/access/remove");
        data = {{"BusinessID", business_id}, {"AccessID", value}};
        break;
    case Action::ListInvitations:
        url.setPath("/business/invitations");
        break;
    case Action::Accept:
        if (!is_id(value)) {
            emit business_access_finished(action, business_id, {}, tr("Select an invitation to accept."));
            return;
        }
        url.setPath("/business/invitations/accept");
        data = {{"InvitationID", value}};
        break;
    }
    const auto request = make_request(url);
    const auto session = session_generation_;
    const auto generation = business_access_generation_;
    auto* reply = data.isEmpty() ? networkManager_->get(request)
                                 : networkManager_->post(request, QJsonDocument(data).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, action, business_id, manage, session, generation] {
        reply->deleteLater();
        if (session != session_generation_ || (manage && generation != business_access_generation_)) return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->readAll());
        if (reply->error() != QNetworkReply::NoError || status < 200 || status >= 300) {
            const bool full = action == Action::Invite &&
                (result.object().value("error").toString() == "plan_limit_reached" ||
                 result.object().value("code").toString() == "plan_limit_reached");
            emit business_access_finished(action, business_id, {}, full
                ? tr("All invited seats are in use. Refresh to see the current total.")
                : access_error(action, status));
            return;
        }
        if ((action == Action::ListAccess && !result.isObject()) ||
            (action == Action::ListInvitations && !result.isArray())) {
            emit business_access_finished(action, business_id, {}, tr("The server returned unreadable access details."));
            return;
        }
        emit business_access_finished(action, business_id, result, {});
        if (action == Action::Accept) get_business_list();
    });
}
