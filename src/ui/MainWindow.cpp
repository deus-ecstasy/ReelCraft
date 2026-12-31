#include "ui/MainWindow.h"
#include "core/Srt.h"
#include "engine/Catalog.h"
#include "engine/MediaProbe.h"
#include "engine/Sfx.h"
#include "engine/TextRenderer.h"
#include "ui/Dialogs.h"
#include "ui/Inspector.h"
#include "ui/LibraryPanel.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include "ui/Timeline.h"
#include <QCloseEvent>
#include <QDirIterator>
#include <QFileDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLockFile>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <cmath>

namespace rc {

static const char* const kFilter = "ReelCraft project (*.rcproj)";

MainWindow::MainWindow() {
    setWindowTitle("ReelCraft");
    resize(1440, 860);
    theme::darkTitleBar(this);
    m_library = new LibraryPanel(&m_doc, &m_thumbs);
    m_preview = new PreviewPanel(&m_doc, &m_player);
    m_inspector = new Inspector(&m_doc, &m_player, m_preview->canvas());
    m_timeline = new Timeline(&m_doc, &m_player, &m_thumbs);
    m_library->setMinimumWidth(400);
    m_preview->setMinimumWidth(470);
    m_inspector->setMinimumWidth(270);

    m_top = new QSplitter(Qt::Horizontal);
    m_top->addWidget(m_library);
    m_top->addWidget(m_preview);
    m_top->addWidget(m_inspector);
    m_top->setStretchFactor(0, 3);
    m_top->setStretchFactor(1, 5);
    m_top->setStretchFactor(2, 0);
    m_top->setSizes({470, 660, 310});
    auto* bottom = new QWidget;
    auto* bl = new QVBoxLayout(bottom);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->setSpacing(0);
    bl->addWidget(buildToolbar());
    bl->addWidget(m_timeline, 1);
    m_main = new QSplitter(Qt::Vertical);
    m_main->addWidget(m_top);
    m_main->addWidget(bottom);
    m_main->setStretchFactor(0, 3);
    m_main->setStretchFactor(1, 2);
    m_main->setSizes({500, 330});
    for (auto* s : {m_top, m_main}) { s->setHandleWidth(4); s->setChildrenCollapsible(false); }
    setCentralWidget(m_main);
    buildMenus();

    askMatch = [this](const MediaItem& m) {
        QMessageBox box(QMessageBox::Question, "Match project settings?",
                        QString("This clip is %1 x %2 at %3 fps, and the project is %4 x %5 at %6 fps.\n\nShould the project take on the clip's settings?")
                            .arg(m.width).arg(m.height).arg(m.fps, 0, 'g', 4).arg(m_doc.project().width).arg(m_doc.project().height).arg(m_doc.project().fps(), 0, 'g', 4),
                        QMessageBox::NoButton, this);
        auto* yes = box.addButton("Match the clip", QMessageBox::AcceptRole);
        box.addButton("Keep project settings", QMessageBox::RejectRole);
        box.exec();
        return box.clickedButton() == yes;
    };

    connect(&m_doc, &Document::changed, this, [this] {
        m_player.setProject(m_doc.snapshot());
        qint64 end = m_doc.project().duration();
        if (!m_player.playing() && m_player.position() > end) m_player.seek(end);
    });
    connect(&m_doc, &Document::stateChanged, this, &MainWindow::updateTitle);
    connect(&m_player, &Player::failed, this, [this](const QString& why) { QMessageBox::critical(this, "ReelCraft", why); });
    connect(m_library, &LibraryPanel::importRequested, this, &MainWindow::importDialog);
    connect(m_library, &LibraryPanel::filesDropped, this, [this](const QStringList& f) { importFiles(f); });
    connect(m_library, &LibraryPanel::addRequested, this, [this](const QJsonObject& a) { addAsset(a); });
    connect(m_library, &LibraryPanel::relinkRequested, this, &MainWindow::relink);
    m_timeline->placeAsset = [this](Project& p, const QJsonObject& a, int t, qint64 f, int c, bool e) { return placeAsset(p, a, t, f, c, e); };
    connect(m_timeline, &Timeline::assetDropped, this, &MainWindow::addAsset);
    connect(m_timeline, &Timeline::filesDropped, this, [this](const QStringList& files, int track, qint64 frame) {
        importFiles(files, [this, track, frame](QVector<int> ids) {
            qint64 at = frame;
            for (int id : ids) {
                int before = m_doc.primary();
                if (addAsset({{"type", "media"}, {"id", id}}, track, at) && m_doc.primary() != before)
                    if (const Clip* c = m_doc.project().clip(m_doc.primary())) at = c->end();
            }
        });
    });
    connect(m_timeline, &Timeline::inspectorTabWanted, m_inspector, &Inspector::showTab);

    // ---- autosave, one file per running copy of the program
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/autosave";
    QDir().mkpath(dir);
    m_autosave = dir + QString("/session-%1.rcproj").arg(QCoreApplication::applicationPid());
    m_lock = std::make_unique<QLockFile>(m_autosave + ".lock");
    m_lock->setStaleLockTime(0);
    m_lock->tryLock(0);
    auto* t = new QTimer(this);
    connect(t, &QTimer::timeout, this, &MainWindow::autosave);
    t->start(20000);

    QSettings s;
    restoreGeometry(s.value("window").toByteArray());
    m_top->restoreState(s.value("splitTop").toByteArray());
    m_main->restoreState(s.value("splitMain").toByteArray());
    m_player.setProject(m_doc.snapshot());
    updateTitle();
}
MainWindow::~MainWindow() {
    QFile::remove(m_autosave);
}

// ---------------------------------------------------------------- menus and toolbar
void MainWindow::buildMenus() {
    auto add = [this](QMenu* m, const QString& text, const QKeySequence& key, std::function<void()> f) {
        auto* a = m->addAction(text);
        a->setShortcut(key);
        connect(a, &QAction::triggered, this, [f] { f(); });
        addAction(a);
        return a;
    };
    auto* file = menuBar()->addMenu("File");
    add(file, "New project", QKeySequence::New, [this] { newProject(); });
    add(file, "Open project...", QKeySequence::Open, [this] {
        if (!maybeSave()) return;
        QString f = QFileDialog::getOpenFileName(this, "Open project", QSettings().value("projectDir").toString(), kFilter);
        if (!f.isEmpty()) openProject(f);
    });
    m_recent = file->addMenu("Open recent");
    connect(m_recent, &QMenu::aboutToShow, this, [this] {
        m_recent->clear();
        for (const auto& f : QSettings().value("recent").toStringList())
            m_recent->addAction(QDir::toNativeSeparators(f), this, [this, f] { if (maybeSave()) openProject(f); })->setEnabled(QFileInfo::exists(f));
        if (m_recent->isEmpty()) m_recent->addAction("Nothing yet")->setEnabled(false);
    });
    file->addSeparator();
    add(file, "Save", QKeySequence::Save, [this] { save(false); });
    add(file, "Save as...", QKeySequence("Ctrl+Shift+S"), [this] { save(true); });
    file->addSeparator();
    add(file, "Import media...", QKeySequence("Ctrl+I"), [this] { importDialog(); });
    add(file, "Import subtitles (.srt)...", {}, [this] { importSubtitles(); });
    add(file, "Save titles as subtitles (.srt)...", {}, [this] { exportSubtitles(); });
    file->addSeparator();
    add(file, "Project settings...", {}, [this] { projectSettings(); });
    add(file, "Export video...", QKeySequence("Ctrl+E"), [this] { exportVideo(); });
    file->addSeparator();
    add(file, "Exit", {}, [this] { close(); });

    auto* ed = menuBar()->addMenu("Edit");
    auto* un = add(ed, "Undo", QKeySequence::Undo, [this] { m_doc.undo(); });
    auto* re = add(ed, "Redo", QKeySequence::Redo, [this] { m_doc.redo(); });
    re->setShortcuts({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")});
    auto state = [this, un, re] {
        un->setEnabled(m_doc.canUndo());
        re->setEnabled(m_doc.canRedo());
        un->setText(m_doc.canUndo() ? "Undo " + m_doc.undoName().toLower() : "Undo");
        re->setText(m_doc.canRedo() ? "Redo " + m_doc.redoName().toLower() : "Redo");
    };
    connect(&m_doc, &Document::stateChanged, this, state);
    state();
    ed->addSeparator();
    add(ed, "Cut", QKeySequence::Cut, [this] { m_timeline->cut(); });
    add(ed, "Copy", QKeySequence::Copy, [this] { m_timeline->copy(); });
    add(ed, "Paste", QKeySequence::Paste, [this] { m_timeline->paste(); });
    add(ed, "Duplicate", QKeySequence("Ctrl+D"), [this] { m_timeline->duplicate(); });
    add(ed, "Select all", QKeySequence::SelectAll, [this] { m_timeline->selectAll(); });
    ed->addSeparator();
    add(ed, "Split at playhead", QKeySequence("Ctrl+B"), [this] { m_timeline->split(); });
    add(ed, "Delete", QKeySequence::Delete, [this] { m_timeline->removeSelected(false); });
    add(ed, "Delete and close gap", QKeySequence("Shift+Del"), [this] { m_timeline->removeSelected(true); });
    add(ed, "Freeze frame", QKeySequence("Alt+F"), [this] { m_timeline->freeze(); });
    add(ed, "Detach audio", QKeySequence("Ctrl+Alt+D"), [this] { m_timeline->detach(); });
    add(ed, "Add or remove marker", QKeySequence("M"), [this] { qint64 f = m_player.position(); m_doc.edit("Marker", [f](Project& p) { edit::toggleMarker(p, f); }); });

    auto* pl = menuBar()->addMenu("Playback");
    add(pl, "Play / pause", QKeySequence("Space"), [this] { m_player.toggle(); });
    auto step = [this](qint64 n) { m_player.pause(); m_player.seek(std::clamp<qint64>(m_player.position() + n, 0, m_doc.project().duration())); };
    add(pl, "Previous frame", QKeySequence("Left"), [step] { step(-1); });
    add(pl, "Next frame", QKeySequence("Right"), [step] { step(1); });
    add(pl, "Back one second", QKeySequence("Shift+Left"), [this, step] { step(-m_doc.project().toFrames(1)); });
    add(pl, "Forward one second", QKeySequence("Shift+Right"), [this, step] { step(m_doc.project().toFrames(1)); });
    // Jump between cuts.
    auto cut = [this](bool next) {
        qint64 f = m_player.position(), best = -1;
        for (const auto& t : m_doc.project().tracks)
            for (const auto& c : t.clips)
                for (qint64 e : {c.start, c.end()})
                    if (next ? e > f && (best < 0 || e < best) : e < f && e > best) best = e;
        if (best >= 0) m_player.seek(best);
    };
    add(pl, "Previous cut", QKeySequence("Up"), [cut] { cut(false); });
    add(pl, "Next cut", QKeySequence("Down"), [cut] { cut(true); });
    add(pl, "Go to start", QKeySequence("Home"), [this] { m_player.seek(0); });
    add(pl, "Go to end", QKeySequence("End"), [this] { m_player.seek(std::max<qint64>(0, m_doc.project().duration() - 1)); });
    pl->addSeparator();
    add(pl, "Full screen preview", QKeySequence("F11"), [this] { m_preview->toggleFullscreen(); });
    add(pl, "Record voice-over...", {}, [this] { recordVoice(); });

    auto* vw = menuBar()->addMenu("View");
    auto* zi = add(vw, "Zoom in", QKeySequence("Ctrl+="), [this] { m_timeline->setZoom(m_timeline->zoom() * 1.4); });
    zi->setShortcuts({QKeySequence("Ctrl+="), QKeySequence("Ctrl++")});
    add(vw, "Zoom out", QKeySequence("Ctrl+-"), [this] { m_timeline->setZoom(m_timeline->zoom() / 1.4); });
    add(vw, "Zoom to fit", QKeySequence("Shift+Z"), [this] { m_timeline->zoomToFit(); });

    auto* help = menuBar()->addMenu("Help");
    add(help, "Keyboard shortcuts", QKeySequence("F1"), [this] {
        QString rows;
        for (auto* a : actions())
            if (!a->shortcut().isEmpty()) {
                QString name = a->text().startsWith("Undo") ? "Undo" : a->text().startsWith("Redo") ? "Redo" : a->text();
                rows += QString("<tr><td><b>%1</b></td><td>%2</td></tr>").arg(a->shortcut().toString(QKeySequence::NativeText).toHtmlEscaped(), name.remove("...").toHtmlEscaped());
            }
        QMessageBox box(QMessageBox::NoIcon, "Keyboard shortcuts", "<table cellpadding='4'>" + rows + "<tr><td><b>Ctrl+wheel</b></td><td>Zoom the timeline</td></tr><tr><td><b>Shift+wheel</b></td><td>Scroll sideways</td></tr></table>", QMessageBox::Close, this);
        box.exec();
    });
    add(help, "About ReelCraft", {}, [this] {
        QMessageBox::about(this, "About ReelCraft", "<h3>ReelCraft " RC_VERSION "</h3><p>A video editor for Windows, written in C++.</p>"
            "<p>Uses <a href='https://ffmpeg.org'>FFmpeg</a> (GPL build) and <a href='https://www.qt.io'>Qt 6</a> (LGPL).</p>");
    });

    auto* corner = new QWidget;
    auto* cl = new QHBoxLayout(corner);
    cl->setContentsMargins(0, 0, 6, 0);
    m_note = new QLabel;
    m_note->setObjectName("dim");
    auto* ex = new QPushButton(theme::icon("export", QColor("#1a100b")), "Export");
    ex->setObjectName("primary");
    ex->setFocusPolicy(Qt::NoFocus);
    connect(ex, &QPushButton::clicked, this, &MainWindow::exportVideo);
    cl->addWidget(m_note);
    cl->addSpacing(12);
    cl->addWidget(ex);
    menuBar()->setCornerWidget(corner);
}

QWidget* MainWindow::buildToolbar() {
    auto* w = new QWidget;
    w->setObjectName("tools");
    w->setAttribute(Qt::WA_StyledBackground);
    w->setStyleSheet("#tools{background:#1b1e24;border-bottom:1px solid #0d0e11;}");
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(8, 4, 12, 4);
    l->setSpacing(3);
    auto btn = [&](const QString& ic, const QString& tip, std::function<void()> f) {
        auto* b = theme::button(ic, tip);
        connect(b, &QToolButton::clicked, this, [f] { f(); });
        l->addWidget(b);
        return b;
    };
    auto gap = [&] { l->addSpacing(5); auto* f = new QFrame; f->setFixedSize(1, 18); f->setStyleSheet("background:#3a404b"); l->addWidget(f); l->addSpacing(5); };
    auto* un = btn("undo", "Undo (Ctrl+Z)", [this] { m_doc.undo(); });
    auto* re = btn("redo", "Redo (Ctrl+Y)", [this] { m_doc.redo(); });
    gap();
    auto* sp = btn("split", "Split at playhead (Ctrl+B)", [this] { m_timeline->split(); });
    auto* de = btn("trash", "Delete (Del)", [this] { m_timeline->removeSelected(false); });
    auto* fr = btn("freeze", "Freeze frame (Alt+F)", [this] { m_timeline->freeze(); });
    auto* sd = btn("speed", "Speed", [this] { m_inspector->showTab("Speed"); });
    btn("marker", "Add or remove marker (M)", [this] { qint64 f = m_player.position(); m_doc.edit("Marker", [f](Project& p) { edit::toggleMarker(p, f); }); });
    btn("text", "Add a title at the playhead", [this] { addAsset({{"type", "title"}, {"index", 0}}); });
    btn("mic", "Record voice-over", [this] { recordVoice(); });
    gap();
    auto* mg = theme::button("magnet", "Snap to edges, markers and playhead");
    mg->setCheckable(true);
    mg->setChecked(true);
    connect(mg, &QToolButton::toggled, this, [this](bool on) { m_timeline->setSnapping(on); });
    l->addWidget(mg);
    auto* rp = theme::button("ripple", "Ripple: trimming and deleting moves later clips along");
    rp->setCheckable(true);
    connect(rp, &QToolButton::toggled, this, [this](bool on) { m_timeline->setRipple(on); });
    l->addWidget(rp);
    l->addStretch();
    btn("minus", "Zoom out (Ctrl+-)", [this] { m_timeline->setZoom(m_timeline->zoom() / 1.4); });
    m_zoom = new QSlider(Qt::Horizontal);
    m_zoom->setRange(0, 1000);
    m_zoom->setFixedWidth(130);
    m_zoom->setFocusPolicy(Qt::NoFocus);
    m_zoom->setAccessibleName("Timeline zoom");
    l->addWidget(m_zoom);
    btn("plus", "Zoom in (Ctrl+=)", [this] { m_timeline->setZoom(m_timeline->zoom() * 1.4); });
    btn("fit", "Zoom to fit (Shift+Z)", [this] { m_timeline->zoomToFit(); });
    // 0..1000 covers 0.002..60 pixels per frame, logarithmically.
    auto toSlider = [](double z) { return int(std::lround(std::log(z / 0.002) / std::log(30000.0) * 1000)); };
    connect(m_zoom, &QSlider::valueChanged, this, [this](int v) { m_timeline->setZoom(0.002 * std::pow(30000.0, v / 1000.0)); });
    connect(m_timeline, &Timeline::zoomChanged, this, [this, toSlider](double z) { QSignalBlocker b(m_zoom); m_zoom->setValue(toSlider(z)); });
    m_zoom->setValue(toSlider(m_timeline->zoom()));

    auto state = [=, this] {
        un->setEnabled(m_doc.canUndo());
        re->setEnabled(m_doc.canRedo());
        const Clip* c = m_doc.project().clip(m_doc.primary());
        de->setEnabled(c || m_doc.transitionOwner());
        sd->setEnabled(c && c->timed());
        fr->setEnabled(c && c->kind == ClipKind::Video);
        sp->setEnabled(m_doc.project().duration() > 0);
    };
    connect(&m_doc, &Document::stateChanged, this, state);
    connect(&m_doc, &Document::selectionChanged, this, state);
    state();
    return w;
}

void MainWindow::note(const QString& text) {
    m_note->setText(text);
    QTimer::singleShot(6000, this, [this, text] { if (m_note->text() == text) m_note->clear(); });
}
void MainWindow::updateTitle() {
    setWindowTitle(QString("%1%2 - ReelCraft").arg(m_doc.displayName(), m_doc.dirty() ? " *" : ""));
}

// ---------------------------------------------------------------- adding things
bool MainWindow::placeAsset(Project& p, const QJsonObject& a, int track, qint64 frame, int clipId, bool atEnd) {
    const QString type = a["type"].toString();
    const bool dropped = frame >= 0;
    if (frame < 0) frame = m_player.position();
    auto put = [&](const Clip& c0, bool mainTrack) {
        Clip c = c0;
        c.start = frame;
        if (dropped) {
            if (track >= 0 && p.tracks[track].kind == edit::trackKindFor(c)) return edit::insertClip(p, track, c);
            return edit::insertOnFreeTrack(p, c);
        }
        auto lanes = edit::tracksOfKind(p, edit::trackKindFor(c));
        if (mainTrack) {
            // The + button: at the playhead when there's room on the first track, else at its end.
            for (int l : lanes) {
                if (p.tracks[l].locked) continue;
                if (!edit::isFree(p.tracks[l], c.start, c.dur)) c.start = p.tracks[l].clips.last().end();
                return edit::insertClip(p, l, c);
            }
        }
        // Titles and shapes go above whatever is showing.
        return edit::insertOnFreeTrack(p, c, lanes.size() > 1 ? lanes[1] : -1);
    };
    if (type == "media") {
        const MediaItem* m = p.mediaById(a["id"].toInt());
        if (!m) return false;
        put(edit::clipForMedia(p, *m), true);
        return true;
    }
    if (type == "sfx") {
        QString name = a["name"].toString();
        if (!m_sfx.contains(name)) {
            MediaItem m;
            QString f = sfxFile(name);
            if (f.isEmpty() || !probeMedia(f, &m, nullptr)) return false;
            m.name = name;
            m_sfx.insert(name, m);
        }
        MediaItem m = m_sfx[name];
        const MediaItem* have = nullptr;
        for (const auto& x : p.media) if (x.path == m.path) have = &x;
        if (have) m = *have;
        else { m.id = p.newId(); p.media.append(m); }
        Clip c = edit::clipForMedia(p, m);
        if (dropped) put(c, true);
        else { c.start = frame; edit::insertOnFreeTrack(p, c); }
        return true;
    }
    if (type == "title") {
        Clip c = titlePresets().value(a["index"].toInt()).clip;
        c.dur = p.toFrames(c.animIn == AnimRollCredits ? 10 : 4);
        c.animDur = std::max(1, int(std::lround(c.animDur * p.fps() / 30)));
        put(c, false);
        return true;
    }
    if (type == "shape" || type == "color") {
        Clip c;
        c.kind = type == "shape" ? ClipKind::Shape : ClipKind::Color;
        c.name = type == "shape" ? shapeName(a["id"].toString()) : a["name"].toString("Colour");
        if (type == "shape") {
            c.shape.shape = a["id"].toString();
            if (c.shape.shape == "arrow" || c.shape.shape == "line") { c.shape.w = 520; c.shape.h = 260; }
            if (c.shape.shape == "frame") { c.shape.w = 1600; c.shape.h = 900; }
        } else {
            c.shape.fill = QColor(a["color"].toString());
        }
        c.dur = p.toFrames(4);
        put(c, false);
        return true;
    }

    // ---- effects and transitions go onto an existing clip
    QVector<int> targets;
    if (clipId) targets << clipId;
    else if (!m_doc.selection().isEmpty()) targets = QVector<int>(m_doc.selection().begin(), m_doc.selection().end());
    if (type == "effect") {
        const EffectDef* def = effectById(a["id"].toString());
        if (!def) return false;
        if (targets.isEmpty())      // nothing selected: the top picture under the playhead
            for (const auto& t : p.tracks)
                for (const auto& c : t.clips)
                    if (c.visual() && !t.hidden && frame >= c.start && frame < c.end()) targets = {c.id};
        bool any = false;
        for (int id : targets) {
            Clip* c = p.clip(id);
            if (!c || !c->visual() || p.tracks[p.trackOf(id)].locked) continue;
            if (def->look)          // one look at a time: a new one replaces the old
                c->effects.removeIf([](const Effect& e) { const EffectDef* d = effectById(e.id); return d && d->look; });
            c->effects.append(makeEffect(def->id));
            any = true;
        }
        return any;
    }
    if (type == "transition") {
        Transition tr{a["id"].toString(), std::max(2, int(p.toFrames(1)))};
        if (clipId) { edit::setTransition(p, clipId, atEnd, tr); return true; }
        // From the + button: the cut nearest to the playhead, on the selected clip if there is one.
        int best = 0;
        bool bestEnd = false;
        qint64 dist = std::numeric_limits<qint64>::max();
        for (const auto& t : p.tracks) {
            if (t.locked || t.kind != TrackKind::Video) continue;
            for (const auto& c : t.clips) {
                if (!targets.isEmpty() && !targets.contains(c.id)) continue;
                for (bool end : {false, true}) {
                    qint64 d = std::llabs((end ? c.end() : c.start) - frame) * 2;
                    bool joined = end ? p.nextTouching(t, c) != nullptr : p.previousTouching(t, c) != nullptr;
                    if (!joined) d += p.toFrames(3600);     // real cuts first, then loose ends
                    if (d < dist) { dist = d; best = c.id; bestEnd = end; }
                }
            }
        }
        if (!best) return false;
        edit::setTransition(p, best, bestEnd, tr);
        return true;
    }
    return false;
}

bool MainWindow::addAsset(const QJsonObject& asset, int track, qint64 frame, int clipId, bool atEnd) {
    const QString type = asset["type"].toString();
    if (type == "media") {
        const MediaItem* m = m_doc.project().mediaById(asset["id"].toInt());
        if (m && m->hasVideo && !m->isImage && m_doc.project().duration() == 0) matchProject(*m);
    }
    bool ok = false;
    QSet<int> before;
    for (const auto& t : m_doc.project().tracks) for (const auto& c : t.clips) before.insert(c.id);
    const bool firstClip = before.isEmpty();
    m_doc.edit("Add " + type, [&](Project& p) { ok = placeAsset(p, asset, track, frame, clipId, atEnd); });
    if (!ok) {
        note(type == "effect" ? "Select a clip first, or drag the effect onto one."
             : type == "transition" ? "Add a clip first, then put the transition on it." : "That could not be added.");
        return false;
    }
    for (const auto& t : m_doc.project().tracks)
        for (const auto& c : t.clips)
            if (!before.contains(c.id)) m_doc.select({c.id});
    if (type == "effect") {
        if (clipId) m_doc.select({clipId});
        m_inspector->showTab("Effects");
    }
    if (firstClip) m_timeline->zoomToFit();
    return true;
}
void MainWindow::matchProject(const MediaItem& m) {
    const Project& p = m_doc.project();
    int w = std::clamp(m.width & ~1, 64, 8192), h = std::clamp(m.height & ~1, 64, 8192);
    bool rateOk = m.fps >= 10 && m.fps <= 125;
    auto r = rateOk ? nearestRate(m.fps) : QPair<int, int>{p.fpsNum, p.fpsDen};
    bool sameRate = r.first * qint64(p.fpsDen) == p.fpsNum * qint64(r.second);
    if ((w == p.width && h == p.height && sameRate) || !askMatch(m)) return;
    m_doc.edit("Match project settings", [&](Project& q) {
        q.width = w;
        q.height = h;
        if (!sameRate) edit::changeFps(q, r.first, r.second);
    });
}

void MainWindow::importDialog() {
    QStringList f = QFileDialog::getOpenFileNames(this, "Import media", QSettings().value("importDir").toString(),
                                                  "Video, pictures and sound (" + mediaPatterns().join(' ') + ");;All files (*)");
    if (f.isEmpty()) return;
    QSettings().setValue("importDir", QFileInfo(f.first()).absolutePath());
    importFiles(f);
}
void MainWindow::importFiles(const QStringList& in, std::function<void(QVector<int>)> then) {
    QStringList files;
    for (const auto& f : in) {
        if (f.endsWith(".rcproj", Qt::CaseInsensitive)) { if (maybeSave()) openProject(f); return; }
        if (QFileInfo(f).isDir()) {
            QDirIterator it(f, QDir::Files);
            while (it.hasNext()) if (QString x = it.next(); looksLikeMedia(x)) files << x;
        } else files << f;
    }
    if (files.isEmpty()) return;
    m_library->showPage("media");
    ++m_importing;
    m_note->setText(QString("Importing %1 file%2...").arg(files.size()).arg(files.size() == 1 ? "" : "s"));
    QPointer<MainWindow> self(this);
    QThreadPool::globalInstance()->start([self, files, then] {
        QVector<MediaItem> good;
        QStringList bad;
        for (const auto& f : files) {
            MediaItem m;
            QString e;
            if (probeMedia(f, &m, &e)) good << m;
            else bad << QFileInfo(f).fileName() + ": " + e;
        }
        QMetaObject::invokeMethod(qApp, [self, good, bad, then] {
            if (!self) return;
            --self->m_importing;
            self->m_note->clear();
            QVector<int> ids;
            self->m_doc.edit("Import", [&](Project& p) {
                for (MediaItem m : good) {
                    int have = 0;
                    for (const auto& x : p.media) if (x.path.compare(m.path, Qt::CaseInsensitive) == 0) have = x.id;
                    if (!have) { m.id = have = p.newId(); p.media.append(m); }
                    ids << have;
                }
            });
            if (then && !ids.isEmpty()) then(ids);
            if (!bad.isEmpty()) QMessageBox::warning(self, "Import", "These files could not be used:\n\n" + bad.join('\n'));
        }, Qt::QueuedConnection);
    });
}

void MainWindow::importSubtitles() {
    QString f = QFileDialog::getOpenFileName(this, "Import subtitles", {}, "Subtitles (*.srt)");
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::ReadOnly)) { QMessageBox::warning(this, "Subtitles", file.errorString()); return; }
    QByteArray raw = file.readAll();
    QStringDecoder dec(QStringDecoder::Utf8);
    QString text = dec(raw);
    if (dec.hasError()) text = QString::fromLatin1(raw);
    if (text.startsWith(QChar(0xFEFF))) text.remove(0, 1);
    auto cues = parseSrt(text);
    if (cues.isEmpty()) { QMessageBox::warning(this, "Subtitles", "No subtitles were found in this file."); return; }
    m_doc.edit("Import subtitles", [&](Project& p) { addSubtitles(p, cues); });
    note(QString("%1 subtitles added").arg(cues.size()));
}
void MainWindow::exportSubtitles() {
    auto cues = collectTitles(m_doc.project());
    if (cues.isEmpty()) { QMessageBox::information(this, "Subtitles", "There are no titles on the timeline."); return; }
    QString f = QFileDialog::getSaveFileName(this, "Save subtitles", m_doc.displayName() + ".srt", "Subtitles (*.srt)");
    if (f.isEmpty()) return;
    QSaveFile file(f);
    if (!file.open(QIODevice::WriteOnly) || file.write(writeSrt(cues).toUtf8()) < 0 || !file.commit())
        QMessageBox::warning(this, "Subtitles", "The file could not be saved: " + file.errorString());
}

void MainWindow::exportVideo() {
    if (m_doc.project().duration() <= 0) { QMessageBox::information(this, "Export", "Add something to the timeline first."); return; }
    m_player.pause();
    ExportDialog d(&m_doc, &m_player, this);
    d.exec();
}
void MainWindow::projectSettings() {
    ProjectDialog d(m_doc.project(), this);
    if (d.exec() == QDialog::Accepted) m_doc.edit("Project settings", [&](Project& p) { d.apply(p); });
}
void MainWindow::recordVoice() {
    m_player.pause();
    VoiceDialog d(&m_doc, &m_player, this);
    connect(&d, &VoiceDialog::recorded, this, [this](const QString& path, qint64 frame) {
        importFiles({path}, [this, frame](QVector<int> ids) {
            const MediaItem* m = m_doc.project().mediaById(ids.first());
            if (!m) return;
            Clip c = edit::clipForMedia(m_doc.project(), *m);
            c.start = frame;
            m_doc.edit("Voice-over", [&](Project& p) { edit::insertOnFreeTrack(p, c); });
        });
    });
    d.exec();
}

// ---------------------------------------------------------------- missing files
void MainWindow::relink(int id) {
    const MediaItem* m = m_doc.project().mediaById(id);
    if (!m) return;
    QString f = QFileDialog::getOpenFileName(this, "Find " + m->name, QFileInfo(m->path).absolutePath(), "Media (" + mediaPatterns().join(' ') + ");;All files (*)");
    if (f.isEmpty()) return;
    MediaItem n;
    QString e;
    if (!probeMedia(f, &n, &e)) { QMessageBox::warning(this, "Replace file", e); return; }
    if (n.hasVideo != m->hasVideo || n.isImage != m->isImage) {
        QMessageBox::warning(this, "Replace file", "Please choose the same kind of file (video, picture or sound).");
        return;
    }
    n.id = id;
    m_doc.edit("Replace file", [&](Project& p) { for (auto& x : p.media) if (x.id == id) x = n; });
}
void MainWindow::checkMissing() {
    QStringList names;
    for (const auto& m : m_doc.project().media) if (m.missing) names << m.name;
    if (names.isEmpty()) return;
    // Sound effects are made by the program itself: just write them again.
    m_doc.edit("Restore sound effects", [](Project& p) {
        for (auto& m : p.media)
            if (m.missing && m.path.contains("/sfx/") && sfxNames().contains(m.name))
                if (QString f = sfxFile(m.name); !f.isEmpty()) { m.path = f; m.missing = false; }
    });
    names.clear();
    for (const auto& m : m_doc.project().media) if (m.missing) names << m.name;
    if (names.isEmpty()) return;
    QMessageBox box(QMessageBox::Warning, "Missing files", QString("%1 file%2 used in this project can't be found:\n\n%3").arg(names.size()).arg(names.size() == 1 ? "" : "s", names.mid(0, 12).join('\n')), QMessageBox::NoButton, this);
    auto* find = box.addButton("Search a folder...", QMessageBox::AcceptRole);
    box.addButton("Continue without them", QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() != find) return;
    QString dir = QFileDialog::getExistingDirectory(this, "Where are the files?");
    if (dir.isEmpty()) return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QHash<QString, QString> found;
    QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        if (names.contains(it.fileName(), Qt::CaseInsensitive)) found.insert(it.fileName().toLower(), it.filePath());
    }
    QApplication::restoreOverrideCursor();
    m_doc.edit("Find missing files", [&](Project& p) {
        for (auto& m : p.media)
            if (m.missing && found.contains(m.name.toLower())) { m.path = found[m.name.toLower()]; m.missing = false; }
    });
    int left = 0;
    for (const auto& m : m_doc.project().media) left += m.missing;
    note(left ? QString("%1 files are still missing").arg(left) : "All files found");
}

