#ifndef CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_CHARACTER_RERANK_H_INCLUDED
#define CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_CHARACTER_RERANK_H_INCLUDED

#include "character_model.h"
#include "coral/language_model/sentence_model.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace coral::language_model {

struct CharacterRerankInput {
    std::shared_ptr<const CharacterModel> model;
    std::string context;
    std::vector<std::string> texts;
    std::vector<double> scores;
    std::shared_ptr<SentenceSearch> sentence;
    bool segment = false;
};
using CharacterRerankBatch = std::vector<CharacterRerankInput>;

// 解析线程只收集拥有文本与模型的快照，或使用已完成的评分；不借用解析器内存。
class CharacterRerankScope {
public:
    explicit CharacterRerankScope(CharacterRerankBatch& capture);
    explicit CharacterRerankScope(const CharacterRerankBatch& completed);
    ~CharacterRerankScope();
    CharacterRerankScope(const CharacterRerankScope&) = delete;
    CharacterRerankScope& operator=(const CharacterRerankScope&) = delete;
    bool replayed_all() const;
    // 基础分已还原为未按按键长度归一的分值。空结果表示保留原顺序，捕获时不执行模型。
    static std::vector<std::size_t> segment_order(std::shared_ptr<const CharacterModel> model,
        std::string_view context, const std::vector<std::string_view>& texts,
        const std::vector<double>& base, double weight);
    static bool score(std::shared_ptr<const CharacterModel> model, std::string_view context,
        const std::vector<std::string_view>& texts, std::vector<double>& scores,
        std::shared_ptr<SentenceSearch> sentence = {}, bool segment = false);
private:
    CharacterRerankScope* previous_;
    CharacterRerankBatch* capture_ = nullptr;
    const CharacterRerankBatch* completed_ = nullptr;
    std::vector<bool> matched_;
    bool mismatch_ = false;
};

struct CharacterRerankTask {
    // 包括基础查询、排队和逐段推理，给回放、通信和界面留出余量。
    static constexpr auto kSegmentBudget = std::chrono::milliseconds(24);
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
    void cancel() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            cancelled = true;
        }
        ready.notify_all();
    }
    std::atomic<bool> cancelled{false};
    std::mutex mutex;
    std::condition_variable ready;
    bool segment = false;
    bool finished = false;
    bool succeeded = false;
    CharacterRerankBatch batch;
};

// 一个宿主最多一个执行中任务与一个最新待执行任务；计算不获取引擎锁。
class AsyncCharacterReranker {
public:
    explicit AsyncCharacterReranker(std::function<void()> prepare_worker = {}) : prepare_worker_(std::move(prepare_worker)) {}
    ~AsyncCharacterReranker();
    std::shared_ptr<CharacterRerankTask> submit(CharacterRerankBatch batch,
        std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max());
    void stop();
private:
    void run();
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    bool stopping_ = false;
    std::shared_ptr<CharacterRerankTask> pending_, active_;
    std::function<void()> prepare_worker_;
};

} // 命名空间 coral::language_model 结束
#endif
