#ifndef CORAL_INCLUDE_CORAL_SPEECH_STREAMING_RECOGNIZER_H_INCLUDED
#define CORAL_INCLUDE_CORAL_SPEECH_STREAMING_RECOGNIZER_H_INCLUDED

#include "coral/speech/recognizer.h"
#include <functional>
#include <memory>
#include <string_view>

namespace coral::speech {

// 仅限制单次输入会话，不代表服务端的额度或协议约束。
inline constexpr unsigned kStreamingSampleRate = 16000;
inline constexpr unsigned kStreamingMaxSeconds = 60;
inline constexpr char kWpsRecordingSource[] = "wps_training";

struct TranscriptUpdate {
    std::string sentence_id;
    std::string text;
    bool is_final = false;
};

// 单次会话内保持首次出现的句子顺序；同一条临时结果采用替换而非追加。
// 由调用方串行化访问，不跨会话共享。最终结果不接受迟到的临时消息覆盖。
class TranscriptAccumulator {
public:
    bool apply(const TranscriptUpdate& update);
    std::string preview_text() const;
    std::string final_text() const;
    bool complete() const noexcept;
private:
    struct Sentence { std::string id, text; bool final = false; };
    std::vector<Sentence> sentences_;
    std::size_t bytes_ = 0;
};

using TranscriptCallback = std::function<void(const TranscriptUpdate&)>;

// 打开会话后由实现异步完成鉴权与 START，暂存有限的 PCM 帧；
// 成功 START 之前不得向服务端发送音频。push_pcm 必须复制数据且不阻塞采集线程。
// finish 发送最后一帧并等待最终转写和结束确认；只有完整结果才返回成功。
// 析构与 cancel 必须停止工作并等待所有回调退出，禁止自动重放已发送音频。
class StreamingSession {
public:
    virtual ~StreamingSession() = default;
    virtual Failure push_pcm(const std::uint8_t* data, std::size_t bytes) = 0;
    virtual Result finish(const RequestControl& control) = 0;
    virtual void cancel() noexcept = 0;
};

using OpenStreamingSession = std::function<std::unique_ptr<StreamingSession>(
    TranscriptCallback, const RequestControl&)>;

bool valid_pcm_frame(const std::uint8_t* data, std::size_t bytes) noexcept;
}
#endif
