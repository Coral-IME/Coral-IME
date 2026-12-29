#ifndef CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_SENTENCE_MODEL_H_INCLUDED
#define CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_SENTENCE_MODEL_H_INCLUDED

#include "coral/language_model/character_model.h"
#include <array>
#include <cstdint>
#include <mutex>

namespace coral::language_model {

struct SentenceArc {
    int id, from, to;
    uint32_t state;
    double weight;
    std::string word;
    bool operator==(const SentenceArc &other) const;
};

struct SentencePath {
    std::string text;
    double base = 0;
    std::vector<int> arcs;
    std::array<double, 5> segmentation{};
    bool operator==(const SentencePath &other) const;
};

class SentenceModel;
class PairBonusModel;

// 只保留本次解析的普通词弧和基础候选。回放时核对完整快照，不借用解析器的内存。
struct SentenceSearch {
    std::shared_ptr<const SentenceModel> model;
    std::shared_ptr<const PairBonusModel> pair_bonus;
    std::string pinyin;
    int end = 0;
    std::vector<SentenceArc> graph;
    std::vector<SentencePath> paths;
    SentencePath winner;
    bool matches(const SentenceSearch &other) const;
};

class SentenceModel {
  public:
    explicit SentenceModel(std::filesystem::path file, bool short_sentences = false);
    bool prepare() const;
    bool rank_short(SentenceSearch& request) const;
    ~SentenceModel();
    SentenceModel(const SentenceModel &) = delete;
    SentenceModel &operator=(const SentenceModel &) = delete;
    // 首次评分才映射统计表。无效资源或没有合格结果时，调用方沿用普通字符重排。
    bool rerank(SentenceSearch &request, const CharacterModel &neural,
                const std::function<bool()> &cancelled) const;

  private:
    struct Data;
    std::filesystem::path file_;
    bool short_sentences_;
    mutable std::once_flag once_;
    mutable std::unique_ptr<Data> data_;
};
}
#endif
