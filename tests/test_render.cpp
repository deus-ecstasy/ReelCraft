#include "engine/Catalog.h"
#include "engine/Compositor.h"
#include "engine/TextRenderer.h"
#include "testutil.h"

using namespace rc;

static const QColor kRed(200, 40, 40), kBlue(40, 60, 200), kGreen(0, 200, 60);

class TestRender : public QObject {
    Q_OBJECT
    std::unique_ptr<Compositor> c;
    int still(Project& p, const QString& key, int w = 640, int h = 360) {
        MediaItem m;
        m.id = p.newId();
        m.path = key;
        m.isImage = m.hasVideo = true;
        m.width = w;
        m.height = h;
        p.media << m;
        return m.id;
    }
    static QImage flat(QColor k, int w = 640, int h = 360) { QImage i(w, h, QImage::Format_RGB32); i.fill(k); return i; }
    static double mean(const QImage& a, const QImage& b) {
        double s = 0;
        for (int y = 0; y < a.height(); y += 3) for (int x = 0; x < a.width(); x += 3) s += tu::diff(a.pixelColor(x, y), b.pixelColor(x, y));
        return s / (a.height() / 3.0 * a.width() / 3.0);
    }

private slots:
    void initTestCase() {
        QVERIFY(QFile::exists(tu::media() + "/ready3"));
        c = std::make_unique<Compositor>();
        QString e;
        QVERIFY2(c->init(Compositor::createSurface(), &e), qPrintable(e));
        c->addMemoryStill("mem:red", flat(kRed));
        c->addMemoryStill("mem:blue", flat(kBlue));
        c->addMemoryStill("mem:green", flat(kGreen));
        QImage scene(640, 360, QImage::Format_RGB32);       // something with detail and colour everywhere
        for (int y = 0; y < 360; ++y)
            for (int x = 0; x < 640; ++x)
                scene.setPixelColor(x, y, QColor::fromHsv((x * 360 / 640), 120 + (y / 20 % 2) * 100, 60 + (x / 16 + y / 16) % 2 * 120 + y / 6));
        c->addMemoryStill("mem:scene", scene);
        QImage quad = flat(kRed);                           // red | blue over green | white
        for (int y = 0; y < 360; ++y) for (int x = 0; x < 640; ++x) quad.setPixelColor(x, y, y < 180 ? (x < 320 ? kRed : kBlue) : (x < 320 ? kGreen : QColor(Qt::white)));
        c->addMemoryStill("mem:quad", quad);
    }
    void cleanupTestCase() { c.reset(); }

