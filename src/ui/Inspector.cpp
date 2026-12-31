#include "ui/Inspector.h"
#include "engine/Catalog.h"
#include "engine/TextRenderer.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QStackedWidget>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace rc {

namespace {
// Sliders and boxes inside a scrolling page must not grab the mouse wheel.
class NoWheel : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::Wheel) { e->ignore(); return true; }
        return QObject::eventFilter(o, e);
    }
};
QObject* noWheel() {
    static QPointer<NoWheel> f;
    if (!f) f = new NoWheel(qApp);
    return f;
}
QString swatch(const QColor& c) {
    return QString("QPushButton{background:%1;border:1px solid #4b525f;border-radius:4px;min-height:18px;padding:2px;} QPushButton:hover{border-color:#ff7a45;}").arg(c.name());
}
}  // namespace

Inspector::Inspector(Document* doc, Player* player, PreviewCanvas* canvas, QWidget* parent)
    : QWidget(parent), m_doc(doc), m_player(player), m_canvas(canvas) {
    m_root = new QVBoxLayout(this);
    m_root->setContentsMargins(0, 0, 0, 0);
    connect(doc, &Document::changed, this, &Inspector::refresh);
    connect(doc, &Document::selectionChanged, this, &Inspector::refresh);
    connect(player, &Player::positionChanged, this, [this] { if (!m_player->playing()) refresh(); });
    connect(player, &Player::playingChanged, this, [this](bool on) { if (!on) refresh(); });
    refresh();
}

QString Inspector::signature() const {
    if (m_doc->transitionOwner()) return QString("t%1%2").arg(m_doc->transitionOwner()).arg(m_doc->transitionAtEnd());
    const Clip* c = clip();
    if (!c) return "project";
    QString s = QString("c%1/%2/%3").arg(c->id).arg(int(c->kind)).arg(c->freeze);
    for (const auto& e : c->effects) s += "/" + e.id;
    return s;
}
void Inspector::refresh() {
    if (m_updating) return;
    if (signature() != m_sig) { rebuild(); return; }
    m_updating = true;
    for (auto& f : m_refreshers) f();
    m_updating = false;
}
void Inspector::showTab(const QString& name) {
    m_lastTab = name;
    if (!m_tabs) return;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (m_tabs->tabText(i) == name) m_tabs->setCurrentIndex(i);
}
void Inspector::rebuild() {
    m_sig = signature();
    m_refreshers.clear();
    if (m_body) { m_body->hide(); m_body->deleteLater(); }
    m_body = new QWidget;
    auto* l = new QVBoxLayout(m_body);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    m_tabs = new QTabBar;
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(false);
    m_tabs->setUsesScrollButtons(true);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    m_stack = new QStackedWidget;
    l->addWidget(m_tabs);
    l->addWidget(m_stack, 1);
    m_root->addWidget(m_body);
    QString want = m_lastTab;
    if (m_doc->transitionOwner()) buildTransition();
    else if (const Clip* c = clip()) buildClip(*c);
    else buildProject();
    connect(m_tabs, &QTabBar::currentChanged, m_stack, &QStackedWidget::setCurrentIndex);
    connect(m_tabs, &QTabBar::tabBarClicked, this, [this](int i) { if (i >= 0) m_lastTab = m_tabs->tabText(i); });
    m_lastTab = want;
    showTab(want);
    m_updating = true;
    for (auto& f : m_refreshers) f();
    m_updating = false;
}

void Inspector::change(const QString& what, const std::function<void(Clip&, qint64)>& fn, const QString& merge) {
    if (m_updating) return;
    const Clip* main = clip();
    if (!main) return;
    ClipKind kind = main->kind;
    QSet<int> ids = m_doc->selection();
    qint64 pos = m_player->position();
    m_doc->edit(what, [&](Project& p) {
        for (int id : ids) {
            Clip* c = p.clip(id);
            if (!c || c->kind != kind || p.tracks[p.trackOf(id)].locked) continue;
            fn(*c, std::clamp<qint64>(pos - c->start, 0, c->dur - 1));
        }
    }, merge.isEmpty() ? QString() : merge + QString::number(main->id));
}

