#pragma once
#ifndef CORAL_MODULES_PHONETICS_CORRECTION_COMPETITION_H_INCLUDED
#define CORAL_MODULES_PHONETICS_CORRECTION_COMPETITION_H_INCLUDED

#include <cstddef>
#include <string_view>
#include <vector>

namespace coral::phonetics {
class CandidateResult;

// 每条路径只能有一个可核实的误击。无法对齐、不支持的编辑或第二处修改都使整条路径失去竞争资格。
enum class CorrectionEdit : unsigned char { kNone, kSwap, kRepeat, kNeighbor, kInvalid };

struct CorrectionEvidence {
    CorrectionEdit edit = CorrectionEdit::kNone;
    bool total_score = false; // 独立纠错图保留整条路径的总分，词格路径按输入长度归一化。
};

namespace detail {
inline constexpr std::size_t kMinCorrectionInput = 8;

inline CorrectionEdit combine_edits(CorrectionEdit a, CorrectionEdit b) {
    if (a == CorrectionEdit::kNone) return b;
    if (b == CorrectionEdit::kNone) return a;
    return CorrectionEdit::kInvalid;
}

CorrectionEdit classify_edit(std::string_view original, std::string_view repaired);
bool protected_reading(std::string_view input);
void promote_correction(std::string_view input, std::vector<CandidateResult>& items);
}
}

#endif
