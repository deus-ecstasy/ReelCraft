#include "engine/TextRenderer.h"
#include <QFontMetricsF>
#include <QPainter>
#include <QTransform>
#include <algorithm>
#include <cmath>

namespace rc {

QStringList titleAnimNames() {
    return {"None", "Fade", "Slide up", "Slide down", "Slide left", "Slide right", "Zoom", "Pop", "Typewriter", "Spin", "Rolling credits"};
}

static AnimState oneAnim(int type, double t, bool in, int len) {   // t: 0 = hidden, 1 = settled
    AnimState s;
    double e = 1 - std::pow(1 - t, 3), off = 1 - e;
    switch (type) {
    case AnimFade: s.opacity = t; break;
    // "Slide up" always moves upwards: in from below, out through the top.
    case AnimSlideUp: s.dy = (in ? 1 : -1) * off * 0.25; s.opacity = t; break;
    case AnimSlideDown: s.dy = (in ? -1 : 1) * off * 0.25; s.opacity = t; break;
    case AnimSlideLeft: s.dx = (in ? 1 : -1) * off * 0.4; s.opacity = t; break;
    case AnimSlideRight: s.dx = (in ? -1 : 1) * off * 0.4; s.opacity = t; break;
    case AnimZoom: s.scale = 0.3 + 0.7 * e; s.opacity = t; break;
    case AnimPop: {
        const double k = 1.9;                       // overshoots a little, then settles
        double u = t - 1;
        s.scale = std::max(0.0, 1 + (k + 1) * u * u * u + k * u * u);
        s.opacity = std::min(1.0, t * 3);
        break;
    }
    case AnimTypewriter: s.chars = int(std::floor(t * len + 1e-6)); if (t >= 1) s.chars = -1; break;
    case AnimSpin: s.rot = -180 * off; s.scale = 0.2 + 0.8 * e; s.opacity = t; break;
    default: break;
    }
    return s;
}

AnimState animState(const Clip& c, double f, double contentH) {
    AnimState s;
    if (c.fromMedia() || c.dur <= 0) return s;
    if (c.animIn == AnimRollCredits) {
        double t = std::clamp(f / double(c.dur), 0.0, 1.0);
        s.dy = (0.5 + contentH / 2) * (1 - 2 * t);
        return s;
    }
    double d = std::clamp<double>(c.animDur, 1, std::max<double>(1, c.dur / 2.0));
    int len = int(c.text.text.size());
    if (c.animIn != AnimNone && f < d) s = oneAnim(c.animIn, std::clamp((f + 1) / d, 0.0, 1.0), true, len);
    if (c.animOut != AnimNone && c.animOut != AnimRollCredits && f >= c.dur - d)
        s = oneAnim(c.animOut, std::clamp((double(c.dur) - f) / d, 0.0, 1.0), false, len);
    return s;
}

static QImage blurred(const QImage& src, int r) {   // three box passes are close to a gaussian
    if (r < 1) return src;
    QImage a = src.convertToFormat(QImage::Format_Alpha8);
    int w = a.width(), h = a.height();
    std::vector<uchar> line(size_t(std::max(w, h)));
    auto pass = [&](uchar* p, int n, int step) {
        int sum = 0, win = 2 * r + 1;
        for (int i = -r; i <= r; ++i) sum += i >= 0 && i < n ? p[i * step] : 0;
        for (int i = 0; i < n; ++i) {
            line[size_t(i)] = uchar(sum / win);
            int out = i - r, in = i + r + 1;
            sum += (in < n ? p[in * step] : 0) - (out >= 0 ? p[out * step] : 0);
        }
        for (int i = 0; i < n; ++i) p[i * step] = line[size_t(i)];
    };
    for (int k = 0; k < 3; ++k) {
        for (int y = 0; y < h; ++y) pass(a.scanLine(y), w, 1);
        for (int x = 0; x < w; ++x) pass(a.bits() + x, h, int(a.bytesPerLine()));
    }
    return a;
}

static QImage renderText(const TextStyle& t, double k, int chars) {
    QFont font(t.font);
    font.setPixelSize(std::max(1, int(std::lround(t.size * k))));
    font.setBold(t.bold);
    font.setItalic(t.italic);
    font.setUnderline(t.underline);
    font.setHintingPreference(QFont::PreferNoHinting);
    font.setLetterSpacing(QFont::AbsoluteSpacing, t.letterSpacing * k);
    QFontMetricsF fm(font);
    QStringList lines = t.text.split('\n');
    double lineH = fm.height() * t.lineSpacing, textW = 1;
    QVector<double> widths;
    for (const auto& l : lines) { widths << fm.horizontalAdvance(l); textW = std::max(textW, widths.last()); }
    double textH = fm.height() + lineH * double(lines.size() - 1);
    double pad = std::ceil(t.outlineW * k + (t.shadow ? t.size * k * 0.16 : 0) + (t.bgOpacity > 0 ? t.size * k * 0.35 : 2) + t.size * k * 0.12);
    QImage img(int(std::ceil(textW + 2 * pad)), int(std::ceil(textH + 2 * pad)), QImage::Format_RGBA8888_Premultiplied);
    if (img.isNull()) return img;
    img.fill(Qt::transparent);

    QPainterPath path;
    int left = chars;
    for (int i = 0; i < lines.size(); ++i) {
        QString s = lines[i];
        if (chars >= 0) { s = s.left(std::max(0, left)); left -= int(lines[i].size()) + 1; }
        // Position by the full line, so typed-on text doesn't jitter.
        double x = pad + (t.align == 0 ? 0 : t.align == 2 ? textW - widths[i] : (textW - widths[i]) / 2);
        if (!s.isEmpty()) path.addText(x, pad + fm.ascent() + i * lineH, font, s);
    }
    path.setFillRule(Qt::WindingFill);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    if (t.bgOpacity > 0) {
        QColor bg = t.bg;
        bg.setAlphaF(float(std::clamp(t.bgOpacity, 0.0, 1.0)));
        double m = t.size * k * 0.3, r = t.size * k * 0.14;
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(pad, pad, textW, textH).adjusted(-m, -m * 0.4, m, m * 0.4), r, r);
    }
    QPen pen(t.outline, t.outlineW * 2 * k, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    if (t.shadow) {
        QImage sh(img.size(), QImage::Format_ARGB32_Premultiplied);
        sh.fill(Qt::transparent);
        QPainter q(&sh);
        q.setRenderHint(QPainter::Antialiasing);
        q.translate(t.size * k * 0.03, t.size * k * 0.05);
        q.fillPath(path, Qt::black);
        if (t.outlineW > 0) q.strokePath(path, pen);
        q.end();
        QImage a = blurred(sh, int(t.size * k * 0.035));
        QImage tint(img.size(), QImage::Format_ARGB32_Premultiplied);
        tint.fill(QColor(0, 0, 0, 170));
        QPainter m(&tint);
        m.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        m.drawImage(0, 0, a);
        m.end();
        p.drawImage(0, 0, tint);
    }
    if (t.outlineW > 0) p.strokePath(path, pen);
    p.fillPath(path, t.color);
    p.end();
    return img;
}

// ---------------------------------------------------------------- shapes
static const QVector<QPair<QString, QString>>& shapeTable() {
    static const QVector<QPair<QString, QString>> t{
        {"rect", "Rectangle"}, {"round", "Rounded box"}, {"circle", "Circle"}, {"ring", "Ring"}, {"triangle", "Triangle"},
        {"star", "Star"}, {"heart", "Heart"}, {"arrow", "Arrow"}, {"bubble", "Speech bubble"}, {"burst", "Burst"},
        {"check", "Check mark"}, {"cross", "Cross"}, {"line", "Line"}, {"hexagon", "Hexagon"}, {"bolt", "Lightning"}, {"frame", "Frame"}};
    return t;
}
QStringList shapeIds() {
    QStringList l;
    for (const auto& s : shapeTable()) l << s.first;
    return l;
}
QString shapeName(const QString& id) {
    for (const auto& s : shapeTable())
        if (s.first == id) return s.second;
    return "Shape";
}

QPainterPath shapePath(const QString& id, const QRectF& r) {
    QPainterPath p;
    // Shapes below are drawn on a unit square and stretched to r.
    auto poly = [](std::initializer_list<QPointF> pts) {
        QPainterPath q;
        q.addPolygon(QPolygonF(QVector<QPointF>(pts)));
        q.closeSubpath();
        return q;
    };
    auto radial = [&](int n, double inner, double phase) {
        QPolygonF g;
        for (int i = 0; i < n * 2; ++i) {
            double a = phase + M_PI * i / n, d = i % 2 ? inner * 0.5 : 0.5;
            g << QPointF(0.5 + d * std::sin(a), 0.5 - d * std::cos(a));
        }
        QPainterPath q;
        q.addPolygon(g);
        q.closeSubpath();
        return q;
    };
    double m = std::min(r.width(), r.height());
    if (id == "round") { p.addRoundedRect(r, m * 0.18, m * 0.18); return p; }
    if (id == "circle") { p.addEllipse(r); return p; }
    if (id == "ring") {
        p.addEllipse(r);
        p.addEllipse(r.adjusted(m * 0.14, m * 0.14, -m * 0.14, -m * 0.14));
        return p;
    }
    if (id == "frame") {
        p.addRect(r);
        p.addRect(r.adjusted(m * 0.05, m * 0.05, -m * 0.05, -m * 0.05));
        return p;
    }
    if (id == "line") { p.addRoundedRect(QRectF(r.left(), r.center().y() - m * 0.04, r.width(), m * 0.08), m * 0.04, m * 0.04); return p; }
    if (id == "bubble") {
        QRectF b = r.adjusted(0, 0, 0, -r.height() * 0.2);
        p.addRoundedRect(b, m * 0.16, m * 0.16);
        QPainterPath tail;
        tail.moveTo(r.left() + r.width() * 0.2, b.bottom() - 1);
        tail.lineTo(r.left() + r.width() * 0.16, r.bottom());
        tail.lineTo(r.left() + r.width() * 0.42, b.bottom() - 1);
        tail.closeSubpath();
        return p.united(tail);
    }
    if (id == "triangle") p = poly({{0.5, 0}, {1, 1}, {0, 1}});
    else if (id == "star") p = radial(5, 0.42, 0);
    else if (id == "burst") p = radial(14, 0.76, 0);
    else if (id == "hexagon") p = poly({{0.25, 0}, {0.75, 0}, {1, 0.5}, {0.75, 1}, {0.25, 1}, {0, 0.5}});
    else if (id == "arrow") p = poly({{0, 0.35}, {0.6, 0.35}, {0.6, 0.1}, {1, 0.5}, {0.6, 0.9}, {0.6, 0.65}, {0, 0.65}});
    else if (id == "check") p = poly({{0, 0.55}, {0.14, 0.41}, {0.37, 0.64}, {0.86, 0.12}, {1, 0.26}, {0.37, 0.92}});
    else if (id == "cross") p = poly({{0.15, 0}, {0.5, 0.35}, {0.85, 0}, {1, 0.15}, {0.65, 0.5}, {1, 0.85}, {0.85, 1}, {0.5, 0.65}, {0.15, 1}, {0, 0.85}, {0.35, 0.5}, {0, 0.15}});
    else if (id == "bolt") p = poly({{0.6, 0}, {0.15, 0.57}, {0.47, 0.57}, {0.35, 1}, {0.85, 0.38}, {0.52, 0.38}});
    else if (id == "heart") {
        p.moveTo(0.5, 0.95);
        p.cubicTo(-0.25, 0.42, 0.08, -0.12, 0.5, 0.22);
        p.cubicTo(0.92, -0.12, 1.25, 0.42, 0.5, 0.95);
        p.closeSubpath();
    } else { p.addRect(r); return p; }
    return QTransform::fromTranslate(r.left(), r.top()).scale(r.width(), r.height()).map(p);
}

static QImage renderShape(const ShapeStyle& s, double k) {
    double sw = s.strokeW * k, w = std::max(1.0, s.w * k), h = std::max(1.0, s.h * k), pad = std::ceil(sw / 2 + 1);
    QImage img(int(std::ceil(w + 2 * pad)), int(std::ceil(h + 2 * pad)), QImage::Format_RGBA8888_Premultiplied);
    if (img.isNull()) return img;
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path = shapePath(s.shape, QRectF(pad, pad, w, h));
    p.fillPath(path, s.fill);
    if (sw > 0) p.strokePath(path, QPen(s.stroke, sw, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    return img;
}

QImage renderGenerated(const Clip& c, double k, int chars) {
    k = std::clamp(k, 0.02, 8.0);
    if (c.kind == ClipKind::Title) return renderText(c.text, k, chars);
    if (c.kind == ClipKind::Shape) return renderShape(c.shape, k);
    QImage img(2, 2, QImage::Format_RGBA8888_Premultiplied);
    img.fill(c.shape.fill);
    return img;
}

}  // namespace rc
