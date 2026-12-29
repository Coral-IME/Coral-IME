#include "coral/language_model/character_rerank.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace coral::language_model;

namespace {
void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

void check_segment(const std::shared_ptr<const CharacterModel>& model) {
    const std::vector<std::string_view> texts{"公示", "公式"};
    const std::vector<double> base{0., -2.};
    const std::string context = "数学先核对一下";
    const std::vector<size_t> swapped{1, 0};
    const auto order = [&](std::string_view history, double weight = .5) {
        return CharacterRerankScope::segment_order(model, history, texts, base, weight);
    };
    // 人工网络在正常续写时对这对同音词给出相同分数；仅较早的两个不同话题字能破平。
    std::vector<double> plain, topic, again;
    require(model->score_candidates(context, texts, plain) && plain.size() == 2 && plain[0] == plain[1],
        "forward fixture must be ambiguous");
    require(model->score_segment(context, texts, topic) && topic.size() == 2 && topic[0] == plain[0] &&
        std::abs(topic[1] - plain[1] - 3.) < 1e-5, "strong topic must give a bounded boost");
    require(order(context) == swapped && order(context, 0.).empty(), "segment weight");
    require(order("先核对一下").empty() && order("数数先核对一下").empty() &&
        order("数学龘先核对一下").empty() && order("").empty(), "weak, repeated or broken context");
    require(order(context) == swapped && model->score_candidates(context, texts, again) && again == plain,
        "topic scoring leaked into the ordinary model");
    require(CharacterRerankScope::segment_order(model, context, {"龘示", "公式"}, base, .5).empty(),
        "unscorable leader");
    std::vector<double> sentinel{123.};
    require(!model->score_segment(context, {"公示", "式"}, sentinel) &&
        !model->score_segment(context, texts, sentinel, [] { return true; }) && sentinel == std::vector<double>{123.},
        "invalid or cancelled input must not publish partial scores");

    CharacterRerankBatch captured;
    {
        CharacterRerankScope capture(captured);
        require(order(context).empty() && captured.size() == 1 && captured.front().segment &&
            captured.front().scores.empty(), "capture must not infer");
    }
    AsyncCharacterReranker worker;
    const auto wait = [](const std::shared_ptr<CharacterRerankTask>& task) {
        std::unique_lock<std::mutex> lock(task->mutex);
        return task->ready.wait_for(lock, std::chrono::seconds(2), [&] { return task->finished; });
    };
    auto expired = worker.submit(captured, std::chrono::steady_clock::now() - std::chrono::seconds(1));
    require(wait(expired) && !expired->succeeded && expired->batch.front().scores.empty(),
        "queue time must consume the query budget");
    auto task = worker.submit(captured);
    require(wait(task) && task->succeeded && task->batch.front().scores == topic, "async and sync disagree");
    const auto& completed = task->batch;
    {
        CharacterRerankScope replay(completed);
        require(order(context) == swapped && replay.replayed_all(), "matching replay failed");
    }
    {
        CharacterRerankScope replay(completed);
        require(order("数数先核对一下").empty() && !replay.replayed_all(), "same tail reused a different topic");
    }

    // 用手写的前向分差验证短词权重、判断门槛及短前文保护，独立于上述网络。
    const auto replay_two = [&](std::string_view history, double delta) {
        captured.front().context.assign(history);
        captured.front().scores = {-5., -5. + delta};
        CharacterRerankScope replay(static_cast<const CharacterRerankBatch&>(captured));
        return order(history);
    };
    require(replay_two("数学", 1.8) == swapped && replay_two("数", 1.8).empty() &&
        replay_two("数学龘数", 1.8).empty() && replay_two("数学", .4).empty() &&
        replay_two("数学", std::numeric_limits<double>::quiet_NaN()).empty(),
        "confidence, missing score or short history gate");

    // 单字不扩池，不因一个字的前文提高权重；已有较长历史才提高选字信心。
    const auto replay_one = [&](std::string_view history) {
        captured.front().context.assign(history);
        captured.front().texts = {"示", "式"};
        captured.front().scores = {-6., -4.};
        CharacterRerankScope replay(static_cast<const CharacterRerankBatch&>(captured));
        return CharacterRerankScope::segment_order(model, history, {"示", "式"}, base, .5);
    };
    require(replay_one("公").empty() && replay_one("数学龘公").empty() && replay_one("先核对一下") == swapped,
        "one-character continuation must stay conservative");
    require(model->context_length("数学龘公") == 1 && model->context_length("数学龘") == 0,
        "unknown tokens must reset effective history");
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        auto model = std::make_shared<CharacterModel>();
        std::string error;
        if (!model->load_file(std::filesystem::u8path(argv[1]), error)) throw std::runtime_error(error);
        check_segment(model);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
