#include "ui/LibraryPanel.h"
#include "engine/Catalog.h"
#include "engine/Compositor.h"
#include "engine/Sfx.h"
#include "engine/TextRenderer.h"
#include "ui/Theme.h"
#include <QButtonGroup>
#include <QDesktopServices>
#include <QDrag>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QOffscreenSurface>
#include <QPainter>
#include <QProcess>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QThread>
#include <QToolButton>
#include <QUrl>

namespace rc {

// ---------------------------------------------------------------- grid
namespace {
constexpr int kCellW = 124, kCellH = 98, kThumbW = 112, kThumbH = 63;

class CellPainter : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {kCellW, kCellH}; }
    static QRect plusRect(const QRect& cell) { return {cell.x() + 6 + kThumbW - 24, cell.y() + 4 + kThumbH - 24, 20, 20}; }
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override {
        p->save();
        p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        QRect r(o.rect.x() + 6, o.rect.y() + 4, kThumbW, kThumbH);
        QPainterPath clip;
        clip.addRoundedRect(r, 5, 5);
        p->fillPath(clip, theme::raised);
        QImage img = i.data(Qt::DecorationRole).value<QImage>();
        bool hot = o.state & QStyle::State_MouseOver, sel = o.state & QStyle::State_Selected;
        if (img.width() > 1) {
            p->save();
            p->setClipPath(clip);
            QSizeF s = QSizeF(img.size()).scaled(r.size(), Qt::KeepAspectRatio);
            p->fillRect(r, theme::bg);
            p->drawImage(QRectF(r.center().x() + 0.5 - s.width() / 2, r.center().y() + 0.5 - s.height() / 2, s.width(), s.height()), img);
            p->restore();
        } else {
            QString type = i.data(AssetGrid::AssetRole).toJsonObject()["type"].toString();
            QString ic = type == "sfx" || i.data(AssetGrid::MarkRole).toString().startsWith("audio") ? "music" : "media";
            p->drawPixmap(r.center() - QPoint(13, 13), theme::pixmap(ic, 27, theme::dim));
        }
        QString badge = i.data(AssetGrid::BadgeRole).toString();
        QFont f = o.font;
        f.setPixelSize(10);
        p->setFont(f);
        if (!badge.isEmpty()) {
            QRect b(0, 0, p->fontMetrics().horizontalAdvance(badge) + 8, 15);
            b.moveTopLeft(r.topLeft() + QPoint(4, 4));
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(0, 0, 0, 165));
            p->drawRoundedRect(b, 3, 3);
            p->setPen(Qt::white);
            p->drawText(b, Qt::AlignCenter, badge);
        }
        if (i.data(AssetGrid::MarkRole).toString().contains("used")) {
            p->setPen(Qt::NoPen);
            p->setBrush(theme::accent);
            p->drawEllipse(QPointF(r.right() - 8, r.top() + 9), 3.5, 3.5);
        }
        if (hot) {
            QRect b = plusRect(o.rect);
            p->setPen(Qt::NoPen);
            p->setBrush(theme::accent);
            p->drawEllipse(b);
            p->drawPixmap(b.topLeft() + QPoint(3, 3), theme::pixmap("plus", 14, QColor("#1a100b")));
        }
        p->setBrush(Qt::NoBrush);
        if (sel || hot) {
            p->setPen(QPen(sel ? theme::accent : QColor(0x4b, 0x52, 0x5f), 1.5));
            p->drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }
        f.setPixelSize(11);
        p->setFont(f);
        p->setPen(sel ? QColor(Qt::white) : theme::text);
        QRect t(o.rect.x() + 4, r.bottom() + 5, kCellW - 8, 18);
        p->drawText(t, Qt::AlignCenter, p->fontMetrics().elidedText(i.data().toString(), Qt::ElideMiddle, t.width()));
        p->restore();
    }
};
}  // namespace

