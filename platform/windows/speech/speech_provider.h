#ifndef CORAL_PLATFORM_WINDOWS_SPEECH_PROVIDER_H_INCLUDED
#define CORAL_PLATFORM_WINDOWS_SPEECH_PROVIDER_H_INCLUDED
#include "coral/speech/streaming_recognizer.h"
namespace coral::speech::win32 {
// 外部供应商实现由构建时显式选择；未配置时保持快捷键关闭。
struct ProviderStatus {
    bool configured = false;
    std::string revision;
};
ProviderStatus provider_status();
std::unique_ptr<StreamingSession> open_provider_stream(TranscriptCallback callback, const RequestControl& control);
}
#endif
