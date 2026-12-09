#include "View/UICode/Views/Dashboard.h"
#include "View/UICode/Views/BusinessAccessDialog.h"
#include "Infrastructure/Logging/Logging.h"
#include "View/UiStyle.h"
#include <QDesktopServices>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>

using namespace App::Views;

App::Views::Dashboard::Dashboard(QWidget *parent) : QWidget(parent) {
  create_page_layout();
  button_connections();
  populate_business_list(QJsonDocument(QJsonObject{}));
}

void App::Views::Dashboard::create_page_layout() {
  auto *content = UiStyle::page_content(this, 920, false);
  // Reserve space above the dashboard scroll area; never overlay its controls.
  auto *banner_row = new QWidget(this);
  banner_row->setObjectName("subscription_banner");
  subscription_banner_ = banner_row;
  auto *banner_outer = new QHBoxLayout(banner_row);
  banner_outer->setContentsMargins(28, 10, 28, 0);
  banner_outer->addStretch();
  auto *banner_card = new QFrame(banner_row);
  banner_card->setObjectName("subscription_banner_card");
  banner_card->setMaximumWidth(920);
  auto *banner_layout = new QHBoxLayout(banner_card);
  banner_layout->setContentsMargins(14, 8, 10, 8);
  banner_layout->setSpacing(10);
  auto *text = UiStyle::label(
      "You are currently on the free plan. There is more room when you need it.",
      banner_card, "planAnnouncement");
  subscription_banner_text_ = text;
  text->setObjectName("subscription_banner_text");
  text->setWordWrap(true);
  auto text_policy = text->sizePolicy();
  text_policy.setHorizontalPolicy(QSizePolicy::Ignored);
  text->setSizePolicy(text_policy);
  auto *compare = new QPushButton("Explore plans", banner_card);
  compare->setObjectName("compare_plans_button");
  compare->setProperty("destination",
                       QUrl("https://invokesystems.app/pricing/"));
  UiStyle::button(compare);
  compare->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  connect(compare, &QPushButton::clicked, this, [] {
    QDesktopServices::openUrl(QUrl("https://invokesystems.app/pricing/"));
  });
  auto *dismiss = new QPushButton(QString::fromUtf8("\xc3\x97"), banner_card);
  dismiss->setObjectName("dismiss_subscription_banner");
  dismiss->setAccessibleName("Dismiss plan announcement");
  dismiss->setToolTip("Dismiss plan announcement");
  UiStyle::button(dismiss);
  dismiss->setFixedWidth(32);
  connect(dismiss, &QPushButton::clicked, this, [this] {
    banner_dismissed_ = true;
    update_subscription_banner();
  });
  banner_layout->addWidget(text, 1);
  banner_layout->addWidget(compare);
  banner_layout->addWidget(dismiss);
  banner_outer->addWidget(banner_card, 1);
  banner_outer->addStretch();
  qobject_cast<QVBoxLayout *>(this->layout())->insertWidget(0, banner_row);
  banner_row->hide();
  button_group_ = new QButtonGroup(this);

  button_group_->setObjectName("dashboard_button_group");
  auto *layout = new QGridLayout(content);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(12);
  layout->setColumnStretch(0, 1);
  layout->setColumnStretch(1, 1);

  auto *title = new QLabel("Your workspace", content);
  title->setObjectName("titleLabel");
  title->setProperty("role", "title");
  title->setAlignment(Qt::AlignLeft);
  layout->addWidget(title, 0, 0, 1, 2);
  auto *subtitle = new QLabel(
      "Create invoices from the business data you already manage.", content);
  subtitle->setObjectName("subtitleLabel");
  subtitle->setProperty("role", "subtitle");
  subtitle->setWordWrap(true);
  subtitle->setAlignment(Qt::AlignLeft);
  layout->addWidget(subtitle, 1, 0, 1, 2);

  auto *business_label = UiStyle::input_label("Active business", content, true);
  business_label->setObjectName("form_label");
  business_label->setProperty("role", "field");
  business_select_ = new QComboBox(content);
  business_select_->setObjectName("business_selector");
  business_select_->setProperty("role", "input");
  business_select_->setAccessibleName("Active business");
  business_select_->setMinimumContentsLength(18);
  business_select_->setSizeAdjustPolicy(
      QComboBox::AdjustToMinimumContentsLengthWithIcon);
  business_label->setBuddy(business_select_);
  auto *business_row = new QHBoxLayout;
  business_row->addWidget(business_label);
  business_row->addSpacing(12);
  business_row->addWidget(business_select_, 1);
  layout->addLayout(business_row, 2, 0, 1, 2);

  invoice_button = new QPushButton("Create new invoice", content);
  client_button = new QPushButton("Create new customer", content);
  business_button = new QPushButton("Configure business", content);
  stock_button = new QPushButton("Create stock item", content);
  account_button = new QPushButton("Account settings", content);
  default_invoice_settings_button =
      new QPushButton("Business invoice settings", content);
  default_invoice_settings_button->setObjectName(
      "default_invoice_settings_button");
  items_button = new QPushButton("Browse business records", content);
  items_button->setObjectName("browse_items_button");
  invoices_button = new QPushButton("Browse invoices", content);
  invoices_button->setObjectName("browse_invoices_button");
  UiStyle::button(invoices_button, "secondary", true);

  invoice_button->setObjectName("primary_dashboard_button");
  client_button->setObjectName("dashboard_button");
  business_button->setObjectName("dashboard_button");
  stock_button->setObjectName("dashboard_button");
  account_button->setObjectName("dashboard_button");
  UiStyle::button(invoice_button, "accent", true);
  for (auto *button :
       {client_button, business_button, stock_button, account_button,
        items_button, default_invoice_settings_button})
    UiStyle::button(button, "secondary", true);
  const auto add_action =
      [layout, content](QPushButton *button, const QString &category,
                        const QString &description, int row, int column) {
        auto *card = new QFrame(content);
        card->setObjectName(category == "06 / PERSONAL" ? "account_action_card"
                                                        : "action_card");
        auto *card_layout = new QVBoxLayout(card);
        card_layout->setContentsMargins(18, 12, 18, 12);
        card_layout->setSpacing(6);
        card_layout->addWidget(UiStyle::label(category, card, "eyebrow"));
        card_layout->addWidget(button);
        auto *detail = UiStyle::label(description, card, "cardDetail");
        detail->setWordWrap(true);
        auto detail_policy = detail->sizePolicy();
        detail_policy.setHorizontalPolicy(QSizePolicy::Ignored);
        detail->setSizePolicy(detail_policy);
        card_layout->addWidget(detail);
        layout->addWidget(card, row, column);
      };
  add_action(invoice_button, "01 / INVOICING",
             "From work done to invoice sent.", 3, 0);
  add_action(client_button, "02 / CUSTOMERS",
             "A place for every working relationship.", 3, 1);
  add_action(business_button, "03 / BUSINESS",
             "Your business, down to the details.", 4, 0);
  add_action(stock_button, "04 / INVENTORY",
             "Products, quantities and pricing.", 4, 1);
  add_action(items_button, "05 / RECORDS",
             "Find the details you need, together.", 5, 0);
  add_action(account_button, "06 / PERSONAL",
             "A little housekeeping for your account.", 5, 1);
  layout->addWidget(invoices_button, 6, 0);
  layout->addWidget(default_invoice_settings_button, 6, 1);
  manage_access_button_ = new QPushButton(tr("Manage business access"), content);
  invitations_button_ = new QPushButton(tr("Business invitations"), content);
  manage_access_button_->setObjectName("manage_business_access_button");
  invitations_button_->setObjectName("business_invitations_button");
  for (auto* button : {manage_access_button_, invitations_button_})
    UiStyle::button(button, "secondary", true);
  layout->addWidget(manage_access_button_, 7, 0);
  layout->addWidget(invitations_button_, 7, 1);
  manage_access_hint_ = UiStyle::label({}, content, "cardDetail");
  manage_access_hint_->setObjectName("manage_business_access_hint");
  manage_access_hint_->setWordWrap(true);
  auto hint_policy = manage_access_hint_->sizePolicy();
  hint_policy.setHorizontalPolicy(QSizePolicy::Ignored);
  manage_access_hint_->setSizePolicy(hint_policy);
  layout->addWidget(manage_access_hint_, 8, 0);
  manage_access_ = new BusinessAccessDialog(true, this);
  business_invitations_ = new BusinessAccessDialog(false, this);
  loading_label_ = UiStyle::label("", content, "status");
  loading_label_->setObjectName("business_loading_status");
  loading_label_->setWordWrap(true);
  layout->addWidget(loading_label_, 9, 0, 1, 2);
  retry_businesses_button_ =
      new QPushButton("Retry loading businesses", content);
  UiStyle::button(retry_businesses_button_, "secondary", true);
  retry_businesses_button_->setObjectName("retry_businesses_button");
  retry_businesses_button_->hide();
  layout->addWidget(retry_businesses_button_, 10, 0);
  connect(retry_businesses_button_, &QPushButton::clicked, this,
          &Dashboard::retry_businesses);

  button_group_->addButton(invoice_button);
  button_group_->addButton(client_button);
  button_group_->addButton(business_button);
  button_group_->addButton(stock_button);
  button_group_->addButton(account_button);
  button_group_->addButton(items_button);
  button_group_->addButton(default_invoice_settings_button);
}

