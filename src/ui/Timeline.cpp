#include "ui/Timeline.h"
#include "engine/TextRenderer.h"
#include "engine/Catalog.h"
#include "ui/LibraryPanel.h"
#include "ui/Theme.h"
#include <QJsonDocument>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace rc {

Timeline::Timeline(Document* doc, Player* player, Thumbs* thumbs, QWidget* parent)
    : QAbstractScrollArea(parent), m_doc(doc), m_player(player), m_thumbs(thumbs) {
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    viewport()->setAcceptDrops(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setMinimumHeight(170);
    auto repaint = [this] { viewport()->update(); };
    connect(doc, &Document::changed, this, [this] { updateScroll(); viewport()->update(); });
    connect(doc, &Document::selectionChanged, this, repaint);
    connect(thumbs, &Thumbs::updated, this, repaint);
    connect(player, &Player::positionChanged, this, [this] { followPlayhead(); viewport()->update(); });
    // Keeps a drag going while the mouse rests against an edge.
    m_scroller = new QTimer(this);
    m_scroller->setInterval(25);
    connect(m_scroller, &QTimer::timeout, this, [this] {
        int dx = m_last.x() > viewport()->width() - 24 ? 18 : m_last.x() < kHeader + 14 && m_last.x() > kHeader - 60 ? -18 : 0;
        if (!dx || (m_mode != MoveClips && m_mode != TrimL && m_mode != TrimR && m_mode != Scrub && m_mode != Band)) return;
        int before = horizontalScrollBar()->value();
        if (dx > 0 && before + dx > horizontalScrollBar()->maximum()) horizontalScrollBar()->setMaximum(before + dx);
        horizontalScrollBar()->setValue(before + dx);
        if (horizontalScrollBar()->value() != before) updateDrag(m_last);
    });
    layoutTracks();
    updateScroll();
}

// ---------------------------------------------------------------- geometry
void Timeline::layoutTracks() {
    const Project& p = shown();
    m_rows.fill(QRect(), p.tracks.size());
    int y = kRuler + 6;
    auto v = edit::tracksOfKind(p, TrackKind::Video), a = edit::tracksOfKind(p, TrackKind::Audio);
    for (int i = int(v.size()) - 1; i >= 0; --i) { m_rows[v[i]] = QRect(0, y, 1, kVideoH); y += kVideoH + kGap; }
    y += 4;
    for (int i : a) { m_rows[i] = QRect(0, y, 1, kAudioH); y += kAudioH + kGap; }
}
void Timeline::updateScroll() {
    layoutTracks();
    int bottom = 0;
    for (const auto& r : m_rows) bottom = std::max(bottom, r.bottom());
    verticalScrollBar()->setRange(0, std::max(0, bottom + 30 - viewport()->height()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(24);
    int view = viewport()->width() - kHeader;
    qint64 len = shown().duration();
    double w = double(len) * m_ppf + view * 0.6;
    horizontalScrollBar()->setRange(0, int(std::clamp(w - view, 0.0, 2e9)));
    horizontalScrollBar()->setPageStep(std::max(1, view));
    horizontalScrollBar()->setSingleStep(40);
}
double Timeline::xOf(qint64 f) const { return kHeader + double(f) * m_ppf - horizontalScrollBar()->value(); }
qint64 Timeline::frameAt(double x) const {
    return std::max<qint64>(0, qint64(std::llround((x - kHeader + horizontalScrollBar()->value()) / m_ppf)));
}
QRect Timeline::trackRect(int i) const {
    if (i < 0 || i >= m_rows.size()) return {};
    return QRect(kHeader, m_rows[i].y() - verticalScrollBar()->value(), viewport()->width() - kHeader, m_rows[i].height());
}
int Timeline::trackAt(int y) const {
    for (int i = 0; i < m_rows.size(); ++i) {
        QRect r = trackRect(i);
        if (y >= r.top() - kGap / 2 - 1 && y <= r.bottom() + kGap / 2 + 1) return i;
    }
    return -1;
}
QRect Timeline::clipRect(int id) const {
    const Project& p = shown();
    int t = p.trackOf(id);
    if (t < 0) return {};
    const Clip* c = p.clip(id);
    QRect tr = trackRect(t);
    // Far-off edges are clamped: QPainter can't take coordinates in the billions.
    double x0 = std::clamp(xOf(c->start), -20000.0, 60000.0), x1 = std::clamp(xOf(c->end()), -20000.0, 60000.0);
    return QRect(QPoint(int(std::lround(x0)), tr.top()), QPoint(std::max(int(std::lround(x0)) + 1, int(std::lround(x1)) - 1), tr.bottom()));
}

void Timeline::setZoom(double z, double anchor) {
    z = std::clamp(z, 0.002, 60.0);
    if (anchor < 0) {
        double ph = xOf(m_player->position());
        anchor = ph >= kHeader && ph <= viewport()->width() ? ph : kHeader + (viewport()->width() - kHeader) / 2.0;
    }
    double f = (anchor - kHeader + horizontalScrollBar()->value()) / m_ppf;
    m_ppf = z;
    updateScroll();
    int want = int(std::clamp(f * m_ppf - (anchor - kHeader), 0.0, 2e9));
    if (want > horizontalScrollBar()->maximum()) horizontalScrollBar()->setMaximum(want);
    horizontalScrollBar()->setValue(want);
    viewport()->update();
    emit zoomChanged(m_ppf);
}
void Timeline::zoomToFit() {
    qint64 d = std::max<qint64>(m_doc->project().duration(), qint64(m_doc->project().fps() * 5));
    setZoom((viewport()->width() - kHeader - 40) / double(d), kHeader);
    horizontalScrollBar()->setValue(0);
}
void Timeline::followPlayhead() {
    if (m_mode != Idle) return;
    double x = xOf(m_player->position());
    if (x > viewport()->width() - 20 || x < kHeader) {
        double want = double(m_player->position()) * m_ppf - (m_player->playing() ? 40 : (viewport()->width() - kHeader) / 2.0);
        if (want > horizontalScrollBar()->maximum()) horizontalScrollBar()->setMaximum(int(std::min(want, 2e9)));
        horizontalScrollBar()->setValue(int(std::clamp(want, 0.0, 2e9)));
    }
}
void Timeline::resizeEvent(QResizeEvent*) { updateScroll(); }
void Timeline::scrollContentsBy(int, int) { viewport()->update(); }

// ---------------------------------------------------------------- hit testing and snapping
QVector<Timeline::HeaderButton> Timeline::headerButtons(int i) const {
    const Track& t = shown().tracks[i];
    QRect r = trackRect(i);
    int y = r.center().y() - 9, x = kHeader - 26;
    QVector<HeaderButton> b;
    auto add = [&](const QString& on, const QString& off, const QString& tip, bool active, std::function<void(Track&)> f) {
        b.append({QRect(x, y, 20, 20), active ? on : off, tip, active, std::move(f)});
        x -= 22;
    };
    add("lock", "unlock", t.locked ? "Unlock track" : "Lock track", t.locked, [](Track& k) { k.locked = !k.locked; });
    add("mute", "volume", t.muted ? "Unmute track" : "Mute track", t.muted, [](Track& k) { k.muted = !k.muted; });
    if (t.kind == TrackKind::Video) add("eyeoff", "eye", t.hidden ? "Show track" : "Hide track", t.hidden, [](Track& k) { k.hidden = !k.hidden; });
    return b;
}
Timeline::Hit Timeline::hitTest(const QPoint& p) const {
    Hit h;
    if (p.x() < kHeader) return h;
    if (p.y() < kRuler) { h.mode = Scrub; return h; }
    int ti = trackAt(p.y());
    h.track = ti;
    if (ti < 0) { h.mode = Band; return h; }
    const Project& pr = m_doc->project();
    const Track& t = pr.tracks[ti];
    QRect tr = trackRect(ti);
    for (const auto& s : edit::transitions(pr, t)) {
        QRect r(QPoint(int(xOf(s.a)), tr.top()), QPoint(int(xOf(s.b)) - 1, tr.top() + tr.height() * 3 / 5));
        if (r.width() < 6 || !r.contains(p)) continue;
        h.clip = s.owner;
        h.transition = true;
        h.atEnd = s.atEnd;
        h.mode = (p.x() < r.left() + 5 || p.x() > r.right() - 5) && r.width() > 16 ? TransLen : Pressed;
        return h;
    }
    // Later clips win on shared edges only by their own half, so both sides of a cut can be grabbed.
    for (const auto& c : t.clips) {
        QRect r = clipRect(c.id);
        if (!r.adjusted(0, 0, 1, 0).contains(p)) continue;
        h.clip = c.id;
        int grip = std::clamp(r.width() / 4, 1, 8);
        if (m_doc->selection().contains(c.id) && p.y() < r.top() + 12 && r.width() > 40) {
            bool sound = c.kind == ClipKind::Audio;
            double fi = xOf(c.start + c.fadeIn), fo = xOf(c.end() - c.fadeOut);
            if (sound && std::abs(p.x() - std::max(fi, r.left() + 5.0)) < 7) { h.mode = FadeL; return h; }
            if (sound && std::abs(p.x() - std::min(fo, r.right() - 5.0)) < 7) { h.mode = FadeR; return h; }
        }
        h.mode = p.x() < r.left() + grip ? TrimL : p.x() > r.right() - grip ? TrimR : Pressed;
        return h;
    }
    h.mode = Band;
    return h;
}

qint64 Timeline::snap(qint64 f, const QSet<int>& ignore, bool* snapped) const {
    if (snapped) *snapped = false;
    if (!m_snap) return f;
    double best = 8.5;
    qint64 out = f;
    auto offer = [&](qint64 c) {
        double d = std::abs(double(c - f)) * m_ppf;
        if (d < best) { best = d; out = c; if (snapped) *snapped = true; }
    };
    const Project& p = m_doc->project();
    offer(0);
    offer(m_player->position());
    for (const auto& m : p.markers) offer(m.frame);
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (!ignore.contains(c.id)) { offer(c.start); offer(c.end()); }
    return out;
}
qint64 Timeline::snapSpan(qint64 start, qint64 dur, const QSet<int>& ignore) {
    bool a = false, b = false;
    qint64 s = snap(start, ignore, &a), e = snap(start + dur, ignore, &b) - dur;
    m_snapLine = -1;
    if (a && (!b || std::llabs(s - start) <= std::llabs(e - start))) { m_snapLine = s; return s; }
    if (b && e >= 0) { m_snapLine = e + dur; return e; }
    return start;
}

// ---------------------------------------------------------------- dragging
void Timeline::setGhost(const std::function<void(Project&)>& fn) {
    m_ghost = m_doc->project();
    fn(m_ghost);
    m_ghostOn = true;
    layoutTracks();
}
void Timeline::clearGhost() {
    m_ghostOn = false;
    m_ghost = {};
    m_snapLine = -1;
    updateScroll();
}
// The same function draws the ghost during a drag and makes the edit at the end.
void Timeline::applyDrag(Project& p) const {
    switch (m_mode) {
    case MoveClips: {
        const Clip* c = p.clip(m_hit.clip);
        if (c) edit::moveClips(p, m_doc->selection(), m_delta, m_trackDelta, edit::trackKindFor(*c));
        break;
    }
    case TrimL: edit::trimStart(p, m_hit.clip, m_target, m_ripple); break;
    case TrimR: edit::trimEnd(p, m_hit.clip, m_target, m_ripple); break;
    case FadeL: if (Clip* c = p.clip(m_hit.clip)) c->fadeIn = int(std::clamp<qint64>(m_target - c->start, 0, c->dur - c->fadeOut)); break;
    case FadeR: if (Clip* c = p.clip(m_hit.clip)) c->fadeOut = int(std::clamp<qint64>(c->end() - m_target, 0, c->dur - c->fadeIn)); break;
    case TransLen:
        if (Clip* c = p.clip(m_hit.clip)) {
            Transition& tr = m_hit.atEnd ? c->transOut : c->transIn;
            qint64 cut = m_hit.atEnd ? c->end() : c->start;
            bool centred = !m_hit.atEnd && p.previousTouching(p.tracks[p.trackOf(c->id)], *c);
            tr.dur = int(std::clamp<qint64>(std::llabs(m_target - cut) * (centred ? 2 : 1), 2, qint64(p.fps() * 10)));
        }
        break;
    default: break;
    }
}
void Timeline::updateDrag(const QPoint& pos) {
    m_last = pos;
    const Project& p = m_doc->project();
    qint64 f = frameAt(pos.x());
    switch (m_mode) {
    case Scrub: {
        bool s = false;
        qint64 to = std::min(f, std::max<qint64>(0, p.duration()));
        if (!p.markers.isEmpty())
            for (const auto& m : p.markers)
                if (std::abs(double(m.frame - f)) * m_ppf < 6) to = m.frame;
        Q_UNUSED(s);
        m_player->seek(to);
        return;
    }
    case MoveClips: {
        const Clip* c = p.clip(m_hit.clip);
        if (!c) return;
        qint64 want = c->start + f - m_pressFrame;
        m_delta = std::max<qint64>(-c->start, snapSpan(std::max<qint64>(0, want), c->dur, m_doc->selection()) - c->start);
        // Which lane is the mouse over, counted from this clip's own?
        TrackKind kind = edit::trackKindFor(*c);
        auto lanes = edit::tracksOfKind(p, kind);
        int home = int(lanes.indexOf(p.trackOf(c->id)));
        clearGhost();
        int over = trackAt(pos.y()), lane = home;
        if (over >= 0 && p.tracks[over].kind == kind) lane = int(lanes.indexOf(over));
        else if (kind == TrackKind::Video && !lanes.isEmpty() && pos.y() < trackRect(lanes.last()).top()) lane = int(lanes.size());
        else if (kind == TrackKind::Audio && !lanes.isEmpty() && pos.y() > trackRect(lanes.last()).bottom()) lane = int(lanes.size());
        else if (over >= 0) lane = 0;           // over the other kind of track: nearest is the first
        m_trackDelta = lane - home;
        qint64 line = -1;
        snapSpan(std::max<qint64>(0, want), c->dur, m_doc->selection());
        line = m_snapLine;
        setGhost([this](Project& g) { applyDrag(g); });
        m_snapLine = line;
        break;
    }
    case TrimL: case TrimR: case FadeL: case FadeR: case TransLen: {
        bool s = false;
        m_target = m_mode == TrimL || m_mode == TrimR ? snap(f, {m_hit.clip}, &s) : f;
        setGhost([this](Project& g) { applyDrag(g); });
        m_snapLine = s ? m_target : -1;
        if (const Clip* c = m_ghost.clip(m_hit.clip)) {
            QString tip;
            if (m_mode == TrimL || m_mode == TrimR) tip = timecode(c->dur, p.fps());
            else if (m_mode == FadeL) tip = QString("Fade in %1 s").arg(c->fadeIn / p.fps(), 0, 'f', 1);
            else if (m_mode == FadeR) tip = QString("Fade out %1 s").arg(c->fadeOut / p.fps(), 0, 'f', 1);
            else tip = QString("%1 s").arg((m_hit.atEnd ? c->transOut : c->transIn).dur / p.fps(), 0, 'f', 1);
            QToolTip::showText(viewport()->mapToGlobal(pos + QPoint(12, 14)), tip, viewport());
        }
        break;
    }
    case Band: {
        m_band = QRect(m_press, pos).normalized();
        QSet<int> ids = m_bandBase;
        for (const auto& t : p.tracks)
            for (const auto& c : t.clips)
                if (!t.locked && clipRect(c.id).intersects(m_band)) ids.insert(c.id);
        m_doc->select(ids);
        break;
    }
    default: break;
    }
    viewport()->update();
}

void Timeline::mousePressEvent(QMouseEvent* e) {
    setFocus();
    const QPoint pos = e->position().toPoint();
    m_press = m_last = pos;
    if (e->button() != Qt::LeftButton) return;
    if (pos.x() < kHeader) {
        int t = pos.y() >= kRuler ? trackAt(pos.y()) : -1;
        if (t < 0) return;
        for (auto& b : headerButtons(t))
            if (b.rect.contains(pos)) {
                auto f = b.toggle;
                m_doc->edit(b.tip, [t, f](Project& p) { f(p.tracks[t]); });
                return;
            }
        return;
    }
    m_hit = hitTest(pos);
    m_pressFrame = frameAt(pos.x());
    m_wasSelected = false;
    if (m_hit.mode == Scrub) {
        m_resumePlay = m_player->playing();
        m_player->pause();
        m_mode = Scrub;
        m_scroller->start();
        updateDrag(pos);
        return;
    }
    const bool add = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
    if (m_hit.transition) {
        m_doc->selectTransition(m_hit.clip, m_hit.atEnd);
        m_mode = m_hit.mode == TransLen && !m_doc->project().tracks[m_hit.track].locked ? TransLen : Idle;
        m_target = m_pressFrame;
        return;
    }
    if (m_hit.mode == Band) {
        m_bandBase = add ? m_doc->selection() : QSet<int>{};
        if (!add) m_doc->select({});
        m_mode = Band;
        m_band = {};
        m_scroller->start();
        return;
    }
    QSet<int> sel = m_doc->selection();
    m_wasSelected = sel.contains(m_hit.clip);
    if (!m_wasSelected) m_doc->select(add ? sel + QSet<int>{m_hit.clip} : QSet<int>{m_hit.clip});
    else if (add) { m_doc->select(sel - QSet<int>{m_hit.clip}); m_mode = Idle; return; }
    if (m_doc->project().tracks[m_hit.track].locked) { m_mode = Idle; return; }
    m_mode = m_hit.mode;
    if (m_mode == TrimL || m_mode == TrimR || m_mode == FadeL || m_mode == FadeR) {
        // Nothing moves until the mouse does.
        const Clip* c = m_doc->project().clip(m_hit.clip);
        m_target = m_mode == TrimL ? c->start : m_mode == TrimR ? c->end() : m_mode == FadeL ? c->start + c->fadeIn : c->end() - c->fadeOut;
    }
}
void Timeline::mouseMoveEvent(QMouseEvent* e) {
    const QPoint pos = e->position().toPoint();
    if (!(e->buttons() & Qt::LeftButton)) {
        Qt::CursorShape c = Qt::ArrowCursor;
        QString tip;
        if (pos.x() < kHeader) {
            int t = pos.y() >= kRuler ? trackAt(pos.y()) : -1;
            if (t >= 0) for (auto& b : headerButtons(t)) if (b.rect.contains(pos)) { c = Qt::PointingHandCursor; tip = b.tip; }
        } else {
            Hit h = hitTest(pos);
            if (h.mode == TrimL || h.mode == TrimR || h.mode == TransLen) c = Qt::SizeHorCursor;
            else if (h.mode == FadeL || h.mode == FadeR) c = Qt::PointingHandCursor;
        }
        viewport()->setCursor(c);
        viewport()->setToolTip(tip);
        return;
    }
    if (m_mode == Pressed) {
        if ((pos - m_press).manhattanLength() < 5) return;
        m_mode = MoveClips;
        m_scroller->start();
    } else if (m_mode != Idle && !m_scroller->isActive()) {
        if ((pos - m_press).manhattanLength() < 2) return;
        m_scroller->start();
    }
    if (m_mode != Idle) updateDrag(pos);
}
void Timeline::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    m_scroller->stop();
    Mode m = m_mode;
    if (m_ghostOn) {
        static const QHash<int, QString> names{{MoveClips, "Move clip"}, {TrimL, "Trim clip"}, {TrimR, "Trim clip"}, {FadeL, "Fade in"}, {FadeR, "Fade out"}, {TransLen, "Transition length"}};
        clearGhost();
        m_doc->edit(names.value(m), [this](Project& p) { applyDrag(p); });
    } else if (m == Pressed && m_wasSelected && m_doc->selection().size() > 1) {
        m_doc->select({m_hit.clip});            // plain click inside a group selects just that one
    } else if (m == Band && m_band.isNull() && m_press.y() >= kRuler) {
        m_player->seek(std::min(m_pressFrame, m_doc->project().duration()));
    }
    m_mode = Idle;
    m_band = {};
    if (m == Scrub && m_resumePlay) m_player->play();
    m_resumePlay = false;
    updateScroll();
    viewport()->update();
}
void Timeline::mouseDoubleClickEvent(QMouseEvent* e) {
    Hit h = hitTest(e->position().toPoint());
    if (!h.clip || h.transition) return;
    const Clip* c = m_doc->project().clip(h.clip);
    if (!c) return;
    m_doc->select({h.clip});
    emit inspectorTabWanted(c->kind == ClipKind::Title ? "Text" : c->kind == ClipKind::Audio ? "Audio" : c->kind == ClipKind::Shape ? "Shape" : c->kind == ClipKind::Color ? "Colour" : "Video");
}
void Timeline::wheelEvent(QWheelEvent* e) {
    QPoint d = e->angleDelta();
    if (e->modifiers() & Qt::ControlModifier) {
        setZoom(m_ppf * std::pow(1.0015, d.y()), std::max<double>(kHeader, e->position().x()));
    } else if (d.x() || (e->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)) || verticalScrollBar()->maximum() == 0) {
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - (d.x() ? d.x() : d.y()));
    } else {
        verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y() / 2);
    }
    e->accept();
}
void Timeline::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape && m_mode != Idle) {     // abandon the drag
        m_mode = Idle;
        m_scroller->stop();
        clearGhost();
        m_band = {};
        viewport()->update();
        return;
    }
    e->ignore();
}

