#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include <QComboBox>
#include <QFileDialog>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <cmath>

namespace rc {

// ---------------------------------------------------------------- canvas
PreviewCanvas::PreviewCanvas(Document* doc, Player* player, QWidget* parent) : QWidget(parent), m_doc(doc), m_player(player) {
    setMinimumSize(240, 135);
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    connect(doc, &Document::selectionChanged, this, qOverload<>(&QWidget::update));
    connect(doc, &Document::changed, this, qOverload<>(&QWidget::update));
}
void PreviewCanvas::setImage(const QImage& img) {
    m_img = img;
    update();
}
QRectF PreviewCanvas::pictureRect() const {
    const Project& p = m_doc->project();
    QSizeF s = QSizeF(p.width, p.height).scaled(QSizeF(size()) - QSizeF(16, 12), Qt::KeepAspectRatio);
    return {QPointF((width() - s.width()) / 2, (height() - s.height()) / 2), s};
}
bool PreviewCanvas::handlesFor(Placement* out) const {
    const Project& p = m_doc->project();
    const Clip* c = p.clip(m_doc->primary());
    if (!c || !c->visual() || c->kind == ClipKind::Color || m_player->playing()) return false;
    const Track& t = p.tracks[p.trackOf(c->id)];
    qint64 f = m_player->position();
    if (t.hidden || t.locked || f < c->start || f >= c->end()) return false;
    QRectF r = pictureRect();
    *out = placeClip(*c, double(f - c->start), r.size(), naturalSize(p, *c));
    out->center += r.topLeft();
    return true;
}
static QPointF rotated(const QPointF& v, double deg) {
    double a = deg * M_PI / 180;
    return {v.x() * std::cos(a) - v.y() * std::sin(a), v.x() * std::sin(a) + v.y() * std::cos(a)};
}
static QVector<QPointF> corners(const Placement& p) {
    double w = p.size.width() / 2, h = p.size.height() / 2;
    return {p.center + rotated({-w, -h}, p.rot), p.center + rotated({w, -h}, p.rot), p.center + rotated({w, h}, p.rot), p.center + rotated({-w, h}, p.rot)};
}
static QPointF rotateHandle(const Placement& p) { return p.center + rotated({0, -p.size.height() / 2 - 24}, p.rot); }

void PreviewCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), theme::bg);
    QRectF r = pictureRect();
    p.fillRect(r, Qt::black);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (!m_img.isNull()) p.drawImage(r, m_img);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_grid) {
        p.setPen(QPen(QColor(255, 255, 255, 90), 1));
        for (int i = 1; i < 3; ++i) {
            p.drawLine(QPointF(r.left() + r.width() * i / 3, r.top()), QPointF(r.left() + r.width() * i / 3, r.bottom()));
            p.drawLine(QPointF(r.left(), r.top() + r.height() * i / 3), QPointF(r.right(), r.top() + r.height() * i / 3));
        }
        p.setPen(QPen(QColor(255, 255, 255, 70), 1, Qt::DashLine));
        p.drawRect(r.adjusted(r.width() * 0.05, r.height() * 0.05, -r.width() * 0.05, -r.height() * 0.05));
    }
    if (m_mode == Move) {
        p.setPen(QPen(theme::accent, 1));
        if (m_snapX) p.drawLine(QPointF(r.center().x(), r.top()), QPointF(r.center().x(), r.bottom()));
        if (m_snapY) p.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y()));
    }
    Placement pl;
    if (handlesFor(&pl)) {
        auto c = corners(pl);
        p.setPen(QPen(theme::accent, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(QPolygonF(c));
        QPointF rh = rotateHandle(pl);
        p.drawLine((c[0] + c[1]) / 2, rh);
        p.setBrush(Qt::white);
        for (const auto& q : c) p.drawEllipse(q, 4.5, 4.5);
        p.drawEllipse(rh, 4.5, 4.5);
    }
}

PreviewCanvas::Mode PreviewCanvas::hit(const QPointF& pos, const Placement& pl) const {
    auto near = [&](const QPointF& q) { return QLineF(pos, q).length() < 11; };
    if (near(rotateHandle(pl))) return Rotate;
    for (const auto& q : corners(pl)) if (near(q)) return Scale;
    return QPolygonF(corners(pl)).containsPoint(pos, Qt::OddEvenFill) ? Move : None;
}
const Clip* PreviewCanvas::clipAt(const QPointF& pos) const {
    const Project& p = m_doc->project();
    qint64 f = m_player->position();
    QRectF r = pictureRect();
    for (int i = int(p.tracks.size()) - 1; i >= 0; --i) {
        const Track& t = p.tracks[i];
        if (t.kind != TrackKind::Video || t.hidden || t.locked) continue;
        for (const auto& c : t.clips) {
            if (f < c.start || f >= c.end()) continue;
            Placement pl = placeClip(c, double(f - c.start), r.size(), naturalSize(p, c));
            pl.center += r.topLeft();
            if (QPolygonF(corners(pl)).containsPoint(pos, Qt::OddEvenFill)) return &c;
        }
    }
    return nullptr;
}
void PreviewCanvas::pickColor(std::function<void(QColor)> done) {
    m_pick = std::move(done);
    setCursor(Qt::CrossCursor);
}

void PreviewCanvas::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    if (m_pick) {
        QRectF r = pictureRect();
        QPointF u((e->position().x() - r.x()) / r.width(), (e->position().y() - r.y()) / r.height());
        auto f = std::move(m_pick);
        m_pick = nullptr;
        unsetCursor();
        if (!m_img.isNull() && QRectF(0, 0, 1, 1).contains(u))
            f(m_img.pixelColor(std::min(int(u.x() * m_img.width()), m_img.width() - 1), std::min(int(u.y() * m_img.height()), m_img.height() - 1)));
        return;
    }
    Placement pl;
    m_mode = handlesFor(&pl) ? hit(e->position(), pl) : None;
    if (m_mode == None || m_mode == Move) {
        // A plain click picks the topmost clip there; the selected one keeps priority for dragging.
        if (m_mode == None) {
            const Clip* c = clipAt(e->position());
            m_doc->select(c ? QSet<int>{c->id} : QSet<int>{});
            if (!c || !handlesFor(&pl)) return;
            m_mode = Move;
        }
    }
    const Clip* c = m_doc->project().clip(m_doc->primary());
    double local = double(m_player->position() - c->start);
    m_press = e->position();
    m_start = pl;
    m_startX = c->x.at(local);
    m_startY = c->y.at(local);
    m_startScale = c->scale.at(local);
    m_startRot = c->rot.at(local);
}
void PreviewCanvas::mouseMoveEvent(QMouseEvent* e) {
    if (m_mode == None) {
        if (m_pick) return;
        Placement pl;
        Mode m = handlesFor(&pl) ? hit(e->position(), pl) : None;
        setCursor(m == Rotate ? Qt::PointingHandCursor : m == Scale ? Qt::SizeFDiagCursor : m == Move ? Qt::SizeAllCursor : Qt::ArrowCursor);
        return;
    }
    const int id = m_doc->primary();
    const Clip* c = m_doc->project().clip(id);
    if (!c) { m_mode = None; return; }
    const qint64 local = m_player->position() - c->start;
    QRectF r = pictureRect();
    QPointF d = e->position() - m_press;
    if (m_mode == Move) {
        if (e->modifiers() & Qt::ShiftModifier) (std::abs(d.x()) > std::abs(d.y()) ? d.ry() : d.rx()) = 0;
        double x = m_startX + d.x() / r.width(), y = m_startY + d.y() / r.height();
        bool free = e->modifiers() & Qt::ControlModifier;
        m_snapX = !free && std::abs(x) * r.width() < 6;
        m_snapY = !free && std::abs(y) * r.height() < 6;
        if (m_snapX) x = 0;
        if (m_snapY) y = 0;
        m_doc->edit("Move picture", [=](Project& p) { Clip* k = p.clip(id); k->x.set(local, x); k->y.set(local, y); }, QString("canvas-move-%1").arg(id));
    } else if (m_mode == Scale) {
        double a = QLineF(m_start.center, m_press).length(), b = QLineF(m_start.center, e->position()).length();
        double s = std::clamp(m_startScale * b / std::max(4.0, a), 0.02, 20.0);
        if (std::abs(s - 1) < 0.015) s = 1;
        m_doc->edit("Resize picture", [=](Project& p) { p.clip(id)->scale.set(local, s); }, QString("canvas-scale-%1").arg(id));
    } else {
        double a = m_startRot + QLineF(m_start.center, m_press).angleTo(QLineF(m_start.center, e->position())) * -1;
        while (a > 180) a -= 360;
        while (a < -180) a += 360;
        double step = e->modifiers() & Qt::ShiftModifier ? 15 : 90;
        double near = std::round(a / step) * step;
        if ((e->modifiers() & Qt::ShiftModifier) || std::abs(a - near) < 2) a = near;
        m_doc->edit("Rotate picture", [=](Project& p) { p.clip(id)->rot.set(local, a); }, QString("canvas-rot-%1").arg(id));
    }
}
void PreviewCanvas::mouseReleaseEvent(QMouseEvent*) {
    if (m_mode != None) m_doc->endMerge();
    m_mode = None;
    update();
}
void PreviewCanvas::wheelEvent(QWheelEvent* e) {
    // Step through frames.
    int d = e->angleDelta().y();
    if (d) m_player->seek(m_player->position() + (d > 0 ? -1 : 1));
    e->accept();
}