AssetGrid::AssetGrid(QWidget* parent) : QListWidget(parent) {
    setViewMode(QListView::IconMode);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setDragEnabled(true);
    setMouseTracking(true);
    setSpacing(2);
    setItemDelegate(new CellPainter(this));
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(this, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) { emit addRequested(i->data(AssetRole).toJsonObject()); });
}
QListWidgetItem* AssetGrid::add(const QString& name, const QJsonObject& asset, const QString& key) {
    auto* i = new QListWidgetItem(name, this);
    i->setData(AssetRole, asset);
    i->setData(KeyRole, key);
    i->setToolTip(name);
    return i;
}
void AssetGrid::setThumb(const QString& key, const QImage& img) {
    for (int i = 0; i < count(); ++i)
        if (item(i)->data(KeyRole).toString() == key) item(i)->setData(Qt::DecorationRole, img);
}
void AssetGrid::startDrag(Qt::DropActions) {
    auto* i = currentItem();
    if (!i) return;
    auto* mime = new QMimeData;
    mime->setData(kAssetMime, QJsonDocument(i->data(AssetRole).toJsonObject()).toJson(QJsonDocument::Compact));
    auto* d = new QDrag(this);
    d->setMimeData(mime);
    QImage img = i->data(Qt::DecorationRole).value<QImage>();
    QPixmap pm(96, 54);
    pm.fill(theme::raised);
    if (img.width() > 1) {
        QPainter p(&pm);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QSize s = img.size().scaled(pm.size(), Qt::KeepAspectRatio);
        p.drawImage(QRect(QPoint((96 - s.width()) / 2, (54 - s.height()) / 2), s), img);
    }
    d->setPixmap(pm);
    d->setHotSpot({10, 10});
    d->exec(Qt::CopyAction);
}
void AssetGrid::mouseReleaseEvent(QMouseEvent* e) {
    auto* i = itemAt(e->pos());
    if (i && e->button() == Qt::LeftButton && CellPainter::plusRect(visualItemRect(i)).contains(e->pos())) {
        emit addRequested(i->data(AssetRole).toJsonObject());
        e->accept();
        setState(NoState);
        return;
    }
    QListWidget::mouseReleaseEvent(e);
}
void AssetGrid::mouseMoveEvent(QMouseEvent* e) {
    auto* i = itemAt(e->pos());
    bool plus = i && CellPainter::plusRect(visualItemRect(i)).contains(e->pos());
    viewport()->setCursor(plus ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QListWidget::mouseMoveEvent(e);
}
void AssetGrid::leaveEvent(QEvent* e) {
    QListWidget::leaveEvent(e);
    viewport()->update();
}

// ---------------------------------------------------------------- sample pictures for effect previews
static QImage sampleScene(bool night) {
    QImage img(480, 270, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QLinearGradient sky(0, 0, 0, 190);
    if (night) { sky.setColorAt(0, QColor("#1b1446")); sky.setColorAt(0.6, QColor("#7b2f86")); sky.setColorAt(1, QColor("#ff8a5c")); }
    else { sky.setColorAt(0, QColor("#2f7fd0")); sky.setColorAt(0.7, QColor("#a8d8f0")); sky.setColorAt(1, QColor("#ffe6b8")); }
    p.fillRect(img.rect(), sky);
    p.setBrush(night ? QColor("#ffe0a8") : QColor("#fff6d8"));
    p.drawEllipse(QPointF(night ? 150 : 350, night ? 150 : 66), night ? 38 : 28, night ? 38 : 28);
    if (night) {
        int x = 0;
        for (int i = 0; x < 480; ++i) {
            int w = 26 + (i * 37) % 30, h = 60 + (i * 53) % 110;
            p.setBrush(QColor(24 + i % 3 * 6, 18 + i % 2 * 6, 48));
            p.drawRect(x, 270 - h, w, h);
            p.setBrush(QColor("#ffd27a"));
            for (int yy = 270 - h + 8; yy < 260; yy += 13)
                for (int xx = x + 5; xx < x + w - 6; xx += 9)
                    if ((xx * 7 + yy * 13 + i) % 5 < 2) p.drawRect(xx, yy, 4, 6);
            x += w + 2;
        }
    } else {
        auto hill = [&](const QColor& c, double base, double amp, double f, double ph) {
            QPainterPath h;
            h.moveTo(0, 270);
            for (int x = 0; x <= 480; x += 4) h.lineTo(x, base - amp * std::sin(x * f + ph) - amp * 0.5 * std::sin(x * f * 2.3 + ph * 2));
            h.lineTo(480, 270);
            p.fillPath(h, c);
        };
        hill(QColor("#7fa6b8"), 170, 26, 0.013, 0.4);
        hill(QColor("#4d8a5b"), 205, 20, 0.010, 2.2);
        hill(QColor("#2f6b3c"), 240, 12, 0.017, 4.0);
        for (int i = 0; i < 9; ++i) {
            double x = 24 + i * 55 + (i * 31) % 20, y = 236 + (i * 17) % 14, s = 20 + (i * 13) % 14;
            p.setBrush(QColor("#1d4a2a"));
            p.drawPolygon(QPolygonF({{x, y - s * 1.9}, {x + s * 0.55, y}, {x - s * 0.55, y}}));
        }
        p.setBrush(QColor("#d8483a"));
        p.drawRect(210, 208, 44, 26);
        p.setBrush(QColor("#7a2a24"));
        p.drawPolygon(QPolygonF({{204.0, 208.0}, {232.0, 190.0}, {260.0, 208.0}}));
        p.setBrush(QColor("#ffe9a8"));
        p.drawRect(226, 216, 11, 18);
    }
    p.end();
    return img;
}

// ---------------------------------------------------------------- panel
LibraryPanel::LibraryPanel(Document* doc, Thumbs* thumbs, QWidget* parent) : QWidget(parent), m_doc(doc), m_thumbs(thumbs) {
    setAcceptDrops(true);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(8, 6, 8, 6);
    bar->setSpacing(2);
    m_tabs = new QButtonGroup(this);
    m_pages = new QStackedWidget;
    const QVector<std::array<QString, 3>> tabs{{"media", "Media", "media"}, {"audio", "Audio", "music"}, {"titles", "Titles", "text"},
        {"transitions", "Transitions", "transition"}, {"effects", "Effects", "effects"}, {"filters", "Filters", "filter"}, {"elements", "Elements", "shapes"}};
    for (const auto& t : tabs) {
        auto* b = new QToolButton;
        b->setObjectName("tab");
        b->setText(t[1]);
        b->setIcon(theme::icon(t[2], theme::dim));
        b->setIconSize({20, 20});
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);
        m_tabs->addButton(b, int(m_ids.size()));
        m_ids << t[0];
        bar->addWidget(b);
    }
    bar->addStretch();
    connect(m_tabs, &QButtonGroup::idClicked, m_pages, &QStackedWidget::setCurrentIndex);
    lay->addLayout(bar);
    auto* rule = new QFrame;
    rule->setFixedHeight(1);
    rule->setStyleSheet("background:#0d0e11");
    lay->addWidget(rule);
    lay->addWidget(m_pages, 1);

    // ---- media
    auto* mp = new QWidget;
    auto* ml = new QVBoxLayout(mp);
    ml->setContentsMargins(8, 8, 8, 4);
    auto* mt = new QHBoxLayout;
    auto* imp = new QPushButton(theme::icon("plus"), "Import");
    imp->setToolTip("Import video, pictures and sound (Ctrl+I)");
    connect(imp, &QPushButton::clicked, this, &LibraryPanel::importRequested);
    m_search = new QLineEdit;
    m_search->setPlaceholderText("Search media");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(theme::icon("search", theme::dim), QLineEdit::LeadingPosition);
    connect(m_search, &QLineEdit::textChanged, this, [this] { m_shown.clear(); rebuildMedia(); });
    mt->addWidget(imp);
    mt->addWidget(m_search, 1);
    ml->addLayout(mt);
    m_mediaStack = new QStackedWidget;
    auto* empty = new QPushButton;
    empty->setCursor(Qt::PointingHandCursor);
    empty->setStyleSheet("QPushButton{background:#171a1f;border:1.5px dashed #3a404b;border-radius:8px;} QPushButton:hover{border-color:#ff7a45;}");
    connect(empty, &QPushButton::clicked, this, &LibraryPanel::importRequested);
    auto* el = new QVBoxLayout(empty);
    el->setAlignment(Qt::AlignCenter);
    auto* ei = new QLabel;
    ei->setPixmap(theme::pixmap("folder", 44, theme::dim));
    ei->setAlignment(Qt::AlignCenter);
    auto* et = new QLabel("Click to import, or drop files here\nVideo, pictures, music");
    et->setObjectName("dim");
    et->setAlignment(Qt::AlignCenter);
    for (auto* l : {ei, et}) { l->setAttribute(Qt::WA_TransparentForMouseEvents); el->addWidget(l); }
    m_empty = empty;
    m_media = new AssetGrid;
    m_media->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_media, &QWidget::customContextMenuRequested, this, &LibraryPanel::mediaMenu);
    connect(m_media, &AssetGrid::addRequested, this, &LibraryPanel::addRequested);
    m_mediaStack->addWidget(m_empty);
    m_mediaStack->addWidget(m_media);
    ml->addWidget(m_mediaStack, 1);
    m_pages->addWidget(mp);

    // ---- sound effects
    m_pages->addWidget(categoryPage({"Sound effects"}, [](AssetGrid* g, const QString&) {
        for (const auto& n : sfxNames()) g->add(n, {{"type", "sfx"}, {"name", n}});
    }));
    // ---- titles
    QStringList cats;
    for (const auto& t : titlePresets()) if (!cats.contains(t.category)) cats << t.category;
    m_pages->addWidget(categoryPage(cats, [](AssetGrid* g, const QString& cat) {
        for (int i = 0; i < titlePresets().size(); ++i) {
            const auto& t = titlePresets()[i];
            if (t.category != cat) continue;
            auto* it = g->add(t.name, {{"type", "title"}, {"index", i}});
            Clip c = t.clip;
            QImage txt = renderGenerated(c, 0.6), card(384, 216, QImage::Format_ARGB32_Premultiplied);
            card.fill(QColor("#2b303a"));
            QPainter p(&card);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            QSizeF s = txt.size();
            s.scale(std::min(344.0, s.width()), std::min(180.0, s.height()), Qt::KeepAspectRatio);
            p.drawImage(QRectF(192 - s.width() / 2, 108 - s.height() / 2, s.width(), s.height()), txt);
            p.end();
            it->setData(Qt::DecorationRole, card);
        }
    }));
    // ---- transitions
    cats.clear();
    for (const auto& t : transitionDefs()) if (!cats.contains(t.category)) cats << t.category;
    m_pages->addWidget(categoryPage(cats, [](AssetGrid* g, const QString& cat) {
        for (const auto& t : transitionDefs())
            if (t.category == cat) g->add(t.name, {{"type", "transition"}, {"id", t.id}}, "tr:" + t.id);
    }));
    // ---- effects and looks
    cats.clear();
    for (const auto& e : effects()) if (!e.look && !cats.contains(e.category)) cats << e.category;
    m_pages->addWidget(categoryPage(cats, [](AssetGrid* g, const QString& cat) {
        for (const auto& e : effects())
            if (!e.look && e.category == cat) g->add(e.name, {{"type", "effect"}, {"id", e.id}}, "fx:" + e.id);
    }));
    m_pages->addWidget(categoryPage({"Looks"}, [](AssetGrid* g, const QString&) {
        for (const auto& e : effects())
            if (e.look) g->add(e.name, {{"type", "effect"}, {"id", e.id}}, "fx:" + e.id);
    }));
    // ---- shapes and colours
    m_pages->addWidget(categoryPage({"Shapes", "Backgrounds"}, [](AssetGrid* g, const QString& cat) {
        if (cat == "Shapes") {
            for (const auto& id : shapeIds()) {
                auto* it = g->add(shapeName(id), {{"type", "shape"}, {"id", id}});
                Clip c;
                c.kind = ClipKind::Shape;
                c.shape.shape = id;
                c.shape.w = id == "arrow" || id == "line" || id == "frame" ? 440 : 300;
                c.shape.h = 300;
                QImage s = renderGenerated(c, 0.5), card(384, 216, QImage::Format_ARGB32_Premultiplied);
                card.fill(QColor("#2b303a"));
                QPainter p(&card);
                p.drawImage((384 - s.width()) / 2, (216 - s.height()) / 2, s);
                p.end();
                it->setData(Qt::DecorationRole, card);
            }
            return;
        }
        const QVector<QPair<QString, QString>> cols{{"Black", "#000000"}, {"White", "#ffffff"}, {"Charcoal", "#23272e"}, {"Coral", "#ff7a45"},
            {"Sun", "#ffc93c"}, {"Mint", "#3ecf8e"}, {"Sky", "#4aa8ff"}, {"Navy", "#14213d"}, {"Violet", "#7b5cff"}, {"Rose", "#ff5c8a"}, {"Green screen", "#00b140"}};
        for (const auto& c : cols) {
            auto* it = g->add(c.first, {{"type", "color"}, {"color", c.second}, {"name", c.first}});
            QImage card(384, 216, QImage::Format_ARGB32_Premultiplied);
            card.fill(QColor(c.second));
            it->setData(Qt::DecorationRole, card);
        }
    }));

    connect(m_doc, &Document::changed, this, &LibraryPanel::rebuildMedia);
    connect(m_thumbs, &Thumbs::updated, this, &LibraryPanel::updateThumbs);
    connect(this, &LibraryPanel::baked, this, [this](const QString& key, const QImage& img) {
        m_baked.insert(key, img);
        for (auto* g : m_grids) g->setThumb(key, img);
    });
    showPage("media");
    rebuildMedia();
    bakePreviews();
}
LibraryPanel::~LibraryPanel() {
    if (m_baker) {
        m_baker->requestInterruption();
        m_baker->wait();
        delete m_baker;
    }
}
void LibraryPanel::showPage(const QString& id) {
    int i = int(m_ids.indexOf(id));
    if (i < 0) return;
    m_tabs->button(i)->setChecked(true);
    m_pages->setCurrentIndex(i);
}

