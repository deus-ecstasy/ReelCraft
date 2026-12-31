#include "core/Model.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace rc {

// ---------------------------------------------------------------- animation
double Anim::at(double f) const {
    if (keys.isEmpty()) return base;
    if (f <= keys.first().frame) return keys.first().value;
    if (f >= keys.last().frame) return keys.last().value;
    for (int i = 1; i < keys.size(); ++i) {
        if (f < keys[i].frame) {
            const Keyframe &a = keys[i - 1], &b = keys[i];
            double t = (f - a.frame) / double(b.frame - a.frame);
            if (a.ease == Ease::Hold) return a.value;
            if (a.ease == Ease::Smooth) t = t * t * (3 - 2 * t);
            return a.value + (b.value - a.value) * t;
        }
    }
    return keys.last().value;
}
int Anim::keyAt(qint64 frame) const {
    for (int i = 0; i < keys.size(); ++i)
        if (keys[i].frame == frame) return i;
    return -1;
}
void Anim::setKey(qint64 frame, double value) {
    int i = keyAt(frame);
    if (i >= 0) { keys[i].value = value; return; }
    Keyframe k{frame, value, Ease::Smooth};
    keys.insert(std::upper_bound(keys.begin(), keys.end(), k,
                                 [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; }), k);
}
void Anim::removeKey(qint64 frame) {
    int i = keyAt(frame);
    if (i < 0) return;
    if (keys.size() == 1) base = keys[0].value;
    keys.removeAt(i);
}
void Anim::shift(qint64 delta) {
    for (auto& k : keys) k.frame += delta;
}

// ---------------------------------------------------------------- clip / project helpers
double Clip::sourceTime(double local, double fps) const {
    if (freeze || !timed()) return in;
    if (reverse) return in + (double(dur) - 1 - local) / fps * speed;
    return in + local / fps * speed;
}

qint64 Project::duration() const {
    qint64 e = 0;
    for (const auto& t : tracks)
        if (!t.clips.isEmpty()) e = std::max(e, t.clips.last().end());
    return e;
}
qint64 Project::toFrames(double s) const { return qint64(std::llround(s * fpsNum / fpsDen)); }
qint64 Project::toSamples(qint64 f) const {
    return qint64(std::llround(double(f) * kSampleRate * fpsDen / fpsNum));
}
const MediaItem* Project::mediaById(int id) const {
    for (const auto& m : media)
        if (m.id == id) return &m;
    return nullptr;
}
const Clip* Project::clip(int id) const {
    for (const auto& t : tracks)
        for (const auto& c : t.clips)
            if (c.id == id) return &c;
    return nullptr;
}
Clip* Project::clip(int id) {
    int t = trackOf(id);
    if (t < 0) return nullptr;
    for (auto& c : tracks[t].clips)
        if (c.id == id) return &c;
    return nullptr;
}
int Project::trackOf(int clipId) const {
    for (int i = 0; i < tracks.size(); ++i)
        for (const auto& c : tracks[i].clips)
            if (c.id == clipId) return i;
    return -1;
}
const Clip* Project::previousTouching(const Track& t, const Clip& c) const {
    for (const auto& o : t.clips)
        if (o.id != c.id && o.end() == c.start) return &o;
    return nullptr;
}
const Clip* Project::nextTouching(const Track& t, const Clip& c) const {
    for (const auto& o : t.clips)
        if (o.id != c.id && o.start == c.end()) return &o;
    return nullptr;
}
Project Project::createEmpty() {
    Project p;
    for (TrackKind k : {TrackKind::Video, TrackKind::Video, TrackKind::Audio, TrackKind::Audio}) {
        Track t;
        t.id = p.newId();
        t.kind = k;
        p.tracks.append(t);
    }
    return p;
}

// ---------------------------------------------------------------- JSON
static QJsonValue animJson(const Anim& a) {
    if (!a.animated()) return a.base;
    QJsonArray keys;
    for (const auto& k : a.keys) keys.append(QJsonArray{double(k.frame), k.value, int(k.ease)});
    return QJsonObject{{"base", a.base}, {"keys", keys}};
}
static Anim animFrom(const QJsonValue& v, double def) {
    if (v.isDouble()) return Anim(v.toDouble());
    Anim a(def);
    if (!v.isObject()) return a;
    a.base = v["base"].toDouble(def);
    for (const auto& kv : v["keys"].toArray()) {
        QJsonArray k = kv.toArray();
        a.setKey(qint64(k.at(0).toDouble()), k.at(1).toDouble());
        a.keys[a.keyAt(qint64(k.at(0).toDouble()))].ease = Ease(qBound(0, k.at(2).toInt(1), 2));
    }
    return a;
}
static QString col(const QColor& c) { return c.name(QColor::HexArgb); }
static QColor colFrom(const QJsonValue& v, const QColor& def) {
    QColor c(v.toString());
    return c.isValid() ? c : def;
}

