#include "ui/MainWindow.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QTimer>
extern "C" {
#include <libavutil/log.h>
}

int main(int argc, char** argv) {
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    app.setApplicationName("ReelCraft");
    app.setOrganizationName("ReelCraft");
    app.setApplicationVersion(RC_VERSION);
    app.setWindowIcon(QIcon(QCoreApplication::applicationDirPath() + "/app.ico"));
    av_log_set_level(AV_LOG_ERROR);
    rc::theme::apply(app);

    rc::MainWindow w;
    w.show();
    const QStringList args = app.arguments().mid(1);
    QTimer::singleShot(0, &w, [&w, args] {
        w.offerRestore();
        if (args.isEmpty()) return;
        if (args.first().endsWith(".rcproj", Qt::CaseInsensitive)) w.openProject(args.first());
        else w.importFiles(args);
    });
    return app.exec();
}
