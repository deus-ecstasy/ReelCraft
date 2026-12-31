#include "engine/AudioMixer.h"
#include "engine/AudioReader.h"
#include "engine/Sfx.h"
#include "engine/VideoReader.h"
#include "testutil.h"
#include <QStandardPaths>
#include <random>

using namespace rc;

static int frameNo(VideoReader& r, double t, bool back = false) {
    auto f = r.frameAt(t, back);
    return f ? tu::readCounter(VideoReader::toImage(f.get(), r.rotation())) : -1;
}
static std::vector<float> mixAll(const Project& p, qint64 from, int n, int chunk = 1024) {
    AudioMixer m;
    std::vector<float> out(size_t(n) * 2);
    for (int i = 0; i < n; i += chunk) m.mix(p, from + i, std::min(chunk, n - i), out.data() + i * 2);
    return out;
}

class TestMedia : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(QFile::exists(tu::media() + "/ready3"));
    }
    void probing() {
        MediaItem m;
        QString e;
        QVERIFY(probeMedia(tu::media() + "/count30.mp4", &m, &e));
        QCOMPARE(QSize(m.width, m.height), QSize(640, 360));
        QVERIFY(m.hasVideo && m.hasAudio && !m.isImage);
        QVERIFY(std::abs(m.fps - 30) < 0.01 && std::abs(m.duration - 8) < 0.1);
        MediaItem r;
        QVERIFY(probeMedia(tu::media() + "/rotated.mp4", &r, &e));
        QCOMPARE(QSize(r.width, r.height), QSize(360, 640));
        QVERIFY(!probeMedia(tu::media() + "/nothing.mp4", &m, &e));
        QFile junk(tu::media() + "/junk.mp4");
        QVERIFY(junk.open(QIODevice::WriteOnly));
        junk.write(QByteArray(5000, 'x'));
        junk.close();
        QVERIFY(!probeMedia(junk.fileName(), &m, &e));
        QVERIFY(!e.isEmpty());
    }
    void frames_data() {
        QTest::addColumn<QString>("file");
        QTest::addColumn<double>("fps");
        QTest::newRow("mp4 30") << "count30.mp4" << 30.0;
        QTest::newRow("mp4 29.97") << "count2997.mp4" << 30000 / 1001.0;
        QTest::newRow("mkv 60") << "count60.mkv" << 60.0;
        QTest::newRow("webm 25") << "count25.webm" << 25.0;
    }
    void frames() {
        QFETCH(QString, file);
        QFETCH(double, fps);
        VideoReader r;
        QVERIFY(r.open(tu::media() + "/" + file));
        int n = std::min(200, int(8 * fps));
        for (int i = 0; i < n; ++i) QCOMPARE(frameNo(r, i / fps), i);                    // playing
        std::mt19937 rng(5);
        for (int k = 0; k < 40; ++k) { int i = int(rng() % n); QCOMPARE(frameNo(r, i / fps), i); }   // jumping about
        for (int i = n - 1; i >= n - 100; --i) QCOMPARE(frameNo(r, i / fps, true), i);   // backwards
        for (int i = 60; i > 40; --i) QCOMPARE(frameNo(r, i / fps), i);                  // stepping back
        QCOMPARE(frameNo(r, 41.5 / fps), 41);                                            // between two frames
        QCOMPARE(frameNo(r, 0), 0);
        int last = frameNo(r, 1000);
        QCOMPARE(last, (int(8 * fps + 1e-6) - 1) % 256);                           // past the end
    }
    void audioPositions_data() {
        QTest::addColumn<QString>("file");
        QTest::newRow("aac mp4") << "count30.mp4";
        QTest::newRow("opus mkv") << "count60.mkv";
        QTest::newRow("vbr mp3") << "beeps_vbr.mp3";
    }
    void audioPositions() {
        QFETCH(QString, file);
        AudioReader r;
        QVERIFY(r.open(tu::media() + "/" + file));
        std::vector<float> s(48000 * 2);
        for (int sec : {0, 3, 6, 2, 5, 1}) {                // each beep starts on the second
            r.read(sec * 48000 - 4800, 48000, s.data());
            qint64 at = tu::onset(s, 0);
            QVERIFY2(std::llabs(at - 4800) < 1500, qPrintable(QString("%1 s: beep at %2").arg(sec).arg(at)));
        }
        // Reading in odd pieces gives the same samples as reading at once.
        std::vector<float> a(20000 * 2), b(20000 * 2);
        r.read(100000, 20000, a.data());
        AudioReader r2;
        QVERIFY(r2.open(tu::media() + "/" + file));
        for (int i = 0; i < 20000;) { int k = std::min(777, 20000 - i); r2.read(100000 + i, k, b.data() + i * 2); i += k; }
        double worst = 0;
        for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, double(std::fabs(a[i] - b[i])));
        QVERIFY2(worst < 0.02, qPrintable(QString::number(worst)));
    }
    void mixing() {
        Project p = tu::project();
        int m = tu::addMedia(p, "tone.wav");
        int c = tu::addClip(p, m, 30, tu::firstAudioTrack(p));
        auto s = mixAll(p, 0, 48000 * 3);
        QCOMPARE(tu::rms(s, 0, 47000), 0.0);
        double full = tu::rms(s, 60000, 20000);
        QVERIFY(full > 0.05);
        QVERIFY(std::abs(tu::pitchOf(s, 60000, 48000) - 440) < 3);
        p.clip(c)->volume = Anim(0.5);
        QVERIFY(std::abs(tu::rms(mixAll(p, 0, 96000), 60000, 20000) / full - 0.5) < 0.02);
        p.clip(c)->volume = Anim(1);
        p.clip(c)->fadeIn = 30;
        s = mixAll(p, 0, 48000 * 3);
        QVERIFY(std::abs(tu::rms(s, 48000 + 24000 - 500, 1000) / full - 0.5) < 0.05);
        p.clip(c)->pan = 1;
        s = mixAll(p, 0, 48000 * 3);
        for (size_t i = 100000; i < 101000; ++i) QCOMPARE(s[i * 2], 0.f);
        p.tracks[tu::firstAudioTrack(p)].muted = true;
        QCOMPARE(tu::rms(mixAll(p, 0, 96000), 0, 96000), 0.0);
    }
    void speedKeepsPitch() {
        Project p = tu::project();
        int m = tu::addMedia(p, "tone.wav");
        int c = tu::addClip(p, m, 0, tu::firstAudioTrack(p));
        for (double v : {0.5, 2.0, 3.0}) {
            Project q = p;
            edit::setSpeed(q, c, v);
            auto s = mixAll(q, 0, 48000);
            double hz = tu::pitchOf(s, 12000, 30000);
            QVERIFY2(std::abs(hz - 440) < 9, qPrintable(QString("%1x: %2 Hz").arg(v).arg(hz)));
            QVERIFY(tu::rms(s, 12000, 30000) > 0.05);
        }
        p.clip(c)->pitch = 12;
        double hz = tu::pitchOf(mixAll(p, 0, 48000), 12000, 30000);
        QVERIFY2(std::abs(hz - 880) < 15, qPrintable(QString::number(hz)));
    }
    void speedKeepsSync() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        int c = tu::addClip(p, m);
        edit::setSpeed(p, c, 2);                            // beeps now come every half second
        auto s = mixAll(p, 0, 48000 * 3);
        for (int k = 1; k < 6; ++k) {
            qint64 at = tu::onset(s, size_t(k) * 24000 - 6000);
            QVERIFY2(std::llabs(at - k * 24000) < 2400, qPrintable(QString("beep %1 at %2").arg(k).arg(at)));
        }
        // The same from the middle, as when pressing play there.
        s = mixAll(p, 60000, 48000);
        QVERIFY(std::llabs(tu::onset(s, 0) - 12000) < 2400);
    }
    void reversedSound() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        int c = tu::addClip(p, m);
        edit::trimEnd(p, c, 60);                            // seconds 0-2: beeps at 0 and 1
        p.clip(c)->reverse = true;                          // now ending at 1.0 and 2.0
        auto s = mixAll(p, 0, 48000 * 2);
        QVERIFY(std::llabs(tu::onset(s, 0) - qint64(48000 * 0.9)) < 1500);
        QVERIFY(tu::rms(s, 50000, 30000) < 0.02);
        QVERIFY(std::llabs(tu::onset(s, 60000) - qint64(48000 * 1.9)) < 1500);
    }
    void crossfade() {
        Project p = tu::project();
        int m = tu::addMedia(p, "tone.wav"), t = tu::firstAudioTrack(p);
        int a = tu::addClip(p, m, 0, t);
        edit::trimEnd(p, a, 60);
        int b = tu::addClip(p, m, 60, t);
        edit::trimStart(p, b, 90);
        edit::moveClips(p, {b}, -30, 0, TrackKind::Audio);
        edit::setTransition(p, b, false, {"dissolve", 30});
        auto s = mixAll(p, 0, 48000 * 3);
        double level = tu::rms(s, 20000, 10000);
        QVERIFY(tu::rms(s, 48000 * 2 - 2000, 4000) > level * 0.3);
        QVERIFY(std::abs(tu::rms(s, 120000, 10000) / level - 1) < 0.05);
    }
    void toneControls() {
        Project p = tu::project();
        int m = tu::addMedia(p, "tone.mp3");
        int c = tu::addClip(p, m, 0, tu::firstAudioTrack(p));
        double base = tu::rms(mixAll(p, 0, 48000), 20000, 20000);
        p.clip(c)->treble = -20;
        double t = tu::rms(mixAll(p, 0, 48000), 20000, 20000);
        QVERIFY2(std::abs(t / base - 1) < 0.15, qPrintable(QString::number(t / base)));     // 440 Hz isn't treble
        p.clip(c)->treble = 0;
        p.clip(c)->bass = 18;
        Project low = tu::project();                        // 80 Hz is where the bass control works
        QVERIFY(tu::ff({"-f", "lavfi", "-i", "sine=80:d=2,volume=0.5", tu::media() + "/low.wav"}));
        int lc = tu::addClip(low, tu::addMedia(low, "low.wav"), 0, tu::firstAudioTrack(low));
        double lowBase = tu::rms(mixAll(low, 0, 48000), 20000, 20000);
        low.clip(lc)->bass = 12;
        double boost = tu::rms(mixAll(low, 0, 48000), 20000, 20000) / lowBase;
        QVERIFY2(boost > 2, qPrintable(QString::number(boost)));
        p.clip(c)->bass = 0;
        p.clip(c)->denoise = true;
        QVERIFY(tu::rms(mixAll(p, 0, 48000), 20000, 20000) > base * 0.3);
    }
    void soundEffects() {
        for (const auto& n : sfxNames()) {
            QString f = sfxFile(n);
            QVERIFY2(!f.isEmpty(), qPrintable(n));
            MediaItem m;
            QVERIFY2(probeMedia(f, &m, nullptr) && m.hasAudio && !m.hasVideo, qPrintable(n));
            AudioReader r;
            QVERIFY(r.open(f));
            std::vector<float> s(48000 * 2);
            r.read(0, 48000, s.data());
            QVERIFY2(tu::rms(s, 0, 48000) > 0.003, qPrintable(n));
        }
    }
};
QTEST_GUILESS_MAIN(TestMedia)
#include "test_media.moc"
