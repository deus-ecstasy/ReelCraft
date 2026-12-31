// Random-access, frame-accurate video decoding. One reader = one play head in one file.
#pragma once
#include "engine/FF.h"
#include <QImage>
#include <QString>
#include <deque>

namespace rc {

int streamRotation(const AVStream* s);  // clockwise degrees to turn the picture: 0, 90, 180, 270

class VideoReader {
public:
    // threads: 0 = as many as useful
    bool open(const QString& path, int threads = 0, QString* error = nullptr);
    // The frame on screen at t seconds from the start of the file: the last one whose timestamp
    // is <= t. Before the first frame / past the end it returns the first / last frame.
    // `backwards` keeps a run of frames around so playing in reverse doesn't decode each frame
    // from the previous keyframe.
    ff::FramePtr frameAt(double t, bool backwards = false);
    int rotation() const { return m_rot; }
    double sampleAspect() const { return m_sar; }
    static QImage toImage(const AVFrame* f, int rotation, int maxHeight = 0);

private:
    struct Timed { double t = 0; ff::FramePtr f; };
    bool decodeNext(Timed* out);
    bool seekTo(double t);
    bool advanceTo(double t);           // decode forward until m_cur is the answer for t
    bool keyframeBetween(double a, double b) const;

    ff::Ptr<AVFormatContext> m_fmt;
    ff::Ptr<AVCodecContext> m_dec;
    ff::Ptr<AVPacket> m_pkt;
    int m_stream = -1, m_rot = 0;
    double m_sar = 1, m_origin = 0, m_frameLen = 1 / 30.0;
    Timed m_cur, m_next;
    bool m_eof = false, m_draining = false;
    std::deque<Timed> m_back;           // consecutive frames, oldest first
};

}  // namespace rc
