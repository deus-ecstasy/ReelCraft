#include "core/Edit.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace rc::edit {

static constexpr qint64 kFar = std::numeric_limits<qint64>::max() / 4;

static void sortTrack(Track& t) {
    std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
}
static void shiftFrom(Track& t, qint64 from, qint64 by, int except = 0) {
    for (auto& c : t.clips)
        if (c.start >= from && c.id != except) c.start += by;
}
static int indexIn(const Track& t, int id) {
    for (int i = 0; i < t.clips.size(); ++i)
        if (t.clips[i].id == id) return i;
    return -1;
}
// Seconds of source a clip may use; "infinite" for stills, titles and frozen frames.
static double sourceLength(const Project& p, const Clip& c) {
    if (!c.timed()) return 1e12;
    const MediaItem* m = p.mediaById(c.mediaId);
    return m && m->duration > 0 ? m->duration : 1e12;
}

TrackKind trackKindFor(const Clip& c) { return c.kind == ClipKind::Audio ? TrackKind::Audio : TrackKind::Video; }

QVector<int> tracksOfKind(const Project& p, TrackKind k) {
    QVector<int> v;
    for (int i = 0; i < p.tracks.size(); ++i)
        if (p.tracks[i].kind == k) v.append(i);
    return v;
}
int addTrack(Project& p, TrackKind k) {
    Track t;
    t.id = p.newId();
    t.kind = k;
    auto same = tracksOfKind(p, k);
    int at = k == TrackKind::Audio ? int(p.tracks.size()) : (same.isEmpty() ? 0 : same.last() + 1);
    p.tracks.insert(at, t);
    return at;
}
bool removeTrack(Project& p, int i) {
    if (i < 0 || i >= p.tracks.size() || tracksOfKind(p, p.tracks[i].kind).size() <= 1) return false;
    p.tracks.removeAt(i);
    return true;
}

bool isFree(const Track& t, qint64 start, qint64 dur, const QSet<int>& ignore) {
    if (start < 0) return false;
    for (const auto& c : t.clips)
        if (!ignore.contains(c.id) && start < c.end() && c.start < start + dur) return false;
    return true;
}

Place findPlace(const Track& t, qint64 start, qint64 dur, const QSet<int>& ignore) {
    start = std::max<qint64>(0, start);
    if (isFree(t, start, dur, ignore)) return {start};
    QVector<const Clip*> cs;
    for (const auto& c : t.clips)
        if (!ignore.contains(c.id)) cs.append(&c);

    Place best;
    qint64 bestDist = kFar;
    auto offer = [&](Place pl) {
        qint64 d = std::llabs(pl.start - start);
        // On a tie prefer the option that leaves other clips alone.
        if (d < bestDist || (d == bestDist && !pl.rippleBy && best.rippleBy)) { bestDist = d; best = pl; }
    };
    for (int i = 0; i <= cs.size(); ++i) {
        qint64 gapA = i ? cs[i - 1]->end() : 0;
        qint64 gapB = i < cs.size() ? cs[i]->start : kFar;
        if (gapB - gapA >= dur) {
            offer({std::clamp(start, gapA, gapB - dur)});
        } else {
            offer({gapA, gapB, dur - (gapB - gapA)});   // squeeze in right after the previous clip
        }
    }
    return best;
}

int insertClip(Project& p, int ti, Clip c) {
    if (ti < 0 || ti >= p.tracks.size() || p.tracks[ti].kind != trackKindFor(c) || p.tracks[ti].locked)
        return insertOnFreeTrack(p, c);
    Track& t = p.tracks[ti];
    Place pl = findPlace(t, c.start, c.dur);
    if (pl.rippleBy) shiftFrom(t, pl.rippleFrom, pl.rippleBy);
    c.id = p.newId();
    c.start = pl.start;
    t.clips.append(c);
    sortTrack(t);
    return c.id;
}

