#include "engine/AudioReader.h"
#include "core/Model.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace rc {

bool AudioReader::open(const QString& path, QString* error) {
    m_fmt = ff::openInput(path, error);
    if (!m_fmt) return false;
    const AVCodec* codec = nullptr;
    m_stream = av_find_best_stream(m_fmt.get(), AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (m_stream < 0 || !codec) {
        if (error) *error = "No sound that can be decoded.";
        return false;
    }
    for (unsigned i = 0; i < m_fmt->nb_streams; ++i)
        if (int(i) != m_stream) m_fmt->streams[i]->discard = AVDISCARD_ALL;
    m_dec.reset(avcodec_alloc_context3(codec));
    avcodec_parameters_to_context(m_dec.get(), m_fmt->streams[m_stream]->codecpar);
    m_dec->pkt_timebase = m_fmt->streams[m_stream]->time_base;
    int r = avcodec_open2(m_dec.get(), codec, nullptr);
    if (r < 0) {
        if (error) *error = ff::err(r);
        return false;
    }
    m_origin = ff::originOf(m_fmt.get());
    m_pkt = ff::makePacket();
    m_frame = ff::makeFrame();
    return true;
}

void AudioReader::seekTo(qint64 pos) {
    AVStream* s = m_fmt->streams[m_stream];
    // Start a little early: codecs like AAC and MP3 need a packet or two to settle.
    double t = std::max(0.0, double(pos) / kSampleRate - 0.15);
    qint64 ts = qint64(std::floor((t + m_origin) / av_q2d(s->time_base)));
    if (pos <= 0) ts = INT64_MIN / 2;
    if (avformat_seek_file(m_fmt.get(), m_stream, INT64_MIN, ts, std::max<qint64>(ts, 0), AVSEEK_FLAG_BACKWARD) < 0)
        av_seek_frame(m_fmt.get(), -1, 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(m_dec.get());
    m_swr.reset();
    m_buf.clear();
    m_eof = m_draining = m_started = false;
}

void AudioReader::append(const uint8_t** data, int samples) {
    int room = int(swr_get_out_samples(m_swr.get(), samples));
    if (room <= 0) return;
    size_t old = m_buf.size();
    m_buf.resize(old + size_t(room) * 2);
    uint8_t* dst = reinterpret_cast<uint8_t*>(m_buf.data() + old);
    int got = swr_convert(m_swr.get(), &dst, room, data, samples);
    m_buf.resize(old + size_t(std::max(0, got)) * 2);
}

bool AudioReader::decodeMore() {
    while (!m_eof) {
        int r = avcodec_receive_frame(m_dec.get(), m_frame.get());
        if (r == 0) {
            if (!m_swr) {
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO, in{};
                if (m_frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                    av_channel_layout_default(&in, std::max(1, m_frame->ch_layout.nb_channels));
                else
                    av_channel_layout_copy(&in, &m_frame->ch_layout);
                SwrContext* s = nullptr;
                swr_alloc_set_opts2(&s, &stereo, AV_SAMPLE_FMT_FLT, kSampleRate, &in, AVSampleFormat(m_frame->format),
                                    m_frame->sample_rate, 0, nullptr);
                av_channel_layout_uninit(&in);
                m_swr.reset(s);
                if (!s || swr_init(s) < 0) { m_eof = true; return false; }
            }
            qint64 ts = m_frame->best_effort_timestamp;
            if (ts != AV_NOPTS_VALUE) {
                double t = ts * av_q2d(m_fmt->streams[m_stream]->time_base) - m_origin;
                qint64 at = std::llround(t * kSampleRate);
                if (!m_started) {
                    m_bufPos = at;
                } else {
                    // Holes in the recording become silence, so sound never slides against picture.
                    qint64 expect = bufEnd() + swr_get_delay(m_swr.get(), kSampleRate);
                    qint64 gap = at - expect;
                    if (gap > kSampleRate / 20 && gap < qint64(kSampleRate) * 600)
                        m_buf.resize(m_buf.size() + size_t(gap) * 2, 0.f);
                }
            } else if (!m_started) {
                m_bufPos = 0;
            }
            m_started = true;
            append(const_cast<const uint8_t**>(m_frame->extended_data), m_frame->nb_samples);
            return true;
        }
        if (r != AVERROR(EAGAIN)) {
            if (m_swr) append(nullptr, 0);
            m_eof = true;
            return false;
        }
        for (;;) {
            r = av_read_frame(m_fmt.get(), m_pkt.get());
            if (r < 0) {
                if (!m_draining) avcodec_send_packet(m_dec.get(), nullptr);
                m_draining = true;
                break;
            }
            bool ours = m_pkt->stream_index == m_stream;
            if (ours) avcodec_send_packet(m_dec.get(), m_pkt.get());
            av_packet_unref(m_pkt.get());
            if (ours) break;
        }
    }
    return false;
}

void AudioReader::read(qint64 pos, int n, float* out) {
    std::memset(out, 0, sizeof(float) * 2 * size_t(n));
    if (!m_dec || n <= 0 || pos + n <= 0) return;
    bool have = m_started && pos >= m_bufPos && pos <= bufEnd() + kSampleRate;
    if (!have && !(m_started && m_eof && pos >= bufEnd())) {
        seekTo(pos);
        // If the seek overshot, go back further until the buffer starts at or before `pos`.
        for (qint64 back = kSampleRate / 2; decodeMore() && m_bufPos > std::max<qint64>(pos, 0) && back < qint64(kSampleRate) * 64; back *= 4) {
            if (pos - back <= 0) { seekTo(0); decodeMore(); break; }
            seekTo(pos - back);
        }
    }
    while (bufEnd() < pos + n && decodeMore()) {}
    qint64 a = std::max(pos, m_bufPos), b = std::min(pos + n, bufEnd());
    if (b > a) std::memcpy(out + (a - pos) * 2, m_buf.data() + (a - m_bufPos) * 2, sizeof(float) * 2 * size_t(b - a));
    // Keep two seconds behind the read position for overlapping reads.
    qint64 keep = pos - 2 * kSampleRate;
    if (keep > m_bufPos + 4 * kSampleRate) {
        qint64 drop = std::min(keep - m_bufPos, bufEnd() - m_bufPos);
        m_buf.erase(m_buf.begin(), m_buf.begin() + drop * 2);
        m_bufPos += drop;
    }
}

}  // namespace rc