// ---------------------------------------------------------------- level meter
namespace {
class Meter : public QWidget {
public:
    Meter(Player* p, QWidget* parent) : QWidget(parent), m_player(p) {
        setFixedSize(36, 16);
        setToolTip("Sound level");
        auto* t = new QTimer(this);
        connect(t, &QTimer::timeout, this, [this] {
            bool any = false;
            for (int i = 0; i < 2; ++i) {
                float v = m_player->level(i), db = v > 0.001f ? std::clamp(1 + std::log10(v) * 20 / 48, 0.f, 1.f) : 0;
                float n = std::max(db, m_v[i] - 0.05f);
                any |= n != m_v[i];
                m_v[i] = n;
            }
            if (any) update();
        });
        t->start(33);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        for (int i = 0; i < 2; ++i) {
            QRect r(0, 3 + i * 6, width(), 4);
            p.fillRect(r, QColor(0x2a, 0x2f, 0x38));
            QLinearGradient g(0, 0, width(), 0);
            g.setColorAt(0, QColor("#3ecf8e"));
            g.setColorAt(0.72, QColor("#d9d04a"));
            g.setColorAt(1, QColor("#ff5a4a"));
            p.fillRect(QRect(0, r.y(), int(width() * m_v[i]), 4), g);
        }
    }
private:
    Player* m_player;
    float m_v[2] = {0, 0};
};
class FullView : public QWidget {
public:
    FullView(Player* player, const QImage& first) : m_img(first) {
        setWindowFlag(Qt::Window);
        setWindowTitle("ReelCraft preview");
        setCursor(Qt::BlankCursor);
        setAttribute(Qt::WA_DeleteOnClose);
        connect(player, &Player::frameReady, this, [this](const QImage& i) { m_img = i; update(); });
        connect(new QShortcut(Qt::Key_Space, this), &QShortcut::activated, player, [player] { player->toggle(); });
        for (auto k : {Qt::Key_Escape, Qt::Key_F11}) connect(new QShortcut(k, this), &QShortcut::activated, this, &QWidget::close);
        connect(new QShortcut(Qt::Key_Left, this), &QShortcut::activated, player, [player] { player->seek(player->position() - 1); });
        connect(new QShortcut(Qt::Key_Right, this), &QShortcut::activated, player, [player] { player->seek(player->position() + 1); });
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::black);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QSize s = m_img.size().scaled(size(), Qt::KeepAspectRatio);
        p.drawImage(QRect(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s), m_img);
    }
    void mouseDoubleClickEvent(QMouseEvent*) override { close(); }
private:
    QImage m_img;
};
}  // namespace

