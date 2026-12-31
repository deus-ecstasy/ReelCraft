#include "engine/AudioReader.h"
#include "engine/Catalog.h"
#include "engine/Exporter.h"
#include "engine/VideoReader.h"
#include "testutil.h"
#include <QSignalSpy>
#include <QTemporaryDir>

using namespace rc;

class TestExport : public QObject {
    Q_OBJECT
    QTemporaryDir dir;

    // Frames 30..149 of the counter clip starting at timeline frame 15, plus the matching beeps.
    Project sample() {
        Project p = tu::project();
        int m = tu::addMedia(p, "count30.mp4");
        int id = tu::addClip(p, m);
        edit::trimEnd(p, id, 150);
        edit::trimStart(p, id, 30);
        edit::moveClips(p, {id}, -15, 0, TrackKind::Video);
        return p;
    }
    QString run(const Project& p, ExportSettings s, bool* ok) {
        Exporter e;
        QSignalSpy done(&e, &Exporter::finished);
        e.start(std::make_shared<Project>(p), s);
        if (done.isEmpty()) done.wait(60000);
        if (done.isEmpty()) { *ok = false; return "timed out"; }
        *ok = done[0][0].toBool();
        return done[0][1].toString();
    }

private slots:
    void initTestCase() { QVERIFY(QFile::exists(tu::media() + "/ready3")); }

