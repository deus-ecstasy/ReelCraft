// Top right: the picture, with handles to move, scale and rotate the selected clip, and the transport.
#pragma once
#include "core/Document.h"
#include "engine/Compositor.h"
#include "engine/Player.h"
#include <QImage>
#include <QWidget>

class QComboBox;
class QLabel;
class QSlider;
class QToolButton;

namespace rc {

class PreviewCanvas : public QWidget {
    Q_OBJECT
public:
    PreviewCanvas(Document* doc, Player* player, QWidget* parent = nullptr);
    void setImage(const QImage& img);
    const QImage& image() const { return m_img; }
    void setGrid(bool on) { m_grid = on; update(); }
    // Arms the colour picker (for the green screen key); the next click reports a colour.
    void pickColor(std::function<void(QColor)> done);
    QRectF pictureRect() const;
    bool handlesFor(Placement* out) const;      // the selected clip, in widget pixels

signals:
    void doubleClicked();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent*) override { emit doubleClicked(); }
    void wheelEvent(QWheelEvent* e) override;

private:
    enum Mode { None, Move, Scale, Rotate };
    Mode hit(const QPointF& pos, const Placement& pl) const;
    const Clip* clipAt(const QPointF& pos) const;
    Document* m_doc;
    Player* m_player;
    QImage m_img;
    bool m_grid = false, m_snapX = false, m_snapY = false;
    Mode m_mode = None;
    QPointF m_press;
    Placement m_start;
    double m_startX = 0, m_startY = 0, m_startScale = 1, m_startRot = 0;
    std::function<void(QColor)> m_pick;
};

class PreviewPanel : public QWidget {
    Q_OBJECT
public:
    PreviewPanel(Document* doc, Player* player, QWidget* parent = nullptr);
    PreviewCanvas* canvas() const { return m_canvas; }
    void toggleFullscreen();
    void snapshot();

protected:
    void resizeEvent(QResizeEvent* e) override;

private:
    void refresh();
    Document* m_doc;
    Player* m_player;
    PreviewCanvas* m_canvas;
    QToolButton* m_play;
    QLabel *m_time, *m_total;
    QSlider* m_scrub;
    QWidget* m_full = nullptr;
    QVector<QWidget*> m_wide;       // hidden when there's little room
};

}  // namespace rc
