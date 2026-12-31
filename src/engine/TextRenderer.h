// Draws titles and shapes to images, and their in/out animations.
#pragma once
#include "core/Model.h"
#include <QImage>
#include <QPainterPath>

namespace rc {

enum TitleAnim { AnimNone, AnimFade, AnimSlideUp, AnimSlideDown, AnimSlideLeft, AnimSlideRight,
                 AnimZoom, AnimPop, AnimTypewriter, AnimSpin, AnimRollCredits, AnimCount };
QStringList titleAnimNames();

// What an animation does to the clip at one moment.
struct AnimState {
    double dx = 0, dy = 0;      // fraction of the canvas
    double scale = 1, rot = 0, opacity = 1;
    int chars = -1;             // typewriter: how many characters show; -1 = all
};
// contentH: height of the drawn title as a fraction of the canvas (rolling credits need it).
AnimState animState(const Clip& c, double localFrame, double contentH);

// The title or shape at `scale` pixels per 1080p pixel. Premultiplied RGBA, tightly bounded.
QImage renderGenerated(const Clip& c, double scale, int chars = -1);

QStringList shapeIds();
QString shapeName(const QString& id);
QPainterPath shapePath(const QString& id, const QRectF& r);

}  // namespace rc
