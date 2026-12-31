// Turns the timeline into sound. Used by one thread at a time (playback and export own one each).
#pragma once
#include "core/Model.h"
#include "engine/AudioReader.h"
#include <map>
#include <memory>
#include <vector>

namespace rc {

class AudioMixer {
public:
    AudioMixer();
    ~AudioMixer();
    // Writes n stereo frames of the mix starting at timeline sample `pos`.
    void mix(const Project& p, qint64 pos, int n, float* out);

private:
    struct Voice;
    Voice* voiceFor(const Project& p, const Clip& c);
    void mixBlock(const Project& p, qint64 pos, int n, float* out);
    std::map<int, std::unique_ptr<Voice>> m_voices;
    std::vector<float> m_tmp;
    quint64 m_tick = 0;
};

}  // namespace rc