// ---------------------------------------------------------------- commands
void Timeline::split() {
    qint64 f = m_player->position();
    QSet<int> only;
    for (int id : m_doc->selection()) {
        const Clip* c = m_doc->project().clip(id);
        if (c && f > c->start && f < c->end()) only.insert(id);
    }
    m_doc->edit("Split", [&](Project& p) { edit::splitAll(p, f, only); });
}
void Timeline::removeSelected(bool ripple) {
    if (int owner = m_doc->transitionOwner()) {
        bool end = m_doc->transitionAtEnd();
        m_doc->edit("Remove transition", [&](Project& p) { if (Clip* c = p.clip(owner)) (end ? c->transOut : c->transIn) = {}; });
        return;
    }
    QSet<int> ids = m_doc->selection();
    if (!ids.isEmpty()) m_doc->edit("Delete", [&](Project& p) { edit::deleteClips(p, ids, ripple || m_ripple); });
}
void Timeline::copy() {
    if (!m_doc->selection().isEmpty()) m_clipboard = edit::copyClips(m_doc->project(), m_doc->selection());
}
void Timeline::cut() {
    copy();
    removeSelected(false);
}
void Timeline::paste() {
    if (m_clipboard.isEmpty()) return;
    QVector<int> ids;
    m_doc->edit("Paste", [&](Project& p) {
        // Media removed from the project since copying can't be pasted back.
        auto ok = m_clipboard;
        ok.removeIf([&](const edit::CopiedClip& c) { return c.clip.fromMedia() && !p.mediaById(c.clip.mediaId); });
        ids = edit::pasteClips(p, ok, m_player->position());
    });
    m_doc->select(QSet<int>(ids.begin(), ids.end()));
}
void Timeline::duplicate() {
    auto clips = edit::copyClips(m_doc->project(), m_doc->selection());
    if (clips.isEmpty()) return;
    qint64 end = 0;
    for (const auto& c : clips) end = std::max(end, c.clip.end());
    QVector<int> ids;
    m_doc->edit("Duplicate", [&](Project& p) { ids = edit::pasteClips(p, clips, end); });
    m_doc->select(QSet<int>(ids.begin(), ids.end()));
}
void Timeline::selectAll() {
    QSet<int> ids;
    for (const auto& t : m_doc->project().tracks)
        if (!t.locked) for (const auto& c : t.clips) ids.insert(c.id);
    m_doc->select(ids);
}
void Timeline::freeze() {
    int made = 0;
    m_doc->edit("Freeze frame", [&](Project& p) { made = edit::freezeFrame(p, m_doc->primary(), m_player->position(), p.toFrames(2)); });
    if (made) m_doc->select({made});
}
void Timeline::detach() {
    QSet<int> ids = m_doc->selection();
    m_doc->edit("Detach audio", [&](Project& p) { for (int id : ids) edit::detachAudio(p, id); });
}
void Timeline::copyEffects() {
    if (const Clip* c = m_doc->project().clip(m_doc->primary())) { m_fx = *c; m_haveFx = true; }
}
void Timeline::pasteEffects() {
    if (!m_haveFx) return;
    m_doc->edit("Paste look", [&](Project& p) {
        for (int id : m_doc->selection())
            if (Clip* c = p.clip(id); c && c->visual()) { c->effects = m_fx.effects; c->color = m_fx.color; c->blend = m_fx.blend; }
    });
}