QWidget* LibraryPanel::categoryPage(const QStringList& cats, const std::function<void(AssetGrid*, const QString&)>& fill) {
    auto* w = new QWidget;
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    auto* stack = new QStackedWidget;
    if (cats.size() > 1) {
        auto* list = new QListWidget;
        list->setObjectName("cats");
        list->setFixedWidth(112);
        list->setFocusPolicy(Qt::NoFocus);
        list->addItems(cats);
        connect(list, &QListWidget::currentRowChanged, stack, &QStackedWidget::setCurrentIndex);
        list->setCurrentRow(0);
        l->addWidget(list);
    }
    for (const auto& c : cats) {
        auto* g = new AssetGrid;
        g->setSelectionMode(QAbstractItemView::SingleSelection);
        g->setContentsMargins(6, 6, 6, 6);
        fill(g, c);
        connect(g, &AssetGrid::addRequested, this, &LibraryPanel::addRequested);
        m_grids << g;
        stack->addWidget(g);
    }
    l->addWidget(stack, 1);
    return w;
}

void LibraryPanel::rebuildMedia() {
    const Project& p = m_doc->project();
    QSet<int> used;
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (c.fromMedia()) used.insert(c.mediaId);
    if (p.media == m_shown && used == m_usedShown && !m_shown.isEmpty()) return;
    m_shown = p.media;
    m_usedShown = used;
    int row = m_media->currentRow(), scroll = m_media->verticalScrollBar()->value();
    m_media->clear();
    QString q = m_search->text().trimmed();
    for (const auto& m : p.media) {
        if (!q.isEmpty() && !m.name.contains(q, Qt::CaseInsensitive)) continue;
        auto* i = m_media->add(m.name, {{"type", "media"}, {"id", m.id}}, QString::number(m.id));
        i->setData(AssetGrid::BadgeRole, m.missing ? "Missing" : m.isImage ? "Picture" : durationText(m.duration));
        i->setData(AssetGrid::MarkRole, QString(m.hasVideo ? "" : "audio") + (used.contains(m.id) ? " used" : ""));
        QStringList tip{m.name};
        if (m.hasVideo) tip << QString("%1 x %2").arg(m.width).arg(m.height) + (m.isImage ? "" : QString(", %1 fps, %2").arg(m.fps, 0, 'g', 4).arg(m.videoCodec));
        if (m.hasAudio) tip << "Sound: " + m.audioCodec;
        tip << QDir::toNativeSeparators(m.path);
        i->setToolTip(tip.join("\n"));
    }
    m_media->setCurrentRow(std::min(row, m_media->count() - 1));
    m_media->verticalScrollBar()->setValue(scroll);
    m_mediaStack->setCurrentWidget(p.media.isEmpty() ? m_empty : static_cast<QWidget*>(m_media));
    updateThumbs();
}
void LibraryPanel::updateThumbs() {
    for (const auto& m : m_doc->project().media) {
        if (!m.hasVideo) continue;
        QImage img = m_thumbs->frame(m, m.isImage ? 0 : std::min(1.0, m.duration * 0.1));
        if (!img.isNull()) m_media->setThumb(QString::number(m.id), img);
    }
}
void LibraryPanel::mediaMenu(const QPoint& pos) {
    auto* i = m_media->itemAt(pos);
    QMenu menu;
    if (!i) {
        menu.addAction("Import media...", this, &LibraryPanel::importRequested);
        menu.exec(m_media->mapToGlobal(pos));
        return;
    }
    QVector<int> ids;
    for (auto* s : m_media->selectedItems()) ids << s->data(AssetGrid::AssetRole).toJsonObject()["id"].toInt();
    const MediaItem* m = m_doc->project().mediaById(i->data(AssetGrid::AssetRole).toJsonObject()["id"].toInt());
    if (!m) return;
    int id = m->id;
    QString path = m->path;
    menu.addAction("Add to timeline", this, [=, this] { for (int x : ids) emit addRequested({{"type", "media"}, {"id", x}}); });
    menu.addAction("Show in folder", this, [path] { QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(path)}); });
    menu.addAction(m->missing ? "Locate missing file..." : "Replace file...", this, [this, id] { emit relinkRequested(id); });
    menu.addSeparator();
    menu.addAction("Remove from project", this, [=, this] {
        m_doc->edit("Remove media", [&](Project& p) { for (int x : ids) edit::removeMedia(p, x); });
    });
    menu.exec(m_media->mapToGlobal(pos));
}
void LibraryPanel::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}
void LibraryPanel::dropEvent(QDropEvent* e) {
    QStringList files;
    for (const auto& u : e->mimeData()->urls())
        if (u.isLocalFile()) files << u.toLocalFile();
    if (!files.isEmpty()) emit filesDropped(files);
}