int insertOnFreeTrack(Project& p, Clip c, int prefer) {
    c.start = std::max<qint64>(0, c.start);
    auto same = tracksOfKind(p, trackKindFor(c));
    if (prefer >= 0 && same.contains(prefer)) {
        // Look upwards from the preferred track first.
        same.erase(std::remove_if(same.begin(), same.end(), [&](int i) { return i < prefer; }), same.end());
    }
    int ti = -1;
    for (int i : same)
        if (!p.tracks[i].locked && isFree(p.tracks[i], c.start, c.dur)) { ti = i; break; }
    if (ti < 0) ti = addTrack(p, trackKindFor(c));
    c.id = p.newId();
    p.tracks[ti].clips.append(c);
    sortTrack(p.tracks[ti]);
    return c.id;
}

bool moveClips(Project& p, const QSet<int>& ids, qint64 delta, int trackDelta, TrackKind deltaKind) {
    struct Moving { Clip c; int lane; TrackKind kind; };
    Project q = p;
    QVector<Moving> mv;
    qint64 first = kFar;
    for (TrackKind k : {TrackKind::Video, TrackKind::Audio}) {
        auto lanes = tracksOfKind(q, k);
        for (int l = 0; l < lanes.size(); ++l) {
            Track& t = q.tracks[lanes[l]];
            for (int i = int(t.clips.size()) - 1; i >= 0; --i) {
                if (!ids.contains(t.clips[i].id)) continue;
                if (t.locked) return false;
                mv.append({t.clips[i], l + (k == deltaKind ? trackDelta : 0), k});
                first = std::min(first, t.clips[i].start);
                t.clips.removeAt(i);
            }
        }
    }
    if (mv.isEmpty()) return false;
    delta = std::max(delta, -first);
    std::sort(mv.begin(), mv.end(), [](const Moving& a, const Moving& b) { return a.c.start < b.c.start; });
    for (auto& m : mv) {
        if (m.lane < 0) return false;
        auto lanes = tracksOfKind(q, m.kind);
        while (m.lane >= lanes.size()) { addTrack(q, m.kind); lanes = tracksOfKind(q, m.kind); }
        Track& t = q.tracks[lanes[m.lane]];
        if (t.locked) return false;
        m.c.start += delta;
        if (!isFree(t, m.c.start, m.c.dur)) {
            if (mv.size() > 1) return false;
            Place pl = findPlace(t, m.c.start, m.c.dur);
            if (pl.rippleBy) shiftFrom(t, pl.rippleFrom, pl.rippleBy);
            m.c.start = pl.start;
        }
        t.clips.append(m.c);
        sortTrack(t);
    }
    p = q;
    return true;
}

void deleteClips(Project& p, const QSet<int>& ids, bool ripple) {
    for (auto& t : p.tracks) {
        if (t.locked) continue;
        for (int i = int(t.clips.size()) - 1; i >= 0; --i) {
            if (!ids.contains(t.clips[i].id)) continue;
            Clip c = t.clips.takeAt(i);
            if (ripple) shiftFrom(t, c.end(), -c.dur);
        }
    }
}

bool closeGap(Project& p, int ti, qint64 frame) {
    if (ti < 0 || ti >= p.tracks.size() || p.tracks[ti].locked) return false;
    Track& t = p.tracks[ti];
    qint64 a = 0, b = kFar;
    for (const auto& c : t.clips) {
        if (frame >= c.start && frame < c.end()) return false;
        if (c.end() <= frame) a = std::max(a, c.end());
        if (c.start > frame) b = std::min(b, c.start);
    }
    if (b == kFar || b <= a) return false;
    shiftFrom(t, b, a - b);
    return true;
}

int splitClip(Project& p, int id, qint64 frame) {
    int ti = p.trackOf(id);
    if (ti < 0 || p.tracks[ti].locked) return 0;
    Track& t = p.tracks[ti];
    int i = indexIn(t, id);
    Clip& left = t.clips[i];
    if (frame <= left.start || frame >= left.end()) return 0;
    Clip right = left;
    right.id = p.newId();
    qint64 ld = frame - left.start, rd = left.dur - ld;
    double perFrame = left.speed / p.fps();
    if (left.timed()) {
        if (left.reverse) left.in += rd * perFrame;     // the left half plays the later part of the source
        else right.in += ld * perFrame;
    }
    left.dur = ld;
    right.start = frame;
    right.dur = rd;
    for (Anim* a : {&right.x, &right.y, &right.scale, &right.rot, &right.opacity, &right.volume}) a->shift(-ld);
    left.transOut = {};
    left.fadeOut = 0;
    left.animOut = 0;
    right.transIn = {};
    right.fadeIn = 0;
    right.animIn = 0;
    int newId = right.id;
    t.clips.insert(i + 1, right);
    return newId;
}

