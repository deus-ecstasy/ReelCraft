// The project data model: plain value types, cheap to copy (Qt containers are copy-on-write), so
// an undo step is a copy of the project and worker threads read their own snapshot.
#pragma once
#include <QColor>
#include <QJsonObject>
#include <QMap>
#include <QSizeF>
#include <QString>
#include <QVector>
#include <memory>

namespace rc {

constexpr int kSampleRate = 48000;

enum class ClipKind { Video, Image, Audio, Title, Shape, Color };
enum class TrackKind { Video, Audio };

// ---- animation
enum class Ease { Linear, Smooth, Hold };
struct Keyframe {
    qint64 frame = 0;   // relative to the clip's start
    double value = 0;
    Ease ease = Ease::Smooth;
    bool operator==(const Keyframe&) const = default;
};
struct Anim {
    double base = 0;
    QVector<Keyframe> keys;  // sorted by frame; empty = constant `base`
    Anim(double b = 0) : base(b) {}
    double at(double frame) const;
    bool animated() const { return !keys.isEmpty(); }
    int keyAt(qint64 frame) const;          // index or -1
    void setKey(qint64 frame, double value);
    // What dragging a slider means: a keyframe here if the property is animated, else the constant.
    void set(qint64 frame, double value) { if (animated()) setKey(frame, value); else base = value; }
    void removeKey(qint64 frame);
    void shift(qint64 delta);               // move every key (clip was trimmed on the left)
    bool operator==(const Anim&) const = default;
};

// ---- per-clip looks
struct TextStyle {
    QString text = "Your text here";
    QString font = "Segoe UI";
    double size = 90;                       // px on a 1080-high canvas
    bool bold = true, italic = false, underline = false;
    QColor color = Qt::white;
    QColor outline = Qt::black;
    double outlineW = 0;
    bool shadow = true;
    QColor bg = QColor(0, 0, 0);
    double bgOpacity = 0;                   // 0..1
    int align = 1;                          // 0 left, 1 centre, 2 right
    double lineSpacing = 1.0;
    double letterSpacing = 0;               // px on a 1080-high canvas
    bool operator==(const TextStyle&) const = default;
};
struct ShapeStyle {
    QString shape = "rect";
    QColor fill = QColor("#ff7a45");
    QColor stroke = Qt::white;
    double strokeW = 0;
    double w = 400, h = 400;                // px on a 1080-high canvas
    bool operator==(const ShapeStyle&) const = default;
};
struct ColorAdj {                           // all -100..100, 0 = untouched
    double exposure = 0, brightness = 0, contrast = 0, saturation = 0, vibrance = 0;
    double temperature = 0, tint = 0, highlights = 0, shadows = 0, hue = 0, sharpen = 0, vignette = 0;
    bool operator==(const ColorAdj&) const = default;
    bool isDefault() const { return *this == ColorAdj(); }
};
struct Effect {
    QString id;                             // key in Catalog
    QVector<double> params;
    bool on = true;
    bool operator==(const Effect&) const = default;
};
struct Crop {
    double l = 0, t = 0, r = 0, b = 0;      // fraction removed from each side
    bool operator==(const Crop&) const = default;
};
struct Mask {
    int type = 0;                           // 0 none, 1 rectangle, 2 ellipse, 3 linear
    double x = 0, y = 0, w = 0.6, h = 0.6, feather = 0.05, rot = 0;
    bool invert = false;
    bool operator==(const Mask&) const = default;
};
struct ChromaKey {
    bool on = false;
    QColor color = QColor(0, 200, 60);
    double similarity = 30, smooth = 12, spill = 50;  // 0..100
    bool operator==(const ChromaKey&) const = default;
};
struct Transition {
    QString id;                             // empty = none
    int dur = 0;                            // frames
    bool valid() const { return !id.isEmpty() && dur > 0; }
    bool operator==(const Transition&) const = default;
};

struct Clip {
    int id = 0;
    ClipKind kind = ClipKind::Video;
    int mediaId = 0;
    QString name;