    void video_data() {
        QTest::addColumn<int>("format");
        QTest::addColumn<bool>("gpu");
        QTest::addColumn<int>("quality");
        QTest::newRow("h264 cpu") << int(ExportSettings::MP4_H264) << false << 1;
        QTest::newRow("h264 gpu") << int(ExportSettings::MP4_H264) << true << 1;
        QTest::newRow("h264 best") << int(ExportSettings::MP4_H264) << true << 2;
        QTest::newRow("hevc cpu") << int(ExportSettings::MP4_HEVC) << false << 0;
        QTest::newRow("hevc gpu") << int(ExportSettings::MP4_HEVC) << true << 1;
        QTest::newRow("prores") << int(ExportSettings::MOV_PRORES) << false << 1;
        QTest::newRow("vp9") << int(ExportSettings::WEBM_VP9) << false << 1;
    }
    void video() {
        QFETCH(int, format);
        QFETCH(bool, gpu);
        QFETCH(int, quality);
        Project p = sample();
        ExportSettings s;
        s.format = ExportSettings::Format(format);
        s.width = 640; s.height = 360;
        s.hardware = gpu;
        s.quality = quality;
        s.path = dir.path() + QString("/v%1%2%3.").arg(format).arg(gpu).arg(quality) + ExportSettings::extension(s.format);
        bool ok = false;
        QString msg = run(p, s, &ok);
        QVERIFY2(ok, qPrintable(msg));
        qInfo() << "encoder" << msg << QFileInfo(s.path).size() / 1000 << "kB";
        QVERIFY(!QFile::exists(s.path + ".part"));

        MediaItem m;
        QString e;
        QVERIFY2(probeMedia(s.path, &m, &e), qPrintable(e));
        QCOMPARE(QSize(m.width, m.height), QSize(640, 360));
        QVERIFY2(std::abs(m.duration - 4.5) < 0.07, qPrintable(QString::number(m.duration)));
        QVERIFY(std::abs(m.fps - 30) < 0.01 && m.hasAudio);
        VideoReader v;
        QVERIFY(v.open(s.path));
        for (int f = 0; f < 135; ++f) {
            auto fr = v.frameAt(f / 30.0);
            QVERIFY(fr);
            QCOMPARE(tu::readCounter(VideoReader::toImage(fr.get(), 0)), f < 15 ? 0 : f + 15);
        }
        // Footage second n shows at n - 0.5 s, and that's where its beep has to be.
        AudioReader a;
        QVERIFY(a.open(s.path));
        std::vector<float> pcm(size_t(48000 * 4.5) * 2);
        a.read(0, int(pcm.size() / 2), pcm.data());
        for (int k = 0; k < 4; ++k) {
            qint64 want = 24000 + k * 48000, at = tu::onset(pcm, size_t(want - 9600));
            QVERIFY2(std::llabs(at - want) < 1500, qPrintable(QString("beep %1 is %2 ms off").arg(k).arg((at - want) / 48.0)));
        }
    }
    void otherRateAndSize() {
        Project p = sample();
        ExportSettings s;
        s.width = 1280; s.height = 720; s.fpsNum = 60; s.hardware = false;
        s.path = dir.path() + "/up.mp4";
        bool ok = false;
        QString msg = run(p, s, &ok);
        QVERIFY2(ok, qPrintable(msg));
        VideoReader v;
        QVERIFY(v.open(s.path));
        for (int f = 30; f < 260; f += 7) QCOMPARE(tu::readCounter(VideoReader::toImage(v.frameAt(f / 60.0).get(), 0)), f / 2 + 15);
        s.fpsNum = 24000; s.fpsDen = 1001;
        s.path = dir.path() + "/film.mp4";
        msg = run(p, s, &ok);
        QVERIFY2(ok, qPrintable(msg));
        MediaItem m;
        QVERIFY(probeMedia(s.path, &m, nullptr));
        QVERIFY(std::abs(m.fps - 23.976) < 0.01 && std::abs(m.duration - 4.5) < 0.1);
    }
    void coloursSurvive() {
        Project p = tu::project(1280, 720);
        tu::addClip(p, tu::addMedia(p, "colour.mp4"));
        ExportSettings s;
        s.width = 1280; s.height = 720; s.quality = 2; s.to = 20;
        for (bool gpu : {false, true}) {
            s.hardware = gpu;
            s.path = dir.path() + "/colour.mp4";
            bool ok = false;
            QString msg = run(p, s, &ok);
            QVERIFY2(ok, qPrintable(msg));
            VideoReader v;
            QVERIFY(v.open(s.path));
            QImage i = VideoReader::toImage(v.frameAt(0.3).get(), 0);
            QVERIFY2(tu::diff(i.pixelColor(200, 300), QColor(0xC8, 0x3C, 0x28)) <= 5, qPrintable(msg + i.pixelColor(200, 300).name()));
            QVERIFY2(tu::diff(i.pixelColor(1000, 300), QColor(0x28, 0x50, 0xC8)) <= 5, qPrintable(msg + i.pixelColor(1000, 300).name()));
        }
    }
    void soundOnlyAndGif() {
        Project p = sample();
        for (auto f : {ExportSettings::MP3, ExportSettings::WAV, ExportSettings::GIF}) {
            ExportSettings s;
            s.format = f;
            s.width = 320; s.height = 180;
            s.fpsNum = f == ExportSettings::GIF ? 10 : 30;
            s.path = dir.path() + "/o." + ExportSettings::extension(f);
            bool ok = false;
            QString msg = run(p, s, &ok);
            QVERIFY2(ok, qPrintable(msg));
            MediaItem m;
            QVERIFY(probeMedia(s.path, &m, nullptr));
            QVERIFY2(std::abs(m.duration - 4.5) < 0.12, qPrintable(QString::number(m.duration)));
            QCOMPARE(m.hasVideo, f == ExportSettings::GIF);
            QCOMPARE(m.hasAudio, f != ExportSettings::GIF);
            if (f == ExportSettings::GIF) {
                VideoReader v;
                QVERIFY(v.open(s.path));
                int n = tu::readCounter(VideoReader::toImage(v.frameAt(2.05).get(), 0));
                QVERIFY2(std::abs(n - 76) <= 2, qPrintable(QString::number(n)));
            }
        }
    }
    void busyTimeline() {
        Project p = sample();
        int m = p.media[0].id;
        int b = tu::addClip(p, m, 135);
        edit::trimEnd(p, b, 200);
        edit::setTransition(p, b, false, {"crosszoom", 20});
        p.clip(b)->effects << makeEffect("glitch") << makeEffect("cinema");
        Clip t = titlePresets()[1].clip;
        t.start = 20; t.dur = 90;
        edit::insertOnFreeTrack(p, t);
        ExportSettings s;
        s.width = 640; s.height = 360;
        s.path = dir.path() + QString::fromUtf8("/busy \u00e9\u4e2d video.mp4");     // awkward file name on purpose
        bool ok = false;
        QString msg = run(p, s, &ok);
        QVERIFY2(ok, qPrintable(msg));
        QVERIFY(QFile::exists(s.path));
    }
    void cancelAndErrors() {
        Project p = sample();
        ExportSettings s;
        s.width = 1920; s.height = 1080; s.hardware = false; s.quality = 2;
        s.path = dir.path() + "/keep.mp4";
        QFile old(s.path);
        QVERIFY(old.open(QIODevice::WriteOnly));
        old.write("old file");
        old.close();
        Exporter e;
        QSignalSpy done(&e, &Exporter::finished);
        e.start(std::make_shared<Project>(p), s);
        QTest::qWait(150);
        e.cancel();
        QVERIFY(!done.isEmpty() || done.wait(20000));
        QCOMPARE(done[0][0].toBool(), false);
        QVERIFY(!QFile::exists(s.path + ".part"));
        QVERIFY(old.open(QIODevice::ReadOnly));
        QCOMPARE(old.readAll(), QByteArray("old file"));                    // what was there is untouched
        bool ok = true;
        s.path = dir.path() + "/no/such/folder/x.mp4";
        QVERIFY(!run(p, s, &ok).isEmpty() && !ok);
        s.path = dir.path() + "/empty.mp4";
        run(tu::project(), s, &ok);
        QVERIFY(!ok);
    }
};
QTEST_MAIN(TestExport)
#include "test_export.moc"
