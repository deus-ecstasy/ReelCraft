// Thumbnails and waveforms, made in the background and cached.
#pragma once
#include "core/Model.h"
#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rc {

using Peaks = std::vector<quint8>;              // loudest sample of every 10 ms, 0..255
constexpr int kPeaksPerSecond = 100;

class Thumbs : public QObject {
    Q_OBJECT
public:
    explicit Thumbs(QObject* parent = nullptr);
    ~Thumbs() override;
    // The cached picture, or null after asking for it; updated() fires when more arrive.
    QImage frame(const MediaItem& m, double seconds);
    std::shared_ptr<const Peaks> peaks(const MediaItem& m);
    static constexpr int kHeight = 90;

signals:
    void updated();

private:
    struct Job { QString path; double t = 0; bool image = false, audio = false; };
    void work(bool audio);
    void add(const Job& j, const QString& key);
    static QString keyOf(const QString& path, double t) { return path + "|" + QString::number(qint64(t * 1000)); }
    QCache<QString, QImage> m_frames{4000};
    QHash<QString, std::shared_ptr<const Peaks>> m_peaks;
    QSet<QString> m_asked;
    std::mutex m_mx;
    std::condition_variable m_cv;
    std::vector<Job> m_video, m_audio;          // taken from the back: newest request first
    bool m_quit = false, m_notified = false;
    std::vector<std::thread> m_threads;
};

}  // namespace rc