void Timeline::contextMenuEvent(QContextMenuEvent* e) {
    const QPoint pos = e->pos();
    QMenu menu;
    if (pos.x() < kHeader || pos.y() < kRuler) {
        int t = pos.y() >= kRuler ? trackAt(pos.y()) : -1;
        menu.addAction("Add video track", this, [this] { m_doc->edit("Add track", [](Project& p) { edit::addTrack(p, TrackKind::Video); }); });
        menu.addAction("Add audio track", this, [this] { m_doc->edit("Add track", [](Project& p) { edit::addTrack(p, TrackKind::Audio); }); });
        if (t >= 0) {
            auto* a = menu.addAction("Delete this track", this, [this, t] { m_doc->edit("Delete track", [t](Project& p) { edit::removeTrack(p, t); }); });
            a->setEnabled(edit::tracksOfKind(m_doc->project(), m_doc->project().tracks[t].kind).size() > 1);
        }
        menu.exec(e->globalPos());
        return;
    }
    Hit h = hitTest(pos);
    qint64 f = frameAt(pos.x());
    if (h.transition) {
        m_doc->selectTransition(h.clip, h.atEnd);
        menu.addAction("Remove transition", this, [this] { removeSelected(false); });
        menu.exec(e->globalPos());
        return;
    }
    if (h.clip && !m_doc->selection().contains(h.clip)) m_doc->select({h.clip});
    if (!h.clip) {
        menu.addAction("Paste", QKeySequence::Paste, this, &Timeline::paste)->setEnabled(!m_clipboard.isEmpty());
        int t = h.track;
        menu.addAction("Close this gap", this, [this, t, f] { m_doc->edit("Close gap", [&](Project& p) { edit::closeGap(p, t, f); }); })->setEnabled(t >= 0);
        menu.addAction("Select all", QKeySequence::SelectAll, this, &Timeline::selectAll);
        menu.exec(e->globalPos());
        return;
    }
    const Clip c = *m_doc->project().clip(h.clip);
    const MediaItem* m = m_doc->project().mediaById(c.mediaId);
    menu.addAction("Cut", QKeySequence::Cut, this, &Timeline::cut);
    menu.addAction("Copy", QKeySequence::Copy, this, &Timeline::copy);
    menu.addAction("Paste", QKeySequence::Paste, this, &Timeline::paste)->setEnabled(!m_clipboard.isEmpty());
    menu.addAction("Duplicate", QKeySequence("Ctrl+D"), this, &Timeline::duplicate);
    menu.addSeparator();
    menu.addAction("Split at playhead", QKeySequence("Ctrl+B"), this, &Timeline::split);
    menu.addAction("Delete", QKeySequence::Delete, this, [this] { removeSelected(false); });
    menu.addAction("Delete and close gap", QKeySequence("Shift+Del"), this, [this] { removeSelected(true); });
    menu.addSeparator();
    if (c.timed()) {
        auto* sm = menu.addMenu("Speed");
        for (double v : {0.25, 0.5, 1.0, 1.5, 2.0, 4.0, 8.0})
            sm->addAction(QString::number(v) + "x", this, [this, v] {
                QSet<int> ids = m_doc->selection();
                m_doc->edit("Speed", [&](Project& p) { for (int id : ids) edit::setSpeed(p, id, v); });
            });
        menu.addAction(c.reverse ? "Play forwards" : "Play in reverse", this, [this, on = !c.reverse] {
            QSet<int> ids = m_doc->selection();
            m_doc->edit("Reverse", [&](Project& p) { for (int id : ids) if (Clip* k = p.clip(id); k && k->timed()) k->reverse = on; });
        });
    }
    if (c.kind == ClipKind::Video) {
        menu.addAction("Freeze frame at playhead", this, &Timeline::freeze);
        menu.addAction("Detach audio", this, &Timeline::detach)->setEnabled(m && m->hasAudio && !c.freeze);
    }
    if (c.kind == ClipKind::Video || c.kind == ClipKind::Audio)
        menu.addAction(c.muted ? "Unmute" : "Mute", this, [this, on = !c.muted] {
            QSet<int> ids = m_doc->selection();
            m_doc->edit("Mute", [&](Project& p) { for (int id : ids) if (Clip* k = p.clip(id)) k->muted = on; });
        });
    menu.addSeparator();
    auto* tm = menu.addMenu("Transition at start");
    auto* te = menu.addMenu("Transition at end");
    for (auto* q : {tm, te})
        for (const auto& t : transitionDefs())
            q->addAction(t.name, this, [this, id = c.id, end = q == te, tid = t.id] {
                m_doc->edit("Add transition", [&](Project& p) { edit::setTransition(p, id, end, {tid, int(p.toFrames(1))}); });
            });
    if (c.visual()) {
        menu.addAction("Copy look (colour and effects)", this, &Timeline::copyEffects);
        menu.addAction("Paste look", this, &Timeline::pasteEffects)->setEnabled(m_haveFx);
    }
    menu.exec(e->globalPos());
}