// ---------------------------------------------------------------- building blocks
QVBoxLayout* Inspector::page(const QString& title) {
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(12, 10, 12, 12);
    l->setSpacing(7);
    l->setAlignment(Qt::AlignTop);
    area->setWidget(w);
    area->viewport()->setAutoFillBackground(false);
    w->setAutoFillBackground(false);
    m_tabs->addTab(title);
    m_stack->addWidget(area);
    return l;
}
void Inspector::heading(QVBoxLayout* l, const QString& text) {
    auto* h = new QLabel(text);
    h->setObjectName("heading");
    if (l->count()) l->addSpacing(8);
    l->addWidget(h);
}
static QHBoxLayout* labelled(QVBoxLayout* l, const QString& text) {
    auto* r = new QHBoxLayout;
    r->setSpacing(5);
    auto* t = new QLabel(text);
    t->setObjectName("dim");
    t->setFixedWidth(82);
    r->addWidget(t);
    l->addLayout(r);
    return r;
}

void Inspector::number(QVBoxLayout* l, const NumberSpec& s) {
    auto* r = labelled(l, s.label);
    auto* sl = new QSlider(Qt::Horizontal);
    auto* sp = new QDoubleSpinBox;
    sl->setMinimumWidth(50);
    sl->setAccessibleName(s.label);
    sp->setAccessibleName(s.label);
    sl->installEventFilter(noWheel());
    sp->installEventFilter(noWheel());
    if (s.min < 0) sl->setObjectName("bipolar");
    const double k = std::pow(10.0, s.decimals);
    sl->setRange(int(std::lround(s.min * k)), int(std::lround(s.max * k)));
    sp->setDecimals(s.decimals);
    sp->setRange(s.min, s.max);
    sp->setSingleStep(s.step);
    sp->setSuffix(s.suffix);
    sp->setFixedWidth(66);
    sp->setAlignment(Qt::AlignRight);
    sp->setKeyboardTracking(false);
    r->addWidget(sl, 1);
    r->addWidget(sp);
    auto set = s.set;
    QString label = s.label;
    auto apply = [this, set, label](double v) { change(label, [set, v](Clip& c, qint64 f) { set(c, f, v); }, "row-" + label); };
    connect(sl, &QSlider::valueChanged, this, [this, apply, k](int v) { if (!m_updating) apply(v / k); });
    connect(sl, &QSlider::sliderReleased, this, [this] { m_doc->endMerge(); });
    connect(sp, &QDoubleSpinBox::valueChanged, this, [this, apply](double v) { if (!m_updating) { apply(v); } });
    connect(sp, &QDoubleSpinBox::editingFinished, this, [this] { m_doc->endMerge(); });

    QToolButton *key = nullptr, *prev = nullptr, *next = nullptr;
    if (s.anim) {
        prev = theme::button("left", "Previous keyframe", nullptr, 11);
        key = theme::button("key", "Add or remove a keyframe here", nullptr, 13);
        next = theme::button("right", "Next keyframe", nullptr, 11);
        for (auto* b : {prev, key, next}) { b->setStyleSheet("QToolButton{padding:1px;}"); r->addWidget(b); }
        r->setSpacing(2);
        auto anim = s.anim;
        connect(key, &QToolButton::clicked, this, [this, anim, label] {
            change("Keyframe: " + label, [anim](Clip& c, qint64 f) {
                Anim* a = anim(c);
                if (a->keyAt(f) >= 0) a->removeKey(f);
                else a->setKey(f, a->at(double(f)));
            });
        });
        auto jump = [this, anim](int dir) {
            const Clip* c = clip();
            if (!c) return;
            Clip copy = *c;
            qint64 f = m_player->position() - c->start, best = -1;
            for (const auto& kf : anim(copy)->keys)
                if (kf.frame >= 0 && kf.frame < c->dur && (dir > 0 ? kf.frame > f && (best < 0 || kf.frame < best) : kf.frame < f && kf.frame > best)) best = kf.frame;
            if (best >= 0) m_player->seek(c->start + best);
        };
        connect(prev, &QToolButton::clicked, this, [jump] { jump(-1); });
        connect(next, &QToolButton::clicked, this, [jump] { jump(1); });
    }
    auto* reset = theme::button("reset", "Reset", nullptr, 13);
    reset->setStyleSheet("QToolButton{padding:1px;}");
    r->addWidget(reset);
    double def = s.def;
    auto anim = s.anim;
    connect(reset, &QToolButton::clicked, this, [this, set, anim, def, label] {
        change("Reset " + label, [=](Clip& c, qint64 f) { if (anim) *anim(c) = Anim(def); set(c, f, def); });
    });

    auto get = s.get;
    m_refreshers << [=, this] {
        const Clip* c = clip();
        if (!c) return;
        qint64 f = std::clamp<qint64>(m_player->position() - c->start, 0, c->dur - 1);
        double v = get(*c, double(f));
        if (!sl->isSliderDown()) sl->setValue(int(std::lround(v * k)));
        if (!sp->hasFocus() || std::abs(sp->value() - v) > 0.5 / k) sp->setValue(v);
        if (key) {
            Clip copy = *c;
            Anim* a = anim(copy);
            bool here = a->keyAt(f) >= 0;
            key->setIcon(theme::icon(here ? "keyon" : "key", a->animated() ? theme::accent : theme::dim));
            prev->setVisible(a->animated());
            next->setVisible(a->animated());
        }
    };
}
void Inspector::check(QVBoxLayout* l, const QString& label, std::function<bool(const Clip&)> get, std::function<void(Clip&, bool)> set) {
    auto* b = new QCheckBox(label);
    l->addWidget(b);
    connect(b, &QCheckBox::toggled, this, [this, set, label](bool on) { change(label, [&](Clip& c, qint64) { set(c, on); }); });
    m_refreshers << [=, this] { if (const Clip* c = clip()) b->setChecked(get(*c)); };
}
void Inspector::choice(QVBoxLayout* l, const QString& label, const QStringList& names, std::function<int(const Clip&)> get, std::function<void(Clip&, int)> set) {
    auto* r = labelled(l, label);
    auto* b = new QComboBox;
    b->setAccessibleName(label);
    b->addItems(names);
    b->installEventFilter(noWheel());
    r->addWidget(b, 1);
    connect(b, &QComboBox::activated, this, [this, set, label](int i) { change(label, [&](Clip& c, qint64) { set(c, i); }); });
    m_refreshers << [=, this] { if (const Clip* c = clip()) b->setCurrentIndex(get(*c)); };
}
void Inspector::color(QVBoxLayout* l, const QString& label, std::function<QColor(const Clip&)> get, std::function<void(Clip&, QColor)> set, bool picker) {
    auto* r = labelled(l, label);
    auto* b = new QPushButton;
    b->setAccessibleName(label);
    r->addWidget(b, 1);
    connect(b, &QPushButton::clicked, this, [=, this] {
        const Clip* c = clip();
        if (!c) return;
        QColorDialog d(get(*c), this);
        d.setWindowTitle(label);
        connect(&d, &QColorDialog::currentColorChanged, this, [&](const QColor& k) {
            if (k.isValid()) change(label, [&](Clip& x, qint64) { set(x, k); }, "color-" + label);
        });
        QColor before = get(*c);
        if (d.exec() != QDialog::Accepted) change(label, [&](Clip& x, qint64) { set(x, before); }, "color-" + label);
        m_doc->endMerge();
    });
    if (picker) {
        auto* p = new QPushButton("Pick from picture");
        r->addWidget(p);
        connect(p, &QPushButton::clicked, this, [=, this] {
            m_canvas->pickColor([=, this](QColor k) { change(label, [&](Clip& x, qint64) { set(x, k); }); });
        });
    }
    m_refreshers << [=, this] { if (const Clip* c = clip()) b->setStyleSheet(swatch(get(*c))); };
}

