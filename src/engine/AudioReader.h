// Random-access audio: any file as 48 kHz stereo float, addressed by sample number.
#pragma once
#include "engine/FF.h"
#include <QString>
#include <vector>

namespace rc {

class AudioReader {
public:
    bool open(const QString& path, QString* error = nullptr);
    // Writes n stereo frames starting at sample `pos` (from the start of the file). Silence before
    // the beginning and after the end.
    void read(qint64 pos, int n, float* out);
    // True once decoding has reached the end of the file.
    bool atEnd() const { return m_eof; }

private:
    void seekTo(qint64 pos);
    bool decodeMore();                  // appends to m_buf; false at the end
    void append(const uint8_t** data, int samples);

    ff::Ptr<AVFormatContext> m_fmt;
    ff::Ptr<AVCodecContext> m_dec;
    ff::Ptr<SwrContext> m_swr;
    ff::Ptr<AVPacket> m_pkt;
    ff::FramePtr m_frame;
    int m_stream = -1;
    double m_origin = 0;
    std::vector<float> m_buf;           // interleaved stereo
    qint64 m_bufPos = 0;                // sample number of m_buf[0]
    bool m_eof = false, m_draining = false, m_started = false;
    qint64 bufEnd() const { return m_bufPos + qint64(m_buf.size() / 2); }
};

}  // namespace rc
