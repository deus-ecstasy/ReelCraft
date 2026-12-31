#include "engine/AudioDevice.h"
#include "core/Model.h"
#include <QFile>
#include <QtEndian>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include <windows.h>
#include <initguid.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

namespace rc {

namespace {
template <class T> struct Com {     // minimal COM pointer
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    T** put() { return &p; }
    void** putv() { return reinterpret_cast<void**>(&p); }
};
struct ComInit {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComInit() { if (SUCCEEDED(hr)) CoUninitialize(); }
};
struct Event {
    HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Event() { CloseHandle(h); }
};
WAVEFORMATEX format(int channels, int bits, WORD tag) {
    WAVEFORMATEX f{};
    f.wFormatTag = tag;
    f.nChannels = WORD(channels);
    f.nSamplesPerSec = kSampleRate;
    f.wBitsPerSample = WORD(bits);
    f.nBlockAlign = WORD(channels * bits / 8);
    f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
    return f;
}
bool openClient(EDataFlow flow, const WAVEFORMATEX& wf, REFERENCE_TIME length, HANDLE ev, Com<IAudioClient>& client) {
    Com<IMMDeviceEnumerator> en;
    Com<IMMDevice> dev;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), en.putv()))) return false;
    if (FAILED(en->GetDefaultAudioEndpoint(flow, eConsole, dev.put()))) return false;
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.putv()))) return false;
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, length, 0, &wf, nullptr))) return false;
    return SUCCEEDED(client->SetEventHandle(ev));
}
}  // namespace

// ---------------------------------------------------------------- output
double AudioOutput::now() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
void AudioOutput::start(Fill fill) {
    stop();
    m_fill = std::move(fill);
    m_stop = false;
    m_pos = m_at = 0;
    m_running = false;
    m_thread = std::thread([this] { run(); });
}
void AudioOutput::stop() {
    m_stop = true;
    if (m_thread.joinable()) m_thread.join();
    std::lock_guard l(m_mx);
    m_running = false;
}
double AudioOutput::position() const {
    std::lock_guard l(m_mx);
    return m_running ? m_pos + (now() - m_at) : m_pos;
}

void AudioOutput::run() {
    ComInit com;
    auto setClock = [this](double pos) {
        std::lock_guard l(m_mx);
        m_pos = pos;
        m_at = now();
        m_running = true;
    };
    double base = 0;    // seconds played on earlier devices (headphones unplugged mid-play, ...)
    while (!m_stop) {
        Event ev;
        Com<IAudioClient> client;
        Com<IAudioRenderClient> render;
        Com<IAudioClock> clock;
        UINT32 size = 0;
        UINT64 freq = 0;
        WAVEFORMATEX wf = format(2, 32, WAVE_FORMAT_IEEE_FLOAT);
        bool ok = openClient(eRender, wf, 2000000 /* 200 ms */, ev.h, client) && SUCCEEDED(client->GetBufferSize(&size)) &&
                  SUCCEEDED(client->GetService(__uuidof(IAudioRenderClient), render.putv())) &&
                  SUCCEEDED(client->GetService(__uuidof(IAudioClock), clock.putv())) && SUCCEEDED(clock->GetFrequency(&freq)) && freq;
        auto push = [&] {
            UINT32 pad = 0;
            BYTE* data = nullptr;
            if (FAILED(client->GetCurrentPadding(&pad))) return false;
            if (size == pad) return true;
            if (FAILED(render->GetBuffer(size - pad, &data))) return false;
            m_fill(reinterpret_cast<float*>(data), int(size - pad));
            return SUCCEEDED(render->ReleaseBuffer(size - pad, 0));
        };
        if (ok && push() && SUCCEEDED(client->Start())) {
            setClock(base);
            while (!m_stop) {
                WaitForSingleObject(ev.h, 50);
                if (m_stop || !push()) break;
                UINT64 pos = 0, qpc = 0;
                if (FAILED(clock->GetPosition(&pos, &qpc))) break;
                LARGE_INTEGER c, f;
                QueryPerformanceCounter(&c);
                QueryPerformanceFrequency(&f);
                double age = double(c.QuadPart) / f.QuadPart - qpc / 1e7;   // the reading's own time stamp
                if (pos) setClock(base + double(pos) / freq + std::clamp(age, 0.0, 0.1));
            }
            client->Stop();
            if (m_stop) return;
            base = position();
            continue;                   // device went away: carry on with the new default one
        }
        // No sound device: keep time (and keep the callback running, it drives the level meters).
        setClock(base);
        std::vector<float> dump(960);
        double fed = 0;
        for (int i = 0; i < 100 && !m_stop; ++i) {
            for (double t = position() - base; fed < t; fed += 0.01) m_fill(dump.data(), 480);
            Sleep(10);
        }
        base = position();
    }
}

