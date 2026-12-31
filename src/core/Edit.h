// Timeline editing operations as plain functions on a Project. No UI in here, so every rule
// (clips never overlap, trims stop at the end of the footage, ...) is unit-tested directly.
#pragma once
#include "core/Model.h"
#include <QSet>

namespace rc::edit {

struct Place {
    qint64 start = 0;
    qint64 rippleFrom = -1, rippleBy = 0;   // push clips starting at/after rippleFrom to the right
};

TrackKind trackKindFor(const Clip& c);
QVector<int> tracksOfKind(const Project& p, TrackKind k);   // indexes into p.tracks, V1/A1 first
int addTrack(Project& p, TrackKind k);                      // on top (video) / at the bottom (audio)
bool removeTrack(Project& p, int trackIndex);

bool isFree(const Track& t, qint64 start, qint64 dur, const QSet<int>& ignore = {});
// Best spot for a clip dropped at `start`: there if free, else the nearest gap that is big
// enough, else squeezed in at the nearest cut by pushing later clips along.
Place findPlace(const Track& t, qint64 start, qint64 dur, const QSet<int>& ignore = {});

int insertClip(Project& p, int trackIndex, Clip c);         // uses findPlace; returns the new id
int insertOnFreeTrack(Project& p, Clip c, int preferTrack = -1);  // never pushes anything; may add a track
bool moveClips(Project& p, const QSet<int>& ids, qint64 delta, int trackDelta, TrackKind deltaKind);
void deleteClips(Project& p, const QSet<int>& ids, bool ripple);
bool closeGap(Project& p, int trackIndex, qint64 frame);

int splitClip(Project& p, int id, qint64 frame);            // id of the right half, or 0
QVector<int> splitAll(Project& p, qint64 frame, const QSet<int>& only = {});
qint64 trimStart(Project& p, int id, qint64 newStart, bool ripple = false);  // return: value reached
qint64 trimEnd(Project& p, int id, qint64 newEnd, bool ripple = false);
void setSpeed(Project& p, int id, double speed);
int detachAudio(Project& p, int id);
int freezeFrame(Project& p, int id, qint64 frame, qint64 dur);

struct CopiedClip { int lane = 0; Clip clip; };             // lane: index among tracks of its kind
QVector<CopiedClip> copyClips(const Project& p, const QSet<int>& ids);
QVector<int> pasteClips(Project& p, const QVector<CopiedClip>& clips, qint64 at);

void setTransition(Project& p, int clipId, bool atEnd, const Transition& t);
struct TransSpan {
    const Clip* from = nullptr;             // null: comes in from nothing
    const Clip* to = nullptr;               // null: goes out to nothing
    Transition tr;
    qint64 a = 0, b = 0;                    // [a, b) on the timeline
    int owner = 0;                          // clip the transition is stored on
    bool atEnd = false;
};
QVector<TransSpan> transitions(const Project& p, const Track& t);

void changeFps(Project& p, int num, int den);
void toggleMarker(Project& p, qint64 frame);
void removeMedia(Project& p, int mediaId);                  // also removes clips that use it
Clip clipForMedia(const Project& p, const MediaItem& m);    // full length, ready to insert

}  // namespace rc::edit