void Dashboard::button_connections() {
  for (auto* dialog : {manage_access_, business_invitations_})
    connect(dialog, &BusinessAccessDialog::request, this, &Dashboard::business_access_requested);
  connect(manage_access_button_, &QPushButton::clicked, this, [this] {
    const auto business = business_select_->currentData().toJsonObject();
    const auto id = business.value("_id").toString();
    if (logged_in_ && !offline_ && !id.isEmpty() && business.value("AccessRole").toString() == "owner")
      manage_access_->open_for(id, business.value("BusinessName").toString(tr("your business")));
  });
  connect(invitations_button_, &QPushButton::clicked, this, [this] {
    if (logged_in_ && !offline_) business_invitations_->open_for();
  });
  connect(invoices_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::Invoices); });
  connect(default_invoice_settings_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::DefaultInvoiceSettings); });
  connect(business_select_, &QComboBox::currentIndexChanged, this,
          &Dashboard::update_business_selection);
  connect(invoice_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::NewInvoice); });
  connect(client_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::NewClient); });
  connect(business_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::BusinessSettings); });
  connect(stock_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::StockSettings); });
  connect(account_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::AccountSettings); });
  connect(items_button, &QPushButton::clicked, this,
          [this]() { emit dash_navigation(Page::Items); });
}

