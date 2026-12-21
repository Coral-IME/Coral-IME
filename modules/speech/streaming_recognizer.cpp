#include "coral/speech/streaming_recognizer.h"
#include <algorithm>

namespace coral::speech {
namespace {
constexpr std::size_t kMaxTranscriptBytes = 65536;
constexpr std::size_t kMaxSentences = 1024;

bool valid_utf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (!first) return false;
        if (first < 0x80) continue;
        unsigned code = 0, remaining = 0, minimum = 0;
        if (first >= 0xc2 && first <= 0xdf) { code = first & 0x1f; remaining = 1; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { code = first & 0x0f; remaining = 2; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { code = first & 0x07; remaining = 3; minimum = 0x10000; }
        else return false;
        if (remaining > text.size() - i) return false;
        while (remaining--) {
            const auto byte = static_cast<unsigned char>(text[i++]);
            if ((byte & 0xc0) != 0x80) return false;
            code = (code << 6) | (byte & 0x3f);
        }
        if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff)) return false;
    }
    return true;
}
}

bool valid_pcm_frame(const std::uint8_t* data, std::size_t bytes) noexcept {
    return data && bytes && bytes % 2 == 0 && bytes <= kStreamingSampleRate * 2;
}

bool TranscriptAccumulator::apply(const TranscriptUpdate& update) {
    if (update.sentence_id.empty() || update.sentence_id.size() > 128 ||
        update.text.size() > kMaxTranscriptBytes || !valid_utf8(update.sentence_id) || !valid_utf8(update.text)) return false;
    auto position = std::find_if(sentences_.begin(), sentences_.end(), [&](const Sentence& sentence) {
        return sentence.id == update.sentence_id;
    });
    if (position != sentences_.end()) {
        if (position->final) return true;
        const auto next_bytes = bytes_ - position->text.size() + update.text.size();
        if (next_bytes > kMaxTranscriptBytes) return false;
        position->text = update.text;
        position->final = update.is_final;
        bytes_ = next_bytes;
    } else {
        if (sentences_.size() >= kMaxSentences || bytes_ + update.text.size() > kMaxTranscriptBytes) return false;
        sentences_.push_back({update.sentence_id, update.text, update.is_final});
        bytes_ += update.text.size();
    }
    return true;
}

std::string TranscriptAccumulator::preview_text() const {
    std::string result;
    result.reserve(bytes_);
    for (const auto& sentence : sentences_) result += sentence.text;
    return result;
}
std::string TranscriptAccumulator::final_text() const {
    std::string result;
    for (const auto& sentence : sentences_) if (sentence.final) result += sentence.text;
    return result;
}
bool TranscriptAccumulator::complete() const noexcept {
    return std::all_of(sentences_.begin(), sentences_.end(), [](const Sentence& sentence) { return sentence.final; });
}
}