// ---------------------------------------------------------------- drops from the library or Explorer
void Timeline::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasFormat(kAssetMime) || e->mimeData()->hasUrls()) e->acceptProposedAction();
}
void Timeline::updateDrop(const QPoint& pos, const QMimeData* mime) {
    clearGhost();
    m_dropMark = {};
    m_dropClip = 0;
    m_dropFiles = !mime->hasFormat(kAssetMime);
    m_dropAsset = m_dropFiles ? QJsonObject() : QJsonDocument::fromJson(mime->data(kAssetMime)).object();
    m_dropTrack = trackAt(pos.y());
    m_dropFrame = frameAt(std::max(pos.x(), kHeader));
    QString type = m_dropAsset["type"].toString();
    const Project& p = m_doc->project();
    if (type == "effect" || type == "transition") {
        // Land on the clip under the mouse; a transition goes to its nearer end.
        if (m_dropTrack >= 0)
            for (const auto& c : p.tracks[m_dropTrack].clips) {
                QRect r = clipRect(c.id);
                if (!r.adjusted(-6, 0, 6, 0).contains(pos)) continue;
                m_dropClip = c.id;
                m_dropAtEnd = pos.x() > r.center().x();
                m_dropMark = r;
                if (type == "transition") {
                    int w = std::clamp(r.width() / 3, 6, 40);
                    m_dropMark = m_dropAtEnd ? QRect(r.right() - w, r.top(), w, r.height()) : QRect(r.left(), r.top(), w, r.height());
                }
                break;
            }
    } else if (!m_dropFiles && placeAsset) {
        Project probe = p;
        // Snap the start of the clip that would be created.
        m_dropFrame = snap(m_dropFrame, {});
        int t = m_dropTrack;
        qint64 f = m_dropFrame;
        setGhost([&](Project& g) { placeAsset(g, m_dropAsset, t, f, 0, false); });
    } else if (m_dropTrack >= 0) {
        QRect r = trackRect(m_dropTrack);
        m_dropMark = QRect(int(xOf(m_dropFrame)), r.top(), 90, r.height());
    }
    viewport()->update();
}
void Timeline::dragMoveEvent(QDragMoveEvent* e) {
    updateDrop(e->position().toPoint(), e->mimeData());
    QString type = m_dropAsset["type"].toString();
    if ((type == "effect" || type == "transition") && !m_dropClip) e->ignore();
    else e->acceptProposedAction();
}
void Timeline::dragLeaveEvent(QDragLeaveEvent*) {
    clearGhost();
    m_dropMark = {};
    viewport()->update();
}
void Timeline::dropEvent(QDropEvent* e) {
    updateDrop(e->position().toPoint(), e->mimeData());
    clearGhost();
    m_dropMark = {};
    e->acceptProposedAction();
    if (m_dropFiles) {
        QStringList files;
        for (const auto& u : e->mimeData()->urls()) if (u.isLocalFile()) files << u.toLocalFile();
        emit filesDropped(files, m_dropTrack, m_dropFrame);
    } else {
        emit assetDropped(m_dropAsset, m_dropTrack, m_dropFrame, m_dropClip, m_dropAtEnd);
    }
    viewport()->update();
}

