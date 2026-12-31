#include "engine/Player.h"
#include "engine/Compositor.h"
#include <algorithm>
#include <cmath>
#include <windows.h>
#include <mmsystem.h>

namespace rc {

Player::Player(QObject* parent) : QObject(parent), m_project(std::make_shared<Project>(Project::createEmpty())) {
    timeBeginPeriod(1);     // 1 ms sleeps, for even frame pacing
    m_surface = Compositor::createSurface();
    m_thread = std::thread([this] { loop(); });
}
Player::~Player() {
    m_out.stop();
    { std::lock_guard l(m_mx); m_quit = true; }
    m_cv.notify_all();
    m_thread.join();
    timeEndPeriod(1);
}

void Player::setProject(ProjectPtr p) {
    { std::lock_guard l(m_mx); m_project = std::move(p); m_dirty = true; }
    m_cv.notify_all();
}
void Player::setQuality(double q) {
    m_quality = q;
    { std::lock_guard l(m_mx); m_renderQuality = q; m_dirty = true; }
    m_cv.notify_all();
}
void Player::setSuspended(bool s) {
    if (s) pause();
    { std::lock_guard l(m_mx); m_suspended = s; m_dirty = true; }
    m_cv.notify_all();
}
void Player::seek(qint64 frame) {
    frame = std::max<qint64>(0, frame);
    bool resume = m_playing;
    if (resume) m_out.stop();
    { std::lock_guard l(m_mx); m_want = m_startFrame = frame; m_dirty = true; }
    if (resume) startAudio(frame);
    m_cv.notify_all();
    if (frame != m_pos) {
        m_pos = frame;
        emit positionChanged(frame);
    }
}
void Player::startAudio(qint64 frame) {
    { std::lock_guard l(m_mx); m_audioPos = m_project->toSamples(frame); m_startFrame = frame; }
    m_out.start([this](float* out, int n) {
        ProjectPtr p;
        { std::lock_guard l(m_mx); p = m_project; }
        m_mixer.mix(*p, m_audioPos, n, out);
        m_audioPos += n;
        float v = m_volume, peak[2] = {0, 0};
        for (int i = 0; i < n * 2; ++i) {
            peak[i & 1] = std::max(peak[i & 1], std::fabs(out[i]));
            out[i] *= v;
        }
        m_level[0] = peak[0];
        m_level[1] = peak[1];
    });
}
void Player::play() {
    if (m_playing) return;
    qint64 end;
    { std::lock_guard l(m_mx); if (m_suspended) return; end = m_project->duration(); }
    if (end <= 0) return;
    if (m_pos >= end - 1) {
        m_pos = 0;
        emit positionChanged(0);
    }
    m_playing = true;
    startAudio(m_pos);
    { std::lock_guard l(m_mx); m_want = m_pos; m_run = true; m_dirty = true; }
    m_cv.notify_all();
    emit playingChanged(true);
}
void Player::pause() {
    if (!m_playing) return;
    m_playing = false;
    m_out.stop();
    m_level[0] = m_level[1] = 0;
    { std::lock_guard l(m_mx); m_run = false; m_want = m_pos; m_dirty = true; }
    m_cv.notify_all();
    emit playingChanged(false);
}
void Player::grab(qint64 frame, std::function<void(QImage)> done) {
    { std::lock_guard l(m_mx); m_grabs.append({frame, std::move(done)}); }
    m_cv.notify_all();
}

qint64 Player::clockFrame(const Project& p) const {
    return m_startFrame + qint64(std::floor(m_out.position() * p.fps() + 1e-6));
}

void Player::deliver(QImage img, qint64 frame, bool ended) {
    {
        std::lock_guard l(m_mx);
        m_box = std::move(img);
        m_boxFrame = frame;
        m_boxEnded = m_boxEnded || ended;
        if (m_boxPending) return;           // the UI hasn't picked up the last one: it gets this instead
        m_boxPending = true;
    }
    QMetaObject::invokeMethod(this, [this] {
        QImage i;
        qint64 f;
        bool end;
        {
            std::lock_guard l(m_mx);
            i = std::move(m_box);
            m_box = {};
            f = m_boxFrame;
            end = m_boxEnded;
            m_boxPending = m_boxEnded = false;
        }
        if (m_playing && f != m_pos) {
            m_pos = f;
            emit positionChanged(f);
        }
        if (!i.isNull()) emit frameReady(i, f);
        if (end && m_playing) pause();
    }, Qt::QueuedConnection);
}

void Player::loop() {
    Compositor comp;
    QString err;
    if (!comp.init(m_surface, &err)) {
        QMetaObject::invokeMethod(this, [this, err] { emit failed(err); }, Qt::QueuedConnection);
        return;
    }
    qint64 last = -1;
    for (;;) {
        ProjectPtr p;
        qint64 frame = 0;
        double q = 1;
        bool running = false, ended = false;
        QVector<Grab> grabs;
        {
            std::unique_lock l(m_mx);
            if (!m_run) m_cv.wait(l, [&] { return m_quit || m_run || (!m_suspended && m_dirty) || !m_grabs.isEmpty(); });
            if (m_quit) return;
            p = m_project;
            q = m_renderQuality;
            grabs.swap(m_grabs);
            running = m_run;
            if (running) {
                frame = clockFrame(*p);
                qint64 end = p->duration();
                if (frame >= end) { frame = std::max<qint64>(0, end - 1); ended = true; }
                if (frame == last && !m_dirty && !ended && grabs.isEmpty()) {
                    m_cv.wait_for(l, std::chrono::milliseconds(1));
                    continue;
                }
            } else {
                frame = m_want;
            }
            if (!m_suspended) m_dirty = false;
            else if (grabs.isEmpty()) continue;
        }
        for (auto& g : grabs) {
            QImage img = comp.render(*p, g.frame, QSize(p->width, p->height));
            auto done = g.done;
            QMetaObject::invokeMethod(this, [done, img] { done(img); }, Qt::QueuedConnection);
        }
        Compositor::Options o;
        o.prewarm = running;
        QSize size(std::max(16, int(std::lround(p->width * q))), std::max(16, int(std::lround(p->height * q))));
        QImage img = comp.render(*p, frame, size, o);
        last = frame;
        deliver(img, frame, ended);
        if (ended) {        // wait for the UI thread to stop playback
            std::unique_lock l(m_mx);
            m_cv.wait_for(l, std::chrono::milliseconds(50), [&] { return m_quit || !m_run; });
        }
    }
}

}  // namespace rc
