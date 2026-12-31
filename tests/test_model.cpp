#include "core/Document.h"
#include "core/Srt.h"
#include "engine/Catalog.h"
#include "testutil.h"
#include <random>

using namespace rc;

static Project withMedia(double seconds = 10) {
    Project p = tu::project();
    MediaItem m;
    m.id = p.newId();
    m.path = "C:/x.mp4";
    m.name = "x.mp4";
    m.hasVideo = m.hasAudio = true;
    m.duration = seconds;
    m.width = 640;
    m.height = 360;
    m.fps = 30;
    p.media << m;
    return p;
}
static int put(Project& p, qint64 start, qint64 dur, int track = 0, double in = 0) {
    Clip c = edit::clipForMedia(p, p.media[0]);
    c.start = start;
    c.dur = dur;
    c.in = in;
    return edit::insertClip(p, track, c);
}
static QString broken(const Project& p) {    // the rules every edit must keep
    QSet<int> ids;
    for (const auto& t : p.tracks) {
        qint64 end = 0;
        for (const auto& c : t.clips) {
            if (c.start < end) return QString("overlap at %1").arg(c.start);
            if (c.dur < 1) return "empty clip";
            if (ids.contains(c.id)) return "duplicate id";
            if ((t.kind == TrackKind::Audio) != (c.kind == ClipKind::Audio)) return "wrong track kind";
            if (c.timed()) {
                double out = c.in + c.dur / p.fps() * c.speed, len = p.mediaById(c.mediaId)->duration;
                if (c.in < -1e-6 || out > len + c.speed / p.fps() + 1e-6) return QString("outside the footage: %1..%2 of %3").arg(c.in).arg(out).arg(len);
            }
            ids.insert(c.id);
            end = c.end();
        }
    }
    return {};
}

