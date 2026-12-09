#pragma once

#include <QIcon>
#include <QPixmap>
#include <QPushButton>
#include "View/UiStyle.h"

namespace App::Views {
inline void set_google_button(QPushButton* button, bool pending,
                              const QString& accessible_label, const QString& cancel_label) {
    button->setAccessibleName(pending ? cancel_label : accessible_label);
    button->setToolTip(pending ? cancel_label : accessible_label);
    if (pending) {
        button->setStyleSheet({});
        button->setIcon(QIcon{});
        button->setText(cancel_label);
    } else {
        // Unmodified pre-approved @2x asset from Google's branding kit.
        QPixmap asset(QStringLiteral(":/icons/google-sign-in-2x.png"));
        asset.setDevicePixelRatio(2.0);
        if (asset.isNull()) { button->setText(accessible_label); return; }
        button->setIcon(QIcon(asset));
        button->setIconSize(QSize(180, 40));
        button->setMinimumHeight(44);
        button->setText({});
        button->setStyleSheet(QStringLiteral(
            "QPushButton { background: transparent; border: 1px solid transparent; padding: 0px; }"
            "QPushButton:focus { border-color: #747775; }"));
    }
}
} // namespace App::Views
