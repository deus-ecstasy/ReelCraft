#include "engine/VideoReader.h"
#include <QTransform>
#include <algorithm>
#include <cmath>

namespace rc {

// Timestamps are rounded to the file's time base, so a request that lands a hair before a frame's
// stamp still means that frame.
static constexpr double kSlack = 0.0008;

int streamRotation(const AVStream* s) {
    const AVPacketSideData* sd = av_packet_side_data_get(s->codecpar->coded_side_data, s->codecpar->nb_coded_side_data,
                                                         AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * sizeof(int32_t)) return 0;
    double r = -av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
    if (std::isnan(r)) return 0;
    int q = int(std::lround(r / 90.0)) % 4;
    return ((q + 4) % 4) * 90;
}

bool VideoReader::open(const QString& path, int threads, QString* error) {
    m_fmt = ff::openInput(path, error);
    if (!m_fmt) return false;
    const AVCodec* codec = nullptr;
    m_stream = av_find_best_stream(m_fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (m_stream < 0 || !codec) {
        if (error) *error = "No video that can be decoded.";
        return false;
    }
    AVStream* s = m_fmt->streams[m_stream];
    // Only read what we need: skipping other streams saves a lot of demuxing.
    for (unsigned i = 0; i < m_fmt->nb_streams; ++i)
        if (int(i) != m_stream) m_fmt->streams[i]->discard = AVDISCARD_ALL;
    m_dec.reset(avcodec_alloc_context3(codec));
    avcodec_parameters_to_context(m_dec.get(), s->codecpar);
    m_dec->pkt_timebase = s->time_base;
    m_dec->thread_count = threads;
    m_dec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    int r = avcodec_open2(m_dec.get(), codec, nullptr);
    if (r < 0) {
        if (error) *error = ff::err(r);
        return false;
    }
    m_pkt = ff::makePacket();
    m_rot = streamRotation(s);
    AVRational sar = av_guess_sample_aspect_ratio(m_fmt.get(), s, nullptr);
    m_sar = sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0;
    m_origin = ff::originOf(m_fmt.get());
    AVRational fr = av_guess_frame_rate(m_fmt.get(), s, nullptr);
    if (fr.num > 0 && fr.den > 0) m_frameLen = 1.0 / av_q2d(fr);
    return true;
}

bool VideoReader::decodeNext(Timed* out) {
    if (m_eof) return false;
    auto f = ff::makeFrame();
    for (;;) {
        int r = avcodec_receive_frame(m_dec.get(), f.get());
        if (r == 0) {
            qint64 ts = f->best_effort_timestamp;
            double tb = av_q2d(m_fmt->streams[m_stream]->time_base);
            out->t = ts != AV_NOPTS_VALUE ? ts * tb - m_origin : (m_cur.f ? m_cur.t + m_frameLen : 0);
            out->f = f;
            return true;
        }
        if (r != AVERROR(EAGAIN)) { m_eof = true; return false; }
        for (;;) {
            r = av_read_frame(m_fmt.get(), m_pkt.get());
            if (r < 0) {
                if (!m_draining) avcodec_send_packet(m_dec.get(), nullptr);
                m_draining = true;
                break;
            }
            bool ours = m_pkt->stream_index == m_stream;
            // A damaged packet is skipped; the decoder picks up at the next good one.
            if (ours) avcodec_send_packet(m_dec.get(), m_pkt.get());
            av_packet_unref(m_pkt.get());
            if (ours) break;
        }
    }
}

bool VideoReader::seekTo(double t) {
    AVStream* s = m_fmt->streams[m_stream];
    qint64 ts = qint64(std::floor((t + m_origin) / av_q2d(s->time_base)));
    int r = avformat_seek_file(m_fmt.get(), m_stream, INT64_MIN, ts, ts, 0);
    if (r < 0) r = av_seek_frame(m_fmt.get(), m_stream, ts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = av_seek_frame(m_fmt.get(), -1, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_dec.get());
    m_cur = m_next = {};
    m_eof = m_draining = false;
    return r >= 0;
}

bool VideoReader::keyframeBetween(double a, double b) const {
    AVStream* s = m_fmt->streams[m_stream];
    double tb = av_q2d(s->time_base);
    int i = av_index_search_timestamp(s, qint64((b + m_origin) / tb), AVSEEK_FLAG_BACKWARD);
    if (i < 0) return b - a > 2.0;      // no index: a seek only pays off for long jumps
    const AVIndexEntry* e = avformat_index_get_entry(s, i);
    return e && e->timestamp * tb - m_origin > a + 0.2;
}

bool VideoReader::advanceTo(double t) {
    if (!m_cur.f && !decodeNext(&m_cur)) return false;
    for (;;) {
        if (!m_next.f && !decodeNext(&m_next)) return true;   // m_cur is the last frame
        if (m_next.t > t + kSlack) return true;
        m_cur = std::move(m_next);
        m_next = {};
    }
}

ff::FramePtr VideoReader::frameAt(double t, bool backwards) {
    if (!m_dec) return nullptr;
    t = std::max(0.0, t);
    if (m_cur.f && t + kSlack >= m_cur.t && ((m_next.f && t + kSlack < m_next.t) || m_eof)) return m_cur.f;

    // Going back a little: serve from, or fill, the run of recent frames.
    if (!m_back.empty() && t + kSlack >= m_back.front().t && t + kSlack < m_back.back().t + m_frameLen) {
        for (auto it = m_back.rbegin(); it != m_back.rend(); ++it)
            if (it->t <= t + kSlack) return it->f;
    }
    bool back = m_cur.f && t < m_cur.t;
    if (backwards || (back && m_cur.t - t < 1.0)) {
        double from = std::max(0.0, t - 0.8);
        m_back.clear();
        for (double tryAt = from, step = 1;; tryAt -= step, step *= 2) {
            if (!seekTo(std::max(0.0, tryAt))) break;
            if (!decodeNext(&m_cur)) break;
            if (m_cur.t <= from + kSlack || tryAt <= 0) break;
        }
        while (m_cur.f && m_cur.t <= t + kSlack) {
            m_back.push_back(m_cur);
            if (m_back.size() > 60) m_back.pop_front();
            if (!decodeNext(&m_next)) break;
            if (m_next.t > t + kSlack) break;
            m_cur = std::move(m_next);
            m_next = {};
        }
        while (m_back.size() > 1 && m_back.front().t < from - m_frameLen) m_back.pop_front();
        return m_cur.f;
    }
    m_back.clear();

    if (!m_cur.f || back || (t > m_cur.t + 0.5 && keyframeBetween(m_next.f ? m_next.t : m_cur.t, t))) {
        // Containers index by decode time, and some keyframes can't be decoded cleanly, so the
        // first picture after a seek may be later than asked for: step further back until it isn't.
        for (double tryAt = t, step = 0.5;; tryAt -= step, step *= 2) {
            seekTo(std::max(0.0, tryAt));
            if (decodeNext(&m_cur) && (m_cur.t <= t + kSlack || tryAt <= 0)) break;
            if (tryAt <= 0) break;
        }
    }
    advanceTo(t);
    return m_cur.f;
}

QImage VideoReader::toImage(const AVFrame* f, int rotation, int maxHeight) {
    if (!f || f->width <= 0) return {};
    int w = f->width, h = f->height;
    if (f->sample_aspect_ratio.num > 0 && f->sample_aspect_ratio.den > 0)
        w = std::max(1, int(std::lround(w * av_q2d(f->sample_aspect_ratio))));
    if (maxHeight > 0 && h > maxHeight) { w = std::max(1, w * maxHeight / h); h = maxHeight; }
    ff::Ptr<SwsContext> sws(sws_getContext(f->width, f->height, AVPixelFormat(f->format), w, h, AV_PIX_FMT_RGBA,
                                           SWS_BILINEAR, nullptr, nullptr, nullptr));
    if (!sws) return {};
    bool hd = f->colorspace == AVCOL_SPC_BT709 || (f->colorspace == AVCOL_SPC_UNSPECIFIED && f->height >= 720);
    const int* coef = sws_getCoefficients(hd ? SWS_CS_ITU709 : SWS_CS_ITU601);
    sws_setColorspaceDetails(sws.get(), coef, f->color_range == AVCOL_RANGE_JPEG, coef, 1, 0, 1 << 16, 1 << 16);
    QImage img(w, h, QImage::Format_RGBA8888);
    uint8_t* dst[4] = {img.bits()};
    int stride[4] = {int(img.bytesPerLine())};
    sws_scale(sws.get(), f->data, f->linesize, 0, f->height, dst, stride);
    if (rotation) img = img.transformed(QTransform().rotate(rotation));
    return img;
}

}  // namespace rc
