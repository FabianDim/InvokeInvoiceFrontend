#pragma once

#include <QLabel>
#include <QPixmap>

namespace App::Views {
// Display the complete circular PNG, preserving its transparent corners.
// Render at 2x for sharp artwork on high-DPI Windows displays.
inline QLabel *brand_logo(QWidget *parent, int width = 75) {
  auto *label = new QLabel(parent);
  label->setObjectName("invoke_systems_logo");
  label->setAccessibleName("Invoke Systems");
  label->setToolTip("Invoke Systems");
  const QPixmap wordmark(":/icons/invoke-systems.png");
  auto rendered = wordmark.scaledToWidth(width * 2, Qt::SmoothTransformation);
  rendered.setDevicePixelRatio(2.0);
  label->setPixmap(rendered);
  label->setFixedSize(width,
                      qRound(rendered.height() / rendered.devicePixelRatio()));
  label->setAlignment(Qt::AlignCenter);
  return label;
}
} // namespace App::Views
