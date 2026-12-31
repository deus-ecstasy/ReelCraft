#pragma once
#include "core/Model.h"
#include <QImage>
#include <QStringList>

namespace rc {

// Opens a file and fills in everything but the id. False + message when it can't be used.
bool probeMedia(const QString& path, MediaItem* out, QString* error);
// A still image (EXIF rotation applied), at most maxSide pixels on the long edge.
QImage loadStill(const QString& path, int maxSide = 4096);
// File dialog filter patterns, e.g. "*.mp4".
QStringList mediaPatterns();
bool looksLikeMedia(const QString& path);

}  // namespace rc
