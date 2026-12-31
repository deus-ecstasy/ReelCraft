// FFmpeg headers plus small RAII wrappers.
#pragma once
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#include <QString>
#include <memory>

namespace rc::ff {

struct Del {
    void operator()(AVFormatContext* p) const { avformat_close_input(&p); }
    void operator()(AVCodecContext* p) const { avcodec_free_context(&p); }
    void operator()(AVFrame* p) const { av_frame_free(&p); }
    void operator()(AVPacket* p) const { av_packet_free(&p); }
    void operator()(SwrContext* p) const { swr_free(&p); }
    void operator()(SwsContext* p) const { sws_freeContext(p); }
    void operator()(AVFilterGraph* p) const { avfilter_graph_free(&p); }
};
template <class T> using Ptr = std::unique_ptr<T, Del>;
using FramePtr = std::shared_ptr<AVFrame>;

inline FramePtr makeFrame() { return FramePtr(av_frame_alloc(), Del()); }
inline Ptr<AVPacket> makePacket() { return Ptr<AVPacket>(av_packet_alloc()); }
inline QString err(int code) {
    char b[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, b, sizeof b);
    return QString::fromUtf8(b);
}
inline Ptr<AVFormatContext> openInput(const QString& path, QString* error = nullptr) {
    AVFormatContext* f = nullptr;
    // FFmpeg takes UTF-8 paths on Windows; "file:" keeps odd names from being read as a protocol.
    int r = avformat_open_input(&f, ("file:" + path).toUtf8().constData(), nullptr, nullptr);
    if (r < 0) { if (error) *error = err(r); return nullptr; }
    Ptr<AVFormatContext> fmt(f);
    r = avformat_find_stream_info(f, nullptr);
    if (r < 0) { if (error) *error = err(r); return nullptr; }
    return fmt;
}
// Time zero of the file, in seconds: audio and video are both measured from here, so they stay in sync.
inline double originOf(const AVFormatContext* f) {
    return f->start_time == AV_NOPTS_VALUE ? 0.0 : f->start_time / double(AV_TIME_BASE);
}

}  // namespace rc::ff