// ---------------------------------------------------------------- pages
void Inspector::buildClip(const Clip& c) {
    const bool media = c.fromMedia(), visual = c.visual();
    const MediaItem* m = m_doc->project().mediaById(c.mediaId);
    const bool sound = c.kind == ClipKind::Audio || (c.kind == ClipKind::Video && m && m->hasAudio && !c.freeze);

    if (c.kind == ClipKind::Title) {
        auto* l = page("Text");
        auto* t = new QPlainTextEdit;
        t->setFixedHeight(84);
        t->setAccessibleName("Title text");
        l->addWidget(t);
        connect(t, &QPlainTextEdit::textChanged, this, [this, t] {
            QString s = t->toPlainText();
            change("Edit text", [s](Clip& k, qint64) { k.text.text = s; }, "text");
        });
        m_refreshers << [=, this] { if (const Clip* k = clip(); k && t->toPlainText() != k->text.text) t->setPlainText(k->text.text); };
        auto* fr = labelled(l, "Font");
        auto* f = new QFontComboBox;
        f->installEventFilter(noWheel());
        f->setMinimumWidth(80);
        fr->addWidget(f, 1);
        connect(f, &QFontComboBox::currentFontChanged, this, [this](const QFont& q) { change("Font", [&](Clip& k, qint64) { k.text.font = q.family(); }); });
        m_refreshers << [=, this] { if (const Clip* k = clip()) f->setCurrentFont(QFont(k->text.font)); };
        number(l, {"Size", 8, 500, 2, 0, "", 90, [](const Clip& k, double) { return k.text.size; }, [](Clip& k, qint64, double v) { k.text.size = v; }, {}});
        color(l, "Colour", [](const Clip& k) { return k.text.color; }, [](Clip& k, QColor v) { k.text.color = v; });
        auto* st = labelled(l, "Style");
        const QVector<std::tuple<QString, QString, bool TextStyle::*>> styles{{"B", "Bold", &TextStyle::bold}, {"I", "Italic", &TextStyle::italic}, {"U", "Underline", &TextStyle::underline}};
        for (const auto& [txt, tip, field] : styles) {
            auto* b = new QPushButton(txt);
            QFont bf = b->font();
            bf.setBold(txt == "B"); bf.setItalic(txt == "I"); bf.setUnderline(txt == "U");
            b->setFont(bf);
            b->setCheckable(true);
            b->setToolTip(tip);
            b->setFixedWidth(34);
            b->setStyleSheet("padding:4px;");
            st->addWidget(b);
            auto fld = field;
            QString name = tip;
            connect(b, &QPushButton::clicked, this, [this, fld, name](bool on) { change(name, [&](Clip& k, qint64) { k.text.*fld = on; }); });
            m_refreshers << [=, this] { if (const Clip* k = clip()) b->setChecked(k->text.*fld); };
        }
        st->addStretch();
        choice(l, "Align", {"Left", "Centre", "Right"}, [](const Clip& k) { return k.text.align; }, [](Clip& k, int v) { k.text.align = v; });
        number(l, {"Letter space", -20, 80, 1, 0, "", 0, [](const Clip& k, double) { return k.text.letterSpacing; }, [](Clip& k, qint64, double v) { k.text.letterSpacing = v; }, {}});
        number(l, {"Line space", 50, 300, 5, 0, "%", 100, [](const Clip& k, double) { return k.text.lineSpacing * 100; }, [](Clip& k, qint64, double v) { k.text.lineSpacing = v / 100; }, {}});
        heading(l, "Outline, shadow and box");
        number(l, {"Outline", 0, 40, 1, 0, "", 0, [](const Clip& k, double) { return k.text.outlineW; }, [](Clip& k, qint64, double v) { k.text.outlineW = v; }, {}});
        color(l, "Outline colour", [](const Clip& k) { return k.text.outline; }, [](Clip& k, QColor v) { k.text.outline = v; });
        check(l, "Shadow", [](const Clip& k) { return k.text.shadow; }, [](Clip& k, bool v) { k.text.shadow = v; });
        number(l, {"Box opacity", 0, 100, 5, 0, "%", 0, [](const Clip& k, double) { return k.text.bgOpacity * 100; }, [](Clip& k, qint64, double v) { k.text.bgOpacity = v / 100; }, {}});
        color(l, "Box colour", [](const Clip& k) { return k.text.bg; }, [](Clip& k, QColor v) { k.text.bg = v; });
    }
    if (c.kind == ClipKind::Shape || c.kind == ClipKind::Color) {
        auto* l = page(c.kind == ClipKind::Shape ? "Shape" : "Colour");
        color(l, "Colour", [](const Clip& k) { return k.shape.fill; }, [](Clip& k, QColor v) { k.shape.fill = v; });
        if (c.kind == ClipKind::Shape) {
            QStringList names;
            for (const auto& id : shapeIds()) names << shapeName(id);
            choice(l, "Shape", names, [](const Clip& k) { return int(shapeIds().indexOf(k.shape.shape)); }, [](Clip& k, int v) { k.shape.shape = shapeIds()[v]; });
            number(l, {"Width", 4, 1920, 10, 0, "", 400, [](const Clip& k, double) { return k.shape.w; }, [](Clip& k, qint64, double v) { k.shape.w = v; }, {}});
            number(l, {"Height", 4, 1080, 10, 0, "", 400, [](const Clip& k, double) { return k.shape.h; }, [](Clip& k, qint64, double v) { k.shape.h = v; }, {}});
            number(l, {"Outline", 0, 80, 1, 0, "", 0, [](const Clip& k, double) { return k.shape.strokeW; }, [](Clip& k, qint64, double v) { k.shape.strokeW = v; }, {}});
            color(l, "Outline colour", [](const Clip& k) { return k.shape.stroke; }, [](Clip& k, QColor v) { k.shape.stroke = v; });
        }
    }
    if (!media) {
        auto* l = page("Animation");
        QStringList in = titleAnimNames(), out = in;
        out.removeLast();                       // rolling credits run for the whole clip
        if (c.kind != ClipKind::Title) in = out;
        choice(l, "In", in, [](const Clip& k) { return k.animIn; }, [](Clip& k, int v) { k.animIn = v; });
        choice(l, "Out", out, [](const Clip& k) { return std::min<int>(k.animOut, AnimRollCredits - 1); }, [](Clip& k, int v) { k.animOut = v; });
        double fps = m_doc->project().fps();
        number(l, {"Length", 0.1, 5, 0.1, 1, " s", 0.5, [fps](const Clip& k, double) { return k.animDur / fps; }, [fps](Clip& k, qint64, double v) { k.animDur = std::max(1, int(std::lround(v * fps))); }, {}});
    }
    if (visual) {
        auto* l = page("Video");
        if (c.kind != ClipKind::Color) {
            heading(l, "Transform");
            number(l, {"Scale", 1, 500, 1, 0, "%", 100, [](const Clip& k, double f) { return k.scale.at(f) * 100; }, [](Clip& k, qint64 f, double v) { k.scale.set(f, v / 100); }, [](Clip& k) { return &k.scale; }});
            int w = m_doc->project().width, h = m_doc->project().height;
            number(l, {"Position X", -double(w), double(w), 1, 0, "", 0, [w](const Clip& k, double f) { return k.x.at(f) * w; }, [w](Clip& k, qint64 f, double v) { k.x.set(f, v / w); }, [](Clip& k) { return &k.x; }});
            number(l, {"Position Y", -double(h), double(h), 1, 0, "", 0, [h](const Clip& k, double f) { return k.y.at(f) * h; }, [h](Clip& k, qint64 f, double v) { k.y.set(f, v / h); }, [](Clip& k) { return &k.y; }});
            number(l, {"Rotation", -360, 360, 1, 0, "\u00b0", 0, [](const Clip& k, double f) { return k.rot.at(f); }, [](Clip& k, qint64 f, double v) { k.rot.set(f, v); }, [](Clip& k) { return &k.rot; }});
            auto* fl = labelled(l, "Flip");
            for (bool horizontal : {true, false}) {
                auto* b = new QPushButton(horizontal ? "Horizontal" : "Vertical");
                b->setCheckable(true);
                b->setStyleSheet("padding:4px 8px;");
                fl->addWidget(b);
                connect(b, &QPushButton::clicked, this, [this, horizontal](bool on) { change("Flip", [&](Clip& k, qint64) { (horizontal ? k.flipH : k.flipV) = on; }); });
                m_refreshers << [=, this] { if (const Clip* k = clip()) b->setChecked(horizontal ? k->flipH : k->flipV); };
            }
            fl->addStretch();
        }
        heading(l, "Blending");
        number(l, {"Opacity", 0, 100, 1, 0, "%", 100, [](const Clip& k, double f) { return k.opacity.at(f) * 100; }, [](Clip& k, qint64 f, double v) { k.opacity.set(f, v / 100); }, [](Clip& k) { return &k.opacity; }});
        QStringList modes;
        for (const auto& b : blendModes()) modes << b.second;
        choice(l, "Blend mode", modes, [](const Clip& k) { for (int i = 0; i < blendModes().size(); ++i) if (blendModes()[i].first == k.blend) return i; return 0; },
               [](Clip& k, int v) { k.blend = blendModes()[v].first; });
        if (media) {
            heading(l, "Frame");
            choice(l, "Fit", {"Fit inside", "Fill the frame", "Stretch"}, [](const Clip& k) { return k.fit; }, [](Clip& k, int v) { k.fit = v; });
            choice(l, "Background", {"None", "Blurred copy", "Colour"}, [](const Clip& k) { return k.bgFill; }, [](Clip& k, int v) { k.bgFill = v; });
            color(l, "Back colour", [](const Clip& k) { return k.bgColor; }, [](Clip& k, QColor v) { k.bgColor = v; });
            heading(l, "Crop");
            const QVector<std::pair<QString, double Crop::*>> sides{{"Left", &Crop::l}, {"Top", &Crop::t}, {"Right", &Crop::r}, {"Bottom", &Crop::b}};
            for (const auto& [name, field] : sides) {
                auto fld = field;
                number(l, {name, 0, 90, 1, 0, "%", 0, [fld](const Clip& k, double) { return k.crop.*fld * 100; }, [fld](Clip& k, qint64, double v) {
                    k.crop.*fld = v / 100;
                    // Always leave something to see.
                    double& o = fld == &Crop::l ? k.crop.r : fld == &Crop::r ? k.crop.l : fld == &Crop::t ? k.crop.b : k.crop.t;
                    o = std::min(o, 0.95 - k.crop.*fld); }, {}});
            }
        }
        heading(l, "Mask");
        choice(l, "Shape", {"None", "Rectangle", "Ellipse", "Band"}, [](const Clip& k) { return k.mask.type; }, [](Clip& k, int v) { k.mask.type = v; });
        const QVector<std::tuple<QString, double, double, double, double Mask::*>> ms{{"Mask X", -100, 100, 0, &Mask::x}, {"Mask Y", -100, 100, 0, &Mask::y}, {"Mask width", 1, 200, 60, &Mask::w},
                                                                                      {"Mask height", 1, 200, 60, &Mask::h}, {"Soft edge", 0, 100, 5, &Mask::feather}};
        for (const auto& [name, lo, hi, def, field] : ms) {
            auto fld = field;
            number(l, {name, lo, hi, 1, 0, "%", def, [fld](const Clip& k, double) { return k.mask.*fld * 100; }, [fld](Clip& k, qint64, double v) { k.mask.*fld = v / 100; }, {}});
        }
        number(l, {"Mask angle", -180, 180, 1, 0, "\u00b0", 0, [](const Clip& k, double) { return k.mask.rot; }, [](Clip& k, qint64, double v) { k.mask.rot = v; }, {}});
        check(l, "Invert mask", [](const Clip& k) { return k.mask.invert; }, [](Clip& k, bool v) { k.mask.invert = v; });
        if (media) {
            heading(l, "Green screen");
            check(l, "Remove a colour", [](const Clip& k) { return k.chroma.on; }, [](Clip& k, bool v) { k.chroma.on = v; });
            color(l, "Colour", [](const Clip& k) { return k.chroma.color; }, [](Clip& k, QColor v) { k.chroma.color = v; k.chroma.on = true; }, true);
            number(l, {"Tolerance", 0, 100, 1, 0, "", 30, [](const Clip& k, double) { return k.chroma.similarity; }, [](Clip& k, qint64, double v) { k.chroma.similarity = v; }, {}});
            number(l, {"Edge softness", 0, 100, 1, 0, "", 12, [](const Clip& k, double) { return k.chroma.smooth; }, [](Clip& k, qint64, double v) { k.chroma.smooth = v; }, {}});
            number(l, {"Remove spill", 0, 100, 1, 0, "", 50, [](const Clip& k, double) { return k.chroma.spill; }, [](Clip& k, qint64, double v) { k.chroma.spill = v; }, {}});
        }

        auto* cl = page("Colour");
        if (c.kind == ClipKind::Color) m_tabs->setTabText(m_tabs->count() - 1, "Adjust");
        const QVector<std::pair<QString, double ColorAdj::*>> adj{{"Exposure", &ColorAdj::exposure}, {"Brightness", &ColorAdj::brightness}, {"Contrast", &ColorAdj::contrast},
            {"Highlights", &ColorAdj::highlights}, {"Shadows", &ColorAdj::shadows}, {"Saturation", &ColorAdj::saturation}, {"Vibrance", &ColorAdj::vibrance},
            {"Temperature", &ColorAdj::temperature}, {"Tint", &ColorAdj::tint}, {"Hue", &ColorAdj::hue}, {"Sharpen", &ColorAdj::sharpen}, {"Vignette", &ColorAdj::vignette}};
        for (const auto& [name, field] : adj) {
            auto fld = field;
            number(cl, {name, fld == &ColorAdj::sharpen ? 0.0 : -100.0, 100, 1, 0, "", 0, [fld](const Clip& k, double) { return k.color.*fld; }, [fld](Clip& k, qint64, double v) { k.color.*fld = v; }, {}});
        }
        auto* rs = new QPushButton("Reset all colour");
        connect(rs, &QPushButton::clicked, this, [this] { change("Reset colour", [](Clip& k, qint64) { k.color = {}; }); });
        cl->addWidget(rs);

        auto* el = page("Effects");
        if (c.effects.isEmpty()) {
            auto* none = new QLabel("Drag an effect or filter onto the clip,\nor press + on one in the library.");
            none->setObjectName("dim");
            none->setWordWrap(true);
            el->addWidget(none);
        }
        for (int i = 0; i < c.effects.size(); ++i) {
            const EffectDef* d = effectById(c.effects[i].id);
            if (!d) continue;
            auto* hr = new QHBoxLayout;
            auto* on = new QCheckBox(d->name);
            on->setStyleSheet("font-weight:600;");
            hr->addWidget(on, 1);
            connect(on, &QCheckBox::toggled, this, [this, i](bool v) { change("Effect on/off", [&](Clip& k, qint64) { if (i < k.effects.size()) k.effects[i].on = v; }); });
            m_refreshers << [=, this] { if (const Clip* k = clip(); k && i < k->effects.size()) on->setChecked(k->effects[i].on); };
            auto* up = theme::button("up", "Apply earlier", nullptr, 14);
            up->setEnabled(i > 0);
            connect(up, &QToolButton::clicked, this, [this, i] { change("Reorder effects", [&](Clip& k, qint64) { if (i < k.effects.size() && i > 0) k.effects.swapItemsAt(i, i - 1); }); });
            auto* del = theme::button("trash", "Remove", nullptr, 15);
            connect(del, &QToolButton::clicked, this, [this, i] { change("Remove effect", [&](Clip& k, qint64) { if (i < k.effects.size()) k.effects.removeAt(i); }); });
            hr->addWidget(up);
            hr->addWidget(del);
            if (el->count()) el->addSpacing(6);
            el->addLayout(hr);
            for (int j = 0; j < d->params.size(); ++j) {
                const ParamDef& pd = d->params[j];
                QString id = d->id;
                // Rows need distinct names so that undo steps of two effects don't merge.
                number(el, {pd.name, pd.min, pd.max, 1, 0, "", pd.def,
                            [i, j](const Clip& k, double) { return i < k.effects.size() && j < k.effects[i].params.size() ? k.effects[i].params[j] : 0.0; },
                            [i, j, id](Clip& k, qint64, double v) { if (i < k.effects.size() && k.effects[i].id == id) { auto& ps = k.effects[i].params; while (ps.size() <= j) ps << 0; ps[j] = v; } }, {}});
            }
        }
    }
    if (sound) {
        auto* l = page("Audio");
        double fps = m_doc->project().fps();
        check(l, "Mute", [](const Clip& k) { return k.muted; }, [](Clip& k, bool v) { k.muted = v; });
        number(l, {"Volume", 0, 400, 1, 0, "%", 100, [](const Clip& k, double f) { return k.volume.at(f) * 100; }, [](Clip& k, qint64 f, double v) { k.volume.set(f, v / 100); }, [](Clip& k) { return &k.volume; }});
        double maxFade = std::max(0.1, std::min(30.0, c.dur / fps));
        number(l, {"Fade in", 0, maxFade, 0.1, 1, " s", 0, [fps](const Clip& k, double) { return k.fadeIn / fps; }, [fps](Clip& k, qint64, double v) { k.fadeIn = int(std::min<qint64>(k.dur, std::llround(v * fps))); }, {}});
        number(l, {"Fade out", 0, maxFade, 0.1, 1, " s", 0, [fps](const Clip& k, double) { return k.fadeOut / fps; }, [fps](Clip& k, qint64, double v) { k.fadeOut = int(std::min<qint64>(k.dur, std::llround(v * fps))); }, {}});
        number(l, {"Balance", -100, 100, 1, 0, "", 0, [](const Clip& k, double) { return k.pan * 100; }, [](Clip& k, qint64, double v) { k.pan = v / 100; }, {}});
        heading(l, "Tone");
        number(l, {"Pitch", -12, 12, 1, 0, " st", 0, [](const Clip& k, double) { return k.pitch; }, [](Clip& k, qint64, double v) { k.pitch = v; }, {}});
        number(l, {"Bass", -20, 20, 1, 0, " dB", 0, [](const Clip& k, double) { return k.bass; }, [](Clip& k, qint64, double v) { k.bass = v; }, {}});
        number(l, {"Treble", -20, 20, 1, 0, " dB", 0, [](const Clip& k, double) { return k.treble; }, [](Clip& k, qint64, double v) { k.treble = v; }, {}});
        check(l, "Reduce background noise", [](const Clip& k) { return k.denoise; }, [](Clip& k, bool v) { k.denoise = v; });
    }
    if (c.timed()) {
        auto* l = page("Speed");
        auto* pr = new QHBoxLayout;
        pr->setSpacing(4);
        auto setSpeed = [this](double v, const QString& merge) {
            if (m_updating) return;
            QSet<int> ids = m_doc->selection();
            m_doc->edit("Speed", [&](Project& p) { for (int id : ids) edit::setSpeed(p, id, v); }, merge);
        };
        for (double v : {0.25, 0.5, 1.0, 1.5, 2.0, 4.0}) {
            auto* b = new QPushButton(QString::number(v) + "x");
            b->setStyleSheet("padding:4px 2px;");
            connect(b, &QPushButton::clicked, this, [setSpeed, v] { setSpeed(v, {}); });
            pr->addWidget(b);
        }
        l->addLayout(pr);
        auto* r = labelled(l, "Speed");
        auto* sp = new QDoubleSpinBox;
        sp->setRange(0.05, 100);
        sp->setDecimals(2);
        sp->setSingleStep(0.1);
        sp->setSuffix("x");
        sp->setKeyboardTracking(false);
        sp->setAccessibleName("Speed");
        sp->installEventFilter(noWheel());
        r->addWidget(sp, 1);
        connect(sp, &QDoubleSpinBox::valueChanged, this, [setSpeed](double v) { setSpeed(v, {}); });
        auto* info = new QLabel;
        info->setObjectName("dim");
        m_refreshers << [=, this] {
            const Clip* k = clip();
            if (!k) return;
            sp->setValue(k->speed);
            info->setText("Length " + timecode(k->dur, m_doc->project().fps()));
        };
        check(l, "Play in reverse", [](const Clip& k) { return k.reverse; }, [](Clip& k, bool v) { k.reverse = v; });
        l->addWidget(info);
    }
}

