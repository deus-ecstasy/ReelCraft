// Everything the library offers: effects, colour looks, transitions and title presets.
// To add one, append an entry in Catalog.cpp; the UI, previews and export pick it up from here.
#pragma once
#include "core/Model.h"
#include <QByteArray>

namespace rc {

struct ParamDef { QString name; double min, max, def; };

struct EffectDef {
    QString id, name, category;
    bool look = false;              // colour look: glsl is `vec3 look(vec3 c, vec2 uv)`, p[0] = strength
    QVector<ParamDef> params;
    QByteArray glsl;                // otherwise `vec4 fx(vec2 uv)`, premultiplied; empty = built in
};
struct TransitionDef {
    QString id, name, category;
    QByteArray glsl;                // `vec4 tr(vec2 uv)` using A(uv), B(uv), t (0..1), asp
};
struct TitlePreset { QString name, category; Clip clip; };

const QVector<EffectDef>& effects();        // looks included
const EffectDef* effectById(const QString& id);
Effect makeEffect(const QString& id);       // with default parameters
const QVector<TransitionDef>& transitionDefs();
const TransitionDef* transitionById(const QString& id);
const QVector<TitlePreset>& titlePresets();
const QVector<QPair<QString, QString>>& blendModes();   // id, name

QByteArray effectPrelude();                 // GLSL shared by all effect shaders
QByteArray transitionPrelude();

}  // namespace rc