QJsonObject clipToJson(const Clip& c) {
    QJsonObject o{{"id", c.id}, {"kind", int(c.kind)}, {"media", c.mediaId}, {"name", c.name},
                  {"start", double(c.start)}, {"dur", double(c.dur)}, {"in", c.in}, {"speed", c.speed},
                  {"reverse", c.reverse}, {"freeze", c.freeze},
                  {"x", animJson(c.x)}, {"y", animJson(c.y)}, {"scale", animJson(c.scale)},
                  {"rot", animJson(c.rot)}, {"opacity", animJson(c.opacity)},
                  {"flipH", c.flipH}, {"flipV", c.flipV}, {"fit", c.fit}, {"bgFill", c.bgFill},
                  {"bgColor", col(c.bgColor)}, {"blend", c.blend},
                  {"crop", QJsonArray{c.crop.l, c.crop.t, c.crop.r, c.crop.b}},
                  {"volume", animJson(c.volume)}, {"muted", c.muted}, {"fadeIn", c.fadeIn}, {"fadeOut", c.fadeOut},
                  {"pan", c.pan}, {"pitch", c.pitch}, {"bass", c.bass}, {"treble", c.treble}, {"denoise", c.denoise}};
    if (c.mask.type)
        o["mask"] = QJsonObject{{"type", c.mask.type}, {"x", c.mask.x}, {"y", c.mask.y}, {"w", c.mask.w}, {"h", c.mask.h},
                                {"feather", c.mask.feather}, {"rot", c.mask.rot}, {"invert", c.mask.invert}};
    if (!(c.chroma == ChromaKey()))
        o["chroma"] = QJsonObject{{"on", c.chroma.on}, {"color", col(c.chroma.color)}, {"similarity", c.chroma.similarity},
                                  {"smooth", c.chroma.smooth}, {"spill", c.chroma.spill}};
    if (!c.color.isDefault()) {
        const ColorAdj& a = c.color;
        o["color"] = QJsonArray{a.exposure, a.brightness, a.contrast, a.saturation, a.vibrance, a.temperature,
                                a.tint, a.highlights, a.shadows, a.hue, a.sharpen, a.vignette};
    }
    if (!c.effects.isEmpty()) {
        QJsonArray fx;
        for (const auto& e : c.effects) {
            QJsonArray p;
            for (double d : e.params) p.append(d);
            fx.append(QJsonObject{{"id", e.id}, {"on", e.on}, {"params", p}});
        }
        o["effects"] = fx;
    }
    if (c.transIn.valid()) o["transIn"] = QJsonObject{{"id", c.transIn.id}, {"dur", c.transIn.dur}};
    if (c.transOut.valid()) o["transOut"] = QJsonObject{{"id", c.transOut.id}, {"dur", c.transOut.dur}};
    if (c.kind == ClipKind::Title) {
        const TextStyle& t = c.text;
        o["text"] = QJsonObject{{"text", t.text}, {"font", t.font}, {"size", t.size}, {"bold", t.bold}, {"italic", t.italic},
                                {"underline", t.underline}, {"color", col(t.color)}, {"outline", col(t.outline)},
                                {"outlineW", t.outlineW}, {"shadow", t.shadow}, {"bg", col(t.bg)}, {"bgOpacity", t.bgOpacity},
                                {"align", t.align}, {"lineSpacing", t.lineSpacing}, {"letterSpacing", t.letterSpacing}};
    }
    if (c.kind == ClipKind::Shape || c.kind == ClipKind::Color)
        o["shape"] = QJsonObject{{"shape", c.shape.shape}, {"fill", col(c.shape.fill)}, {"stroke", col(c.shape.stroke)},
                                 {"strokeW", c.shape.strokeW}, {"w", c.shape.w}, {"h", c.shape.h}};
    if (!c.fromMedia()) { o["animIn"] = c.animIn; o["animOut"] = c.animOut; o["animDur"] = c.animDur; }
    return o;
}

