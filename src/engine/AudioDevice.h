// Speakers and microphone through WASAPI (built into Windows).
#pragma once
#include <QString>
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

namespace rc {

// Plays 48 kHz stereo float pulled from a callback on its own thread.
class AudioOutput {
public:
    using Fill = std::function<void(float* out, int frames)>;
    ~AudioOutput() { stop(); }
    void start(Fill fill);
    void stop();                        // returns once the callback can no longer run
    // Seconds actually heard since start(). Runs on the system clock when there is no device.
    double position() const;

private:
    void run();
    double now() const;
    Fill m_fill;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    mutable std::mutex m_mx;
    double m_pos = 0, m_at = 0;         // position m_pos was true at time m_at
    bool m_running = false;
};

// Records the default microphone to a 16-bit WAV file.
class AudioRecorder {
public:
    ~AudioRecorder() { stop(); }
    void start(const QString& wavPath);
    // Finishes the file. False when nothing usable was captured; error() says why.
    bool stop();
    bool recording() const { return m_thread.joinable(); }
    bool failed() const { return m_failed; }
    float level() const { return m_level; }
    QString error() const { std::lock_guard l(m_mx); return m_error; }

private:
    void run(QString path);
    void fail(const QString& why);
    std::thread m_thread;
    std::atomic<bool> m_stop{false}, m_failed{false};
    std::atomic<float> m_level{0};
    std::atomic<qint64> m_frames{0};
    mutable std::mutex m_mx;
    QString m_error;
};

}  // namespace rc