QVector<int> splitAll(Project& p, qint64 frame, const QSet<int>& only) {
    QVector<int> ids, out;
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (only.isEmpty() || only.contains(c.id)) ids.append(c.id);
    for (int id : ids)
        if (int n = splitClip(p, id, frame)) out.append(n);
    return out;
}

qint64 trimStart(Project& p, int id, qint64 ns, bool ripple) {
    int ti = p.trackOf(id);
    if (ti < 0) return ns;
    Track& t = p.tracks[ti];
    int i = indexIn(t, id);
    Clip& c = t.clips[i];
    if (t.locked) return c.start;
    double perFrame = c.speed / p.fps();
    qint64 lo = ripple ? -kFar : (i ? t.clips[i - 1].end() : 0);
    if (c.timed()) {
        double spare = c.reverse ? sourceLength(p, c) - (c.in + c.dur * perFrame) : c.in;
        lo = std::max(lo, c.start - qint64(std::floor(std::max(0.0, spare) / perFrame + 1e-6)));
    }
    ns = std::clamp(ns, std::min(lo, c.end() - 1), c.end() - 1);
    qint64 d = ns - c.start;
    if (!d) return c.start;
    if (c.timed() && !c.reverse) c.in = std::max(0.0, c.in + d * perFrame);
    qint64 oldEnd = c.end();
    c.dur -= d;
    for (Anim* a : {&c.x, &c.y, &c.scale, &c.rot, &c.opacity, &c.volume}) a->shift(-d);
    if (ripple) shiftFrom(t, oldEnd, -d, id);   // the clip stays put, everything after follows
    else c.start = ns;
    return ns;
}

qint64 trimEnd(Project& p, int id, qint64 ne, bool ripple) {
    int ti = p.trackOf(id);
    if (ti < 0) return ne;
    Track& t = p.tracks[ti];
    int i = indexIn(t, id);
    Clip& c = t.clips[i];
    if (t.locked) return c.end();
    double perFrame = c.speed / p.fps();
    qint64 hi = !ripple && i + 1 < t.clips.size() ? t.clips[i + 1].start : kFar;
    if (c.timed()) {
        double spare = c.reverse ? c.in : sourceLength(p, c) - (c.in + c.dur * perFrame);
        hi = std::min(hi, c.end() + qint64(std::floor(std::max(0.0, spare) / perFrame + 1e-6)));
    }
    ne = std::clamp(ne, c.start + 1, std::max(hi, c.start + 1));
    qint64 oldEnd = c.end(), d = ne - oldEnd;
    if (!d) return ne;
    if (c.timed() && c.reverse) c.in = std::max(0.0, c.in - d * perFrame);
    c.dur += d;
    if (ripple) shiftFrom(t, oldEnd, d, id);
    return ne;
}

void setSpeed(Project& p, int id, double speed) {
    int ti = p.trackOf(id);
    if (ti < 0 || p.tracks[ti].locked) return;
    Track& t = p.tracks[ti];
    int i = indexIn(t, id);
    Clip& c = t.clips[i];
    speed = std::clamp(speed, 0.05, 100.0);
    if (!c.timed() || speed == c.speed) return;
    double k = c.speed / speed;
    qint64 oldEnd = c.end();
    c.dur = std::max<qint64>(1, std::llround(c.dur * k));
    c.speed = speed;
    for (Anim* a : {&c.x, &c.y, &c.scale, &c.rot, &c.opacity, &c.volume})
        for (auto& key : a->keys) key.frame = std::llround(key.frame * k);
    if (i + 1 < t.clips.size()) {
        qint64 next = t.clips[i + 1].start, newEnd = c.end();
        if (next == oldEnd || next < newEnd) shiftFrom(t, oldEnd, newEnd - next, id);
    }
}

