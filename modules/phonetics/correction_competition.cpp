#include "pch.h"
#include "correction_competition.h"
#include "candidate_result.h"
#include "syllable_helpers.h"

#include <algorithm>
#include <cmath>

namespace coral::phonetics::detail {
namespace {
constexpr std::size_t kMinCorrectedLength = 3;
constexpr double kEditMargin = 6.0;
constexpr double kNeighborMargin = 10.0;

bool covers_input(const CandidateResult& item, std::string_view input) {
    std::vector<std::string_view> cells;
    if (!syntax::han_cells(item.sentence, cells) || cells.size() != item.pinyin.size()) return false;
    for (const auto& part : item.pinyin) {
        if (part.empty() || input.substr(0, part.size()) != part) return false;
        input.remove_prefix(part.size());
    }
    return input.empty();
}

bool adjacent_keys(char a, char b) {
    for (std::string_view row : {"qwertyuiop", "asdfghjkl", "zxcvbnm"}) {
        const auto i = row.find(a);
        const auto j = row.find(b);
        if (i != row.npos && j != row.npos && (i + 1 == j || j + 1 == i)) return true;
    }
    return false;
}
}

CorrectionEdit classify_edit(std::string_view original, std::string_view repaired) {
    if (!syntax::is_valid_full_pinyin(repaired)) return CorrectionEdit::kInvalid;
    if (original == repaired) return CorrectionEdit::kNone;
    if (original.size() < 3 || syntax::is_valid_full_pinyin(original)) return CorrectionEdit::kInvalid;

    // 首个差异之前两串相同。重复按键时，差异也可能在原串末尾。
    std::size_t i = 0;
    while (i < original.size() && i < repaired.size() && original[i] == repaired[i]) ++i;
    if (original.size() == repaired.size() + 1 && i > 0 && original[i] == original[i - 1] &&
        original.substr(i + 1) == repaired.substr(i)) return CorrectionEdit::kRepeat;
    if (original.size() != repaired.size()) return CorrectionEdit::kInvalid;
    if (i + 1 < original.size() && original[i] == repaired[i + 1] && original[i + 1] == repaired[i] &&
        original.substr(i + 2) == repaired.substr(i + 2)) return CorrectionEdit::kSwap;
    if (original.substr(i + 1) == repaired.substr(i + 1) && adjacent_keys(original[i], repaired[i]))
        return CorrectionEdit::kNeighbor;
    return CorrectionEdit::kInvalid;
}

bool protected_reading(std::string_view input) {
    // 在所有切分上求最少简拼数。0 表示全拼，1 表示只有一个声母简拼，2 表示尚无可信切分。
    std::vector<unsigned char> cost(input.size() + 1, 2);
    cost[0] = 0;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (cost[i] == 2) continue;
        for (std::size_t j = i + 1; j <= input.size() && j - i <= 6; ++j) {
            const auto part = input.substr(i, j - i);
            if (syntax::is_valid_full_pinyin(part)) {
                cost[j] = (std::min)(cost[j], cost[i]);
            } else if (cost[i] == 0 && cost[j] == 2 &&
                (part.size() == 1 || part == "zh" || part == "ch" || part == "sh") && syntax::is_jian_pin(part)) {
                cost[j] = 1;
            }
        }
    }
    return cost.back() < 2;
}

void promote_correction(std::string_view input, std::vector<CandidateResult>& items) {
    if (items.size() < 2 || input.size() < kMinCorrectionInput ||
        input.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string_view::npos) return;
    const auto& leader = items.front();
    if (leader.is_corrected || leader.is_fixed_candidate || leader.index >= 0 ||
        leader.continuation_bonus > 0 || std::isfinite(leader.learned_order_score)) return;

    const double scale = 1.0 + input.size();
    const double normal_score = leader.ordering_score() * scale;
    if (!std::isfinite(normal_score)) return;
    double best_gap = 0;
    std::size_t winner = 0;
    for (std::size_t i = 1; i < items.size(); ++i) {
        const auto& item = items[i];
        const auto edit = item.correction.edit;
        if (!item.is_corrected || !item.is_correction_supplement ||
            edit == CorrectionEdit::kNone || edit == CorrectionEdit::kInvalid ||
            item.pinyin.size() < kMinCorrectedLength || item.pinyin.size() >= leader.pinyin.size()) continue;

        // 先比较总分，只在确有挑战者时才检查全串切分。保留两个来源各自的原始分数和学习标记。
        const double gap = item.probability * (item.correction.total_score ? 1.0 : scale) - normal_score;
        const double margin = edit == CorrectionEdit::kNeighbor ? kNeighborMargin : kEditMargin;
        if (!std::isfinite(gap) || gap < margin || gap <= best_gap || !covers_input(item, input)) continue;
        if (!winner && (!covers_input(leader, input) || protected_reading(input))) return;
        best_gap = gap;
        winner = i;
    }
    if (winner) std::rotate(items.begin(), items.begin() + winner, items.begin() + winner + 1);
}
}