void Dashboard::set_offline(bool offline) {
  offline_ = offline;
  if (offline) reset_access_dialogs(true);
  if (offline) {
    free_plan_ = false;
    google_account_ = false;
  }
  update_access_controls();
  update_subscription_banner();
  account_button->setVisible(!offline);
  findChild<QFrame *>("account_action_card")->setVisible(!offline);
  business_button->setText(offline ? "Create demo business"
                                   : "Configure business");
  items_button->setText(offline ? "Browse demo records"
                                : "Browse business records");
  invoices_button->setText(offline ? "Browse demo invoices"
                                   : "Browse invoices");
  findChild<QLabel *>("titleLabel")
      ->setText(offline ? "Try a demo invoice" : "Your workspace");
  findChild<QLabel *>("subtitleLabel")
      ->setText(
          offline
              ? "Create a business, customer and items locally. PDF export "
                "requires internet; nothing is saved to an account."
              : "Create invoices from the business data you already manage.");
}

void Dashboard::set_logged_in(bool logged_in) {
  logged_in_ = logged_in;
  if (!logged_in) {
    free_plan_ = false;
    google_account_ = false;
    banner_dismissed_ = false;
    reset_access_dialogs(true);
  }
  update_access_controls();
  update_subscription_banner();
}

void Dashboard::set_account_plan(const QString &plan) {
  free_plan_ = plan == "free";
  update_access_controls();
  update_subscription_banner();
}

void Dashboard::set_google_account(bool google_account) {
  google_account_ = google_account;
  update_subscription_banner();
}

void Dashboard::update_subscription_banner() {
  subscription_banner_text_->setText(google_account_
      ? tr("You’re on the Free plan. For website billing, set a website password in Account settings if you haven’t already.")
      : tr("You are currently on the free plan. There is more room when you need it."));
  subscription_banner_->setVisible(logged_in_ && !offline_ && free_plan_ &&
                                   !banner_dismissed_);
}

void Dashboard::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  if (logged_in_ && !offline_)
    emit account_plan_requested();
}

void Dashboard::changeEvent(QEvent *event) {
  QWidget::changeEvent(event);
  // Recheck after returning from hosted checkout in the browser.
  if (event->type() == QEvent::ActivationChange && isActiveWindow() &&
      isVisible() && logged_in_ && !offline_)
    emit account_plan_requested();
}

bool Dashboard::has_business() const {
  return !business_select_->currentData()
              .toJsonObject()
              .value("_id")
              .toString()
              .isEmpty();
}

bool Dashboard::active_business_is_member() const {
  return business_select_->currentData().toJsonObject().value("AccessRole").toString() == "member";
}

void Dashboard::forget_business(const QString& id) {
  if (id.isEmpty() || business_select_->currentData().toJsonObject().value("_id").toString() != id)
    return;
  {
    const QSignalBlocker blocker(business_select_);
    business_select_->removeItem(business_select_->currentIndex());
    business_select_->setCurrentIndex(0);
  }
  update_business_selection();
}