int detachAudio(Project& p, int id) {
    Clip* c = p.clip(id);
    if (!c || c->kind != ClipKind::Video || c->freeze) return 0;
    const MediaItem* m = p.mediaById(c->mediaId);
    if (!m || !m->hasAudio) return 0;
    Clip a;
    a.kind = ClipKind::Audio;
    a.mediaId = c->mediaId;
    a.name = c->name;
    a.start = c->start; a.dur = c->dur; a.in = c->in; a.speed = c->speed; a.reverse = c->reverse;
    a.volume = c->volume; a.fadeIn = c->fadeIn; a.fadeOut = c->fadeOut; a.pan = c->pan; a.pitch = c->pitch;
    a.bass = c->bass; a.treble = c->treble; a.denoise = c->denoise;
    c->muted = true;
    return insertOnFreeTrack(p, a);
}

int freezeFrame(Project& p, int id, qint64 frame, qint64 dur) {
    const Clip* c = p.clip(id);
    if (!c || c->kind != ClipKind::Video || frame < c->start || frame >= c->end()) return 0;
    int ti = p.trackOf(id);
    if (p.tracks[ti].locked) return 0;
    Clip f = *c;
    qint64 local = frame - c->start;
    f.in = c->sourceTime(double(local), p.fps());
    f.freeze = true;
    f.speed = 1;
    f.reverse = false;
    f.muted = true;
    f.start = frame;
    f.dur = std::max<qint64>(1, dur);
    f.transIn = f.transOut = {};
    f.fadeIn = f.fadeOut = 0;
    // The look at that instant is held too.
    for (Anim* a : {&f.x, &f.y, &f.scale, &f.rot, &f.opacity}) *a = Anim(a->at(double(local)));
    splitClip(p, id, frame);
    Track& t = p.tracks[ti];
    shiftFrom(t, frame, f.dur);
    f.id = p.newId();
    t.clips.append(f);
    sortTrack(t);
    return f.id;
}

QVector<CopiedClip> copyClips(const Project& p, const QSet<int>& ids) {
    QVector<CopiedClip> out;
    for (TrackKind k : {TrackKind::Video, TrackKind::Audio}) {
        auto lanes = tracksOfKind(p, k);
        for (int l = 0; l < lanes.size(); ++l)
            for (const auto& c : p.tracks[lanes[l]].clips)
                if (ids.contains(c.id)) out.append({l, c});
    }
    return out;
}

QVector<int> pasteClips(Project& p, const QVector<CopiedClip>& clips, qint64 at) {
    QVector<int> ids;
    if (clips.isEmpty()) return ids;
    qint64 first = kFar;
    for (const auto& c : clips) first = std::min(first, c.clip.start);
    // Clips that shared a track stay together on one track.
    for (TrackKind k : {TrackKind::Video, TrackKind::Audio}) {
        QMap<int, QVector<Clip>> groups;
        for (const auto& c : clips)
            if (trackKindFor(c.clip) == k) groups[c.lane].append(c.clip);
        for (auto it = groups.begin(); it != groups.end(); ++it) {
            for (auto& c : it.value()) c.start += at - first;
            auto fits = [&](int ti) {
                if (p.tracks[ti].locked) return false;
                for (const auto& c : it.value())
                    if (!isFree(p.tracks[ti], c.start, c.dur)) return false;
                return true;
            };
            auto lanes = tracksOfKind(p, k);
            int ti = -1;
            for (int l = std::min<int>(it.key(), int(lanes.size()) - 1); l >= 0 && l < lanes.size() && ti < 0; ++l)
                if (fits(lanes[l])) ti = lanes[l];
            if (ti < 0) ti = addTrack(p, k);
            for (auto c : it.value()) {
                c.id = p.newId();
                ids.append(c.id);
                p.tracks[ti].clips.append(c);
            }
            sortTrack(p.tracks[ti]);
        }
    }
    return ids;
}

void setTransition(Project& p, int clipId, bool atEnd, const Transition& tr) {
    int ti = p.trackOf(clipId);
    if (ti < 0 || p.tracks[ti].locked) return;
    Clip* c = p.clip(clipId);
    if (atEnd) {
        if (const Clip* n = p.nextTouching(p.tracks[ti], *c)) p.clip(n->id)->transIn = tr;
        else c->transOut = tr;
    } else {
        c->transIn = tr;
    }
}

