#ifndef CORAL_PLATFORM_WINDOWS_SPEECH_MICROPHONE_CAPTURE_H_INCLUDED
#define CORAL_PLATFORM_WINDOWS_SPEECH_MICROPHONE_CAPTURE_H_INCLUDED
#include "coral/speech/streaming_recognizer.h"
#include <atomic>
#include <functional>
#include <string>
namespace coral::speech::win32 {
struct MicrophoneInfo { bool available = false; std::wstring name; std::wstring message; };
MicrophoneInfo query_microphone();
struct CaptureProgress { unsigned duration_ms = 0; unsigned level = 0; };
// 分帧回调必须立即返回；网络连接及发送在独立的识别会话线程执行。
using PcmFrameSink = std::function<Failure(const std::uint8_t*, std::size_t)>;
struct CaptureResult { AudioClip audio; std::wstring error; bool cancelled = false; unsigned peak_level = 0; Failure failure = Failure::kNone; };
CaptureResult capture_microphone(const std::atomic<bool>& stop, const std::atomic<bool>& cancelled,
    unsigned max_seconds, const std::function<void(CaptureProgress)>& progress, const PcmFrameSink& sink = {});
}
#endif