    // time: [start, start+dur) on the timeline, in project frames; `in` is seconds into the source
    qint64 start = 0, dur = 0;
    double in = 0;
    double speed = 1;
    bool reverse = false;
    bool freeze = false;                    // hold the frame at `in`

    // picture
    Anim x{0}, y{0};                        // centre offset, fraction of canvas width / height
    Anim scale{1}, rot{0}, opacity{1};
    bool flipH = false, flipV = false;
    int fit = 0;                            // 0 fit, 1 fill (crop to cover), 2 stretch
    int bgFill = 0;                         // 0 none, 1 blurred copy, 2 colour
    QColor bgColor = Qt::black;
    QString blend = "normal";
    Crop crop;
    Mask mask;
    ChromaKey chroma;
    ColorAdj color;
    QVector<Effect> effects;
    Transition transIn, transOut;           // transIn sits on the cut when the previous clip touches

    // sound
    Anim volume{1};                         // linear gain
    bool muted = false;
    int fadeIn = 0, fadeOut = 0;            // frames
    double pan = 0;                         // -1..1
    double pitch = 0;                       // semitones
    double bass = 0, treble = 0;            // dB
    bool denoise = false;

    // generated content
    TextStyle text;
    ShapeStyle shape;
    int animIn = 0, animOut = 0;            // title animation, see TextRenderer.h
    int animDur = 15;                       // frames

    qint64 end() const { return start + dur; }
    bool visual() const { return kind != ClipKind::Audio; }
    bool fromMedia() const { return kind == ClipKind::Video || kind == ClipKind::Image || kind == ClipKind::Audio; }
    bool timed() const { return (kind == ClipKind::Video || kind == ClipKind::Audio) && !freeze; }
    // Source time (seconds) shown at a clip-relative frame. Works outside [0,dur) too, for the
    // spare material that transitions use.
    double sourceTime(double localFrame, double fps) const;
    bool operator==(const Clip&) const = default;
};

struct MediaItem {
    int id = 0;
    QString path, name;
    bool hasVideo = false, hasAudio = false, isImage = false;
    double duration = 0;                    // seconds; 0 for stills
    int width = 0, height = 0;              // as displayed (after rotation and pixel aspect)
    double fps = 0;
    QString videoCodec, audioCodec;
    bool missing = false;
    bool operator==(const MediaItem&) const = default;
};

struct Track {
    int id = 0;
    TrackKind kind = TrackKind::Video;
    bool muted = false, hidden = false, locked = false;
    double volume = 1;
    QVector<Clip> clips;                    // sorted by start, never overlapping
    bool operator==(const Track&) const = default;
};

struct Marker {
    qint64 frame = 0;
    QString name;
    bool operator==(const Marker&) const = default;
};

struct Project {
    int width = 1920, height = 1080;
    int fpsNum = 30, fpsDen = 1;
    QVector<MediaItem> media;
    QVector<Track> tracks;                  // video tracks bottom to top, then audio tracks
    QVector<Marker> markers;
    int nextId = 1;

    double fps() const { return double(fpsNum) / fpsDen; }
    int newId() { return nextId++; }
    qint64 duration() const;                // frames
    qint64 toFrames(double seconds) const;
    double toSeconds(qint64 frames) const { return double(frames) * fpsDen / fpsNum; }
    qint64 toSamples(qint64 frames) const;  // audio sample at which a frame starts
    const MediaItem* mediaById(int id) const;
    const Clip* clip(int id) const;
    Clip* clip(int id);
    int trackOf(int clipId) const;          // index or -1
    // The neighbours a transition joins: clips that touch this one exactly.
    const Clip* previousTouching(const Track& t, const Clip& c) const;
    const Clip* nextTouching(const Track& t, const Clip& c) const;

    static Project createEmpty();
    QJsonObject toJson(const QString& baseDir = {}) const;
    static Project fromJson(const QJsonObject& o, const QString& baseDir, QString* error);
    bool operator==(const Project&) const = default;
};
using ProjectPtr = std::shared_ptr<const Project>;

QJsonObject clipToJson(const Clip& c);
Clip clipFromJson(const QJsonObject& o);

QString timecode(qint64 frame, double fps);
QString durationText(double seconds);

}  // namespace rc