QVector<TransSpan> transitions(const Project& p, const Track& t) {
    QVector<TransSpan> out;
    for (int i = 0; i < t.clips.size(); ++i) {
        const Clip& c = t.clips[i];
        const Clip* prev = i && t.clips[i - 1].end() == c.start ? &t.clips[i - 1] : nullptr;
        const Clip* next = i + 1 < t.clips.size() && t.clips[i + 1].start == c.end() ? &t.clips[i + 1] : nullptr;
        bool hasOut = next ? next->transIn.valid() : c.transOut.valid();
        if (c.transIn.valid()) {
            TransSpan s{prev, &c, c.transIn, 0, 0, c.id, false};
            if (prev) {
                qint64 d = std::min<qint64>({c.transIn.dur, prev->dur, c.dur});
                s.a = c.start - d / 2;
                s.b = s.a + d;
            } else {
                qint64 d = std::min<qint64>(c.transIn.dur, hasOut ? std::max<qint64>(1, c.dur / 2) : c.dur);
                s.a = c.start;
                s.b = s.a + d;
            }
            if (s.b > s.a) out.append(s);
        }
        if (!next && c.transOut.valid()) {
            qint64 d = std::min<qint64>(c.transOut.dur, c.transIn.valid() ? std::max<qint64>(1, c.dur / 2) : c.dur);
            out.append({&c, nullptr, c.transOut, c.end() - d, c.end(), c.id, true});
        }
    }
    return out;
}

void changeFps(Project& p, int num, int den) {
    double k = (double(num) / den) / p.fps();
    auto f = [k](qint64 v) { return qint64(std::llround(v * k)); };
    auto f1 = [&](int v) { return v ? std::max(1, int(f(v))) : 0; };
    for (auto& t : p.tracks) {
        qint64 prevEnd = 0;
        for (auto& c : t.clips) {
            qint64 a = std::max(prevEnd, f(c.start)), b = std::max(a + 1, f(c.end()));
            c.start = a;
            c.dur = b - a;
            prevEnd = b;
            for (Anim* an : {&c.x, &c.y, &c.scale, &c.rot, &c.opacity, &c.volume})
                for (auto& key : an->keys) key.frame = f(key.frame);
            c.transIn.dur = f1(c.transIn.dur);
            c.transOut.dur = f1(c.transOut.dur);
            c.fadeIn = f1(c.fadeIn);
            c.fadeOut = f1(c.fadeOut);
            c.animDur = f1(c.animDur);
        }
    }
    for (auto& m : p.markers) m.frame = f(m.frame);
    p.fpsNum = num;
    p.fpsDen = den;
}

void toggleMarker(Project& p, qint64 frame) {
    for (int i = 0; i < p.markers.size(); ++i)
        if (p.markers[i].frame == frame) { p.markers.removeAt(i); return; }
    p.markers.append({frame, QString("Marker %1").arg(p.markers.size() + 1)});
    std::sort(p.markers.begin(), p.markers.end(), [](const Marker& a, const Marker& b) { return a.frame < b.frame; });
}

void removeMedia(Project& p, int mediaId) {
    for (auto& t : p.tracks)
        t.clips.removeIf([&](const Clip& c) { return c.fromMedia() && c.mediaId == mediaId; });
    p.media.removeIf([&](const MediaItem& m) { return m.id == mediaId; });
}

Clip clipForMedia(const Project& p, const MediaItem& m) {
    Clip c;
    c.mediaId = m.id;
    c.name = m.name;
    if (m.isImage) {
        c.kind = ClipKind::Image;
        c.dur = std::max<qint64>(1, p.toFrames(5));
    } else {
        c.kind = m.hasVideo ? ClipKind::Video : ClipKind::Audio;
        // Round down: a clip must not run past its footage.
        c.dur = std::max<qint64>(1, qint64(std::floor(m.duration * p.fps() + 1e-3)));
    }
    return c;
}

}  // namespace rc::edit