Clip clipFromJson(const QJsonObject& o) {
    Clip c;
    c.id = o["id"].toInt();
    c.kind = ClipKind(qBound(0, o["kind"].toInt(), 5));
    c.mediaId = o["media"].toInt();
    c.name = o["name"].toString();
    c.start = std::max<qint64>(0, qint64(o["start"].toDouble()));
    c.dur = std::max<qint64>(1, qint64(o["dur"].toDouble()));
    c.in = o["in"].toDouble();
    c.speed = qBound(0.05, o["speed"].toDouble(1), 100.0);
    c.reverse = o["reverse"].toBool();
    c.freeze = o["freeze"].toBool();
    c.x = animFrom(o["x"], 0); c.y = animFrom(o["y"], 0); c.scale = animFrom(o["scale"], 1);
    c.rot = animFrom(o["rot"], 0); c.opacity = animFrom(o["opacity"], 1);
    c.flipH = o["flipH"].toBool(); c.flipV = o["flipV"].toBool();
    c.fit = o["fit"].toInt(); c.bgFill = o["bgFill"].toInt();
    c.bgColor = colFrom(o["bgColor"], Qt::black);
    c.blend = o["blend"].toString("normal");
    QJsonArray cr = o["crop"].toArray();
    if (cr.size() == 4) c.crop = {cr[0].toDouble(), cr[1].toDouble(), cr[2].toDouble(), cr[3].toDouble()};
    c.volume = animFrom(o["volume"], 1);
    c.muted = o["muted"].toBool();
    c.fadeIn = o["fadeIn"].toInt(); c.fadeOut = o["fadeOut"].toInt();
    c.pan = o["pan"].toDouble(); c.pitch = o["pitch"].toDouble();
    c.bass = o["bass"].toDouble(); c.treble = o["treble"].toDouble(); c.denoise = o["denoise"].toBool();
    if (o.contains("mask")) {
        QJsonObject m = o["mask"].toObject();
        c.mask = {m["type"].toInt(), m["x"].toDouble(), m["y"].toDouble(), m["w"].toDouble(0.6), m["h"].toDouble(0.6),
                  m["feather"].toDouble(0.05), m["rot"].toDouble(), m["invert"].toBool()};
    }
    if (o.contains("chroma")) {
        QJsonObject k = o["chroma"].toObject();
        c.chroma = {k["on"].toBool(), colFrom(k["color"], c.chroma.color), k["similarity"].toDouble(30),
                    k["smooth"].toDouble(12), k["spill"].toDouble(50)};
    }
    QJsonArray a = o["color"].toArray();
    double* f[] = {&c.color.exposure, &c.color.brightness, &c.color.contrast, &c.color.saturation, &c.color.vibrance,
                   &c.color.temperature, &c.color.tint, &c.color.highlights, &c.color.shadows, &c.color.hue,
                   &c.color.sharpen, &c.color.vignette};
    for (int i = 0; i < a.size() && i < 12; ++i) *f[i] = a[i].toDouble();
    for (const QJsonValue ev : o["effects"].toArray()) {
        Effect e;
        e.id = ev["id"].toString();
        e.on = ev["on"].toBool(true);
        for (const auto& p : ev["params"].toArray()) e.params.append(p.toDouble());
        c.effects.append(e);
    }
    c.transIn = {o["transIn"]["id"].toString(), o["transIn"]["dur"].toInt()};
    c.transOut = {o["transOut"]["id"].toString(), o["transOut"]["dur"].toInt()};
    if (o.contains("text")) {
        QJsonObject t = o["text"].toObject();
        TextStyle d;
        c.text = {t["text"].toString(), t["font"].toString(d.font), t["size"].toDouble(d.size), t["bold"].toBool(),
                  t["italic"].toBool(), t["underline"].toBool(), colFrom(t["color"], d.color), colFrom(t["outline"], d.outline),
                  t["outlineW"].toDouble(), t["shadow"].toBool(), colFrom(t["bg"], d.bg), t["bgOpacity"].toDouble(),
                  t["align"].toInt(1), t["lineSpacing"].toDouble(1), t["letterSpacing"].toDouble()};
    }
    if (o.contains("shape")) {
        QJsonObject s = o["shape"].toObject();
        c.shape = {s["shape"].toString("rect"), colFrom(s["fill"], c.shape.fill), colFrom(s["stroke"], Qt::white),
                   s["strokeW"].toDouble(), s["w"].toDouble(400), s["h"].toDouble(400)};
    }
    c.animIn = o["animIn"].toInt(); c.animOut = o["animOut"].toInt(); c.animDur = o["animDur"].toInt(15);
    return c;
}

