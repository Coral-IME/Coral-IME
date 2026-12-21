#include "coral/speech/recognizer.h"
#include <cstring>
#include <fstream>

namespace coral::speech {
Failure load_audio_file(const std::filesystem::path& path, AudioFormat format,
    AudioClip& output, std::uint32_t sample_rate) {
    try {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) return Failure::kInvalidAudio;
        const auto length = file.tellg();
        if (length <= 0 || length > static_cast<std::streamoff>(kMaxAudioBytes)) return Failure::kInvalidAudio;
        AudioClip audio;
        audio.format = format;
        audio.sample_rate = sample_rate;
        audio.bytes.resize(static_cast<std::size_t>(length));
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(audio.bytes.data()), length) || file.peek() != EOF)
            return Failure::kInvalidAudio;
        output = std::move(audio);
        return Failure::kNone;
    } catch (...) { return Failure::kInvalidAudio; }
}
}