void Inspector::buildTransition() {
    auto* l = page("Transition");
    int owner = m_doc->transitionOwner();
    bool atEnd = m_doc->transitionAtEnd();
    auto current = [=, this]() -> Transition {
        const Clip* c = m_doc->project().clip(owner);
        return c ? (atEnd ? c->transOut : c->transIn) : Transition();
    };
    auto put = [=, this](const Transition& t, const QString& merge) {
        if (m_updating) return;
        m_doc->edit("Change transition", [&](Project& p) { if (Clip* c = p.clip(owner)) (atEnd ? c->transOut : c->transIn) = t; }, merge);
    };
    auto* r = labelled(l, "Type");
    auto* b = new QComboBox;
    for (const auto& t : transitionDefs()) b->addItem(t.name, t.id);
    b->installEventFilter(noWheel());
    r->addWidget(b, 1);
    connect(b, &QComboBox::activated, this, [=] { Transition t = current(); t.id = b->currentData().toString(); put(t, {}); });
    auto* r2 = labelled(l, "Length");
    auto* sp = new QDoubleSpinBox;
    sp->setRange(0.1, 10);
    sp->setDecimals(1);
    sp->setSingleStep(0.1);
    sp->setSuffix(" s");
    sp->installEventFilter(noWheel());
    r2->addWidget(sp, 1);
    connect(sp, &QDoubleSpinBox::valueChanged, this, [=, this](double v) { Transition t = current(); t.dur = std::max(1, int(m_doc->project().toFrames(v))); put(t, "transition-length"); });
    auto* del = new QPushButton(theme::icon("trash"), "Remove transition");
    connect(del, &QPushButton::clicked, this, [=] { put({}, {}); });
    l->addSpacing(6);
    l->addWidget(del);
    m_refreshers << [=, this] {
        Transition t = current();
        b->setCurrentIndex(b->findData(t.id));
        sp->setValue(m_doc->project().toSeconds(t.dur));
    };
}

