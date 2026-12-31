// Preview playback: a render thread for pictures, an audio thread for sound; sound is the clock.
#pragma once
#include "core/Model.h"
#include "engine/AudioDevice.h"
#include "engine/AudioMixer.h"
#include <QImage>
#include <QObject>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

class QOffscreenSurface;

namespace rc {

class Player : public QObject {
    Q_OBJECT
public:
    explicit Player(QObject* parent = nullptr);
    ~Player() override;

    void setProject(ProjectPtr p);
    void seek(qint64 frame);
    void play();
    void pause();
    void toggle() { m_playing ? pause() : play(); }
    bool playing() const { return m_playing; }
    qint64 position() const { return m_pos; }
    void setQuality(double factor);         // 1 = project size, 0.5 = half, ...
    double quality() const { return m_quality; }
    void setVolume(double v) { m_volume = float(v); }
    float level(int channel) const { return m_level[channel ? 1 : 0]; }
    // Full-size picture of a frame, delivered on the UI thread.
    void grab(qint64 frame, std::function<void(QImage)> done);
    // While something heavy (an export) runs, the preview keeps still.
    void setSuspended(bool s);

signals:
    void frameReady(const QImage& image, qint64 frame);
    void positionChanged(qint64 frame);
    void playingChanged(bool playing);
    void failed(const QString& message);

private:
    void loop();
    void startAudio(qint64 frame);
    void deliver(QImage img, qint64 frame, bool ended);
    qint64 clockFrame(const Project& p) const;

    std::shared_ptr<QOffscreenSurface> m_surface;
    std::thread m_thread;
    mutable std::mutex m_mx;
    std::condition_variable m_cv;
    // guarded by m_mx
    ProjectPtr m_project;
    qint64 m_want = 0;
    bool m_dirty = true, m_quit = false, m_run = false, m_suspended = false;
    double m_renderQuality = 0.5;
    qint64 m_startFrame = 0;
    struct Grab { qint64 frame; std::function<void(QImage)> done; };
    QVector<Grab> m_grabs;
    QImage m_box;                           // newest picture not yet picked up by the UI
    qint64 m_boxFrame = 0;
    bool m_boxPending = false, m_boxEnded = false;

    AudioOutput m_out;
    AudioMixer m_mixer;                     // audio thread only
    qint64 m_audioPos = 0;                  // audio thread only (set before it starts)
    std::atomic<float> m_volume{1}, m_level[2] = {0, 0};

    // UI thread
    bool m_playing = false;
    qint64 m_pos = 0;
    double m_quality = 0.5;
};

}  // namespace rc