QJsonObject Project::toJson(const QString& baseDir) const {
    QJsonArray jm, jt, jk;
    for (const auto& m : media) {
        QJsonObject o{{"id", m.id}, {"path", m.path}, {"name", m.name}, {"video", m.hasVideo}, {"audio", m.hasAudio},
                      {"image", m.isImage}, {"duration", m.duration}, {"width", m.width}, {"height", m.height},
                      {"fps", m.fps}, {"vcodec", m.videoCodec}, {"acodec", m.audioCodec}};
        // A second, relative path lets a project folder move together with its media.
        if (!baseDir.isEmpty()) o["rel"] = QDir(baseDir).relativeFilePath(m.path);
        jm.append(o);
    }
    for (const auto& t : tracks) {
        QJsonArray jc;
        for (const auto& c : t.clips) jc.append(clipToJson(c));
        jt.append(QJsonObject{{"id", t.id}, {"kind", int(t.kind)}, {"muted", t.muted}, {"hidden", t.hidden},
                              {"locked", t.locked}, {"volume", t.volume}, {"clips", jc}});
    }
    for (const auto& k : markers) jk.append(QJsonObject{{"frame", double(k.frame)}, {"name", k.name}});
    return {{"app", "ReelCraft"}, {"version", 1}, {"width", width}, {"height", height}, {"fpsNum", fpsNum},
            {"fpsDen", fpsDen}, {"nextId", nextId}, {"media", jm}, {"tracks", jt}, {"markers", jk}};
}

Project Project::fromJson(const QJsonObject& o, const QString& baseDir, QString* error) {
    if (o["app"].toString() != "ReelCraft") {
        if (error) *error = "This is not a ReelCraft project file.";
        return {};
    }
    if (o["version"].toInt() > 1) {
        if (error) *error = "This project was saved by a newer version of ReelCraft.";
        return {};
    }
    Project p;
    p.width = qBound(16, o["width"].toInt(1920), 8192);
    p.height = qBound(16, o["height"].toInt(1080), 8192);
    p.fpsNum = std::max(1, o["fpsNum"].toInt(30));
    p.fpsDen = std::max(1, o["fpsDen"].toInt(1));
    int maxId = 0;
    for (const QJsonValue v : o["media"].toArray()) {
        MediaItem m;
        m.id = v["id"].toInt(); m.path = v["path"].toString(); m.name = v["name"].toString();
        m.hasVideo = v["video"].toBool(); m.hasAudio = v["audio"].toBool(); m.isImage = v["image"].toBool();
        m.duration = v["duration"].toDouble(); m.width = v["width"].toInt(); m.height = v["height"].toInt();
        m.fps = v["fps"].toDouble(); m.videoCodec = v["vcodec"].toString(); m.audioCodec = v["acodec"].toString();
        if (!QFileInfo::exists(m.path) && !baseDir.isEmpty() && v["rel"].isString()) {
            QString alt = QDir::cleanPath(QDir(baseDir).absoluteFilePath(v["rel"].toString()));
            if (QFileInfo::exists(alt)) m.path = alt;
        }
        m.missing = !QFileInfo::exists(m.path);
        maxId = std::max(maxId, m.id);
        p.media.append(m);
    }
    for (const QJsonValue v : o["tracks"].toArray()) {
        Track t;
        t.id = v["id"].toInt(); t.kind = v["kind"].toInt() == 1 ? TrackKind::Audio : TrackKind::Video;
        t.muted = v["muted"].toBool(); t.hidden = v["hidden"].toBool(); t.locked = v["locked"].toBool();
        t.volume = v["volume"].toDouble(1);
        for (const QJsonValue cv : v["clips"].toArray()) {
            Clip c = clipFromJson(cv.toObject());
            maxId = std::max(maxId, c.id);
            t.clips.append(c);
        }
        std::stable_sort(t.clips.begin(), t.clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        // A damaged file must not break the "never overlapping" rule the editor relies on.
        for (int i = 1; i < t.clips.size(); ++i)
            t.clips[i].start = std::max(t.clips[i].start, t.clips[i - 1].end());
        maxId = std::max(maxId, t.id);
        p.tracks.append(t);
    }
    if (p.tracks.isEmpty()) p.tracks = createEmpty().tracks, maxId = std::max(maxId, 4);
    std::stable_sort(p.tracks.begin(), p.tracks.end(), [](const Track& a, const Track& b) { return a.kind < b.kind; });
    for (const QJsonValue v : o["markers"].toArray()) p.markers.append({qint64(v["frame"].toDouble()), v["name"].toString()});
    p.nextId = std::max(o["nextId"].toInt(1), maxId + 1);
    return p;
}

// ---------------------------------------------------------------- text
QString timecode(qint64 frame, double fps) {
    int base = std::max(1, int(std::lround(fps)));
    frame = std::max<qint64>(0, frame);
    qint64 s = frame / base;
    return QString("%1:%2:%3:%4").arg(s / 3600, 2, 10, QChar('0')).arg(s / 60 % 60, 2, 10, QChar('0'))
        .arg(s % 60, 2, 10, QChar('0')).arg(frame % base, 2, 10, QChar('0'));
}
QString durationText(double sec) {
    qint64 s = qint64(std::llround(std::max(0.0, sec)));
    return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                     : QString("%1:%2").arg(s / 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
}

}  // namespace rc