// ---------------------------------------------------------------- painting
static QColor baseColor(const Clip& c) {
    switch (c.kind) {
    case ClipKind::Video: return theme::clipVideo;
    case ClipKind::Image: return theme::clipImage;
    case ClipKind::Audio: return theme::clipAudio;
    case ClipKind::Title: return theme::clipTitle;
    default: return theme::clipShape;
    }
}

void Timeline::drawThumbs(QPainter& p, const Clip& c, const MediaItem& m, const QRect& r) {
    if (m.width <= 0 || r.height() < 10) return;
    double tw = std::clamp(double(r.height()) * m.width / m.height, 12.0, 400.0);
    const Project& pr = shown();
    // One picture per tile. Times are rounded to a grid that only changes with big zoom steps, so
    // scrolling and small zooms reuse what is already there.
    double secPerTile = tw / m_ppf / pr.fps() * (c.timed() ? c.speed : 1);
    double grid = std::pow(2.0, std::floor(std::log2(std::max(0.05, secPerTile))));
    int first = std::max(0, int((kHeader - xOf(c.start)) / tw));
    double x0 = xOf(c.start);
    for (int i = first;; ++i) {
        double x = x0 + i * tw;
        if (x > r.right() || x > viewport()->width()) break;
        double t = c.sourceTime((i + 0.5) * tw / m_ppf, pr.fps());
        t = std::clamp(t, 0.0, std::max(0.0, m.duration - 0.05));
        QImage img = m_thumbs->frame(m, m.isImage ? 0 : std::floor(t / grid) * grid);
        if (img.width() > 1) p.drawImage(QRectF(x, r.top(), tw + 0.5, r.height()), img);
    }
}
void Timeline::drawWave(QPainter& p, const Clip& c, const MediaItem& m, const QRect& r) {
    auto pk = m_thumbs->peaks(m);
    if (!pk || pk->empty()) return;
    int a = std::max(r.left(), kHeader), b = std::min(r.right(), viewport()->width());
    double fps = shown().fps(), x0 = xOf(c.start), mid = r.bottom() + 1, h = r.height();
    QVector<QLineF> lines;
    lines.reserve(std::max(0, b - a));
    for (int x = a; x <= b; ++x) {
        double f0 = (x - x0) / m_ppf, f1 = (x + 1 - x0) / m_ppf;
        double t0 = c.sourceTime(f0, fps), t1 = c.sourceTime(f1, fps);
        if (t0 > t1) std::swap(t0, t1);
        qint64 i0 = qint64(t0 * kPeaksPerSecond), i1 = std::max(i0 + 1, qint64(std::ceil(t1 * kPeaksPerSecond)));
        i0 = std::clamp<qint64>(i0, 0, qint64(pk->size()));
        i1 = std::clamp<qint64>(i1, 0, qint64(pk->size()));
        int v = 0;
        qint64 step = std::max<qint64>(1, (i1 - i0) / 64);
        for (qint64 i = i0; i < i1; i += step) v = std::max<int>(v, (*pk)[size_t(i)]);
        double g = c.muted ? 0.35 : c.volume.at(f0);
        if (c.fadeIn && f0 < c.fadeIn) g *= f0 / c.fadeIn;
        if (c.fadeOut && f0 > c.dur - c.fadeOut) g *= (c.dur - f0) / c.fadeOut;
        double y = std::min(1.0, std::sqrt(v / 255.0) * std::sqrt(std::max(0.0, g))) * h;
        if (y >= 0.5) lines << QLineF(x + 0.5, mid - y, x + 0.5, mid);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(c.kind == ClipKind::Audio ? QColor(0x7d, 0xe0, 0xb8, 210) : QColor(255, 255, 255, 120));
    p.drawLines(lines);
    p.setRenderHint(QPainter::Antialiasing);
}

void Timeline::drawClip(QPainter& p, const Project& pr, const Track& t, const Clip& c, const QRect& r) {
    if (r.right() < kHeader || r.left() > viewport()->width()) return;
    const MediaItem* m = pr.mediaById(c.mediaId);
    bool sel = m_doc->selection().contains(c.id);
    QColor base = m && m->missing && c.fromMedia() ? QColor(0x7a, 0x2b, 0x30) : baseColor(c);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(r).adjusted(0.5, 0.5, 0.5, 0.5), 4, 4);
    p.save();
    p.setClipPath(shape, Qt::IntersectClip);
    p.fillRect(r, base);
    const bool audio = c.kind == ClipKind::Audio;
    QRect body = r.adjusted(0, 15, 0, 0);
    if (m && c.visual() && c.fromMedia() && !m->missing) {
        bool wave = m->hasAudio && !c.freeze && r.height() > 40;
        QRect pic = wave ? body.adjusted(0, 0, 0, -14) : body;
        drawThumbs(p, c, *m, pic);
        if (wave) drawWave(p, c, *m, QRect(body.left(), body.bottom() - 13, body.width(), 14));
    } else if (m && audio && !m->missing) {
        drawWave(p, c, *m, body.adjusted(0, 1, 0, -2));
    } else if (c.kind == ClipKind::Title) {
        QFont f = font();
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(255, 255, 255, 215));
        p.drawText(body.adjusted(8, 0, -4, 0), Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(QString(c.text.text).replace('\n', "  "), Qt::ElideRight, std::max(0, body.width() - 12)));
    } else if (c.kind == ClipKind::Shape && body.width() > 16) {
        double k = std::min(44.0 / std::max(1.0, c.shape.w), (body.height() - 8.0) / std::max(1.0, c.shape.h));
        QRectF box(body.left() + 8, 0, c.shape.w * k, c.shape.h * k);
        box.moveCenter(QPointF(box.center().x(), body.center().y() + 0.5));
        p.fillPath(shapePath(c.shape.shape, box), c.shape.fill);
    } else if (c.kind == ClipKind::Color) {
        p.fillRect(QRect(body.left() + 6, body.center().y() - 10, std::min(36, body.width() - 12), 20), c.shape.fill);
    }
    if (audio && (c.fadeIn || c.fadeOut)) {
        QPolygonF pg;
        double fi = xOf(c.start + c.fadeIn), fo = xOf(c.end() - c.fadeOut);
        if (c.fadeIn) { pg << QPointF(r.left(), r.top()) << QPointF(fi, r.top()) << QPointF(r.left(), r.bottom() + 1); p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 90)); p.drawPolygon(pg); }
        pg.clear();
        if (c.fadeOut) { pg << QPointF(r.right() + 1, r.top()) << QPointF(fo, r.top()) << QPointF(r.right() + 1, r.bottom() + 1); p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 90)); p.drawPolygon(pg); }
    }
    // name strip
    p.fillRect(QRect(r.left(), r.top(), r.width(), 15), base.darker(125));
    QStringList tags;
    if (c.timed() && std::abs(c.speed - 1) > 1e-6) tags << QString::number(c.speed, 'g', 3) + "x";
    if (c.reverse) tags << "reverse";
    if (c.freeze) tags << "freeze";
    if (c.muted && c.kind != ClipKind::Image) tags << "muted";
    if (!c.effects.isEmpty() || !c.color.isDefault()) tags << "fx";
    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    int tx = std::max(r.left(), kHeader) + 6, right = r.right() - 5;
    if (!tags.isEmpty() && r.width() > 70) {
        QString s = tags.join("  ");
        int w = p.fontMetrics().horizontalAdvance(s);
        p.setPen(QColor(0xff, 0xc9, 0xa8));
        p.drawText(QRect(right - w, r.top(), w, 15), Qt::AlignVCenter, s);
        right -= w + 6;
    }
    if (right - tx > 14) {
        p.setPen(QColor(255, 255, 255, 220));
        p.drawText(QRect(tx, r.top(), right - tx, 15), Qt::AlignVCenter, p.fontMetrics().elidedText(c.name, Qt::ElideRight, right - tx));
    }
    if (t.hidden || t.locked) p.fillRect(r, QColor(0x13, 0x15, 0x19, t.hidden ? 150 : 80));
    p.restore();

    if (sel) {
        // Keyframes of the selected clip.
        p.setPen(Qt::NoPen);
        p.setBrush(theme::accent);
        for (const Anim* a : {&c.x, &c.y, &c.scale, &c.rot, &c.opacity, &c.volume})
            for (const auto& k : a->keys) {
                if (k.frame < 0 || k.frame > c.dur) continue;
                double x = xOf(c.start + k.frame), y = r.bottom() - 6;
                if (x < kHeader) continue;
                p.drawPolygon(QPolygonF({{x, y - 4}, {x + 4, y}, {x, y + 4}, {x - 4, y}}));
            }
        p.setPen(QPen(theme::accent, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(r).adjusted(1, 1, 0, 0), 4, 4);
        if (audio && r.width() > 40) {
            p.setPen(QPen(QColor("#1a100b"), 1));
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(std::max(xOf(c.start + c.fadeIn), r.left() + 5.0), r.top() + 5.0), 4, 4);
            p.drawEllipse(QPointF(std::min(xOf(c.end() - c.fadeOut), r.right() - 5.0), r.top() + 5.0), 4, 4);
        }
    } else {
        p.setPen(QPen(QColor(0, 0, 0, 110), 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
    }
}

void Timeline::drawRuler(QPainter& p) {
    const Project& pr = shown();
    p.fillRect(QRect(0, 0, viewport()->width(), kRuler), theme::panel);
    double fps = pr.fps(), pxPerSec = m_ppf * fps;
    static const double steps[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1200, 1800, 3600, 7200, 18000, 36000};
    qint64 step = 0;        // frames between labels
    for (int f : {1, 2, 5, 10}) if (!step && f < fps && f * m_ppf >= 78) step = f;
    for (double s : steps) if (!step && s * pxPerSec >= 78) step = pr.toFrames(s);
    if (!step) step = pr.toFrames(72000);
    int sub = step >= 10 ? 10 : step >= 5 ? 5 : int(step);
    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    p.setRenderHint(QPainter::Antialiasing, false);
    qint64 a = std::max<qint64>(0, frameAt(kHeader) / step * step), end = frameAt(viewport()->width()) + step;
    for (qint64 k = a; k <= end; k += step) {
        for (int i = 0; i < sub; ++i) {
            double x = xOf(k) + double(step) * m_ppf * i / sub;
            if (x < kHeader) continue;
            p.setPen(QColor(0x4b, 0x52, 0x5f));
            p.drawLine(QPointF(x, i ? kRuler - 5 : kRuler - 10), QPointF(x, kRuler - 1));
        }
        double x = xOf(k);
        if (x < kHeader - 60) continue;
        p.setPen(theme::dim);
        QString s = timecode(k, fps);
        p.drawText(QPointF(x + 4, 13), step < qint64(fps) ? s : s.left(8));
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (const auto& m : pr.markers) {
        double x = xOf(m.frame);
        if (x < kHeader) continue;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#4aa8ff"));
        p.drawPolygon(QPolygonF({{x - 5, 12}, {x + 5, 12}, {x + 5, 19}, {x, 25}, {x - 5, 19}}));
    }
}
void Timeline::drawHeaders(QPainter& p) {
    const Project& pr = shown();
    p.fillRect(QRect(0, 0, kHeader, viewport()->height()), theme::panel);
    int vn = 0, an = 0;
    for (int i = 0; i < pr.tracks.size(); ++i) {
        const Track& t = pr.tracks[i];
        QString name = t.kind == TrackKind::Video ? QString("Video %1").arg(++vn) : QString("Audio %1").arg(++an);
        QRect r = trackRect(i);
        r.setLeft(0);
        r.setWidth(kHeader - 2);
        if (r.bottom() < kRuler) continue;
        p.fillRect(r, QColor(0x20, 0x24, 0x2b));
        QFont f = font();
        f.setPixelSize(11);
        p.setFont(f);
        p.setPen(t.hidden || t.muted ? theme::dim : theme::text);
        p.drawText(r.adjusted(10, 0, 0, 0), Qt::AlignVCenter, name);
        for (const auto& b : headerButtons(i))
            p.drawPixmap(b.rect.topLeft() + QPoint(2, 2), theme::pixmap(b.icon, 16, b.on ? theme::accent : theme::dim, devicePixelRatioF()));
    }
    p.fillRect(QRect(0, 0, kHeader, kRuler), theme::panel);
    p.fillRect(QRect(kHeader - 1, 0, 1, viewport()->height()), theme::line);
}

void Timeline::paintEvent(QPaintEvent*) {
    QPainter p(viewport());
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.fillRect(viewport()->rect(), theme::bg);
    const Project& pr = shown();
    if (m_rows.size() != pr.tracks.size()) layoutTracks();
    p.save();
    p.setClipRect(QRect(kHeader, kRuler, viewport()->width() - kHeader, viewport()->height() - kRuler));
    bool any = false;
    for (int i = 0; i < pr.tracks.size(); ++i) {
        const Track& t = pr.tracks[i];
        QRect tr = trackRect(i);
        p.fillRect(tr, QColor(0x1a, 0x1d, 0x22));
        for (const auto& c : t.clips) { drawClip(p, pr, t, c, clipRect(c.id)); any = true; }
        for (const auto& s : edit::transitions(pr, t)) {
            QRectF r(xOf(s.a), tr.top() + 15, std::max(4.0, double(s.b - s.a) * m_ppf), tr.height() * 0.45);
            if (r.right() < kHeader || r.left() > viewport()->width()) continue;
            bool on = m_doc->transitionOwner() == s.owner && m_doc->transitionAtEnd() == s.atEnd;
            p.setPen(QPen(on ? theme::accent : QColor(255, 255, 255, 170), on ? 2 : 1));
            p.setBrush(QColor(0x22, 0x26, 0x2e, 215));
            p.drawRoundedRect(r, 3, 3);
            if (r.width() > 20) p.drawPixmap(QPointF(r.center().x() - 7, r.center().y() - 7), theme::pixmap("transition", 14, on ? theme::accent : Qt::white));
        }
    }
    if (!any && !m_dropMark.isValid()) {
        p.setPen(theme::dim);
        p.drawText(QRect(kHeader, kRuler, viewport()->width() - kHeader, std::min(viewport()->height() - kRuler, 190)), Qt::AlignCenter, "Drag media here to start your video");
    }
    if (m_dropMark.isValid()) {
        p.setPen(QPen(theme::accent, 2));
        p.setBrush(QColor(0xff, 0x7a, 0x45, 60));
        p.drawRoundedRect(QRectF(m_dropMark).adjusted(1, 1, -1, -1), 4, 4);
    }
    if (m_mode == Band && !m_band.isNull()) {
        p.setPen(QPen(theme::accent, 1));
        p.setBrush(QColor(0xff, 0x7a, 0x45, 35));
        p.drawRect(m_band);
    }
    p.restore();

    drawRuler(p);
    if (m_snapLine >= 0 && m_ghostOn) {
        double x = xOf(m_snapLine);
        p.setPen(QPen(QColor("#ffd23f"), 1));
        p.drawLine(QPointF(x + 0.5, kRuler), QPointF(x + 0.5, viewport()->height()));
    }
    double x = xOf(m_player->position());
    if (x >= kHeader - 1) {
        p.setPen(QPen(theme::accent, 1.4));
        p.drawLine(QPointF(x, 14), QPointF(x, viewport()->height()));
        p.setPen(Qt::NoPen);
        p.setBrush(theme::accent);
        p.drawPolygon(QPolygonF({{x - 6, 4}, {x + 6, 4}, {x + 6, 12}, {x, 19}, {x - 6, 12}}));
    }
    drawHeaders(p);
}

}  // namespace rc
