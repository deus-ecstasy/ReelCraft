// Drives the real main window with mouse and keyboard events. Pictures of the window are saved to
// <build>/shots so they can be looked at.
#include "engine/Catalog.h"
#include "engine/Player.h"
#include "testutil.h"
#include "core/Document.h"
#include "ui/Dialogs.h"
#include "ui/Inspector.h"
#include "ui/LibraryPanel.h"
#include "ui/MainWindow.h"
#include "ui/PreviewPanel.h"
#include "ui/Theme.h"
#include "ui/Timeline.h"
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>

using namespace rc;

class TestUi : public QObject {
    Q_OBJECT
    std::unique_ptr<MainWindow> w;
    QString shots;
    Timeline* tl() { return w->timeline(); }
    const Project& p() { return w->document()->project(); }
    void shot(const QString& name) { QTest::qWait(250); w->grab().save(shots + "/" + name + ".png"); }
    int import(const QString& f) {
        int id = 0;
        w->importFiles({tu::media() + "/" + f}, [&](QVector<int> ids) { id = ids.first(); });
        if (!QTest::qWaitFor([&] { return id != 0; }, 15000)) qWarning() << "import timed out" << f;
        return id;
    }
    void drag(QPoint a, QPoint b, Qt::KeyboardModifiers m = {}) {
        QWidget* v = tl()->viewport();
        QTest::mousePress(v, Qt::LeftButton, m, a);
        for (int i = 1; i <= 8; ++i) {
            QPoint q = a + (b - a) * i / 8;
            QMouseEvent e(QEvent::MouseMove, q, v->mapToGlobal(QPointF(q)), Qt::NoButton, Qt::LeftButton, m);
            QApplication::sendEvent(v, &e);
        }
        QTest::mouseRelease(v, Qt::LeftButton, m, b);
    }
    void drop(const QJsonObject& asset, QPoint at) {
        QMimeData mime;
        mime.setData(kAssetMime, QJsonDocument(asset).toJson());
        QWidget* v = tl()->viewport();
        QDragEnterEvent en(at, Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(v, &en);
        QDragMoveEvent mv(at, Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(v, &mv);
        QDropEvent dr(at, Qt::CopyAction, &mime, Qt::LeftButton, {});
        QApplication::sendEvent(v, &dr);
    }
    // Shortcuts only reach the active window. Whoever uses the PC during the test may well be in another
    // one, so always start from there and activate ours inside Qt only, without taking the focus away.
    void key(Qt::Key k, Qt::KeyboardModifiers m = {}) {
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(nullptr);
        QApplication::setActiveWindow(w.get());
        QT_WARNING_POP
        QTest::keyClick(w.get(), k, m);
    }
    QImage previewNow(qint64 frame) {
        QImage out;
        bool got = false;
        w->player()->grab(frame, [&](QImage i) { out = i; got = true; });
        if (!QTest::qWaitFor([&] { return got; }, 10000)) qWarning() << "no preview picture" << frame;
        return out;
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("ReelCraftTest");
        QCoreApplication::setApplicationName("ReelCraftTest");
        QSettings().clear();
        QVERIFY(QFile::exists(tu::media() + "/ready3"));
        shots = QCoreApplication::applicationDirPath() + "/shots";
        QDir().mkpath(shots);
        theme::apply(*qApp);
        w = std::make_unique<MainWindow>();
        w->askMatch = [](const MediaItem&) { return true; };
        w->resize(1440, 860);
        w->player()->setVolume(0);      // the test footage beeps
        // Shown without taking focus, so it doesn't get in the way of whoever is using the PC.
        w->setAttribute(Qt::WA_ShowWithoutActivating);
        w->show();
        QVERIFY(QTest::qWaitForWindowExposed(w.get()));
    }
    void cleanupTestCase() {
        w->document()->reset();
        w.reset();
    }
    void importAndAdd() {
        shot("1-empty");
        int m = import("count30.mp4");
        QVERIFY(m);
        QVERIFY(w->addAsset({{"type", "media"}, {"id", m}}));
        QCOMPARE(QSize(p().width, p().height), QSize(640, 360));    // took on the clip's settings
        QCOMPARE(p().tracks[0].clips.size(), 1);
        QCOMPARE(p().tracks[0].clips[0].dur, 240);
        QCOMPARE(w->document()->primary(), p().tracks[0].clips[0].id);
        QCOMPARE(import("count30.mp4"), m);                         // importing twice doesn't duplicate
        QCOMPARE(p().media.size(), 1);
    }
    void dragMovesClip() {
        int id = p().tracks[0].clips[0].id;
        QRect r = tl()->clipRect(id);
        tl()->setSnapping(false);
        int dx = 90;
        drag(r.center(), r.center() + QPoint(dx, 0));
        qint64 want = qint64(std::llround(dx / tl()->zoom()));
        QVERIFY2(std::llabs(p().clip(id)->start - want) <= 1, qPrintable(QString("%1 instead of %2").arg(p().clip(id)->start).arg(want)));
        tl()->setSnapping(true);
        r = tl()->clipRect(id);
        drag(r.center(), r.center() - QPoint(dx - 5, 0));           // close to zero: snaps there
        QCOMPARE(p().clip(id)->start, 0);
        r = tl()->clipRect(id);
        drag(r.center(), QPoint(r.center().x(), tl()->trackRect(1).center().y()));
        QCOMPARE(p().trackOf(id), 1);
        w->document()->undo();
        QCOMPARE(p().trackOf(id), 0);
    }
    void trimAndSplit() {
        int id = p().tracks[0].clips[0].id;
        QRect r = tl()->clipRect(id);
        tl()->setSnapping(false);
        drag(QPoint(r.right() - 2, r.center().y()), QPoint(r.right() - 102, r.center().y()));
        qint64 d = p().clip(id)->dur;
        QVERIFY2(std::llabs(d - (240 - std::llround(100 / tl()->zoom()))) <= 2, qPrintable(QString::number(d)));
        w->document()->undo();
        QCOMPARE(p().clip(id)->dur, 240);
        w->player()->seek(100);
        key(Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(p().tracks[0].clips.size(), 2);
        QCOMPARE(p().tracks[0].clips[1].start, 100);
        QCOMPARE(tu::readCounter(previewNow(99)), 99);
        QCOMPARE(tu::readCounter(previewNow(100)), 100);
        tl()->setSnapping(true);
    }
    void dropsFromLibrary() {
        int first = p().tracks[0].clips[0].id, second = p().tracks[0].clips[1].id;
        QRect r = tl()->clipRect(second);
        drop({{"type", "transition"}, {"id", "dissolve"}}, QPoint(r.left() + 12, r.center().y()));
        QCOMPARE(p().clip(second)->transIn.id, QString("dissolve"));
        drop({{"type", "effect"}, {"id", "cinema"}}, tl()->clipRect(first).center());
        QCOMPARE(p().clip(first)->effects.size(), 1);
        drop({{"type", "effect"}, {"id", "noir"}}, tl()->clipRect(first).center());
        QCOMPARE(p().clip(first)->effects.size(), 1);               // looks replace each other
        drop({{"type", "title"}, {"index", 1}}, QPoint(int(tl()->xOf(30)), tl()->trackRect(1).center().y()));
        QCOMPARE(p().tracks[1].clips.size(), 1);
        QCOMPARE(p().tracks[1].clips[0].start, 30);
        drop({{"type", "sfx"}, {"name", "Whoosh"}}, QPoint(int(tl()->xOf(60)), tl()->trackRect(2).center().y()));
        QCOMPARE(p().tracks[2].clips.size(), 1);
        int before = int(p().media.size());
        drop({{"type", "sfx"}, {"name", "Whoosh"}}, QPoint(int(tl()->xOf(150)), tl()->trackRect(2).center().y()));
        QCOMPARE(int(p().media.size()), before);
        drop({{"type", "shape"}, {"id", "star"}}, QPoint(int(tl()->xOf(160)), tl()->trackRect(1).center().y()));
        QCOMPARE(p().tracks[1].clips.size(), 2);
        w->player()->seek(50);
        shot("2-editing");
    }
    void inspectorEdits() {
        int id = p().tracks[1].clips[0].id;
        w->document()->select({id});
        w->inspector()->showTab("Text");
        shot("3-title");
        w->inspector()->showTab("Video");
        QDoubleSpinBox* op = nullptr;
        for (auto* s : w->inspector()->findChildren<QDoubleSpinBox*>()) if (s->accessibleName() == "Opacity") op = s;
        QVERIFY(op);
        op->setValue(40);
        QVERIFY(std::abs(p().clip(id)->opacity.base - 0.4) < 1e-9);
        QCOMPARE(w->document()->undoName(), QString("Opacity"));
        w->document()->undo();
        QCOMPARE(op->value(), 100.0);                               // the panel follows undo
        // Keyframe button: one here, another later, and the value between them moves.
        w->player()->seek(p().clip(id)->start);
        QToolButton* key = nullptr;
        for (auto* b : op->parentWidget()->findChildren<QToolButton*>())
            if (b->toolTip().contains("keyframe here") && std::abs(b->mapTo(w.get(), QPoint()).y() - op->mapTo(w.get(), QPoint()).y()) < 12) key = b;
        QVERIFY(key);
        key->click();
        w->player()->seek(p().clip(id)->start + 40);
        op->setValue(0);
        QCOMPARE(p().clip(id)->opacity.keys.size(), 2);
        QVERIFY(std::abs(p().clip(id)->opacity.at(20) - 0.5) < 0.01);
        w->document()->select({p().tracks[0].clips[0].id});
        for (const char* t : {"Colour", "Effects", "Audio", "Speed", "Video"}) { w->inspector()->showTab(t); shot(QString("4-inspector-%1").arg(t)); }
    }
    void canvasHandles() {
        int id = p().tracks[1].clips[1].id;
        w->document()->select({id});
        w->player()->seek(p().clip(id)->start + 60);
        QTest::qWait(100);
        auto* c = w->preview()->canvas();
        Placement pl;
        QVERIFY(c->handlesFor(&pl));
        QPoint a = pl.center.toPoint();
        QTest::mousePress(c, Qt::LeftButton, {}, a);
        QMouseEvent mv(QEvent::MouseMove, QPointF(a + QPoint(80, 40)), c->mapToGlobal(QPointF(a + QPoint(80, 40))), Qt::NoButton, Qt::LeftButton, {});
        QApplication::sendEvent(c, &mv);
        QTest::mouseRelease(c, Qt::LeftButton, {}, a + QPoint(80, 40));
        QVERIFY(std::abs(p().clip(id)->x.base - 80 / c->pictureRect().width()) < 0.01);
        QVERIFY(c->handlesFor(&pl));
        shot("5-canvas");
    }
    void deleteAndUndoEverything() {
        int clips = 0;
        for (const auto& t : p().tracks) clips += int(t.clips.size());
        key(Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(int(w->document()->selection().size()), clips);
        key(Qt::Key_Delete);
        QCOMPARE(p().duration(), 0);
        key(Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(p().duration() > 0);
        Project full = p();
        while (w->document()->canUndo()) w->document()->undo();
        while (w->document()->canRedo()) w->document()->redo();
        QCOMPARE(p().duration(), 0);                                // redo ends at the delete again
        w->document()->undo();
        QVERIFY(p() == full);
    }
    void playback() {
        w->player()->seek(0);
        QTest::qWait(300);
        QVector<qint64> seen;
        QElapsedTimer t;
        auto con = connect(w->player(), &Player::frameReady, this, [&](const QImage&, qint64 f) { seen << f; });
        w->player()->play();
        t.start();
        QTest::qWait(3000);
        qint64 at = w->player()->position();
        double el = t.elapsed() / 1000.0;
        w->player()->pause();
        disconnect(con);
        qInfo() << "played to frame" << at << "in" << el << "s," << seen.size() << "pictures shown";
        QVERIFY2(at > el * 30 - 15 && at < el * 30 + 4, "playback speed");
        for (int i = 1; i < seen.size(); ++i) QVERIFY(seen[i] >= seen[i - 1]);
        QVERIFY2(seen.size() > at * 0.85, "too many skipped pictures");
        // Runs to the end and stops there.
        w->player()->seek(p().duration() - 20);
        w->player()->play();
        QVERIFY(QTest::qWaitFor([&] { return !w->player()->playing(); }, 4000));
        QCOMPARE(w->player()->position(), p().duration() - 1);
    }
    void saveOpenDialogs() {
        QString f = shots + "/test.rcproj", e;
        QVERIFY(w->document()->save(f, &e));
        Project before = p();
        QVERIFY(w->openProject(f));
        QVERIFY(p() == before);
        ExportDialog d(w->document(), w->player());
        d.show();
        QTest::qWait(700);
        d.grab().save(shots + "/6-export.png");
        ProjectDialog s(p());
        s.show();
        QTest::qWait(100);
        s.grab().save(shots + "/7-project.png");
        w->resize(1180, 700);
        shot("9-small");
        w->resize(1440, 860);
        for (const char* pg : {"titles", "transitions", "effects", "filters", "elements", "audio"}) { w->library()->showPage(pg); shot(QString("8-library-%1").arg(pg)); }
    }
    void crashRecovery() {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/autosave";
        const QString mine = dir + QString("/session-%1.rcproj").arg(QCoreApplication::applicationPid());
        QString shown;
        for (auto* l : w->inspector()->findChildren<QLabel*>()) shown += l->text();
        QVERIFY2(shown.contains("test"), qPrintable(shown));        // the open project's name, not "Untitled"

        w->document()->edit("Marker", [](Project& q) { edit::toggleMarker(q, 7); });
        Project unsaved = p();
        w->autosave();
        QVERIFY(QFile::exists(mine));
        // What a crashed copy leaves behind: its autosave, and a lock held by a process that is gone.
        QProcess gone;
        gone.start("cmd.exe", {"/c", "exit"});
        QVERIFY(gone.waitForStarted());
        qint64 pid = gone.processId();
        QVERIFY(gone.waitForFinished());
        const QString theirs = dir + QString("/session-%1.rcproj").arg(pid);
        QVERIFY(QFile::copy(mine, theirs));
        QFile lock(theirs + ".lock");
        QVERIFY(lock.open(QIODevice::WriteOnly));
        lock.write(QString("%1\nReelCraft\n%2\n").arg(pid).arg(QSysInfo::machineHostName()).toUtf8());
        lock.close();

        QString e;
        QVERIFY(w->document()->save(shots + "/test.rcproj", &e));
        w->autosave();
        QVERIFY(!QFile::exists(mine));                              // saved: nothing older may be offered later
        w->document()->reset();
        QString question;
        QTimer::singleShot(300, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) { question = box->text(); box->button(QMessageBox::Yes)->click(); }
        });
        w->offerRestore();
        QVERIFY2(question.contains("test"), qPrintable(question));
        QVERIFY(p() == unsaved);
        QVERIFY(w->document()->dirty());
        QCOMPARE(w->document()->displayName(), QString("test"));
        QVERIFY(!QFile::exists(theirs));
    }
};
QTEST_MAIN(TestUi)
#include "test_ui.moc"
