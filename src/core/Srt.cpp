#include "core/Srt.h"
#include "core/Edit.h"
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace rc {

QVector<Cue> parseSrt(const QString& raw) {
    QString text = raw;
    text.replace("\r\n", "\n").replace('\r', '\n');
    static const QRegularExpression time(
        R"((\d+):(\d+):(\d+)[,.](\d{1,3})\s*-->\s*(\d+):(\d+):(\d+)[,.](\d{1,3}))");
    static const QRegularExpression tags("<[^>]*>|\\{\\\\[^}]*\\}");
    QVector<Cue> out;
    QStringList lines = text.split('\n');
    for (int i = 0; i < lines.size(); ++i) {
        auto m = time.match(lines[i]);
        if (!m.hasMatch()) continue;
        auto sec = [&](int g) {
            return m.captured(g).toInt() * 3600 + m.captured(g + 1).toInt() * 60 + m.captured(g + 2).toInt() +
                   m.captured(g + 3).leftJustified(3, '0').toInt() / 1000.0;
        };
        Cue c{sec(1), sec(5), {}};
        QStringList body;
        while (i + 1 < lines.size() && !lines[i + 1].trimmed().isEmpty() && !time.match(lines[i + 1]).hasMatch())
            body << lines[++i].trimmed();
        c.text = body.join('\n').remove(tags);
        if (c.to > c.from && !c.text.isEmpty()) out.append(c);
    }
    std::stable_sort(out.begin(), out.end(), [](const Cue& a, const Cue& b) { return a.from < b.from; });
    return out;
}

static QString stamp(double s) {
    qint64 ms = std::llround(s * 1000);
    return QString("%1:%2:%3,%4").arg(ms / 3600000, 2, 10, QChar('0')).arg(ms / 60000 % 60, 2, 10, QChar('0'))
        .arg(ms / 1000 % 60, 2, 10, QChar('0')).arg(ms % 1000, 3, 10, QChar('0'));
}
QString writeSrt(const QVector<Cue>& cues) {
    QString out;
    for (int i = 0; i < cues.size(); ++i)
        out += QString("%1\n%2 --> %3\n%4\n\n").arg(i + 1).arg(stamp(cues[i].from), stamp(cues[i].to), cues[i].text);
    return out;
}

int addSubtitles(Project& p, const QVector<Cue>& cues) {
    if (cues.isEmpty()) return 0;
    Track& t = p.tracks[edit::addTrack(p, TrackKind::Video)];
    int n = 0;
    qint64 prevEnd = 0;
    for (const auto& q : cues) {
        Clip c;
        c.kind = ClipKind::Title;
        c.name = "Subtitle";
        c.text.text = q.text;
        c.text.size = 54;
        c.text.outlineW = 4;
        c.text.bold = true;
        c.start = std::max(prevEnd, p.toFrames(q.from));
        c.dur = p.toFrames(q.to) - c.start;
        c.y = Anim(0.38);
        if (c.dur < 1) continue;
        prevEnd = c.end();
        c.id = p.newId();
        t.clips.append(c);
        ++n;
    }
    return n;
}

QVector<Cue> collectTitles(const Project& p) {
    QVector<Cue> out;
    for (const auto& t : p.tracks)
        for (const auto& c : t.clips)
            if (c.kind == ClipKind::Title && !t.hidden && !c.text.text.trimmed().isEmpty())
                out.append({p.toSeconds(c.start), p.toSeconds(c.end()), c.text.text.trimmed()});
    std::stable_sort(out.begin(), out.end(), [](const Cue& a, const Cue& b) { return a.from < b.from; });
    return out;
}

}  // namespace rc
