#include "engine/MediaProbe.h"
#include "engine/FF.h"
#include "engine/VideoReader.h"
#include <QFileInfo>
#include <QImageReader>
#include <cmath>

namespace rc {

static const QStringList kVideo{"mp4", "mov", "m4v", "mkv", "webm", "avi", "wmv", "flv", "mpg", "mpeg", "ts", "mts",
                                "m2ts", "3gp", "ogv", "gif", "vob", "mxf"};
static const QStringList kAudio{"mp3", "wav", "m4a", "aac", "flac", "ogg", "opus", "wma", "aiff", "aif"};
static const QStringList kImage{"png", "jpg", "jpeg", "bmp", "webp", "tif", "tiff", "tga"};

QStringList mediaPatterns() {
    QStringList out;
    for (const auto* l : {&kVideo, &kAudio, &kImage})
        for (const auto& e : *l) out << "*." + e;
    return out;
}
bool looksLikeMedia(const QString& path) {
    QString e = QFileInfo(path).suffix().toLower();
    return kVideo.contains(e) || kAudio.contains(e) || kImage.contains(e);
}

QImage loadStill(const QString& path, int maxSide) {
    QImageReader r(path);
    r.setAutoTransform(true);
    r.setAllocationLimit(1024);
    QSize s = r.size();
    if (s.isValid() && std::max(s.width(), s.height()) > maxSide) r.setScaledSize(s.scaled(maxSide, maxSide, Qt::KeepAspectRatio));
    QImage img = r.read();
    if (img.isNull()) {
        // Formats Qt has no plugin for (webp, tiff, tga): let FFmpeg have a go.
        VideoReader v;
        if (v.open(path)) {
            if (auto f = v.frameAt(0)) img = VideoReader::toImage(f.get(), v.rotation());
        }
    }
    if (img.isNull()) return img;
    if (std::max(img.width(), img.height()) > maxSide)
        img = img.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

bool probeMedia(const QString& path, MediaItem* m, QString* error) {
    QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) {
        if (error) *error = "File not found.";
        return false;
    }
    m->path = QDir::cleanPath(fi.absoluteFilePath());
    m->name = fi.fileName();

    QString e;
    auto fmt = ff::openInput(m->path, &e);
    if (!fmt) {
        if (error) *error = e;
        return false;
    }
    int v = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int a = av_find_best_stream(fmt.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    // Cover art in a song is not video.
    if (v >= 0 && (fmt->streams[v]->disposition & AV_DISPOSITION_ATTACHED_PIC)) v = -1;

    if (kImage.contains(fi.suffix().toLower())) {
        QImage img = loadStill(m->path, 16384);
        if (img.isNull()) {
            if (error) *error = "The picture could not be read.";
            return false;
        }
        m->isImage = m->hasVideo = true;
        m->hasAudio = false;
        m->width = img.width();
        m->height = img.height();
        m->videoCodec = fi.suffix().toUpper();
        return true;
    }
    if (v < 0 && a < 0) {
        if (error) *error = "No video or sound in this file.";
        return false;
    }
    m->duration = fmt->duration > 0 ? fmt->duration / double(AV_TIME_BASE) : 0;
    if (v >= 0) {
        AVStream* s = fmt->streams[v];
        if (!avcodec_find_decoder(s->codecpar->codec_id)) {
            if (error) *error = "Unsupported video format.";
            return false;
        }
        m->hasVideo = true;
        m->videoCodec = QString::fromUtf8(avcodec_get_name(s->codecpar->codec_id)).toUpper();
        AVRational fr = av_guess_frame_rate(fmt.get(), s, nullptr);
        m->fps = fr.num && fr.den ? av_q2d(fr) : 0;
        double w = s->codecpar->width, h = s->codecpar->height;
        AVRational sar = av_guess_sample_aspect_ratio(fmt.get(), s, nullptr);
        if (sar.num > 0 && sar.den > 0) w = w * sar.num / sar.den;
        int rot = streamRotation(s);
        if (rot == 90 || rot == 270) std::swap(w, h);
        m->width = int(std::lround(w));
        m->height = int(std::lround(h));
        if (m->duration <= 0 && s->duration > 0) m->duration = s->duration * av_q2d(s->time_base);
        if (m->width <= 0 || m->height <= 0) {
            if (error) *error = "The video has no picture size.";
            return false;
        }
    }
    if (a >= 0) {
        AVStream* s = fmt->streams[a];
        m->hasAudio = avcodec_find_decoder(s->codecpar->codec_id) != nullptr;
        m->audioCodec = QString::fromUtf8(avcodec_get_name(s->codecpar->codec_id)).toUpper();
    }
    if (m->duration <= 0) {
        // Some streams (raw or cut-off recordings) carry no length: read through and find the end.
        auto pkt = ff::makePacket();
        double last = 0;
        while (av_read_frame(fmt.get(), pkt.get()) >= 0) {
            AVStream* s = fmt->streams[pkt->stream_index];
            qint64 ts = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
            if (ts != AV_NOPTS_VALUE) last = std::max(last, (ts + pkt->duration) * av_q2d(s->time_base));
            av_packet_unref(pkt.get());
        }
        m->duration = last - ff::originOf(fmt.get());
    }
    if (m->duration <= 0) {
        if (error) *error = "The file is empty or damaged.";
        return false;
    }
    return true;
}

}  // namespace rc
