#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "candidate_result.h"
#include "correction_path.h"

namespace {
using namespace coral::phonetics;
using Items = std::vector<CandidateResult>;
constexpr std::string_view kInput = "jintianzhognwu";

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Items candidates() {
    Items items(3);
    items[0].sentence = "今天这个你屋";
    items[0].pinyin = {"jin", "tian", "zho", "g", "n", "wu"};
    items[0].probability = -2.0f;
    items[1].sentence = "今天";
    items[1].pinyin = {"jin", "tian"};
    items[2].sentence = "今天中午";
    items[2].pinyin = {"jin", "tian", "zhogn", "wu"};
    items[2].is_corrected = items[2].is_correction_supplement = true;
    items[2].correction = {detail::classify_edit("zhogn", "zhong"), true};
    items[2].probability = -24.0f;
    return items;
}

void check_edits() {
    using detail::classify_edit;
    require(classify_edit("zhogn", "zhong") == CorrectionEdit::kSwap, "adjacent swap");
    require(classify_edit("miing", "ming") == CorrectionEdit::kRepeat &&
        classify_edit("mingg", "ming") == CorrectionEdit::kRepeat &&
        classify_edit("mming", "ming") == CorrectionEdit::kRepeat, "repeated key");
    require(classify_edit("xiamg", "xiang") == CorrectionEdit::kNeighbor, "keyboard neighbor");
    require(classify_edit("xiaqg", "xiang") == CorrectionEdit::kInvalid &&
        classify_edit("xang", "xiang") == CorrectionEdit::kInvalid &&
        classify_edit("qing", "qign") == CorrectionEdit::kInvalid &&
        classify_edit("qian", "qiang") == CorrectionEdit::kInvalid &&
        classify_edit("xi", "xu") == CorrectionEdit::kInvalid, "ambiguous or unsupported edit");
    require(detail::protected_reading("jintianzhongwu") && detail::protected_reading("jintianzhwu") &&
        detail::protected_reading("jintianzwu") && detail::protected_reading("yangghaotianqi") &&
        !detail::protected_reading(kInput), "full or one-initial segmentation");
}

void check_selected_path() {
    using namespace coral::phonetics::detail;
    std::vector<std::vector<CorrectionPathEdge>> edges(9);
    edges[0].push_back({8, "备选", -12, {0, 8}, 1, CorrectionEdit::kNeighbor});
    edges[0].push_back({3, "今", -3, {0, 3}, 0, CorrectionEdit::kNone});
    edges[3].push_back({8, "中", -2, {3, 8}, 1, CorrectionEdit::kSwap});
    std::vector<std::string> parts;
    int types = 0;
    auto edit = CorrectionEdit::kNone;
    auto result = solve_correction_path(edges, "jinzhogn", parts, types, &edit);
    require(result.first == "今中" && edit == CorrectionEdit::kSwap &&
        parts == std::vector<std::string>{"jin", "zhogn"}, "only winning edges may contribute evidence");
    edges[0][1].edit = CorrectionEdit::kRepeat;
    solve_correction_path(edges, "jinzhogn", parts, types, &edit);
    require(edit == CorrectionEdit::kInvalid, "two edits on distinct edges");
}

void check_competition() {
    auto items = candidates();
    detail::promote_correction(kInput, items);
    require(items[0].sentence == "今天中午" && items[1].sentence == "今天这个你屋" &&
        items[2].sentence == "今天" && items[0].probability == -24.0f &&
        items[0].is_correction_supplement, "exact margin, preserved runner-up and original score");
    auto moved = std::move(items[0]);
    require(moved.correction.total_score && items[0].correction.edit == CorrectionEdit::kNone, "move construction");
    items[1] = std::move(moved);
    require(items[1].correction.edit == CorrectionEdit::kSwap && !moved.correction.total_score, "move assignment");
    items[1].reset();
    require(items[1].correction.edit == CorrectionEdit::kNone && !items[1].correction.total_score, "pool reset");

    items = candidates();
    items.emplace_back();
    auto& other = items.back();
    other.sentence = "今天中五";
    other.pinyin = items[2].pinyin;
    other.is_corrected = other.is_correction_supplement = true;
    other.correction = {CorrectionEdit::kSwap, false};
    other.probability = -1.5f;
    detail::promote_correction(kInput, items);
    require(items.front().sentence == "今天中五", "normalized path competes on total score");
    items = candidates();
    items.back().correction.edit = CorrectionEdit::kNeighbor;
    items.back().probability = -20.0f;
    detail::promote_correction(kInput, items);
    require(items.front().is_corrected, "neighbor at ten points");

    const auto protected_case = [](auto modify) {
        auto list = candidates();
        modify(list);
        detail::promote_correction(kInput, list);
        require(!list.front().is_corrected, "protected leader or invalid challenger displaced");
    };
    protected_case([](Items& v) { v.front().continuation_bonus = 0.1; });
    protected_case([](Items& v) { v.front().learned_order_score = -3; });
    protected_case([](Items& v) { v.front().index = 0; });
    protected_case([](Items& v) { v.front().is_fixed_candidate = 1; });
    protected_case([](Items& v) { v.back().correction.edit = CorrectionEdit::kNeighbor; });
    protected_case([](Items& v) { v.back().correction.edit = CorrectionEdit::kInvalid; });
    protected_case([](Items& v) { v.back().probability = -24.1f; });
    protected_case([](Items& v) { v.back().probability = std::numeric_limits<float>::infinity(); });
    protected_case([](Items& v) { v.back().pinyin.back() = "wo"; });
    protected_case([](Items& v) { v.back().sentence = "今天中A"; });
    protected_case([](Items& v) { v.back().is_correction_supplement = false; });
    protected_case([](Items& v) { v.front().pinyin = v.back().pinyin; v.front().sentence = "今天中五"; });
}
}

int main() {
    try {
        check_edits();
        check_selected_path();
        check_competition();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