class TestModel : public QObject {
    Q_OBJECT
private slots:
    void dropFindsRoom() {
        Project p = withMedia();
        put(p, 0, 100);
        put(p, 150, 100);
        QCOMPARE(edit::findPlace(p.tracks[0], 100, 50).start, 100);     // exact gap
        QCOMPARE(edit::findPlace(p.tracks[0], 95, 50).start, 100);      // nudged into it
        auto pl = edit::findPlace(p.tracks[0], 240, 80);                // nearest: after the last clip
        QCOMPARE(pl.start, 250);
        QCOMPARE(pl.rippleBy, 0);
        pl = edit::findPlace(p.tracks[0], 105, 80);                     // gap too small: push the rest along
        QCOMPARE(pl.start, 100);
        QCOMPARE(pl.rippleFrom, 150);
        QCOMPARE(pl.rippleBy, 30);
        put(p, 105, 80);
        QCOMPARE(p.tracks[0].clips.size(), 3);
        QCOMPARE(p.tracks[0].clips[2].start, 180);
        QCOMPARE(broken(p), QString());
    }
    void splitKeepsContent() {
        Project p = withMedia();
        int id = put(p, 30, 120, 0, 1.0);
        Clip* c = p.clip(id);
        c->speed = 2;
        c->x.setKey(0, 0);
        c->x.setKey(100, 1);
        c->fadeIn = 5; c->fadeOut = 6;
        c->transIn = {"dissolve", 10}; c->transOut = {"dissolve", 12};
        Clip before = *c;
        int r = edit::splitClip(p, id, 80);
        QVERIFY(r);
        const Clip &a = *p.clip(id), &b = *p.clip(r);
        QCOMPARE(a.end(), 80); QCOMPARE(b.start, 80); QCOMPARE(b.end(), 150);
        for (qint64 f = 30; f < 150; ++f) {
            const Clip& k = f < 80 ? a : b;
            QVERIFY(std::abs(k.sourceTime(double(f - k.start), 30) - before.sourceTime(double(f - 30), 30)) < 1e-9);
            QVERIFY(std::abs(k.x.at(double(f - k.start)) - before.x.at(double(f - 30))) < 1e-9);
        }
        QCOMPARE(a.fadeIn, 5); QCOMPARE(a.fadeOut, 0); QCOMPARE(b.fadeIn, 0); QCOMPARE(b.fadeOut, 6);
        QVERIFY(a.transIn.valid() && !a.transOut.valid() && !b.transIn.valid() && b.transOut.valid());
        QCOMPARE(edit::splitClip(p, id, 30), 0);                        // nothing to split at an edge
    }
    void splitReversed() {
        Project p = withMedia();
        int id = put(p, 0, 90, 0, 2.0);
        p.clip(id)->reverse = true;
        Clip before = *p.clip(id);
        int r = edit::splitClip(p, id, 40);
        for (qint64 f = 0; f < 90; ++f) {
            const Clip& k = f < 40 ? *p.clip(id) : *p.clip(r);
            QVERIFY(std::abs(k.sourceTime(double(f - k.start), 30) - before.sourceTime(double(f), 30)) < 1e-9);
        }
    }
    void trimLimits() {
        Project p = withMedia(10);
        int a = put(p, 60, 60, 0, 1.0), b = put(p, 200, 60);
        QCOMPARE(edit::trimStart(p, a, 0), 30);         // only one second of spare footage
        QCOMPARE(p.clip(a)->in, 0.0);
        QCOMPARE(edit::trimEnd(p, a, 500), 200);        // stops at the next clip
        QCOMPARE(edit::trimEnd(p, b, 9999), 500);       // stops where the footage ends
        QCOMPARE(edit::trimEnd(p, b, 0), 201);          // never empty
        QCOMPARE(broken(p), QString());
    }
    void trimReversedKeepsOtherEnd() {
        Project p = withMedia(10);
        int id = put(p, 100, 60, 0, 4.0);
        p.clip(id)->reverse = true;
        double last = p.clip(id)->sourceTime(59, 30);
        edit::trimStart(p, id, 110);
        QVERIFY(std::abs(p.clip(id)->sourceTime(49, 30) - last) < 1e-9);
        double first = p.clip(id)->sourceTime(0, 30);
        edit::trimEnd(p, id, 150);
        QVERIFY(std::abs(p.clip(id)->sourceTime(0, 30) - first) < 1e-9);
    }
    void rippleTrimAndDelete() {
        Project p = withMedia();
        int a = put(p, 0, 100), b = put(p, 100, 50), c = put(p, 170, 40);
        edit::trimEnd(p, a, 80, true);
        QCOMPARE(p.clip(b)->start, 80); QCOMPARE(p.clip(c)->start, 150);
        edit::trimStart(p, a, 10, true);
        QCOMPARE(p.clip(a)->start, 0); QCOMPARE(p.clip(a)->dur, 70); QCOMPARE(p.clip(b)->start, 70);
        edit::deleteClips(p, {b}, true);
        QCOMPARE(p.clip(c)->start, 90);
        QVERIFY(edit::closeGap(p, 0, 80));
        QCOMPARE(p.clip(c)->start, 70);
        edit::deleteClips(p, {a}, false);
        QCOMPARE(p.clip(c)->start, 70);
    }
    void moving() {
        Project p = withMedia();
        int a = put(p, 0, 50), b = put(p, 50, 50), c = put(p, 100, 50);
        QVERIFY(edit::moveClips(p, {a}, 0, 1, TrackKind::Video));
        QCOMPARE(p.trackOf(a), 1);
        QVERIFY(edit::moveClips(p, {a}, 20, 1, TrackKind::Video));      // above the top track: a new one appears
        QCOMPARE(p.tracks.size(), 5); QCOMPARE(p.trackOf(a), 2); QCOMPARE(p.clip(a)->start, 20);
        QVERIFY(!edit::moveClips(p, {a}, 0, -5, TrackKind::Video));
        QVERIFY(edit::moveClips(p, {b, c}, -500, 0, TrackKind::Video)); // stops at zero, keeps the spacing
        QCOMPARE(p.clip(b)->start, 0); QCOMPARE(p.clip(c)->start, 50);
        p.tracks[0].locked = true;
        QVERIFY(!edit::moveClips(p, {b}, 10, 0, TrackKind::Video));
        QCOMPARE(broken(p), QString());
    }
    void speedAndNeighbours() {
        Project p = withMedia();
        int a = put(p, 0, 100), b = put(p, 100, 50);
        p.clip(a)->x.setKey(50, 1);
        edit::setSpeed(p, a, 2);
        QCOMPARE(p.clip(a)->dur, 50); QCOMPARE(p.clip(b)->start, 50); QCOMPARE(p.clip(a)->x.keys[0].frame, 25);
        edit::setSpeed(p, a, 0.5);
        QCOMPARE(p.clip(a)->dur, 200); QCOMPARE(p.clip(b)->start, 200);
        QCOMPARE(broken(p), QString());
    }
    void freezeAndDetach() {
        Project p = withMedia();
        int a = put(p, 0, 100);
        int f = edit::freezeFrame(p, a, 40, 60);
        QVERIFY(f);
        QCOMPARE(p.tracks[0].clips.size(), 3); QCOMPARE(p.duration(), 160);
        QVERIFY(std::abs(p.clip(f)->sourceTime(33, 30) - 40 / 30.0) < 1e-9);
        int s = edit::detachAudio(p, a);
        QVERIFY(s); QVERIFY(p.clip(a)->muted);
        QCOMPARE(p.tracks[p.trackOf(s)].kind, TrackKind::Audio);
        QCOMPARE(p.clip(s)->dur, p.clip(a)->dur);
        QCOMPARE(broken(p), QString());
    }
    void transitionsSpan() {
        Project p = withMedia();
        int a = put(p, 0, 100), b = put(p, 100, 20);
        edit::setTransition(p, a, true, {"dissolve", 30});              // on the cut, so it belongs to b
        QVERIFY(p.clip(b)->transIn.valid() && !p.clip(a)->transOut.valid());
        auto s = edit::transitions(p, p.tracks[0]);
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].from->id, a); QCOMPARE(s[0].to->id, b);
        QCOMPARE(s[0].a, 90); QCOMPARE(s[0].b, 110);                    // no longer than the shorter clip
        edit::setTransition(p, a, false, {"wipel", 15});
        edit::setTransition(p, b, true, {"wipel", 50});
        s = edit::transitions(p, p.tracks[0]);
        QCOMPARE(s.size(), 3);
        for (int i = 1; i < s.size(); ++i) QVERIFY(s[i].a >= s[i - 1].b);
        QVERIFY(!s[0].from && !s[2].to);
    }
    void copyPaste() {
        Project p = withMedia();
        int a = put(p, 10, 50), b = put(p, 60, 50, 1);
        auto c = edit::copyClips(p, {a, b});
        auto ids = edit::pasteClips(p, c, 200);
        QCOMPARE(ids.size(), 2);
        QCOMPARE(p.clip(ids[0])->start, 200); QCOMPARE(p.clip(ids[1])->start, 250);
        ids = edit::pasteClips(p, c, 20);                               // occupied: other tracks are used
        QCOMPARE(broken(p), QString());
        QCOMPARE(p.clip(ids[0])->start, 20);
    }
    void frameRateChange() {
        Project p = withMedia();
        int a = put(p, 0, 100), b = put(p, 100, 51);
        edit::changeFps(p, 60, 1);
        QCOMPARE(p.clip(a)->dur, 200); QCOMPARE(p.clip(b)->start, 200); QCOMPARE(p.clip(b)->dur, 102);
        edit::changeFps(p, 24000, 1001);
        QCOMPARE(p.clip(a)->end(), p.clip(b)->start);                   // still touching
        QCOMPARE(broken(p), QString());
    }
    void saveAndLoad() {
        Project p = withMedia();
        int a = put(p, 0, 100);
        Clip* c = p.clip(a);
        c->scale.setKey(3, 1.5); c->scale.setKey(20, 2); c->scale.keys[0].ease = Ease::Hold;
        c->effects << makeEffect("glitch") << makeEffect("cinema");
        c->effects[0].on = false;
        c->color.contrast = 33; c->color.vignette = -10;
        c->mask = {2, 0.1, 0.2, 0.3, 0.4, 0.5, 30, true};
        c->chroma = {true, QColor("#12ab34"), 41, 22, 13};
        c->crop = {0.1, 0.2, 0.3, 0.05};
        c->transIn = {"clock", 20}; c->blend = "screen"; c->bgFill = 1; c->pitch = 3; c->reverse = true;
        for (const auto& t : titlePresets()) { Clip k = t.clip; k.dur = 40; k.start = 0; edit::insertOnFreeTrack(p, k); }
        p.markers << Marker{12, "M"};
        p.tracks[1].locked = true;
        p.media[0].missing = true;                                      // C:/x.mp4 doesn't exist
        QString e;
        Project q = Project::fromJson(QJsonDocument::fromJson(QJsonDocument(p.toJson("C:/")).toJson()).object(), "C:/", &e);
        QCOMPARE(e, QString());
        QVERIFY(q == p);
        Project::fromJson({{"app", "Other"}}, {}, &e);
        QVERIFY(!e.isEmpty());
    }
    void undoAndMerge() {
        Document d;
        Project p = withMedia();
        put(p, 0, 100);
        d.reset(p);
        int id = d.project().tracks[0].clips[0].id;
        for (int i = 1; i <= 20; ++i) d.edit("Scale", [&](Project& q) { q.clip(id)->scale = Anim(i); }, "scale");
        d.endMerge();
        d.edit("Scale", [&](Project& q) { q.clip(id)->scale = Anim(50); }, "scale");
        d.edit("Nothing", [](Project&) {});                             // no change, no undo step
        QVERIFY(d.dirty());
        d.undo();
        QCOMPARE(d.project().clip(id)->scale.base, 20.0);
        d.undo();
        QCOMPARE(d.project().clip(id)->scale.base, 1.0);
        QVERIFY(!d.canUndo() && !d.dirty());
        d.redo(); d.redo();
        QCOMPARE(d.project().clip(id)->scale.base, 50.0);
        d.select({id});
        d.edit("Delete", [&](Project& q) { edit::deleteClips(q, {id}, false); });
        QVERIFY(d.selection().isEmpty()); QCOMPARE(d.primary(), 0);
    }
    void subtitles() {
        auto c = parseSrt("1\r\n00:00:01,500 --> 00:00:03,000\r\n<i>Hello</i>\r\nworld\r\n\r\n2\r\n00:01:00.25 --> 00:01:02,000\r\nBye\r\n");
        QCOMPARE(c.size(), 2);
        QCOMPARE(c[0].text, QString("Hello\nworld")); QCOMPARE(c[0].from, 1.5); QCOMPARE(c[1].from, 60.25);
        Project p = withMedia();
        QCOMPARE(addSubtitles(p, c), 2);
        auto back = parseSrt(writeSrt(collectTitles(p)));
        QCOMPARE(back.size(), 2); QCOMPARE(back[0].text, c[0].text); QCOMPARE(back[0].from, 1.5);
    }
    void randomEditsKeepTheRules() {
        std::mt19937 rng(20261230);
        auto r = [&](int a, int b) { return std::uniform_int_distribution<int>(a, b)(rng); };
        for (int round = 0; round < 60; ++round) {
            Project p = withMedia(20);
            for (int step = 0; step < 150; ++step) {
                QVector<int> ids;
                for (const auto& t : p.tracks) for (const auto& c : t.clips) ids << c.id;
                int id = ids.isEmpty() ? 0 : ids[r(0, int(ids.size()) - 1)], op = ids.size() < 3 ? 0 : r(0, 12);
                switch (op) {
                case 0: put(p, r(0, 800), r(1, 300), 0, r(0, 8)); break;
                case 1: edit::splitClip(p, id, p.clip(id)->start + r(0, 200)); break;
                case 2: edit::trimStart(p, id, p.clip(id)->start + r(-100, 100), r(0, 1)); break;
                case 3: edit::trimEnd(p, id, p.clip(id)->end() + r(-100, 100), r(0, 1)); break;
                case 4: edit::moveClips(p, {id}, r(-300, 300), r(-1, 1), edit::trackKindFor(*p.clip(id))); break;
                case 5: edit::moveClips(p, {id, ids[r(0, int(ids.size()) - 1)]}, r(-100, 100), 0, TrackKind::Video); break;
                case 6: edit::setSpeed(p, id, r(1, 40) / 10.0); break;
                case 7: if (r(0, 2) == 0) edit::deleteClips(p, {id}, r(0, 1)); break;
                case 8: edit::freezeFrame(p, id, p.clip(id)->start + r(0, 50), r(1, 40)); break;
                case 9: if (Clip* c = p.clip(id); c->timed()) c->reverse = !c->reverse; break;
                case 10: edit::detachAudio(p, id); break;
                case 11: edit::pasteClips(p, edit::copyClips(p, {id, ids[0]}), r(0, 600)); break;
                case 12: edit::closeGap(p, r(0, int(p.tracks.size()) - 1), r(0, 600)); break;
                }
                QString b = broken(p);
                QVERIFY2(b.isEmpty(), qPrintable(QString("round %1 step %2 op %3: %4").arg(round).arg(step).arg(op).arg(b)));
                for (const auto& t : p.tracks) edit::transitions(p, t);
            }
        }
    }
};
QTEST_GUILESS_MAIN(TestModel)
#include "test_model.moc"
