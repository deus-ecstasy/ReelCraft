#include "engine/Sfx.h"
#include "core/Model.h"
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <vector>

namespace rc {

QStringList sfxNames() {
    return {"Whoosh", "Pop", "Click", "Ding", "Beep", "Boom", "Riser", "Camera shutter", "Countdown", "Error buzz", "Coin", "Heartbeat", "Wind", "Typing"};
}

static std::vector<float> make(const QString& n) {
    const double sr = kSampleRate, tau = 2 * M_PI;
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> uni(-1, 1);
    auto gen = [&](double sec, const std::function<double(double)>& f) {
        std::vector<float> v(size_t(sec * sr));
        for (size_t i = 0; i < v.size(); ++i) v[i] = float(f(double(i) / sr));
        return v;
    };
    // Noise through a resonant band-pass whose pitch can move.
    double lp = 0, bp = 0;
    auto band = [&](double freq, double q) {
        double f = 2 * std::sin(M_PI * std::min(freq, sr / 7) / sr), in = uni(rng);
        lp += f * bp;
        bp += f * (in - lp - bp / q);
        return bp;
    };
    double phase = 0;
    auto sweep = [&](double freq) { phase += tau * freq / sr; return std::sin(phase); };

    if (n == "Whoosh") return gen(0.7, [&](double t) { double e = std::pow(std::sin(M_PI * t / 0.7), 2); return band(350 + 2600 * e, 1.6) * e * 0.9; });
    if (n == "Pop") return gen(0.14, [&](double t) { return sweep(180 + 900 * std::exp(-t * 45)) * std::exp(-t * 32); });
    if (n == "Click") return gen(0.05, [&](double t) { return (band(3200, 2) + 0.5 * std::sin(tau * 1900 * t)) * std::exp(-t * 160); });
    if (n == "Ding") return gen(1.6, [&](double t) { return 0.45 * (std::sin(tau * 1568 * t) + 0.5 * std::sin(tau * 3136 * t) * std::exp(-t * 3) + 0.3 * std::sin(tau * 4710 * t) * std::exp(-t * 6)) * std::exp(-t * 3.2); });
    if (n == "Beep") return gen(0.35, [&](double t) { return 0.6 * std::sin(tau * 1000 * t) * std::min({1.0, t * 200, (0.35 - t) * 200}); });
    if (n == "Boom") return gen(2.0, [&](double t) { return std::tanh(1.8 * (sweep(38 + 70 * std::exp(-t * 9)) * std::exp(-t * 2.3) + band(180, 0.8) * 0.5 * std::exp(-t * 6))); });
    if (n == "Riser") return gen(3.0, [&](double t) { double k = t / 3; return (sweep(110 * std::pow(8.0, k)) * 0.35 + band(400 + 5000 * k * k, 2.2) * 0.55) * k * k * std::min(1.0, (3 - t) * 60); });
    if (n == "Camera shutter") return gen(0.28, [&](double t) { auto hit = [&](double at) { return t >= at ? std::exp(-(t - at) * 95) : 0; }; return band(2600, 1.2) * (hit(0) + 0.8 * hit(0.11)); });
    if (n == "Countdown") return gen(4.0, [&](double t) { double s = std::fmod(t, 1.0); bool last = t >= 3; double len = last ? 0.8 : 0.14; return s < len ? 0.55 * std::sin(tau * (last ? 1320 : 880) * t) * std::min({1.0, s * 300, (len - s) * 300}) : 0; });
    if (n == "Error buzz") return gen(0.5, [&](double t) { double g = std::fmod(t, 0.25) < 0.2 ? 1 : 0; return 0.35 * g * std::tanh(4 * std::sin(tau * 130 * t)) * std::min(1.0, (0.5 - t) * 100); });
    if (n == "Coin") return gen(0.7, [&](double t) { double f = t < 0.08 ? 988 : 1319; return 0.35 * std::tanh(2 * std::sin(tau * f * t)) * (t < 0.08 ? 1 : std::exp(-(t - 0.08) * 6)); });
    if (n == "Heartbeat") return gen(1.8, [&](double t) { double s = std::fmod(t, 0.9); auto b = [&](double at, double g) { return s >= at ? g * std::sin(tau * 52 * (s - at)) * std::exp(-(s - at) * 18) : 0; }; return b(0.02, 1.0) + b(0.24, 0.7); });
    if (n == "Wind") return gen(5.0, [&](double t) { double g = 0.5 + 0.3 * std::sin(tau * 0.31 * t) + 0.2 * std::sin(tau * 0.73 * t + 1); return band(280 + 420 * g, 3) * (0.35 + 0.65 * g) * std::min({1.0, t * 1.5, (5 - t) * 1.5}); });
    if (n == "Typing") {
        std::vector<double> at;
        for (double t = 0.02; t < 2.3; t += 0.11 + 0.055 * uni(rng)) at.push_back(t);
        return gen(2.5, [&](double t) { double e = 0; for (double a : at) if (t >= a) e += std::exp(-(t - a) * 170); return band(2300, 1.5) * std::min(e, 1.0); });
    }
    return {};
}

QString sfxFile(const QString& name) {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/sfx";
    QString path = dir + "/" + name + ".wav";
    if (QFile::exists(path)) return path;
    std::vector<float> s = make(name);
    if (s.empty() || !QDir().mkpath(dir)) return {};
    float peak = 0.001f;
    for (float v : s) peak = std::max(peak, std::fabs(v));
    QByteArray b;
    auto u32 = [&](quint32 v) { v = qToLittleEndian(v); b.append(reinterpret_cast<char*>(&v), 4); };
    auto u16 = [&](quint16 v) { v = qToLittleEndian(v); b.append(reinterpret_cast<char*>(&v), 2); };
    quint32 bytes = quint32(s.size() * 2);
    b.append("RIFF"); u32(36 + bytes); b.append("WAVEfmt "); u32(16); u16(1); u16(1); u32(kSampleRate); u32(kSampleRate * 2);
    u16(2); u16(16); b.append("data"); u32(bytes);
    for (float v : s) u16(quint16(qint16(std::lround(v / peak * 0.8f * 32767))));
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(b) != b.size()) return {};
    return path;
}

}  // namespace rc