// Runs every effect and transition once on sample pictures, with the real compositor.
void LibraryPanel::bakePreviews() {
    auto surface = Compositor::createSurface();
    m_baker = QThread::create([this, surface] {
        Compositor comp;
        if (!comp.init(surface, nullptr)) return;
        comp.addMemoryStill("mem:a", sampleScene(false));
        comp.addMemoryStill("mem:b", sampleScene(true));
        Project p = Project::createEmpty();
        p.width = 480;
        p.height = 270;
        for (const char* k : {"mem:a", "mem:b"}) {
            MediaItem m;
            m.id = p.newId();
            m.path = k;
            m.isImage = m.hasVideo = true;
            m.width = 480;
            m.height = 270;
            p.media << m;
        }
        Clip a = edit::clipForMedia(p, p.media[0]), b = edit::clipForMedia(p, p.media[1]);
        const QSize size(kThumbW * 2, kThumbH * 2);
        for (const auto& t : transitionDefs()) {
            if (QThread::currentThread()->isInterruptionRequested()) return;
            Project q = p;
            edit::insertClip(q, 0, a);
            Clip c = b;
            c.start = a.dur;
            int id = edit::insertClip(q, 0, c);
            edit::setTransition(q, id, false, {t.id, 30});
            emit baked("tr:" + t.id, comp.render(q, a.dur - (t.name.startsWith("Fade") || t.name == "Flash" ? 6 : 1), size));
        }
        for (const auto& e : effects()) {
            if (QThread::currentThread()->isInterruptionRequested()) return;
            Project q = p;
            Clip c = a;
            c.effects << makeEffect(e.id);
            edit::insertClip(q, 0, c);
            emit baked("fx:" + e.id, comp.render(q, 25, size));
        }
    });
    m_baker->start(QThread::LowPriority);
}

}  // namespace rc
