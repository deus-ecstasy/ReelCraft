// SubRip (.srt) subtitles <-> title clips.
#pragma once
#include "core/Model.h"

namespace rc {

struct Cue { double from = 0, to = 0; QString text; };
QVector<Cue> parseSrt(const QString& text);
QString writeSrt(const QVector<Cue>& cues);
// Adds the cues as title clips on a new video track; returns how many were added.
int addSubtitles(Project& p, const QVector<Cue>& cues);
// Every title clip in time order.
QVector<Cue> collectTitles(const Project& p);

}  // namespace rc