void Inspector::buildProject() {
    auto* l = page("Project");
    auto* info = new QLabel;
    info->setTextFormat(Qt::RichText);
    l->addWidget(info);
    auto* hint = new QLabel("Select a clip on the timeline to edit it here.");
    hint->setObjectName("dim");
    hint->setWordWrap(true);
    l->addSpacing(8);
    l->addWidget(hint);
    m_refreshers << [=, this] {
        const Project& p = m_doc->project();
        int clips = 0;
        for (const auto& t : p.tracks) clips += int(t.clips.size());
        info->setText(QString("<table cellpadding='3'><tr><td style='color:#8b93a1'>Name</td><td>%1</td></tr><tr><td style='color:#8b93a1'>Size</td><td>%2 x %3</td></tr>"
                              "<tr><td style='color:#8b93a1'>Frame rate</td><td>%4 fps</td></tr><tr><td style='color:#8b93a1'>Length</td><td>%5</td></tr><tr><td style='color:#8b93a1'>Clips</td><td>%6</td></tr></table>")
                          .arg(m_doc->displayName().toHtmlEscaped()).arg(p.width).arg(p.height).arg(p.fps(), 0, 'g', 5).arg(durationText(p.toSeconds(p.duration()))).arg(clips));
    };
}

}  // namespace rc