// ---------------------------------------------------------------- panel
PreviewPanel::PreviewPanel(Document* doc, Player* player, QWidget* parent) : QWidget(parent), m_doc(doc), m_player(player) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 6);
    lay->setSpacing(2);
    m_canvas = new PreviewCanvas(doc, player);
    lay->addWidget(m_canvas, 1);

    m_scrub = new QSlider(Qt::Horizontal);
    m_scrub->setFocusPolicy(Qt::NoFocus);
    m_scrub->setAccessibleName("Position");
    auto* sr = new QHBoxLayout;
    sr->setContentsMargins(12, 2, 12, 0);
    sr->addWidget(m_scrub);
    lay->addLayout(sr);
    connect(m_scrub, &QSlider::sliderMoved, this, [this](int v) { m_player->seek(v); });
    connect(m_scrub, &QSlider::actionTriggered, this, [this](int a) {
        if (a != QAbstractSlider::SliderMove) m_player->seek(m_scrub->sliderPosition());
    });

    auto* row = new QHBoxLayout;
    row->setContentsMargins(12, 0, 12, 0);
    row->setSpacing(3);
    m_time = new QLabel("00:00:00:00");
    m_time->setStyleSheet("font-family:Consolas;font-size:13px;color:#ff7a45;");
    m_total = new QLabel;
    m_total->setStyleSheet("font-family:Consolas;font-size:13px;color:#8b93a1;");
    QFont mono("Consolas");
    mono.setPixelSize(13);
    m_time->setFixedWidth(QFontMetrics(mono).horizontalAdvance("00:00:00:00") + 4);
    m_total->setFixedWidth(QFontMetrics(mono).horizontalAdvance("/ 00:00:00:00") + 4);
    row->addWidget(m_time);
    row->addWidget(m_total);
    row->addStretch(1);
    auto* home = theme::button("prev", "Back to the start (Home)");
    auto* back = theme::button("left", "Previous frame (Left)");
    m_play = theme::button("play", "Play / pause (Space)", nullptr, 26);
    auto* fwd = theme::button("right", "Next frame (Right)");
    auto* end = theme::button("next", "Go to the end (End)");
    connect(home, &QToolButton::clicked, this, [this] { m_player->seek(0); });
    connect(back, &QToolButton::clicked, this, [this] { m_player->pause(); m_player->seek(m_player->position() - 1); });
    connect(m_play, &QToolButton::clicked, this, [this] { m_player->toggle(); });
    connect(fwd, &QToolButton::clicked, this, [this] { m_player->pause(); m_player->seek(m_player->position() + 1); });
    connect(end, &QToolButton::clicked, this, [this] { m_player->seek(std::max<qint64>(0, m_doc->project().duration() - 1)); });
    for (auto* b : {home, back, m_play, fwd, end}) row->addWidget(b);
    row->addStretch(1);

    auto* q = new QComboBox;
    q->setToolTip("Preview quality. Lower is smoother on slow PCs; exports are always full quality.");
    q->addItem("Full", 1.0);
    q->addItem("1/2", 0.5);
    q->addItem("1/3", 1.0 / 3);
    q->addItem("1/4", 0.25);
    q->setFocusPolicy(Qt::NoFocus);
    connect(q, &QComboBox::currentIndexChanged, this, [this, q] {
        m_player->setQuality(q->currentData().toDouble());
        QSettings().setValue("previewQuality", q->currentIndex());
    });
    int saved = QSettings().value("previewQuality", 1).toInt();
    q->setCurrentIndex(std::clamp(saved, 0, 3));
    m_player->setQuality(q->currentData().toDouble());
    row->addWidget(q);
    auto* grid = theme::button("grid", "Show grid and safe area");
    grid->setCheckable(true);
    connect(grid, &QToolButton::toggled, m_canvas, &PreviewCanvas::setGrid);
    row->addWidget(grid);
    auto* snap = theme::button("camera", "Save this frame as a picture");
    connect(snap, &QToolButton::clicked, this, &PreviewPanel::snapshot);
    row->addWidget(snap);
    auto* full = theme::button("full", "Full screen (F11)");
    connect(full, &QToolButton::clicked, this, &PreviewPanel::toggleFullscreen);
    row->addWidget(full);
    auto* vi = theme::button("volume", "Mute the preview");
    vi->setCheckable(true);
    auto* vol = new QSlider(Qt::Horizontal);
    vol->setFixedWidth(52);
    vol->setRange(0, 100);
    vol->setValue(100);
    vol->setFocusPolicy(Qt::NoFocus);
    vol->setToolTip("Preview volume (does not change the export)");
    auto applyVol = [this, vi, vol] {
        m_player->setVolume(vi->isChecked() ? 0 : std::pow(vol->value() / 100.0, 1.6));
        vi->setIcon(theme::icon(vi->isChecked() || !vol->value() ? "mute" : "volume"));
    };
    connect(vi, &QToolButton::toggled, this, applyVol);
    connect(vol, &QSlider::valueChanged, this, applyVol);
    row->addWidget(vi);
    row->addWidget(vol);
    auto* meter = new Meter(player, this);
    row->addWidget(meter);
    lay->addLayout(row);
    m_wide = {vol, meter};

    connect(player, &Player::frameReady, m_canvas, &PreviewCanvas::setImage);
    connect(player, &Player::positionChanged, this, &PreviewPanel::refresh);
    connect(player, &Player::playingChanged, this, [this](bool on) {
        m_play->setIcon(theme::icon(on ? "pause" : "play"));
        m_canvas->update();
    });
    connect(doc, &Document::changed, this, &PreviewPanel::refresh);
    connect(m_canvas, &PreviewCanvas::doubleClicked, this, &PreviewPanel::toggleFullscreen);
    refresh();
}
void PreviewPanel::refresh() {
    const Project& p = m_doc->project();
    qint64 d = p.duration();
    m_time->setText(timecode(m_player->position(), p.fps()));
    m_total->setText("/ " + timecode(d, p.fps()));
    if (!m_scrub->isSliderDown()) {
        m_scrub->setRange(0, int(std::max<qint64>(0, d - 1)));
        m_scrub->setPageStep(std::max(1, int(p.fps())));
        m_scrub->setValue(int(m_player->position()));
    }
}
// The transport needs its room; the rest gives way when the panel is narrow.
void PreviewPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    m_total->setVisible(width() >= 640);
    for (auto* w : m_wide) w->setVisible(width() >= 540);
}
void PreviewPanel::toggleFullscreen() {
    if (m_full) { m_full->close(); return; }
    m_full = new FullView(m_player, m_canvas->image());
    connect(m_full, &QObject::destroyed, this, [this] { m_full = nullptr; });
    m_full->setGeometry(screen()->geometry());
    m_full->showFullScreen();
}
void PreviewPanel::snapshot() {
    m_player->grab(m_player->position(), [this](QImage img) {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        QString name = m_doc->displayName() + " " + timecode(m_player->position(), m_doc->project().fps()).replace(':', '-') + ".png";
        QString path = QFileDialog::getSaveFileName(this, "Save frame", dir + "/" + name, "PNG picture (*.png);;JPEG picture (*.jpg)");
        if (!path.isEmpty() && !img.save(path, nullptr, 95)) QMessageBox::warning(this, "ReelCraft", "The picture could not be saved there.");
    });
}

}  // namespace rc
