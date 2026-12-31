#include "engine/Exporter.h"
#include "engine/AudioMixer.h"
#include "engine/Compositor.h"
#include "engine/FF.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <windows.h>

namespace rc {

using F = ExportSettings;

QString F::formatName(Format f) {
    switch (f) {
    case MP4_H264: return "MP4 (H.264) - plays everywhere";
    case MP4_HEVC: return "MP4 (H.265) - smaller files";
    case MOV_PRORES: return "MOV (ProRes 422) - for further editing";
    case WEBM_VP9: return "WebM (VP9) - for websites";
    case GIF: return "Animated GIF";
    case MP3: return "MP3 - sound only";
    case WAV: return "WAV - sound only, uncompressed";
    default: return {};
    }
}
QString F::extension(Format f) {
    static const char* e[] = {"mp4", "mp4", "mov", "webm", "gif", "mp3", "wav"};
    return e[f];
}

static double targetKbps(const F& s) {     // typical bitrate for a quality level, to estimate sizes
    if (s.bitrateKbps > 0) return s.bitrateKbps;
    double mpx = double(s.width) * s.height * s.fpsNum / s.fpsDen / 1e6;
    double k = s.quality == 0 ? 60 : s.quality == 2 ? 230 : 125;
    if (s.format == F::MP4_HEVC) k *= 0.6;
    if (s.format == F::WEBM_VP9) k *= 0.65;
    if (s.format == F::MOV_PRORES) k = 2300;
    if (s.format == F::GIF) k = 1500;
    return mpx * k;
}
double estimateBytes(const Project& p, const F& s) {
    double sec = p.toSeconds((s.to < 0 ? p.duration() : s.to) - s.from);
    double kbps = 0;
    if (F::hasVideo(s.format)) kbps += targetKbps(s);
    if (F::hasAudio(s.format)) kbps += s.format == F::WAV || s.format == F::MOV_PRORES ? 1536 : s.audioKbps;
    return sec * kbps * 125;
}

// ---------------------------------------------------------------- encoders
static ff::Ptr<AVCodecContext> openVideo(const QByteArray& name, const F& s, bool globalHeader, QString* error) {
    const AVCodec* codec = avcodec_find_encoder_by_name(name.constData());
    if (!codec) { *error = name + " is not available"; return nullptr; }
    ff::Ptr<AVCodecContext> c(avcodec_alloc_context3(codec));
    c->width = s.width;
    c->height = s.height;
    c->time_base = {s.fpsDen, s.fpsNum};
    c->framerate = {s.fpsNum, s.fpsDen};
    c->pix_fmt = name == "prores_ks" ? AV_PIX_FMT_YUV422P10LE : name.endsWith("_qsv") || name.endsWith("_amf") ? AV_PIX_FMT_NV12
               : name == "gif" ? AV_PIX_FMT_PAL8 : AV_PIX_FMT_YUV420P;
    if (name != "gif") {
        c->color_range = AVCOL_RANGE_MPEG;
        c->colorspace = AVCOL_SPC_BT709;
        c->color_primaries = AVCOL_PRI_BT709;
        c->color_trc = AVCOL_TRC_BT709;
        c->gop_size = std::max(1, int(std::lround(2.0 * s.fpsNum / s.fpsDen)));
    }
    if (globalHeader) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    AVDictionary* o = nullptr;
    auto set = [&](const char* k, const QByteArray& v) { av_dict_set(&o, k, v.constData(), 0); };
    int q = std::clamp(s.quality, 0, 2);
    bool rate = s.bitrateKbps > 0;
    if (rate && name != "gif" && name != "prores_ks") {
        c->bit_rate = qint64(s.bitrateKbps) * 1000;
        c->rc_max_rate = c->bit_rate * 3 / 2;
        c->rc_buffer_size = int(std::min<qint64>(c->bit_rate * 2, INT_MAX));
    }
    if (name == "libx264" || name == "libx265") {
        set("preset", q == 2 ? "medium" : "fast");
        if (!rate) set("crf", QByteArray::number((name == "libx265" ? 3 : 0) + (q == 0 ? 26 : q == 1 ? 21 : 17)));
        if (name == "libx265") set("x265-params", "log-level=error");
    } else if (name.endsWith("_nvenc")) {
        set("preset", q == 2 ? "p6" : "p5");
        set("rc", "vbr");
        set("spatial-aq", "1");
        if (!rate) { set("cq", QByteArray::number((name.startsWith("hevc") ? 3 : 0) + (q == 0 ? 29 : q == 1 ? 24 : 19))); c->bit_rate = 0; }
    } else if (name.endsWith("_amf")) {
        if (!rate) {
            QByteArray v = QByteArray::number(q == 0 ? 28 : q == 1 ? 23 : 18);
            set("rc", "cqp"); set("qp_i", v); set("qp_p", v); set("qp_b", v);
        }
    } else if (name.endsWith("_qsv")) {
        if (!rate) c->global_quality = q == 0 ? 28 : q == 1 ? 23 : 18;
    } else if (name == "libvpx-vp9") {
        set("deadline", "realtime");
        set("cpu-used", q == 2 ? "4" : "6");
        set("row-mt", "1");
        c->thread_count = std::min(16, int(std::thread::hardware_concurrency()));
        if (!rate) { c->bit_rate = 0; set("crf", QByteArray::number(q == 0 ? 38 : q == 1 ? 31 : 24)); }
    } else if (name == "prores_ks") {
        set("profile", q == 2 ? "3" : q == 1 ? "2" : "1");
        c->thread_count = 0;
    }
    int r = avcodec_open2(c.get(), codec, &o);
    av_dict_free(&o);
    if (r < 0) { *error = QString::fromUtf8(name) + ": " + ff::err(r); return nullptr; }
    return c;
}

QString hardwareEncoder(F::Format f) {
    if (f != F::MP4_H264 && f != F::MP4_HEVC) return {};
    static QMutex mx;
    static QHash<int, QString> known;
    QMutexLocker l(&mx);
    if (known.contains(f)) return known[f];
    QByteArray base = f == F::MP4_HEVC ? "hevc" : "h264";
    QString found;
    int level = av_log_get_level();
    av_log_set_level(AV_LOG_QUIET);     // encoders for other brands complain loudly
    for (const char* kind : {"_nvenc", "_qsv", "_amf"}) {
        F s;
        s.format = f;
        QString e;
        if (openVideo(base + kind, s, false, &e)) { found = QString::fromUtf8(base + kind); break; }
    }
    av_log_set_level(level);
    known[f] = found;
    return found;
}

// ---------------------------------------------------------------- output file
namespace {
struct Writer {
    AVFormatContext* fmt = nullptr;
    ff::Ptr<AVCodecContext> v, a;
    AVStream *vs = nullptr, *as = nullptr;
    ff::Ptr<AVPacket> pkt = ff::makePacket();
    bool header = false;
    ~Writer() {
        if (!fmt) return;
        if (fmt->pb) avio_closep(&fmt->pb);
        avformat_free_context(fmt);
    }
    QString send(AVCodecContext* c, AVStream* s, const AVFrame* f) {
        int r = avcodec_send_frame(c, f);
        if (r < 0 && r != AVERROR_EOF) return "Encoding failed: " + ff::err(r);
        for (;;) {
            r = avcodec_receive_packet(c, pkt.get());
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return {};
            if (r < 0) return "Encoding failed: " + ff::err(r);
            av_packet_rescale_ts(pkt.get(), c->time_base, s->time_base);
            if (!pkt->duration && c == v.get()) pkt->duration = av_rescale_q(1, c->time_base, s->time_base);
            pkt->stream_index = s->index;
            r = av_interleaved_write_frame(fmt, pkt.get());
            if (r < 0) return r == AVERROR(ENOSPC) ? "The disk is full." : "Writing the file failed: " + ff::err(r);
        }
    }
};
}  // namespace

QString Exporter::run(const Project& p, const F& in, QString* used) {
    F s = in;
    s.width = std::max(16, s.width & ~1);       // video formats need even sizes
    s.height = std::max(16, s.height & ~1);
    qint64 from = std::max<qint64>(0, s.from), to = s.to < 0 ? p.duration() : std::min(s.to, p.duration());
    if (to <= from) return "There is nothing to export: the timeline is empty.";
    const bool wantV = F::hasVideo(s.format), wantA = F::hasAudio(s.format);
    const double outFps = double(s.fpsNum) / s.fpsDen;
    const qint64 frames = std::max<qint64>(1, std::llround(p.toSeconds(to - from) * outFps));
    const qint64 firstSample = p.toSamples(from), samples = p.toSamples(to) - firstSample;

    const QString part = s.path + ".part";      // the real name appears only when everything worked
    static const char* muxer[] = {"mp4", "mp4", "mov", "webm", "gif", "mp3", "wav"};
    Writer w;
    int r = avformat_alloc_output_context2(&w.fmt, nullptr, muxer[s.format], part.toUtf8().constData());
    if (r < 0) return "Could not start the file: " + ff::err(r);
    bool gh = w.fmt->oformat->flags & AVFMT_GLOBALHEADER;

    // ---- video encoder, falling back to the processor when the graphics card says no
    if (wantV) {
        QByteArray name;
        QString err;
        switch (s.format) {
        case F::MP4_H264: name = "libx264"; break;
        case F::MP4_HEVC: name = "libx265"; break;
        case F::MOV_PRORES: name = "prores_ks"; break;
        case F::WEBM_VP9: name = "libvpx-vp9"; break;
        default: name = "gif"; break;
        }
        QString hw = s.hardware ? hardwareEncoder(s.format) : QString();
        if (!hw.isEmpty()) w.v = openVideo(hw.toUtf8(), s, gh, &err);
        if (w.v) *used = hw;
        else { w.v = openVideo(name, s, gh, &err); *used = QString::fromUtf8(name); }
        if (!w.v) return "No video encoder could be started. " + err;
        w.vs = avformat_new_stream(w.fmt, nullptr);
        avcodec_parameters_from_context(w.vs->codecpar, w.v.get());
        w.vs->time_base = w.v->time_base;
        w.vs->avg_frame_rate = w.v->framerate;
        if (s.format == F::MP4_HEVC) w.vs->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');  // what Apple players expect
    }
    // ---- audio encoder
    ff::Ptr<SwrContext> swr;
    int aframe = 1024;
    if (wantA) {
        const char* name = s.format == F::WEBM_VP9 ? "libopus" : s.format == F::MP3 ? "libmp3lame"
                         : s.format == F::WAV || s.format == F::MOV_PRORES ? "pcm_s16le" : "aac";
        const AVCodec* codec = avcodec_find_encoder_by_name(name);
        if (!codec) return QString("The sound encoder %1 is missing.").arg(name);
        w.a.reset(avcodec_alloc_context3(codec));
        w.a->sample_rate = kSampleRate;
        av_channel_layout_default(&w.a->ch_layout, 2);
        w.a->sample_fmt = !strcmp(name, "libopus") ? AV_SAMPLE_FMT_FLT : !strcmp(name, "pcm_s16le") ? AV_SAMPLE_FMT_S16 : AV_SAMPLE_FMT_FLTP;
        w.a->bit_rate = qint64(s.audioKbps) * 1000;
        w.a->time_base = {1, kSampleRate};
        if (gh) w.a->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        r = avcodec_open2(w.a.get(), codec, nullptr);
        if (r < 0) return "The sound encoder could not be started: " + ff::err(r);
        if (w.a->frame_size > 0) aframe = w.a->frame_size;
        w.as = avformat_new_stream(w.fmt, nullptr);
        avcodec_parameters_from_context(w.as->codecpar, w.a.get());
        w.as->time_base = w.a->time_base;
        SwrContext* sw = nullptr;
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        swr_alloc_set_opts2(&sw, &w.a->ch_layout, w.a->sample_fmt, kSampleRate, &st, AV_SAMPLE_FMT_FLT, kSampleRate, 0, nullptr);
        swr.reset(sw);
        if (!sw || swr_init(sw) < 0) return "The sound converter could not be started.";
        if (!wantV) *used = name;
    }
    r = avio_open(&w.fmt->pb, ("file:" + part).toUtf8().constData(), AVIO_FLAG_WRITE);
    if (r < 0) return "Can't write to this folder: " + ff::err(r);
    struct PartFile { QString path; ~PartFile() { if (!path.isEmpty()) QFile::remove(path); } } cleanup{part};
    // Declared after `cleanup`, so the file is closed before it is removed.
    struct Close { Writer& w; ~Close() { if (w.fmt && w.fmt->pb) avio_closep(&w.fmt->pb); } } closer{w};
    AVDictionary* mo = nullptr;
    if (s.format <= F::MOV_PRORES) av_dict_set(&mo, "movflags", "+faststart", 0);
    r = avformat_write_header(w.fmt, &mo);
    av_dict_free(&mo);
    if (r < 0) return "Could not start the file: " + ff::err(r);

    // ---- the encoder thread: takes finished pictures, adds the matching sound, writes the file
    std::mutex mx;
    std::condition_variable cv;
    std::deque<QImage> queue;
    bool done = false, stop = false;
    QString failure;

    AudioMixer mixer;
    std::vector<float> pcm(size_t(aframe) * 2);
    qint64 audioAt = 0;
    auto audioUntil = [&](qint64 end) -> QString {
        while (audioAt < end && audioAt < samples) {
            int n = int(std::min<qint64>(aframe, samples - audioAt));
            mixer.mix(p, firstSample + audioAt, n, pcm.data());
            auto f = ff::makeFrame();
            f->format = w.a->sample_fmt;
            f->sample_rate = kSampleRate;
            f->nb_samples = n;
            av_channel_layout_copy(&f->ch_layout, &w.a->ch_layout);
            if (av_frame_get_buffer(f.get(), 0) < 0) return QString("Out of memory.");
            const uint8_t* src = reinterpret_cast<const uint8_t*>(pcm.data());
            swr_convert(swr.get(), f->extended_data, n, &src, n);
            f->pts = audioAt;
            audioAt += n;
            QString e = w.send(w.a.get(), w.as, f.get());
            if (!e.isEmpty()) return e;
        }
        return QString();
    };

    auto encodeAll = [&]() -> QString {
        ff::Ptr<SwsContext> sws;
        ff::Ptr<AVFilterGraph> graph;
        AVFilterContext *gsrc = nullptr, *gsink = nullptr;
        if (wantV && s.format == F::GIF) {      // each picture gets its own 256 colours
            graph.reset(avfilter_graph_alloc());
            QByteArray args = QString("video_size=%1x%2:pix_fmt=bgra:time_base=%3/%4:pixel_aspect=1/1").arg(s.width).arg(s.height).arg(s.fpsDen).arg(s.fpsNum).toUtf8();
            avfilter_graph_create_filter(&gsrc, avfilter_get_by_name("buffer"), "in", args.constData(), nullptr, graph.get());
            avfilter_graph_create_filter(&gsink, avfilter_get_by_name("buffersink"), "out", nullptr, nullptr, graph.get());
            if (!gsrc || !gsink) return "The GIF palette filter is missing.";
            AVFilterInOut *outs = avfilter_inout_alloc(), *ins = avfilter_inout_alloc();
            outs->name = av_strdup("in"); outs->filter_ctx = gsrc; outs->pad_idx = 0; outs->next = nullptr;
            ins->name = av_strdup("out"); ins->filter_ctx = gsink; ins->pad_idx = 0; ins->next = nullptr;
            int e = avfilter_graph_parse_ptr(graph.get(), "split[a][b];[a]palettegen=stats_mode=single[p];[b][p]paletteuse=new=1:dither=sierra2_4a", &ins, &outs, nullptr);
            avfilter_inout_free(&ins);
            avfilter_inout_free(&outs);
            if (e < 0 || (e = avfilter_graph_config(graph.get(), nullptr)) < 0) return "The GIF palette filter failed: " + ff::err(e);
        } else if (wantV) {
            // BT.709, the standard for HD, in and out of the file.
            SwsContext* c = sws_alloc_context();
            av_opt_set_int(c, "srcw", s.width, 0); av_opt_set_int(c, "srch", s.height, 0);
            av_opt_set_int(c, "dstw", s.width, 0); av_opt_set_int(c, "dsth", s.height, 0);
            av_opt_set_int(c, "src_format", AV_PIX_FMT_BGRA, 0); av_opt_set_int(c, "dst_format", w.v->pix_fmt, 0);
            av_opt_set_int(c, "sws_flags", SWS_BILINEAR | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INP, 0);
            av_opt_set_int(c, "threads", 4, 0);
            sws.reset(c);
            if (sws_init_context(c, nullptr, nullptr) < 0) return "The colour converter could not be started.";
            // Only after starting it: the worker threads' converters are created there and need this too.
            const int* k = sws_getCoefficients(SWS_CS_ITU709);
            sws_setColorspaceDetails(c, k, 1, k, 0, 0, 1 << 16, 1 << 16);
        }
        qint64 n = 0;
        auto drainGif = [&]() -> QString {
            auto g = ff::makeFrame();
            while (av_buffersink_get_frame(gsink, g.get()) >= 0) {
                QString e = w.send(w.v.get(), w.vs, g.get());
                av_frame_unref(g.get());
                if (!e.isEmpty()) return e;
            }
            return {};
        };
        while (wantV) {
            QImage img;
            {
                std::unique_lock l(mx);
                cv.wait(l, [&] { return stop || done || !queue.empty(); });
                if (stop) return {};
                if (queue.empty()) break;
                img = std::move(queue.front());
                queue.pop_front();
            }
            cv.notify_all();
            auto f = ff::makeFrame();
            f->width = s.width;
            f->height = s.height;
            f->format = graph ? AV_PIX_FMT_BGRA : w.v->pix_fmt;
            if (av_frame_get_buffer(f.get(), 0) < 0) return "Out of memory.";
            f->pts = n;
            QString e;
            if (graph) {
                for (int y = 0; y < s.height; ++y) memcpy(f->data[0] + qptrdiff(y) * f->linesize[0], img.constScanLine(y), size_t(s.width) * 4);
                if (av_buffersrc_add_frame(gsrc, f.get()) < 0) return "The GIF palette filter failed.";
                e = drainGif();
            } else {
                // Threaded scaling works on whole frames.
                auto sf = ff::makeFrame();
                sf->width = s.width;
                sf->height = s.height;
                sf->format = AV_PIX_FMT_BGRA;
                if (av_frame_get_buffer(sf.get(), 0) < 0) return "Out of memory.";
                for (int y = 0; y < s.height; ++y) memcpy(sf->data[0] + qptrdiff(y) * sf->linesize[0], img.constScanLine(y), size_t(s.width) * 4);
                int c = sws_scale_frame(sws.get(), f.get(), sf.get());
                if (c < 0) return "Colour conversion failed: " + ff::err(c);
                f->pts = n;
                f->color_range = AVCOL_RANGE_MPEG;
                f->colorspace = AVCOL_SPC_BT709;
                f->color_primaries = AVCOL_PRI_BT709;
                f->color_trc = AVCOL_TRC_BT709;
                e = w.send(w.v.get(), w.vs, f.get());
            }
            if (!e.isEmpty()) return e;
            ++n;
            if (wantA) {
                e = audioUntil(std::llround(double(n) / outFps * kSampleRate));
                if (!e.isEmpty()) return e;
            }
        }
        if (graph) {
            if (av_buffersrc_add_frame(gsrc, nullptr) >= 0) {
                QString e = drainGif();
                if (!e.isEmpty()) return e;
            }
        }
        if (wantV) {
            QString e = w.send(w.v.get(), w.vs, nullptr);
            if (!e.isEmpty()) return e;
        }
        return {};
    };

    QElapsedTimer clock;
    clock.start();
    qint64 lastTick = 0;
    auto report = [&](double frac, double count) {
        if (clock.elapsed() - lastTick < 100) return;
        lastTick = clock.elapsed();
        double el = clock.elapsed() / 1000.0;
        emit progress(frac, count / el, frac > 0.002 ? el / frac * (1 - frac) : -1);
    };

    if (wantV) {
        Compositor comp;
        QString err;
        if (!comp.init(m_surface, &err)) return err;
        std::thread enc([&] {
            QString e = encodeAll();
            std::lock_guard l(mx);
            if (!e.isEmpty()) { failure = e; stop = true; }
            cv.notify_all();
        });
        const double step = p.fps() / outFps;
        Compositor::Options o;
        o.prewarm = true;
        for (qint64 i = 0; i < frames && !m_cancel; ++i) {
            // Take the timeline frame showing at the middle of this output frame.
            qint64 f = from + std::min(to - from - 1, qint64(std::floor((double(i) + 0.5) * step)));
            QImage img = comp.render(p, f, QSize(s.width, s.height), o);
            if (img.isNull()) { std::lock_guard l(mx); failure = "Drawing the picture failed."; stop = true; break; }
            {
                std::unique_lock l(mx);
                cv.wait(l, [&] { return stop || queue.size() < 6; });
                if (stop) break;
                queue.push_back(std::move(img));
            }
            cv.notify_all();
            report(double(i + 1) / frames, double(i + 1));
        }
        { std::lock_guard l(mx); done = true; if (m_cancel) stop = true; }
        cv.notify_all();
        enc.join();
        if (!failure.isEmpty()) return failure;
    }
    if (wantA && !m_cancel) {
        // The rest of the sound; everything, for sound-only formats.
        while (audioAt < samples && !m_cancel) {
            QString e = audioUntil(audioAt + kSampleRate);
            if (!e.isEmpty()) return e;
            report(double(audioAt) / samples, double(audioAt) / kSampleRate * outFps);
        }
        QString e = w.send(w.a.get(), w.as, nullptr);
        if (!e.isEmpty()) return e;
    }
    if (m_cancel) return "cancelled";
    r = av_write_trailer(w.fmt);
    if (r < 0) return "Finishing the file failed: " + ff::err(r);
    r = avio_closep(&w.fmt->pb);
    if (r < 0) return "Finishing the file failed: " + ff::err(r);
    // Swap the finished file in; an existing one is only replaced at this point.
    if (!MoveFileExW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(part).utf16()),
                     reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(s.path).utf16()), MOVEFILE_REPLACE_EXISTING)) {
        cleanup.path.clear();
        return "The video is ready but could not be renamed (is the old file open somewhere?). It is saved as " + QDir::toNativeSeparators(part);
    }
    cleanup.path.clear();
    return {};
}

Exporter::Exporter(QObject* parent) : QObject(parent), m_surface(Compositor::createSurface()) {}
Exporter::~Exporter() {
    m_cancel = true;
    if (m_thread.joinable()) m_thread.join();
}
void Exporter::start(ProjectPtr p, const ExportSettings& s) {
    if (m_running) return;
    if (m_thread.joinable()) m_thread.join();
    m_cancel = false;
    m_running = true;
    m_thread = std::thread([this, p, s] {
        QString encoder, e = run(*p, s, &encoder);
        QMetaObject::invokeMethod(this, [this, e, encoder] {
            m_running = false;
            emit finished(e.isEmpty(), e.isEmpty() ? encoder : e);
        }, Qt::QueuedConnection);
    });
}

}  // namespace rc
