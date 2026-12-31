#include "engine/Thumbs.h"
#include "engine/AudioReader.h"
#include "engine/MediaProbe.h"
#include "engine/VideoReader.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

namespace rc {

Thumbs::Thumbs(QObject* parent) : QObject(parent) {
    m_threads.emplace_back([this] { work(false); });
    m_threads.emplace_back([this] { work(false); });
    m_threads.emplace_back([this] { work(true); });
}
Thumbs::~Thumbs() {
    { std::lock_guard l(m_mx); m_quit = true; }
    m_cv.notify_all();
    for (auto& t : m_threads) t.join();
}

void Thumbs::add(const Job& j, const QString& key) {
    if (m_asked.contains(key)) return;
    m_asked.insert(key);
    {
        std::lock_guard l(m_mx);
        auto& q = j.audio ? m_audio : m_video;
        q.push_back(j);
        if (!j.audio && q.size() > 300) {       // scrolled past long ago: forget, ask again if needed
            m_asked.remove(keyOf(q.front().path, q.front().t));
            q.erase(q.begin());
        }
    }
    m_cv.notify_all();
}
QImage Thumbs::frame(const MediaItem& m, double t) {
    if (!m.hasVideo || m.missing) return {};
    if (m.isImage) t = 0;
    QString key = keyOf(m.path, t);
    if (QImage* i = m_frames.object(key)) return *i;
    add({m.path, t, m.isImage, false}, key);
    return {};
}
std::shared_ptr<const Peaks> Thumbs::peaks(const MediaItem& m) {
    if (!m.hasAudio || m.missing) return nullptr;
    auto it = m_peaks.find(m.path);
    if (it != m_peaks.end()) return *it;
    add({m.path, 0, false, true}, m.path + "|audio");
    return nullptr;
}

static Peaks loadPeaks(const QString& path, const std::function<bool()>& quit) {
    QFileInfo fi(path);
    QByteArray id = QCryptographicHash::hash((path + QString::number(fi.size()) + fi.lastModified().toString(Qt::ISODateWithMs)).toUtf8(),
                                             QCryptographicHash::Sha1).toHex();
    QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/peaks";
    QFile f(dir + "/" + QString::fromLatin1(id));
    if (f.open(QIODevice::ReadOnly)) {
        QByteArray b = f.readAll();
        if (!b.isEmpty()) return Peaks(b.begin(), b.end());
    }
    f.close();
    Peaks out;
    AudioReader r;
    if (!r.open(path)) return out;
    const int step = kSampleRate / kPeaksPerSecond;
    std::vector<float> buf(size_t(kSampleRate) * 2);
    for (qint64 pos = 0; pos < qint64(kSampleRate) * 3600 * 24; pos += kSampleRate) {
        if (quit()) return {};
        r.read(pos, kSampleRate, buf.data());
        for (int i = 0; i < kPeaksPerSecond; ++i) {
            float m = 0;
            for (int k = 0; k < step * 2; ++k) m = std::max(m, std::fabs(buf[size_t(i * step * 2 + k)]));
            out.push_back(quint8(std::lround(std::min(1.f, m) * 255)));
        }
        if (r.atEnd()) break;       // the end of the file lay inside this second
    }
    QDir().mkpath(dir);
    if (f.open(QIODevice::WriteOnly)) f.write(reinterpret_cast<const char*>(out.data()), qint64(out.size()));
    return out;
}

void Thumbs::work(bool audio) {
    struct Open { QString path; std::unique_ptr<VideoReader> r; };
    std::vector<Open> readers;                  // most recent last
    for (;;) {
        Job j;
        {
            std::unique_lock l(m_mx);
            auto& q = audio ? m_audio : m_video;
            m_cv.wait(l, [&] { return m_quit || !q.empty(); });
            if (m_quit) return;
            j = q.back();
            q.pop_back();
        }
        QImage img;
        std::shared_ptr<const Peaks> pk;
        if (audio) {
            pk = std::make_shared<Peaks>(loadPeaks(j.path, [this] { std::lock_guard l(m_mx); return m_quit; }));
        } else if (j.image) {
            img = loadStill(j.path, 640);
        } else {
            auto it = std::find_if(readers.begin(), readers.end(), [&](const Open& o) { return o.path == j.path; });
            if (it == readers.end()) {
                auto r = std::make_unique<VideoReader>();
                if (!r->open(j.path, 2)) r.reset();
                if (readers.size() >= 2) readers.erase(readers.begin());
                readers.push_back({j.path, std::move(r)});
                it = readers.end() - 1;
            }
            if (it->r)
                if (auto f = it->r->frameAt(j.t)) img = VideoReader::toImage(f.get(), it->r->rotation(), kHeight * 2);
        }
        if (!img.isNull()) img = img.scaledToHeight(kHeight, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QMetaObject::invokeMethod(this, [this, j, img, pk] {
            if (j.audio) m_peaks[j.path] = pk;
            else {
                // An unreadable frame is cached as a tiny blank, so it isn't asked for forever.
                QImage store = img;
                if (store.isNull()) { store = QImage(1, 1, QImage::Format_ARGB32_Premultiplied); store.fill(Qt::transparent); }
                m_frames.insert(keyOf(j.path, j.t), new QImage(store));
                m_asked.remove(keyOf(j.path, j.t));
            }
            if (!m_notified) {                  // at most one repaint per event loop round
                m_notified = true;
                QMetaObject::invokeMethod(this, [this] { m_notified = false; emit updated(); }, Qt::QueuedConnection);
            }
        }, Qt::QueuedConnection);
    }
}

}  // namespace rc
