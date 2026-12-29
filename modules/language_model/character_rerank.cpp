#include "coral/language_model/character_rerank.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <utility>

namespace coral::language_model {
namespace {
thread_local CharacterRerankScope* current_scope = nullptr;
bool matches(const CharacterRerankInput& input, const std::shared_ptr<const CharacterModel>& model,
    std::string_view context, const std::vector<std::string_view>& texts,
    const std::shared_ptr<SentenceSearch>& sentence, bool segment) {
    if (input.segment != segment) return false;
    if (bool(input.sentence) != bool(sentence) || (sentence && !input.sentence->matches(*sentence))) return false;
    return input.model == model && input.context == context && input.texts.size() == texts.size() &&
        std::equal(input.texts.begin(), input.texts.end(), texts.begin());
}
}

CharacterRerankScope::CharacterRerankScope(CharacterRerankBatch& capture)
    : previous_(current_scope), capture_(&capture) { current_scope = this; }
CharacterRerankScope::CharacterRerankScope(const CharacterRerankBatch& completed)
    : previous_(current_scope), completed_(&completed), matched_(completed.size(), false) { current_scope = this; }
CharacterRerankScope::~CharacterRerankScope() { current_scope = previous_; }
bool CharacterRerankScope::replayed_all() const {
    return completed_ && !mismatch_ && std::all_of(matched_.begin(), matched_.end(), [](bool value) { return value; });
}

std::vector<std::size_t> CharacterRerankScope::segment_order(std::shared_ptr<const CharacterModel> model,
    std::string_view context, const std::vector<std::string_view>& texts,
    const std::vector<double>& base, double weight) {
    if (!model || context.empty() || texts.size() < 2 || texts.size() > CharacterModel::kMaxSegmentCandidates ||
        base.size() != texts.size() || !std::isfinite(weight) || weight <= 0 || weight > 8 ||
        !std::all_of(base.begin(), base.end(), [](double value) { return std::isfinite(value); })) return {};
    std::vector<double> scores;
    if (!score(model, context, texts, scores, {}, true) || scores.size() != base.size() ||
        !std::isfinite(scores.front())) return {};

    // 仅对同音短片段调整权重，普通组句和单字前文仍用原规则。
    const auto history = model->context_length(context);
    if (!history) return {};
    const auto length = std::count_if(texts.front().begin(), texts.front().end(),
        [](unsigned char c) { return (c & 0xc0) != 0x80; });
    double slope = 3.0, margin = 1.0;
    if (length == 1 && history >= 5) {
        slope = 4.0;
        margin = 0.75;
    } else if (length == 2 && history >= 2) {
        slope = 3.5;
        margin = 0.5;
    } else if (length >= 3 && length <= 5 && history >= 2) {
        slope = 4.0;
    }
    auto values = base;
    bool changed = false;
    for (size_t i = 1; i < scores.size(); ++i) {
        if (!std::isfinite(scores[i])) continue;
        const double advantage = std::clamp(scores[i] - scores.front() - margin, 0.0, 15.0);
        values[i] += weight * slope * advantage;
        changed |= advantage > 0;
    }
    if (!changed) return {};
    std::vector<std::size_t> order(texts.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return values[a] > values[b]; });
    if (std::is_sorted(order.begin(), order.end())) return {};
    return order;
}