void Dashboard::populate_business_list(const QJsonDocument &list) {
  ::Infrastructure::Logging::Operation operation(
      ::Infrastructure::Logging::ui(), "Dashboard.populate_business_list");
  const auto previous_id = pending_business_id_.isEmpty()
                               ? business_select_->currentData()
                                     .toJsonObject()
                                     .value("_id")
                                     .toString()
                               : pending_business_id_;
  pending_business_id_.clear();
  {
    const QSignalBlocker blocker(business_select_);
    business_select_->clear();
    QVector<QJsonObject> businesses;
    const auto root = list.object();
    for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
      auto business = it.value().toObject();
      if (business.value("_id").toString().isEmpty())
        business["_id"] = it.key();
      if (!business.value("_id").toString().isEmpty())
        businesses.append(business);
    }
    std::sort(businesses.begin(), businesses.end(),
              [](const QJsonObject &a, const QJsonObject &b) {
                return a.value("BusinessName")
                           .toString()
                           .localeAwareCompare(
                               b.value("BusinessName").toString()) < 0;
              });
    business_select_->addItem(businesses.isEmpty()
                                  ? "Create a business to get started"
                                  : "Choose a business");
    int selected_index = 0;
    for (const auto &business : businesses) {
      const auto id = business.value("_id").toString();
      business_select_->addItem(
          business.value("BusinessName").toString("Business"), business);
      if (id == previous_id)
        selected_index = business_select_->count() - 1;
    }
    if (businesses.size() == 1)
      selected_index = 1;
    business_select_->setCurrentIndex(selected_index);
    business_select_->setEnabled(!businesses.isEmpty());
  }
  set_loading(false);
  update_business_selection();
}

void Dashboard::update_business_selection() {
  ::Infrastructure::Logging::Operation operation(
      ::Infrastructure::Logging::ui(), "Dashboard.update_business_selection");
  const bool selected = has_business();
  const auto business = business_select_->currentData().toJsonObject();
  const auto id = business.value("_id").toString();
  if (access_business_id_ != id || business.value("AccessRole").toString() != "owner")
    reset_access_dialogs(false);
  access_business_id_ = id;
  update_access_controls();
  business_button->setText(offline_ ? tr("Create demo business") : active_business_is_member() ? tr("Create a business") : tr("Configure business"));
  invoice_button->setEnabled(selected);
  client_button->setEnabled(selected);
  stock_button->setEnabled(selected);
  items_button->setEnabled(selected);
  invoices_button->setEnabled(selected);
  emit business_chosen(business_select_->currentData().toJsonObject());
}

void Dashboard::update_access_controls() {
  const bool online = logged_in_ && !offline_;
  const auto business = business_select_->currentData().toJsonObject();
  const bool selected = has_business();
  const bool owner = business.value("AccessRole").toString() == "owner";
  manage_access_button_->setVisible(online);
  manage_access_button_->setEnabled(online && selected && owner);
  invitations_button_->setVisible(online);
  invitations_button_->setEnabled(online);  // Recipients can accept before they have a business.
  default_invoice_settings_button->setEnabled(selected && !active_business_is_member());

  QString hint;
  if (online) {
    if (!selected)
      hint = tr("Choose a business to manage access.");
    else if (!owner)
      hint = tr("Only the business owner can manage access.");
    if (free_plan_ && (!selected || owner)) {
      if (!hint.isEmpty()) hint += QStringLiteral(" ");
      hint += tr("Your Free plan doesn’t include adding people. Invites are available on Basic and Executive.");
    }
  }
  manage_access_hint_->setText(hint);
  manage_access_hint_->setVisible(!hint.isEmpty());
  manage_access_button_->setAccessibleDescription(hint);
}

void Dashboard::reset_access_dialogs(bool include_invitations) {
  manage_access_->close();
  manage_access_->reset();
  if (include_invitations) {
    business_invitations_->close();
    business_invitations_->reset();
  }
}

void Dashboard::business_access_finished(Application::Business::BusinessAccessAction action, const QString& business_id,
                                         const QJsonDocument& result, const QString& error) {
  using Action = Application::Business::BusinessAccessAction;
  auto* dialog = action == Action::ListInvitations || action == Action::Accept ? business_invitations_ : manage_access_;
  dialog->complete(action, business_id, result, error);
}

void Dashboard::set_loading(bool loading) {
  UiStyle::message(loading_label_, loading ? "Loading businesses..." : "");
  retry_businesses_button_->hide();
  if (loading && business_select_->count() == 1)
    business_select_->setItemText(0, "Loading businesses...");
  business_select_->setEnabled(!loading && business_select_->count() > 1);
}
void Dashboard::set_error(const QString &message) {
  set_loading(false);
  if (business_select_->count() == 1)
    business_select_->setItemText(0, "Businesses could not be loaded");
  UiStyle::message(loading_label_, "Could not load businesses: " + message);
  retry_businesses_button_->show();
}
