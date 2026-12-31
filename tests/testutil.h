// Test footage whose content says exactly which frame and which moment it is, so that decoding,
// playback and export can be checked frame by frame and sample by sample.
#pragma once
#include "core/Edit.h"
#include "core/Model.h"
#include "engine/MediaProbe.h"
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLockFile>
#include <QProcess>
#include <QtTest>
#include <cmath>
#include <vector>
extern "C" {
#include <libavutil/log.h>
}

namespace tu {

inline QString ffmpegDir() { return qEnvironmentVariable("RC_FFMPEG"); }
inline bool ff(const QStringList& args) {
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(ffmpegDir() + "/ffmpeg.exe", QStringList{"-hide_banner", "-loglevel", "error", "-y"} + args);
    p.waitForFinished(60000);
    if (p.exitCode() != 0 || p.error() == QProcess::FailedToStart) qWarning() << "ffmpeg failed" << args << p.readAll() << p.errorString();
    return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

// The frame number as 8 vertical stripes: stripe k is white when bit k is set.
inline const char* counter() { return "format=yuv420p,geq=lum='if(bitand(N,pow(2,floor(X*8/W))),235,16)':cb=128:cr=128"; }
// A 1 kHz beep in the first tenth of every second.
inline const char* beeps() { return "aevalsrc='0.5*sin(2*PI*1000*t)*lt(mod(t,1),0.1)|0.5*sin(2*PI*1000*t)*lt(mod(t,1),0.1)':s=48000"; }

// Folder with the shared footage; made once, by whichever test program gets there first.
inline QString media() {
    static QString dir = [] {
        av_log_set_level(AV_LOG_FATAL);
        QString d = QCoreApplication::applicationDirPath() + "/testmedia";
        QDir().mkpath(d);
        QLockFile lock(d + "/lock");
        lock.tryLock(60000);
        if (QFile::exists(d + "/ready3")) return d;
        auto counterClip = [&](const QString& name, const QString& rate, const QStringList& codec) {
            return ff(QStringList{"-f", "lavfi", "-i", "color=black:s=640x360:r=" + rate + ":d=8," + counter(), "-f", "lavfi", "-i", QString(beeps()) + ":d=8"} + codec + QStringList{"-shortest", d + "/" + name});
        };
        const QStringList h264{"-c:v", "libx264", "-g", "60", "-bf", "3", "-crf", "14", "-c:a", "aac"};
        bool ok = counterClip("count30.mp4", "30", h264) && counterClip("count2997.mp4", "30000/1001", h264) &&
                  counterClip("count60.mkv", "60", {"-c:v", "libx264", "-g", "250", "-crf", "14", "-c:a", "libopus"}) &&
                  counterClip("count25.webm", "25", {"-c:v", "libvpx-vp9", "-deadline", "realtime", "-cpu-used", "8", "-crf", "20", "-b:v", "0", "-c:a", "libopus"}) &&
                  ff({"-display_rotation:v:0", "-90", "-i", d + "/count30.mp4", "-c", "copy", d + "/rotated.mp4"}) &&
                  ff({"-f", "lavfi", "-i", "sine=440:r=44100:d=5", "-c:a", "pcm_s16le", d + "/tone.wav"}) &&
                  ff({"-i", d + "/tone.wav", "-c:a", "libmp3lame", "-b:a", "192k", d + "/tone.mp3"}) &&
                  ff({"-f", "lavfi", "-i", QString(beeps()) + ":d=30", "-c:a", "libmp3lame", "-q:a", "4", d + "/beeps_vbr.mp3"}) &&
                  // Bars with exact colours, tagged BT.709.
                  ff({"-f", "lavfi", "-i", "color=0xC83C28:s=1280x720:r=30:d=2,drawbox=x=640:y=0:w=640:h=720:color=0x2850C8:t=fill,scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
                      "-c:v", "libx264", "-crf", "10", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-color_range", "tv", d + "/colour.mp4"});
        if (ok) { QFile f(d + "/ready3"); if (f.open(QIODevice::WriteOnly)) f.write("ok"); }
        return d;
    }();
    return dir;
}

inline int readCounter(const QImage& img, QRectF area = {}) {
    if (area.isNull()) area = QRectF(0, 0, img.width(), img.height());
    int n = 0;
    for (int k = 0; k < 8; ++k) {
        QColor c = img.pixelColor(int(area.x() + area.width() * (k + 0.5) / 8), int(area.center().y()));
        if (qGray(c.rgb()) > 127) n |= 1 << k;
    }
    return n;
}

inline rc::Project project(int w = 640, int h = 360, int num = 30, int den = 1) {
    rc::Project p = rc::Project::createEmpty();
    p.width = w; p.height = h; p.fpsNum = num; p.fpsDen = den;
    return p;
}
inline int addMedia(rc::Project& p, const QString& file) {
    rc::MediaItem m;
    QString e;
    if (!rc::probeMedia(file.contains(':') ? file : media() + "/" + file, &m, &e)) { qWarning() << file << e; return 0; }
    m.id = p.newId();
    p.media.append(m);
    return m.id;
}
// Puts a whole media item on a track; returns the clip id.
inline int addClip(rc::Project& p, int mediaId, qint64 start = 0, int track = 0) {
    rc::Clip c = rc::edit::clipForMedia(p, *p.mediaById(mediaId));
    c.start = start;
    return rc::edit::insertClip(p, track, c);
}
inline int firstAudioTrack(const rc::Project& p) { return rc::edit::tracksOfKind(p, rc::TrackKind::Audio).first(); }

inline double rms(const std::vector<float>& s, size_t from, size_t n) {   // stereo frames
    double a = 0;
    for (size_t i = from * 2; i < (from + n) * 2 && i < s.size(); ++i) a += double(s[i]) * s[i];
    return std::sqrt(a / double(n * 2));
}
// First stereo frame at or after `from` louder than the threshold, or -1.
inline qint64 onset(const std::vector<float>& s, size_t from, float level = 0.1f) {
    for (size_t i = from; i < s.size() / 2; ++i) if (std::fabs(s[i * 2]) > level) return qint64(i);
    return -1;
}
// Pitch of a clean tone, from its zero crossings.
inline double pitchOf(const std::vector<float>& s, size_t from, size_t n) {
    int crossings = 0;
    for (size_t i = from + 1; i < from + n; ++i) if (s[(i - 1) * 2] < 0 && s[i * 2] >= 0) ++crossings;
    return crossings * 48000.0 / double(n);
}
inline int diff(QColor a, QColor b) { return std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()), std::abs(a.blue() - b.blue())}); }

}  // namespace tu