// ---------------------------------------------------------------- project files
void MainWindow::addRecent(const QString& path) {
    QSettings s;
    QStringList r = s.value("recent").toStringList();
    r.removeAll(path);
    r.prepend(path);
    s.setValue("recent", r.mid(0, 10));
    s.setValue("projectDir", QFileInfo(path).absolutePath());
}
bool MainWindow::openProject(const QString& path) {
    m_player.pause();
    QString e;
    if (!m_doc.load(path, &e)) { QMessageBox::warning(this, "Open project", e); return false; }
    m_player.seek(0);
    addRecent(path);
    m_timeline->zoomToFit();
    checkMissing();
    return true;
}
bool MainWindow::save(bool as) {
    QString path = m_doc.path();
    if (as || path.isEmpty()) {
        QString dir = path.isEmpty() ? QSettings().value("projectDir", QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString() + "/My video.rcproj" : path;
        path = QFileDialog::getSaveFileName(this, "Save project", dir, kFilter);
        if (path.isEmpty()) return false;
        if (!path.endsWith(".rcproj", Qt::CaseInsensitive)) path += ".rcproj";
    }
    QString e;
    if (!m_doc.save(path, &e)) { QMessageBox::warning(this, "Save project", "The project could not be saved: " + e); return false; }
    autosave();
    addRecent(path);
    note("Saved");
    return true;
}
bool MainWindow::maybeSave() {
    if (!m_doc.dirty()) return true;
    auto r = QMessageBox::question(this, "ReelCraft", "Save the changes to \"" + m_doc.displayName() + "\"?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return r == QMessageBox::Discard || (r == QMessageBox::Save && save(false));
}
void MainWindow::newProject() {
    if (!maybeSave()) return;
    m_player.pause();
    m_doc.reset();
    m_player.seek(0);
}
void MainWindow::autosave() {
    if (!m_doc.dirty()) {       // everything is in the project file: an older copy must not be offered after a crash
        QFile::remove(m_autosave);
        m_autosaved.reset();
        return;
    }
    if (m_autosaved == m_doc.snapshot()) return;
    QJsonObject o = m_doc.project().toJson();
    o["original"] = m_doc.path();
    QSaveFile f(m_autosave);
    if (f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(o).toJson(QJsonDocument::Compact)) > 0 && f.commit()) m_autosaved = m_doc.snapshot();
}
void MainWindow::offerRestore() {
    QDir dir(QFileInfo(m_autosave).absolutePath());
    for (const auto& fi : dir.entryInfoList({"session-*.rcproj"}, QDir::Files, QDir::Time)) {
        if (fi.absoluteFilePath() == QFileInfo(m_autosave).absoluteFilePath()) continue;
        QLockFile lock(fi.absoluteFilePath() + ".lock");
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0)) continue;         // that copy of the program is still running
        QFile f(fi.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QString e;
        Project p = Project::fromJson(o, {}, &e);
        if (!e.isEmpty() || p.duration() == 0) { f.remove(); continue; }
        QString orig = o["original"].toString();
        auto r = QMessageBox::question(this, "Restore your work?", QString("ReelCraft closed unexpectedly while you were working on \"%1\" (%2).\n\nRestore the unsaved changes?")
                                           .arg(orig.isEmpty() ? "Untitled" : QFileInfo(orig).completeBaseName(), fi.lastModified().toString("d MMMM, HH:mm")));
        f.remove();
        if (r != QMessageBox::Yes) continue;
        m_doc.restore(p, orig);
        m_timeline->zoomToFit();
        checkMissing();
        autosave();
        return;
    }
}
void MainWindow::closeEvent(QCloseEvent* e) {
    m_player.pause();
    if (!maybeSave()) { e->ignore(); return; }
    QSettings s;
    s.setValue("window", saveGeometry());
    s.setValue("splitTop", m_top->saveState());
    s.setValue("splitMain", m_main->saveState());
    e->accept();
}

}  // namespace rc
