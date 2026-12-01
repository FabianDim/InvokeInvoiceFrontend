#pragma once

#include <QLabel>
#include <QPixmap>

namespace App::Views {
// Keep the supplied artwork intact; display its wordmark without the surrounding
// square canvas. Render at 2x for sharp text on high-DPI Windows displays.
inline QLabel* brand_logo(QWidget* parent, int width = 132) {
    auto* label = new QLabel(parent);
    label->setObjectName("invoke_systems_logo");
    label->setAccessibleName("Invoke Systems");
    label->setToolTip("Invoke Systems");
    const QPixmap artwork(":/icons/invoke-systems.png");
    const auto wordmark = artwork.copy(190, 560, 1620, 940);
    auto rendered = wordmark.scaledToWidth(width * 2, Qt::SmoothTransformation);
    rendered.setDevicePixelRatio(2.0);
    label->setPixmap(rendered);
    label->setFixedSize(width, qRound(rendered.height() / rendered.devicePixelRatio()));
    label->setAlignment(Qt::AlignCenter);
    return label;
}
} // namespace App::Views
