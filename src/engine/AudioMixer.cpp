#include "engine/AudioMixer.h"
#include "core/Edit.h"
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace rc {

// ---------------------------------------------------------------- one clip's sound
struct AudioMixer::Voice {
    QString path;
    AudioReader reader;
    bool ok = false;
    quint64 lastUsed = 0;

    // Filter chain for speed, pitch, tone and noise reduction. Sequential only: any jump rebuilds it.
    QString chain;
    ff::Ptr<AVFilterGraph> graph;
    AVFilterContext *src = nullptr, *sink = nullptr;
    qint64 fed = 0;             // next input sample to feed
    qint64 inPts = 0;
    qint64 next = INT64_MIN;    // clip-relative output sample the chain will produce next
    std::vector<float> fifo;

    static QString chainFor(const Clip& c) {
        QStringList f;
        double pitch = std::pow(2.0, c.pitch / 12.0);
        if (std::abs(c.pitch) > 0.01) f << QString("asetrate=%1").arg(int(std::lround(kSampleRate * pitch))) << QString("aresample=%1").arg(kSampleRate);
        double tempo = std::abs(c.pitch) > 0.01 ? c.speed / pitch : c.speed;
        while (tempo < 0.5) { f << "atempo=0.5"; tempo /= 0.5; }
        while (tempo > 100) { f << "atempo=100"; tempo /= 100; }
        if (std::abs(tempo - 1) > 1e-6) f << QString("atempo=%1").arg(tempo, 0, 'f', 8);
        if (c.denoise) f << "afftdn=nr=20:nf=-35:tn=1";
        if (std::abs(c.bass) > 0.05) f << QString("bass=g=%1:f=110").arg(c.bass);
        if (std::abs(c.treble) > 0.05) f << QString("treble=g=%1:f=5000").arg(c.treble);
        return f.join(',');
    }

    // Source samples in playing order: index 0 is the first sample heard at the clip's start.
    void readOrdered(const Clip& c, const Project& p, qint64 i, int n, float* out) {
        qint64 base = std::llround(c.in * kSampleRate);
        if (!c.reverse) { reader.read(base + i, n, out); return; }
        qint64 len = std::llround(double(p.toSamples(c.dur)) * c.speed);
        reader.read(base + len - i - n, n, out);
        for (int a = 0, b = n - 1; a < b; ++a, --b) {
            std::swap(out[a * 2], out[b * 2]);
            std::swap(out[a * 2 + 1], out[b * 2 + 1]);
        }
    }

    bool build(const QString& spec) {
        graph.reset(avfilter_graph_alloc());
        QByteArray args = QString("sample_rate=%1:sample_fmt=flt:channel_layout=stereo:time_base=1/%1").arg(kSampleRate).toUtf8();
        if (avfilter_graph_create_filter(&src, avfilter_get_by_name("abuffer"), "in", args.constData(), nullptr, graph.get()) < 0) return false;
        if (avfilter_graph_create_filter(&sink, avfilter_get_by_name("abuffersink"), "out", nullptr, nullptr, graph.get()) < 0) return false;
        AVFilterInOut *outs = avfilter_inout_alloc(), *ins = avfilter_inout_alloc();
        outs->name = av_strdup("in"); outs->filter_ctx = src; outs->pad_idx = 0; outs->next = nullptr;
        ins->name = av_strdup("out"); ins->filter_ctx = sink; ins->pad_idx = 0; ins->next = nullptr;
        QByteArray full = (spec + QString(",aformat=sample_fmts=flt:sample_rates=%1:channel_layouts=stereo").arg(kSampleRate)).toUtf8();
        int r = avfilter_graph_parse_ptr(graph.get(), full.constData(), &ins, &outs, nullptr);
        avfilter_inout_free(&ins);
        avfilter_inout_free(&outs);
        return r >= 0 && avfilter_graph_config(graph.get(), nullptr) >= 0;
    }

    void render(const Clip& c, const Project& p, qint64 off, int n, float* out) {
        QString spec = chainFor(c);
        if (spec.isEmpty()) {
            next = INT64_MIN;
            readOrdered(c, p, off, n, out);
            return;
        }
        QString key = spec + QString("|%1|%2|%3").arg(c.in, 0, 'g', 12).arg(c.reverse ? c.dur : 0).arg(c.reverse);
        if (key != chain || next != off || !graph) {
            // Noise reduction learns as it goes: run it up so the sound is the same wherever you start.
            int warm = c.denoise ? kSampleRate / 2 : 0;
            chain = key;
            fifo.clear();
            inPts = 0;
            fed = std::llround(double(off - warm) * c.speed);
            if (!build(spec)) { graph.reset(); std::memset(out, 0, sizeof(float) * 2 * size_t(n)); return; }
            if (warm) { fill(c, p, warm); fifo.erase(fifo.begin(), fifo.begin() + std::min(fifo.size(), size_t(warm) * 2)); }
        }
        fill(c, p, n);
        size_t have = std::min(fifo.size(), size_t(n) * 2);
        std::memcpy(out, fifo.data(), have * sizeof(float));
        std::memset(out + have, 0, (size_t(n) * 2 - have) * sizeof(float));
        fifo.erase(fifo.begin(), fifo.begin() + have);
        next = off + n;
    }

    void fill(const Clip& c, const Project& p, int n) {
        auto got = ff::makeFrame();
        for (int guard = 0; fifo.size() < size_t(n) * 2 && guard < 20000; ++guard) {
            int r = av_buffersink_get_frame(sink, got.get());
            if (r >= 0) {
                const float* d = reinterpret_cast<const float*>(got->data[0]);
                fifo.insert(fifo.end(), d, d + got->nb_samples * 2);
                av_frame_unref(got.get());
                continue;
            }
            if (r != AVERROR(EAGAIN)) return;
            auto in = ff::makeFrame();
            in->format = AV_SAMPLE_FMT_FLT;
            in->sample_rate = kSampleRate;
            in->nb_samples = 2048;
            av_channel_layout_default(&in->ch_layout, 2);
            if (av_frame_get_buffer(in.get(), 0) < 0) return;
            readOrdered(c, p, fed, in->nb_samples, reinterpret_cast<float*>(in->data[0]));
            in->pts = inPts;
            inPts += in->nb_samples;
            fed += in->nb_samples;
            if (av_buffersrc_add_frame(src, in.get()) < 0) return;
        }
    }
};

AudioMixer::AudioMixer() = default;
AudioMixer::~AudioMixer() = default;

AudioMixer::Voice* AudioMixer::voiceFor(const Project& p, const Clip& c) {
    const MediaItem* m = p.mediaById(c.mediaId);
    if (!m || !m->hasAudio || m->missing) return nullptr;
    auto& v = m_voices[c.id];
    if (!v || v->path != m->path) {
        v = std::make_unique<Voice>();
        v->path = m->path;
        v->ok = v->reader.open(m->path);
    }
    v->lastUsed = m_tick;
    return v->ok ? v.get() : nullptr;
}

// ---------------------------------------------------------------- mixing
void AudioMixer::mix(const Project& p, qint64 pos, int n, float* out) {
    std::memset(out, 0, sizeof(float) * 2 * size_t(n));
    ++m_tick;
    // Short blocks keep volume keyframes and fades smooth.
    for (int done = 0; done < n;) {
        int k = std::min(512, n - done);
        mixBlock(p, pos + done, k, out + done * 2);
        done += k;
    }
    for (int i = 0; i < n * 2; ++i) {   // rounded off instead of clipped when tracks add up too loud
        float a = std::fabs(out[i]);
        if (a > 0.9f) out[i] = std::copysign(0.9f + 0.1f * std::tanh((a - 0.9f) / 0.1f), out[i]);
    }
    for (auto it = m_voices.begin(); it != m_voices.end();)
        it = m_tick - it->second->lastUsed > 400 ? m_voices.erase(it) : std::next(it);
}

void AudioMixer::mixBlock(const Project& p, qint64 pos, int n, float* out) {
    m_tmp.resize(size_t(n) * 2);
    const double framesPerSample = p.fps() / kSampleRate;
    for (const auto& t : p.tracks) {
        if (t.muted || t.volume <= 0) continue;
        QVector<edit::TransSpan> spans;
        bool spansReady = false;
        for (const auto& c : t.clips) {
            if (c.muted || c.freeze || (c.kind != ClipKind::Video && c.kind != ClipKind::Audio)) continue;
            qint64 a = c.start, b = c.end();
            // Transitions reach past the cut by at most half their length.
            qint64 pad = std::max<qint64>(c.transIn.dur, 0) + 1;
            if (p.toSamples(b) + kSampleRate * 30 < pos || p.toSamples(a - pad) > pos + n) continue;
            if (!spansReady) { spans = edit::transitions(p, t); spansReady = true; }
            const edit::TransSpan *in = nullptr, *outSpan = nullptr;
            for (const auto& s : spans) {
                bool cross = s.from && s.to;
                if (!cross && c.kind != ClipKind::Audio) continue;   // a picture-only fade leaves sound alone
                if (s.to && s.to->id == c.id) { in = &s; a = std::min(a, s.a); }
                if (s.from && s.from->id == c.id) { outSpan = &s; b = std::max(b, s.b); }
            }
            qint64 sa = p.toSamples(a), sb = p.toSamples(b);
            qint64 from = std::max(pos, sa), to = std::min(pos + n, sb);
            if (from >= to) continue;
            Voice* v = voiceFor(p, c);
            if (!v) continue;
            int k = int(to - from);
            qint64 origin = p.toSamples(c.start);
            v->render(c, p, from - origin, k, m_tmp.data());

            double f0 = double(from - origin) * framesPerSample, f1 = double(to - origin) * framesPerSample;
            double g0 = c.volume.at(f0) * t.volume, g1 = c.volume.at(f1) * t.volume;
            float left = float(std::min(1.0, 1 - c.pan)), right = float(std::min(1.0, 1 + c.pan));
            float* dst = out + (from - pos) * 2;
            for (int i = 0; i < k; ++i) {
                double x = double(i) / k, f = f0 + (f1 - f0) * x, g = g0 + (g1 - g0) * x;
                if (c.fadeIn > 0 && f < c.fadeIn) g *= std::max(0.0, f / c.fadeIn);
                if (c.fadeOut > 0 && f > c.dur - c.fadeOut) g *= std::max(0.0, (c.dur - f) / c.fadeOut);
                double tl = f + c.start;
                if (in && tl < in->b) g *= std::sin(M_PI_2 * std::clamp((tl - in->a) / double(in->b - in->a), 0.0, 1.0));
                if (outSpan && tl >= outSpan->a) g *= std::cos(M_PI_2 * std::clamp((tl - outSpan->a) / double(outSpan->b - outSpan->a), 0.0, 1.0));
                dst[i * 2] += m_tmp[size_t(i) * 2] * float(g) * left;
                dst[i * 2 + 1] += m_tmp[size_t(i) * 2 + 1] * float(g) * right;
            }
        }
    }
}

}  // namespace rc