// ---------------------------------------------------------------- microphone
void AudioRecorder::start(const QString& path) {
    stop();
    m_stop = m_failed = false;
    m_level = 0;
    m_frames = 0;
    { std::lock_guard l(m_mx); m_error.clear(); }
    m_thread = std::thread([this, path] { run(path); });
}
bool AudioRecorder::stop() {
    m_stop = true;
    if (m_thread.joinable()) m_thread.join();
    return !m_failed && m_frames > 0;
}
void AudioRecorder::fail(const QString& why) {
    std::lock_guard l(m_mx);
    m_error = why;
    m_failed = true;
}

void AudioRecorder::run(QString path) {
    ComInit com;
    Event ev;
    Com<IAudioClient> client;
    Com<IAudioCaptureClient> cap;
    WAVEFORMATEX wf = format(1, 16, WAVE_FORMAT_PCM);
    if (!openClient(eCapture, wf, 2000000, ev.h, client) ||
        FAILED(client->GetService(__uuidof(IAudioCaptureClient), cap.putv())))
        return fail("No microphone is available. Check that one is plugged in and that Windows allows desktop apps to use it.");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return fail("Could not write " + path + ": " + f.errorString());
    auto header = [&](quint32 bytes) {
        QByteArray h;
        auto u32 = [&](quint32 v) { v = qToLittleEndian(v); h.append(reinterpret_cast<char*>(&v), 4); };
        auto u16 = [&](quint16 v) { v = qToLittleEndian(v); h.append(reinterpret_cast<char*>(&v), 2); };
        h.append("RIFF"); u32(36 + bytes); h.append("WAVEfmt "); u32(16); u16(1); u16(1);
        u32(kSampleRate); u32(kSampleRate * 2); u16(2); u16(16); h.append("data"); u32(bytes);
        f.seek(0);
        f.write(h);
    };
    header(0);
    if (FAILED(client->Start())) return fail("The microphone could not be started.");
    std::vector<char> silence;
    while (!m_stop) {
        WaitForSingleObject(ev.h, 50);
        UINT32 packet = 0;
        while (SUCCEEDED(cap->GetNextPacketSize(&packet)) && packet) {
            BYTE* data = nullptr;
            UINT32 n = 0;
            DWORD flags = 0;
            if (FAILED(cap->GetBuffer(&data, &n, &flags, nullptr, nullptr))) break;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                silence.assign(size_t(n) * 2, 0);
                f.write(silence.data(), qint64(silence.size()));
                m_level = 0;
            } else {
                f.write(reinterpret_cast<const char*>(data), qint64(n) * 2);
                int peak = 0;
                const qint16* s = reinterpret_cast<const qint16*>(data);
                for (UINT32 i = 0; i < n; ++i) peak = std::max(peak, std::abs(int(s[i])));
                m_level = peak / 32768.f;
            }
            m_frames += n;
            cap->ReleaseBuffer(n);
        }
    }
    client->Stop();
    header(quint32(m_frames * 2));
}

}  // namespace rc
