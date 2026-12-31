// The timeline: tracks, clips, trimming, snapping, drag and drop.
#pragma once
#include "core/Document.h"
#include "engine/Player.h"
#include "engine/Thumbs.h"
#include <QAbstractScrollArea>
#include <QJsonObject>
#include <functional>

class QTimer;

namespace rc {

class Timeline : public QAbstractScrollArea {
    Q_OBJECT
public:
    static constexpr int kHeader = 128, kRuler = 26, kVideoH = 60, kAudioH = 46, kGap = 3;

    Timeline(Document* doc, Player* player, Thumbs* thumbs, QWidget* parent = nullptr);

    double zoom() const { return m_ppf; }                   // pixels per frame
    void setZoom(double ppf, double anchorX = -1);          // keeps the frame under anchorX in place
    void zoomToFit();
    bool snapping() const { return m_snap; }
    void setSnapping(bool on) { m_snap = on; }
    bool ripple() const { return m_ripple; }
    void setRipple(bool on) { m_ripple = on; }

    // Geometry, in viewport pixels (also used by the tests).
    double xOf(qint64 frame) const;
    qint64 frameAt(double x) const;
    QRect trackRect(int trackIndex) const;
    QRect clipRect(int clipId) const;
    int trackAt(int y) const;                               // index into project tracks, or -1

    // Editing commands on the selection; the main window's menus call these too.
    void split();
    void removeSelected(bool ripple);
    void copy();
    void cut();
    void paste();
    void duplicate();
    void selectAll();
    void freeze();
    void detach();
    void copyEffects();
    void pasteEffects();
    void followPlayhead();

    // Turns a library asset into an edit. Set by the main window, which owns importing.
    // track/frame < 0: use the playhead and a free track. clipId: clip under the cursor, or 0.
    std::function<bool(Project&, const QJsonObject&, int track, qint64 frame, int clipId, bool atEnd)> placeAsset;

signals:
    void zoomChanged(double ppf);
    void filesDropped(const QStringList& files, int track, qint64 frame);
    void assetDropped(const QJsonObject& asset, int track, qint64 frame, int clipId, bool atEnd);
    void inspectorTabWanted(const QString& name);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void scrollContentsBy(int, int) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    enum Mode { Idle, Scrub, Pressed, MoveClips, TrimL, TrimR, FadeL, FadeR, Band, TransLen };
    struct Hit { Mode mode = Idle; int clip = 0; int track = -1; bool transition = false, atEnd = false; };
    struct HeaderButton { QRect rect; QString icon, tip; bool on = false; std::function<void(Track&)> toggle; };

    const Project& shown() const { return m_ghostOn ? m_ghost : m_doc->project(); }
    void layoutTracks();
    void updateScroll();
    Hit hitTest(const QPoint& p) const;
    QVector<HeaderButton> headerButtons(int trackIndex) const;
    qint64 snap(qint64 frame, const QSet<int>& ignore, bool* snapped = nullptr) const;
    qint64 snapSpan(qint64 start, qint64 dur, const QSet<int>& ignore);
    void applyDrag(Project& p) const;
    void updateDrag(const QPoint& pos);
    void setGhost(const std::function<void(Project&)>& fn);
    void clearGhost();
    void updateDrop(const QPoint& pos, const QMimeData* mime);
    void drawClip(QPainter& p, const Project& pr, const Track& t, const Clip& c, const QRect& r);
    void drawThumbs(QPainter& p, const Clip& c, const MediaItem& m, const QRect& r);
    void drawWave(QPainter& p, const Clip& c, const MediaItem& m, const QRect& r);
    void drawRuler(QPainter& p);
    void drawHeaders(QPainter& p);

    Document* m_doc;
    Player* m_player;
    Thumbs* m_thumbs;
    double m_ppf = 4;
    bool m_snap = true, m_ripple = false;
    QVector<QRect> m_rows;                  // per project track, unscrolled y

    Mode m_mode = Idle;
    Hit m_hit;
    QPoint m_press, m_last;
    qint64 m_pressFrame = 0, m_delta = 0, m_target = 0;
    int m_trackDelta = 0;
    bool m_wasSelected = false, m_resumePlay = false;
    QSet<int> m_bandBase;
    QRect m_band;
    qint64 m_snapLine = -1;
    Project m_ghost;
    bool m_ghostOn = false;

    QJsonObject m_dropAsset;
    int m_dropClip = 0, m_dropTrack = -1;
    qint64 m_dropFrame = 0;
    bool m_dropAtEnd = false, m_dropFiles = false;
    QRect m_dropMark;

    QVector<edit::CopiedClip> m_clipboard;
    bool m_haveFx = false;
    Clip m_fx;
    QTimer* m_scroller;
};

}  // namespace rc
