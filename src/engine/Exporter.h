// Renders the timeline to a file on background threads.
#pragma once
#include "core/Model.h"
#include <QObject>
#include <atomic>
#include <thread>

class QOffscreenSurface;

namespace rc {

struct ExportSettings {
    enum Format { MP4_H264, MP4_HEVC, MOV_PRORES, WEBM_VP9, GIF, MP3, WAV, FormatCount };
    QString path;
    Format format = MP4_H264;
    int width = 1920, height = 1080;
    int fpsNum = 30, fpsDen = 1;
    int quality = 1;                // 0 smaller file, 1 recommended, 2 best
    int bitrateKbps = 0;            // > 0: use this instead of the quality level
    int audioKbps = 192;
    bool hardware = true;           // graphics card encoder when there is one
    qint64 from = 0, to = -1;       // timeline frames; to < 0 = until the end

    static QString formatName(Format f);
    static QString extension(Format f);
    static bool hasVideo(Format f) { return f < MP3; }
    static bool hasAudio(Format f) { return f != GIF; }
};
// Rough size of the finished file, for the dialog.
double estimateBytes(const Project& p, const ExportSettings& s);
// The graphics card encoder that works on this PC for a format, or empty. Slow the first time.
QString hardwareEncoder(ExportSettings::Format f);

class Exporter : public QObject {
    Q_OBJECT
public:
    explicit Exporter(QObject* parent = nullptr);
    ~Exporter() override;
    void start(ProjectPtr p, const ExportSettings& s);
    void cancel() { m_cancel = true; }
    bool running() const { return m_running; }

signals:
    void progress(double fraction, double framesPerSecond, double secondsLeft);
    void finished(bool ok, const QString& message);     // message: error, or the encoder used

private:
    QString run(const Project& p, const ExportSettings& s, QString* encoder);   // empty = fine
    std::shared_ptr<QOffscreenSurface> m_surface;
    std::thread m_thread;
    std::atomic<bool> m_cancel{false}, m_running{false};
};

}  // namespace rc