    void shadersCompile() {
        int looks = 0;
        for (const auto& e : effects()) looks += e.look;
        qInfo() << effects().size() - looks << "effects," << looks << "filters," << transitionDefs().size() << "transitions," << titlePresets().size() << "titles," << shapeIds().size() << "shapes," << blendModes().size() << "blend modes";
        c->compileAll();
        QVERIFY2(c->shaderErrors().isEmpty(), qPrintable(c->shaderErrors()));
    }
    void framesMatchTime() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        int id = tu::addClip(p, m, 10);
        QCOMPARE(c->render(p, 5, {640, 360}).pixelColor(300, 100), QColor(Qt::black));
        for (int f : {10, 11, 12, 40, 100, 99, 50, 230}) QCOMPARE(tu::readCounter(c->render(p, f, {640, 360})), f - 10);
        edit::trimStart(p, id, 40);
        QCOMPARE(tu::readCounter(c->render(p, 40, {640, 360})), 30);
        edit::splitClip(p, id, 100);
        for (int f = 95; f < 106; ++f) QCOMPARE(tu::readCounter(c->render(p, f, {640, 360})), f - 10);
        p.clip(id)->reverse = true;
        QCOMPARE(tu::readCounter(c->render(p, 40, {640, 360})), 89);
        QCOMPARE(tu::readCounter(c->render(p, 99, {640, 360})), 30);
        p.clip(id)->reverse = false;
        edit::setSpeed(p, id, 2);
        QCOMPARE(tu::readCounter(c->render(p, 50, {640, 360})), 50);
        int fr = edit::freezeFrame(p, id, 50, 20);
        QVERIFY(fr);
        QCOMPARE(tu::readCounter(c->render(p, 50, {640, 360})), 50);
        QCOMPARE(tu::readCounter(c->render(p, 69, {640, 360})), 50);
        QCOMPARE(tu::readCounter(c->render(p, 70, {640, 360})), 50);
        QCOMPARE(tu::readCounter(c->render(p, 71, {640, 360})), 52);
    }
    void coloursAreExact() {
        Project p = tu::project(1280, 720);
        tu::addClip(p, tu::addMedia(p, "colour.mp4"));
        QImage i = c->render(p, 10, {1280, 720});
        QVERIFY2(tu::diff(i.pixelColor(200, 300), QColor(0xC8, 0x3C, 0x28)) <= 4, qPrintable(i.pixelColor(200, 300).name()));
        QVERIFY2(tu::diff(i.pixelColor(1000, 300), QColor(0x28, 0x50, 0xC8)) <= 4, qPrintable(i.pixelColor(1000, 300).name()));
    }
    void rotatedPhoneVideo() {
        Project p = tu::project(360, 640);
        tu::addClip(p, tu::addMedia(p, "rotated.mp4"));
        QImage i = c->render(p, 1, {360, 640});             // frame 1: only the first stripe is white
        // Turned a quarter clockwise, the left stripe ends up along the top.
        QVERIFY(qGray(i.pixel(180, 40)) > 200);
        QVERIFY(qGray(i.pixel(180, 600)) < 40);
    }
    void placement() {
        Project p = tu::project();
        int id = tu::addClip(p, still(p, "mem:quad"));
        QImage i = c->render(p, 0, {640, 360});
        QVERIFY(tu::diff(i.pixelColor(100, 60), kRed) < 3 && tu::diff(i.pixelColor(500, 60), kBlue) < 3 && tu::diff(i.pixelColor(100, 300), kGreen) < 3);
        Clip* k = p.clip(id);
        k->scale = Anim(0.5);
        k->x = Anim(0.25);
        i = c->render(p, 0, {640, 360});                    // now covers x 320..640, y 90..270
        QCOMPARE(i.pixelColor(200, 180), QColor(Qt::black));
        QVERIFY(tu::diff(i.pixelColor(330, 100), kRed) < 3 && tu::diff(i.pixelColor(630, 100), kBlue) < 3);
        QCOMPARE(i.pixelColor(480, 80), QColor(Qt::black));
        k->flipH = true;
        QVERIFY(tu::diff(c->render(p, 0, {640, 360}).pixelColor(330, 100), kBlue) < 3);
        k->flipH = false; k->x = Anim(0); k->scale = Anim(1); k->rot = Anim(180);
        QVERIFY(tu::diff(c->render(p, 0, {640, 360}).pixelColor(600, 340), kRed) < 3);
        k->rot = Anim(0);
        k->crop = {0.5, 0, 0, 0.5};                         // only the blue quarter, refitted
        i = c->render(p, 0, {640, 360});
        QVERIFY(tu::diff(i.pixelColor(20, 20), kBlue) < 3 && tu::diff(i.pixelColor(620, 340), kBlue) < 3);
        k->crop = {};
        k->x.setKey(0, 0); k->x.setKey(30, 1);
        QVERIFY(tu::diff(c->render(p, 0, {640, 360}).pixelColor(20, 20), kRed) < 3);
        QCOMPARE(c->render(p, 15, {640, 360}).pixelColor(20, 20), QColor(Qt::black));
        // The same picture at another size.
        k->x = Anim(0);
        i = c->render(p, 0, {320, 180});
        QVERIFY(tu::diff(i.pixelColor(50, 30), kRed) < 3 && tu::diff(i.pixelColor(250, 30), kBlue) < 3);
    }
    void fitModes() {
        Project p = tu::project(360, 640);                  // a wide clip in a tall project
        int id = tu::addClip(p, still(p, "mem:red"));
        QImage i = c->render(p, 0, {360, 640});
        QCOMPARE(i.pixelColor(180, 20), QColor(Qt::black));
        QVERIFY(tu::diff(i.pixelColor(180, 320), kRed) < 3);
        p.clip(id)->bgFill = 1;
        QVERIFY(c->render(p, 0, {360, 640}).pixelColor(180, 20).red() > 100);
        p.clip(id)->bgFill = 0;
        for (int f : {1, 2}) { p.clip(id)->fit = f; QVERIFY(tu::diff(c->render(p, 0, {360, 640}).pixelColor(180, 20), kRed) < 3); }
    }
    void layersAndBlending() {
        Project p = tu::project();
        tu::addClip(p, still(p, "mem:red"));
        int top = tu::addClip(p, still(p, "mem:blue"), 0, 1);
        auto at = [&] { return c->render(p, 0, {640, 360}).pixelColor(320, 180); };
        QVERIFY(tu::diff(at(), kBlue) < 3);
        p.clip(top)->opacity = Anim(0.5);
        QVERIFY(tu::diff(at(), QColor(120, 50, 120)) < 4);
        p.clip(top)->opacity = Anim(1);
        p.clip(top)->blend = "multiply";
        QVERIFY(tu::diff(at(), QColor(200 * 40 / 255, 40 * 60 / 255, 40 * 200 / 255)) < 4);
        p.clip(top)->blend = "screen";
        QVERIFY(tu::diff(at(), QColor(255 - 55 * 215 / 255, 255 - 215 * 195 / 255, 255 - 215 * 55 / 255)) < 4);
        p.clip(top)->blend = "add";
        QVERIFY(tu::diff(at(), QColor(240, 100, 240)) < 4);
        for (const auto& b : blendModes()) { p.clip(top)->blend = b.first; QVERIFY(!c->render(p, 0, {64, 36}).isNull()); }
        p.clip(top)->blend = "normal";
        p.clip(top)->mask = {2, 0, 0, 0.4, 0.4, 0.02, 0, false};
        QImage i = c->render(p, 0, {640, 360});
        QVERIFY(tu::diff(i.pixelColor(320, 180), kBlue) < 3 && tu::diff(i.pixelColor(20, 20), kRed) < 3);
        p.clip(top)->mask.invert = true;
        i = c->render(p, 0, {640, 360});
        QVERIFY(tu::diff(i.pixelColor(320, 180), kRed) < 3 && tu::diff(i.pixelColor(20, 20), kBlue) < 3);
        p.tracks[1].hidden = true;
        QVERIFY(tu::diff(c->render(p, 0, {640, 360}).pixelColor(20, 20), kRed) < 3);
    }
    void greenScreen() {
        Project p = tu::project();
        tu::addClip(p, still(p, "mem:blue"));
        int top = tu::addClip(p, still(p, "mem:quad"), 0, 1);
        p.clip(top)->chroma = {true, kGreen, 30, 12, 50};
        QImage i = c->render(p, 0, {640, 360});
        QVERIFY(tu::diff(i.pixelColor(100, 300), kBlue) < 6);               // green became see-through
        QVERIFY2(tu::diff(i.pixelColor(100, 60), kRed) < 12, qPrintable(i.pixelColor(100, 60).name()));
        QVERIFY(tu::diff(i.pixelColor(500, 300), Qt::white) < 12);
    }
    void colourControls() {
        Project p = tu::project();
        int id = tu::addClip(p, still(p, "mem:scene"));
        QImage base = c->render(p, 0, {320, 180});
        double ColorAdj::*all[] = {&ColorAdj::exposure, &ColorAdj::brightness, &ColorAdj::contrast, &ColorAdj::saturation, &ColorAdj::vibrance, &ColorAdj::temperature,
                                   &ColorAdj::tint, &ColorAdj::highlights, &ColorAdj::shadows, &ColorAdj::hue, &ColorAdj::sharpen, &ColorAdj::vignette};
        int n = 0;
        for (auto f : all) {
            p.clip(id)->color = {};
            p.clip(id)->color.*f = 60;
            double d = mean(base, c->render(p, 0, {320, 180}));
            QVERIFY2(d > 0.7, qPrintable(QString("control %1 changes by %2").arg(n).arg(d)));
            ++n;
        }
        p.clip(id)->color = {};
        p.clip(id)->color.saturation = -100;
        QColor g = c->render(p, 0, {320, 180}).pixelColor(40, 40);
        QVERIFY(std::abs(g.red() - g.green()) < 3 && std::abs(g.green() - g.blue()) < 3);
    }
    void everyEffectDoesSomething() {
        Project p = tu::project();
        int id = tu::addClip(p, still(p, "mem:scene"));
        QImage base = c->render(p, 25, {640, 360});
        for (const auto& e : effects()) {
            double d = 0;
            for (int f : {25, 33, 47, 58}) {                                // some only act now and then
                p.clip(id)->effects = {makeEffect(e.id)};
                QImage i = c->render(p, f, {640, 360});
                d = std::max(d, mean(base, i));
                QVERIFY2(mean(i, flat(Qt::black)) > 3, qPrintable(e.id + " is black"));
            }
            QVERIFY2(d > 1, qPrintable(QString("%1 changes by only %2").arg(e.id).arg(d)));
            p.clip(id)->effects[0].on = false;
            QVERIFY(mean(base, c->render(p, 25, {640, 360})) < 0.01);
        }
    }
    void everyTransitionGoesFromAToB() {
        Project p = tu::project();
        tu::addClip(p, still(p, "mem:scene"));                              // frames 0-149
        int b = tu::addClip(p, still(p, "mem:quad"), 150);
        QImage a = c->render(p, 0, {640, 360}), z = c->render(p, 299, {640, 360});
        for (const auto& t : transitionDefs()) {
            edit::setTransition(p, b, false, {t.id, 60});
            QVERIFY2(mean(c->render(p, 119, {640, 360}), a) < 0.01, qPrintable(t.id));
            QVERIFY2(mean(c->render(p, 120, {640, 360}), a) < 14, qPrintable(t.id + " starts with a jump"));
            QVERIFY2(mean(c->render(p, 179, {640, 360}), z) < 14, qPrintable(t.id + " ends with a jump"));
            QVERIFY2(mean(c->render(p, 180, {640, 360}), z) < 0.01, qPrintable(t.id));
            QImage mid = c->render(p, 150, {640, 360});
            QVERIFY2(mean(mid, a) > 3 && mean(mid, z) > 3, qPrintable(t.id + " has no middle"));
        }
    }
    void transitionUsesSpareFootage() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        int a = tu::addClip(p, m);
        edit::trimEnd(p, a, 60);
        int b = tu::addClip(p, m, 60);
        edit::trimStart(p, b, 90);
        edit::moveClips(p, {b}, -30, 0, TrackKind::Video);                  // b starts at 60 with frame 30
        edit::setTransition(p, b, false, {"wipel", 20});
        // Just after the cut the old clip keeps moving on the left of the wipe.
        QImage i = c->render(p, 62, {640, 360});
        QVERIFY((qGray(i.pixel(40, 180)) > 127) == bool(62 & 1));
        QVERIFY((qGray(i.pixel(600, 180)) > 127) == bool(32 & 128));
        QCOMPARE(tu::readCounter(c->render(p, 70, {640, 360})), 40);
    }
    void titlesAndShapes() {
        Project p = tu::project(1920, 1080);
        for (const auto& t : titlePresets()) {
            Project q = p;
            Clip k = t.clip;
            k.dur = 120;
            edit::insertOnFreeTrack(q, k);
            QImage i = c->render(q, 60, {960, 540});
            QVERIFY2(mean(i, flat(Qt::black, 960, 540)) > 0.15, qPrintable(t.name));
        }
        Clip k;
        k.kind = ClipKind::Title;
        k.dur = 90;
        k.text.shadow = false;
        k.text.text = "MMMM";
        for (int a = 1; a < AnimRollCredits; ++a) {
            Project q = p;
            k.animIn = k.animOut = a;
            k.animDur = 20;
            int id = edit::insertOnFreeTrack(q, k);
            QImage in = c->render(q, 1, {960, 540}), mid = c->render(q, 45, {960, 540}), out = c->render(q, 89, {960, 540});
            QVERIFY2(mean(in, mid) > 0.5 && mean(out, mid) > 0.5, qPrintable(titleAnimNames()[a]));
            q.clip(id)->animIn = q.clip(id)->animOut = 0;
            QVERIFY2(mean(mid, c->render(q, 0, {960, 540})) < 0.01, qPrintable(titleAnimNames()[a] + " doesn't settle"));
        }
        for (const auto& s : shapeIds()) {
            Project q = p;
            Clip h;
            h.kind = ClipKind::Shape;
            h.dur = 10;
            h.shape.shape = s;
            edit::insertOnFreeTrack(q, h);
            QVERIFY2(mean(c->render(q, 0, {960, 540}), flat(Qt::black, 960, 540)) > 0.2, qPrintable(s));
        }
        // A shape lands where the drag handles say it is.
        Clip h;
        h.kind = ClipKind::Shape;
        h.dur = 10;
        h.x = Anim(0.2);
        int id = edit::insertOnFreeTrack(p, h);
        Placement pl = placeClip(*p.clip(id), 0, {960, 540}, naturalSize(p, *p.clip(id)));
        QImage i = c->render(p, 0, {960, 540});
        QRectF r(pl.center - QPointF(pl.size.width() / 2, pl.size.height() / 2), pl.size);
        QVERIFY(tu::diff(i.pixelColor(int(r.left() + 6), int(r.top() + 6)), h.shape.fill) < 4);
        QCOMPARE(i.pixelColor(int(r.left() - 4), int(r.center().y())), QColor(Qt::black));
    }
    void missingFootage() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        tu::addClip(p, m);
        p.media[0].path = "C:/not/here.mp4";
        QVERIFY(mean(c->render(p, 0, {640, 360}), flat(Qt::black)) > 5);    // a notice, not a crash
    }
};
QTEST_MAIN(TestRender)
#include "test_render.moc"
