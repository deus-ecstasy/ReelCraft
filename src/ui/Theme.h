// Colours, stylesheet and icons.
#pragma once
#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;
class QToolButton;
class QWidget;

namespace rc::theme {

inline const QColor bg{0x13, 0x15, 0x19}, panel{0x1b, 0x1e, 0x24}, raised{0x26, 0x2a, 0x32}, hover{0x30, 0x35, 0x3f},
    line{0x0d, 0x0e, 0x11}, text{0xdd, 0xe1, 0xe8}, dim{0x8b, 0x93, 0xa1}, accent{0xff, 0x7a, 0x45},
    clipVideo{0x2f, 0x5d, 0x8c}, clipImage{0x3d, 0x6f, 0x73}, clipAudio{0x2c, 0x6e, 0x58}, clipTitle{0x6f, 0x4b, 0x94},
    clipShape{0x94, 0x6a, 0x2c}, warn{0xe2, 0x5c, 0x5c};

void apply(QApplication& app);
QIcon icon(const QString& name, const QColor& color = text);
QPixmap pixmap(const QString& name, int size, const QColor& color, double dpr = 1);
QToolButton* button(const QString& iconName, const QString& tip, QWidget* parent = nullptr, int size = 18);
void darkTitleBar(QWidget* window);

}  // namespace rc::theme
