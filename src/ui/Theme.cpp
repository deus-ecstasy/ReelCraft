#include "ui/Theme.h"
#include <QApplication>
#include <QHash>
#include <QPainter>
#include <QPalette>
#include <QStyleFactory>
#include <QSvgRenderer>
#include <QToolButton>
#include <dwmapi.h>

namespace rc::theme {

// 24x24 line icons.
static const QHash<QString, const char*>& shapes() {
    static const QHash<QString, const char*> s{
        {"undo", "<path d='M9 14 4 9l5-5'/><path d='M4 9h10a6 6 0 0 1 0 12h-3'/>"},
        {"redo", "<path d='m15 14 5-5-5-5'/><path d='M20 9H10a6 6 0 0 0 0 12h3'/>"},
        {"trash", "<path d='M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13M10 11v5M14 11v5'/>"},
        {"split", "<circle cx='6' cy='6' r='3'/><circle cx='6' cy='18' r='3'/><path d='M8.5 7.8 20 19M8.5 16.2 20 5'/>"},
        {"copy", "<rect x='9' y='9' width='11' height='11' rx='2'/><path d='M5 15H4V4h11v1'/>"},
        {"paste", "<rect x='5' y='5' width='14' height='16' rx='2'/><path d='M9 5V3h6v2'/>"},
        {"play", "<path d='M7 4.5v15l12-7.5z' fill='#c' />"},
        {"pause", "<path d='M8 5v14M16 5v14' stroke-width='3.4'/>"},
        {"stop", "<rect x='6' y='6' width='12' height='12' rx='1.5' fill='#c'/>"},
        {"prev", "<path d='M17 6v12l-9-6z' fill='#c'/><path d='M6 6v12'/>"},
        {"next", "<path d='M7 6v12l9-6z' fill='#c'/><path d='M18 6v12'/>"},
        {"plus", "<path d='M12 5v14M5 12h14'/>"},
        {"minus", "<path d='M5 12h14'/>"},
        {"search", "<circle cx='11' cy='11' r='6.5'/><path d='m16 16 4.5 4.5'/>"},
        {"folder", "<path d='M3 6h6l2 2.5h10V19H3z'/>"},
        {"media", "<rect x='3' y='5' width='18' height='14' rx='2'/><path d='m10 9 5 3-5 3z' fill='#c'/>"},
        {"music", "<circle cx='7' cy='18' r='2.8'/><circle cx='17' cy='16' r='2.8'/><path d='M9.8 18V6l10-2v12'/>"},
        {"text", "<path d='M5 7V4h14v3M12 4v16M9 20h6'/>"},
        {"transition", "<rect x='3' y='6' width='11' height='12' rx='1.5'/><path d='M10 6h9.5A1.5 1.5 0 0 1 21 7.500v9a1.500 1.500 0 0 1-1.500 1.500H10zM14 6 10 18' fill='none'/>"},
        {"effects", "<path d='m5 19 9.500-9.500M12 7l5 5'/><path d='M17 3v4M15 5h4M20 11v3M18.500 12.500h3M8 3v3M6.500 4.500h3'/>"},
        {"filter", "<circle cx='9' cy='9.500' r='5.500'/><circle cx='15' cy='9.500' r='5.500'/><circle cx='12' cy='15' r='5.500'/>"},
        {"shapes", "<circle cx='7.500' cy='16.500' r='4'/><rect x='13.500' y='12.500' width='7.500' height='7.500' rx='1'/><path d='M12 3 7.500 10h9z'/>"},
        {"eye", "<path d='M2.500 12S6 5.500 12 5.500 21.500 12 21.500 12 18 18.500 12 18.500 2.500 12 2.500 12z'/><circle cx='12' cy='12' r='2.800'/>"},
        {"eyeoff", "<path d='M4 4l16 16M9.500 6A9 9 0 0 1 12 5.500c6 0 9.500 6.500 9.500 6.500a17 17 0 0 1-3 3.700M6 7.700A16 16 0 0 0 2.500 12S6 18.500 12 18.500a9 9 0 0 0 4-1'/>"},
        {"lock", "<rect x='5' y='11' width='14' height='9' rx='2'/><path d='M8 11V8a4 4 0 0 1 8 0v3'/>"},
        {"unlock", "<rect x='5' y='11' width='14' height='9' rx='2'/><path d='M8 11V8a4 4 0 0 1 7.500-2'/>"},
        {"volume", "<path d='M4 9.500v5h3.500L12 19V5L7.500 9.500z'/><path d='M15.500 9a4 4 0 0 1 0 6M18 6.500a8 8 0 0 1 0 11'/>"},
        {"mute", "<path d='M4 9.500v5h3.500L12 19V5L7.500 9.500z'/><path d='m16 9.500 5 5M21 9.500l-5 5'/>"},
        {"mic", "<rect x='9' y='3' width='6' height='11' rx='3'/><path d='M5.500 11.500a6.500 6.500 0 0 0 13 0M12 18v3'/>"},
        {"camera", "<path d='M3 8h4l1.500-2.500h7L17 8h4v11H3z'/><circle cx='12' cy='13' r='3.500'/>"},
        {"full", "<path d='M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5'/>"},
        {"magnet", "<path d='M5 4v8a7 7 0 0 0 14 0V4h-4.500v8a2.500 2.500 0 0 1-5 0V4zM5 8h4.500M14.500 8H19'/>"},
        {"ripple", "<path d='M3 6v12M21 6v12M7 12h10M13.500 8.500 17 12l-3.500 3.500'/>"},
        {"marker", "<path d='M7 4h10v11l-5 5-5-5z'/>"},
        {"speed", "<path d='M4.500 18a9 9 0 1 1 15 0'/><path d='m12 14 4-5'/>"},
        {"key", "<path d='m12 5 6 7-6 7-6-7z'/>"},
        {"keyon", "<path d='m12 5 6 7-6 7-6-7z' fill='#c'/>"},
        {"left", "<path d='m14 6-6 6 6 6'/>"},
        {"right", "<path d='m10 6 6 6-6 6'/>"},
        {"reset", "<path d='M4.500 12a7.500 7.500 0 1 0 2.500-5.600'/><path d='M4 4v5h5'/>"},
        {"export", "<path d='M12 15V4M8 8l4-4 4 4M5 14v5h14v-5'/>"},
        {"gear", "<circle cx='12' cy='12' r='3'/><path d='M12 3v3M12 18v3M3 12h3M18 12h3M5.600 5.600l2.100 2.100M16.300 16.300l2.100 2.100M5.600 18.400l2.100-2.100M16.300 7.700l2.100-2.100'/>"},
        {"fit", "<path d='M4 6v12M20 6v12M8 12h8M10.500 9.500 8 12l2.500 2.500M13.500 9.500 16 12l-2.500 2.500'/>"},
        {"freeze", "<path d='M12 3v18M4.200 7.500l15.600 9M19.800 7.500l-15.600 9M9.500 4.500 12 7l2.500-2.500M9.500 19.500 12 17l2.500 2.500'/>"},
        {"close", "<path d='m6 6 12 12M18 6 6 18'/>"},
        {"grid", "<rect x='4' y='4' width='16' height='16' rx='1'/><path d='M4 9.300h16M4 14.600h16M9.300 4v16M14.600 4v16'/>"},
        {"up", "<path d='m6 14 6-6 6 6'/>"},
        {"down", "<path d='m6 10 6 6 6-6'/>"},
    };
    return s;
}

QPixmap pixmap(const QString& name, int size, const QColor& c, double dpr) {
    QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='#c' stroke-width='1.7' "
                     "stroke-linecap='round' stroke-linejoin='round'>" + QByteArray(shapes().value(name, "")) + "</svg>";
    svg.replace("#c", c.name().toUtf8());
    QSvgRenderer r(svg);
    QPixmap pm(int(size * dpr), int(size * dpr));
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    r.render(&p);
    p.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
}
QIcon icon(const QString& name, const QColor& c) {
    QIcon i;
    for (int s : {16, 20, 24, 32, 48}) {
        i.addPixmap(pixmap(name, s, c), QIcon::Normal, QIcon::Off);
        i.addPixmap(pixmap(name, s, accent), QIcon::Normal, QIcon::On);
        i.addPixmap(pixmap(name, s, QColor(0x4c, 0x52, 0x5d)), QIcon::Disabled, QIcon::Off);
    }
    return i;
}
QToolButton* button(const QString& n, const QString& tip, QWidget* parent, int size) {
    auto* b = new QToolButton(parent);
    b->setIcon(icon(n));
    b->setIconSize({size, size});
    b->setToolTip(tip);
    b->setAccessibleName(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}
void darkTitleBar(QWidget* w) {
    BOOL on = TRUE;
    HWND h = reinterpret_cast<HWND>(w->winId());
    if (FAILED(DwmSetWindowAttribute(h, 20, &on, sizeof on))) DwmSetWindowAttribute(h, 19, &on, sizeof on);
}

void apply(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, panel);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, bg);
    p.setColor(QPalette::AlternateBase, raised);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::ToolTipBase, raised);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, QColor(0x1a, 0x10, 0x0b));
    p.setColor(QPalette::Link, accent);
    for (auto r : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText}) p.setColor(QPalette::Disabled, r, QColor(0x5a, 0x60, 0x6c));
    app.setPalette(p);
    QFont f("Segoe UI");
    f.setPixelSize(12);
    app.setFont(f);
    app.setStyleSheet(R"(
QMainWindow, QDialog { background: #1b1e24; }
QToolTip { background: #262a32; color: #dde1e8; border: 1px solid #3a404b; padding: 4px 6px; }
QMenuBar { background: #131519; color: #b9c0cc; padding: 6px 6px; }
QMenuBar::item { padding: 5px 10px; border-radius: 4px; background: transparent; }
QMenuBar::item:selected { background: #262a32; color: #fff; }
QMenu { background: #22262d; border: 1px solid #3a404b; padding: 5px; }
QMenu::item { padding: 6px 26px 6px 22px; border-radius: 4px; }
QMenu::item:selected { background: #3a404b; }
QMenu::item:disabled { color: #5a606c; }
QMenu::separator { height: 1px; background: #353a44; margin: 5px 8px; }
QToolButton { border: none; border-radius: 5px; padding: 4px; color: #dde1e8; }
QToolButton:hover { background: #30353f; }
QToolButton:pressed { background: #3a404b; }
QToolButton::menu-indicator { image: none; }
QToolButton#tab { padding: 6px 4px 5px 4px; min-width: 42px; color: #8b93a1; font-size: 11px; border-radius: 6px; }
QToolButton#tab:checked { color: #ff7a45; background: #262a32; }
QPushButton { background: #2c313a; border: 1px solid #3a404b; border-radius: 5px; padding: 6px 14px; }
QPushButton:hover { background: #363c47; }
QPushButton:pressed { background: #262a32; }
QPushButton:disabled { color: #5a606c; }
QPushButton#primary { background: #ff7a45; border: none; color: #1a100b; font-weight: 600; padding: 7px 18px; }
QMenuBar QPushButton#primary { padding: 5px 16px; }
QPushButton#primary:hover { background: #ff9062; }
QPushButton#primary:disabled { background: #4a3b34; color: #8a7a72; }
QPushButton:checked { background: #ff7a45; color: #1a100b; }
QLineEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QComboBox, QFontComboBox { background: #13151a; border: 1px solid #333843; border-radius: 4px; padding: 3px 6px; selection-background-color: #ff7a45; }
QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border-color: #ff7a45; }
QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 0; }
QComboBox::drop-down { border: none; width: 20px; }
QComboBox::down-arrow { image: url(:/ui/chevron.svg); width: 12px; height: 12px; }
QComboBox QAbstractItemView { background: #22262d; border: 1px solid #3a404b; selection-background-color: #3a404b; selection-color: #fff; }
QSlider::groove:horizontal { height: 3px; background: #3a404b; border-radius: 1px; }
QSlider::sub-page:horizontal { background: #ff7a45; border-radius: 1px; }
QSlider#bipolar::sub-page:horizontal { background: #3a404b; }
QSlider::handle:horizontal { background: #e8ebf0; width: 11px; height: 11px; margin: -4px 0; border-radius: 5px; }
QSlider::handle:horizontal:hover { background: #fff; }
QSlider::sub-page:horizontal:disabled { background: #3a404b; }
QSlider::handle:horizontal:disabled { background: #5a606c; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0; }
QScrollBar::handle { background: #3a404b; border-radius: 4px; margin: 1px; min-height: 28px; min-width: 28px; }
QScrollBar::handle:hover { background: #4b525f; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QListWidget { background: #1b1e24; border: none; outline: none; }
QListWidget#cats { background: #171a1f; }
QListWidget#cats::item { padding: 7px 10px; border-radius: 4px; color: #a7aebb; }
QListWidget#cats::item:selected { background: #2c313a; color: #ff7a45; }
QScrollArea { border: none; background: transparent; }
QTabBar { background: transparent; }
QTabBar::tab { background: transparent; color: #8b93a1; padding: 8px 11px; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #fff; border-bottom-color: #ff7a45; }
QTabBar::tab:hover { color: #dde1e8; }
QCheckBox { spacing: 7px; }
QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid #4b525f; border-radius: 3px; background: #13151a; }
QCheckBox::indicator:checked { background: #ff7a45; border-color: #ff7a45; image: url(:/ui/check.svg); }
QProgressBar { background: #13151a; border: none; border-radius: 4px; height: 8px; text-align: center; color: transparent; }
QProgressBar::chunk { background: #ff7a45; border-radius: 4px; }
QSplitter::handle { background: #0d0e11; }
QLabel#heading { font-size: 12px; font-weight: 600; color: #dde1e8; }
QLabel#dim { color: #8b93a1; }
)");
}

}  // namespace rc::theme
