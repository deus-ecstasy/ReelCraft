// Draws one frame of the timeline on the GPU (OpenGL 3.3). Preview, export and library previews
// all use this class, so what you see is what you export.
#pragma once
#include "core/Edit.h"
#include "core/Model.h"
#include <QImage>
#include <QOffscreenSurface>
#include <QPointF>
#include <QSizeF>
#include <memory>

namespace rc {

// Where a clip lands on the canvas, in canvas pixels. The UI uses it for the drag handles.
struct Placement {
    QPointF center;
    QSizeF size;
    double rot = 0;                 // degrees, clockwise
};
// `natural`: size of the content after cropping. For media any unit works (only the shape counts,
// it is fitted to the canvas); for titles and shapes it is in 1080p pixels.
Placement placeClip(const Clip& c, double localFrame, QSizeF canvas, QSizeF natural);
QSizeF naturalSize(const Project& p, const Clip& c);     // after cropping, for placeClip

class Compositor {
public:
    Compositor();
    ~Compositor();                  // on the thread that called init()
    // The surface has to be made on the UI thread; everything else runs on one worker thread.
    static std::shared_ptr<QOffscreenSurface> createSurface();
    bool init(std::shared_ptr<QOffscreenSurface> surface, QString* error);

    struct Options {
        bool prewarm = false;       // open clips that start soon, in the background
        bool transparent = false;   // keep alpha instead of a black background
    };
    QImage render(const Project& p, qint64 frame, QSize out, const Options& o);
    QImage render(const Project& p, qint64 frame, QSize out) { return render(p, frame, out, Options()); }

    // A picture that has no file: media whose path is `key` shows this image (library previews).
    void addMemoryStill(const QString& key, const QImage& img);
    QString shaderErrors() const;   // compile problems so far, empty when fine
    void compileAll();              // tests: build every effect and transition shader

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace rc
