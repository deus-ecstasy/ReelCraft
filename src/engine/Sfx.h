// A small set of sound effects, synthesised here so they are free to use anywhere.
#pragma once
#include <QString>
#include <QStringList>

namespace rc {
QStringList sfxNames();
// Path of the effect as a WAV file, written on first use. Empty if it can't be written.
QString sfxFile(const QString& name);
}
