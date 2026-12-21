#include "speech_provider.h"
namespace coral::speech::win32 {
ProviderStatus provider_status() { return {}; }
std::unique_ptr<StreamingSession> open_provider_stream(TranscriptCallback, const RequestControl&) { return {}; }
}