bool CharacterRerankScope::score(std::shared_ptr<const CharacterModel> model, std::string_view context,
    const std::vector<std::string_view>& texts, std::vector<double>& scores,
    std::shared_ptr<SentenceSearch> sentence, bool segment) {
    auto* scope = current_scope;
    if (sentence) {
        sentence->winner = {};
        if (!sentence->model || !context.empty()) sentence.reset();
    }
    if (!scope) {
        if (model && sentence && sentence->model->rerank(*sentence, *model, {})) return false;
        return model && (segment ? model->score_segment(context, texts, scores) :
            model->score_candidates(context, texts, scores));
    }
    if (scope->capture_) {
        auto& batch = *scope->capture_;
        if (!model || batch.size() >= 8) return false;
        if (std::none_of(batch.begin(), batch.end(), [&](const auto& item) { return matches(item, model, context, texts, sentence, segment); })) {
            CharacterRerankInput input;
            input.segment = segment;
            input.sentence = std::move(sentence);
            input.model = std::move(model); input.context.assign(context);
            for (auto text : texts) input.texts.emplace_back(text);
            batch.push_back(std::move(input));
        }
        return false;
    }
    for (size_t i = 0; i < scope->completed_->size(); ++i) {
        const auto& input = (*scope->completed_)[i];
        if (!matches(input, model, context, texts, sentence, segment)) continue;
        if (sentence && !input.sentence->winner.text.empty()) {
            sentence->winner = input.sentence->winner;
            scope->matched_[i] = true;
            return false;
        }
        if (input.scores.size() == texts.size()) {
            scope->matched_[i] = true; scores = input.scores; return true;
        }
    }
    scope->mismatch_ = true;
    return false;
}

AsyncCharacterReranker::~AsyncCharacterReranker() { stop(); }
std::shared_ptr<CharacterRerankTask> AsyncCharacterReranker::submit(CharacterRerankBatch batch,
    std::chrono::steady_clock::time_point deadline) {
    auto task = std::make_shared<CharacterRerankTask>();
    task->segment = batch.size() == 1 && batch.front().segment;
    task->deadline = task->segment ? std::min(deadline,
        std::chrono::steady_clock::now() + CharacterRerankTask::kSegmentBudget) : deadline;
    task->batch = std::move(batch);
    // 同一批次可能再次提交；各任务只能写入自己的结果。
    for (auto& item : task->batch) {
        if (item.sentence && item.sentence.use_count() > 1)
            item.sentence = std::make_shared<SentenceSearch>(*item.sentence);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) { task->cancelled = true; task->finished = true; return task; }
        if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        if (pending_) pending_->cancel();
        if (active_) active_->cancel();
        pending_ = task;
    }
    wake_.notify_one();
    return task;
}
void AsyncCharacterReranker::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        if (pending_) pending_->cancel();
        if (active_) active_->cancel();
        pending_.reset();
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}
void AsyncCharacterReranker::run() {
    if (prepare_worker_) { try { prepare_worker_(); } catch (...) {} }
    for (;;) {
        std::shared_ptr<CharacterRerankTask> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || pending_; });
            if (stopping_) return;
            task = std::move(pending_); active_ = task;
        }
        const auto deadline = std::min(task->deadline,
            std::chrono::steady_clock::now() + std::chrono::milliseconds(150));
        const auto cancelled = [&] { return task->cancelled.load(std::memory_order_relaxed) ||
            std::chrono::steady_clock::now() >= deadline; };
        bool succeeded = !cancelled();
        try {
            for (auto& input : task->batch) {
                // 补搜成功只批量调用一次字符模型。缺表或无可用结果时沿用原始评分。
                if (input.sentence && input.sentence->model && input.model && input.sentence->model->rerank(
                        *input.sentence, *input.model, cancelled)) continue;
                std::vector<std::string_view> texts(input.texts.begin(), input.texts.end());
                if (cancelled() || !input.model || !(input.segment ?
                        input.model->score_segment(input.context, texts, input.scores, cancelled) :
                        input.model->score_candidates(input.context, texts, input.scores, cancelled))) {
                    succeeded = false; break;
                }
            }
        } catch (...) { succeeded = false; }
        {
            std::lock_guard<std::mutex> lock(task->mutex);
            task->succeeded = succeeded && !cancelled(); task->finished = true;
        }
        task->ready.notify_all();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (active_ == task) active_.reset();
        }
    }
}
} // 命名空间 coral::language_model 结束
