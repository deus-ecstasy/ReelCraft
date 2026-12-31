// How fast pictures are drawn and exported with realistic footage. Not a pass/fail test.
#include "engine/Catalog.h"
#include "engine/Compositor.h"
#include "engine/Exporter.h"
#include "testutil.h"
#include <QElapsedTimer>
#include <QEventLoop>
#include <QGuiApplication>

using namespace rc;

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    const QString d = tu::media();
    const QString hd = d + "/hd60.mp4", uhd = d + "/uhd30.mp4";
    if (!QFile::exists(hd)) tu::ff({"-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=60:d=8,noise=alls=12:allf=t,format=yuv420p", "-c:v", "libx264", "-preset", "veryfast", "-b:v", "16M", "-g", "120", "-bf", "2", hd});
    if (!QFile::exists(uhd)) tu::ff({"-f", "lavfi", "-i", "testsrc2=s=3840x2160:r=30:d=6,noise=alls=8:allf=t,format=p010le", "-c:v", "hevc_nvenc", "-b:v", "50M", "-g", "60", uhd});

    auto out = [](const QString& s) { fprintf(stdout, "%s\n", qPrintable(s)); fflush(stdout); };
    auto surface = Compositor::createSurface();
    Compositor c;
    QString err;
    if (!c.init(surface, &err)) { out(err); return 1; }

    auto measure = [&](const QString& name, const Project& p, double quality, int from, int frames) {
        QSize s(int(p.width * quality), int(p.height * quality));
        c.render(p, from, s);
        QVector<double> ms;
        QElapsedTimer t;
        for (int f = from + 1; f <= from + frames; ++f) {
            t.start();
            c.render(p, f, s);
            ms << t.nsecsElapsed() / 1e6;
        }
        double sum = 0;
        for (double x : ms) sum += x;
        std::sort(ms.begin(), ms.end());
        out(QString("%1 %2x%3: %4 fps, slowest 1%: %5 ms").arg(name, -34).arg(s.width()).arg(s.height()).arg(ms.size() * 1000 / sum, 0, 'f', 0).arg(ms[ms.size() * 99 / 100], 0, 'f', 1));
    };

    if (argc > 1) {         // bench <video file> [folder for sample pictures]
        MediaItem info;
        if (!probeMedia(QString::fromLocal8Bit(argv[1]), &info, &err)) { out(err); return 1; }
        out(QString("%1: %2x%3 %4 fps %5 %6 s, sound: %7").arg(info.name).arg(info.width).arg(info.height).arg(info.fps).arg(info.videoCodec).arg(info.duration).arg(info.audioCodec));
        Project q = tu::project(info.width, info.height, int(std::lround(info.fps)));
        tu::addClip(q, tu::addMedia(q, QString::fromLocal8Bit(argv[1])));
        int len = int(q.duration());
        measure("your file", q, 0.5, 0, std::min(240, len - 1));
        for (int i = 0; argc > 2 && i < 4; ++i) c.render(q, (len - 1) * i / 3, {640, 640 * info.height / info.width}).save(QString("%1/real%2.png").arg(argv[2]).arg(i));
        if (argc > 2) {     // a small edit of it: cut, transition, filter, title
            int left = q.tracks[0].clips[0].id, right = edit::splitClip(q, left, len / 2);
            edit::trimStart(q, right, len / 2 + 15);
            edit::closeGap(q, 0, len / 2);
            edit::setTransition(q, right, false, {"crosszoom", 20});
            q.clip(left)->effects << makeEffect("cinema");
            Clip k = titlePresets()[1].clip;
            k.start = 15;
            k.dur = 90;
            edit::insertOnFreeTrack(q, k);
            ExportSettings s;
            s.width = info.width; s.height = info.height; s.fpsNum = q.fpsNum;
            s.path = QString("%1/real_export.mp4").arg(argv[2]);
            Exporter e;
            QEventLoop loop;
            QObject::connect(&e, &Exporter::finished, &loop, [&](bool ok, const QString& msg) { out(QString("export %1: %2").arg(ok ? "done" : "FAILED", msg)); loop.quit(); });
            e.start(std::make_shared<Project>(q), s);
            loop.exec();
        }
        return 0;
    }

    Project one = tu::project(1920, 1080, 60);
    tu::addClip(one, tu::addMedia(one, hd));
    measure("1080p60, one clip", one, 0.5, 0, 240);
    measure("1080p60, one clip", one, 1, 0, 240);

    Project busy = one;
    int m = busy.media[0].id;
    busy.clip(busy.tracks[0].clips[0].id)->effects << makeEffect("cinema") << makeEffect("glow");
    int pip = tu::addClip(busy, m, 10, 1);
    busy.clip(pip)->scale = Anim(0.4);
    busy.clip(pip)->x = Anim(0.25);
    Clip title = titlePresets()[1].clip;
    title.start = 0;
    title.dur = 400;
    edit::insertOnFreeTrack(busy, title);
    measure("two clips, title, look, glow", busy, 0.5, 20, 240);

    Project big = tu::project(3840, 2160, 30);
    tu::addClip(big, tu::addMedia(big, uhd));
    measure("4K 10-bit HEVC", big, 0.5, 0, 90);
    measure("4K 10-bit HEVC", big, 0.25, 0, 90);

    // Dragging the playhead about.
    QElapsedTimer t;
    t.start();
    for (int i = 0; i < 30; ++i) c.render(one, (i * 137) % 470, {960, 540});
    out(QString("jumping around in 1080p60: %1 ms per jump").arg(t.elapsed() / 30.0, 0, 'f', 0));

    for (bool gpu : {true, false}) {
        Exporter e;
        QEventLoop loop;
        ExportSettings s;
        s.width = 1920; s.height = 1080; s.fpsNum = 60; s.hardware = gpu;
        s.path = d + "/bench_out.mp4";
        QObject::connect(&e, &Exporter::finished, &loop, [&](bool ok, const QString& msg) {
            double sec = t.elapsed() / 1000.0;
            out(QString("export 1080p60, busy timeline, %1: %2 s for %3 s of video%4").arg(msg).arg(sec, 0, 'f', 1).arg(busy.toSeconds(busy.duration()), 0, 'f', 1).arg(ok ? "" : " FAILED"));
            loop.quit();
        });
        t.start();
        e.start(std::make_shared<Project>(busy), s);
        loop.exec();
    }
    QFile::remove(d + "/bench_out.mp4");
    return 0;
}
