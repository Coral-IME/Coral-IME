#include "pch.h"
#include "candidate_decoder.h"
#include "lexicon_catalog.h"
#include "coral/language_model/pair_bonus_model.h"
#include <fstream>
#include <functional>
#include <iostream>
#include <random>

namespace {
struct Edge { int from, to; uint32_t id; float weight; };
std::string_view word(uint32_t id) {
    switch (id) { case 12: return "甲"; case 13: return "乙"; case 14: return "丙";
        case 15: return "甲乙"; case 16: return "吧"; case 17: return "把"; case 18: return "已"; default: return "丁"; }
}
struct FirstScore {
    double probability;
    double bonus;
    size_t count;
};
double decode(const std::vector<Edge>& edges, int length, uint32_t condition, float influence,
    const coral::phonetics::ContextScorer& model, std::string* first = nullptr, std::string_view input_text = {},
    FirstScore* score = nullptr) {
    using namespace coral::phonetics;
    support::ParseArenaScope arena;
    LexiconCatalog lexicon;
    CandidateLattice lattice;
    const std::string input = input_text.empty() ? std::string(length, 'a') : std::string(input_text);
    lattice.init_graph(length + 1, input, lexicon);
    for (int i = 0; i <= length; ++i) lattice.set_input_offset(i, i);
    for (const auto& edge : edges) {
        const auto reading = std::string_view(input).substr(edge.from, edge.to - edge.from);
        PhoneticSequence sequence({reading}, {}, edge.from, edge.to, 3, false, false);
        ParsePhrases phrases;
        phrases.emplace_back(word(edge.id), std::string(reading), edge.weight, edge.id, 0.f);
        bool hit = false, english = false, span = false;
        if (!lattice.process_phrases(phrases, sequence, lexicon, false, 25, length + 1,
            false, {}, input, hit, english, span)) throw std::runtime_error("Cannot build bonus fixture");
    }
    CandidateDecoder decoder;
    decoder.set_condition_id(condition, influence);
#if CORAL_ENABLE_CHARACTER_MODEL
    decoder.set_smart_candidates(false);
#endif
    if (!decoder.init(lattice, model)) throw std::runtime_error("Cannot initialize bonus decoder");
    vector<CandidateResult> results;
    ParseTextSet seen;
    float cost = kMaxWeight;
    if (!decoder.get_parsed_res(results, {}, seen, {}, cost)) throw std::runtime_error("No bonus path");
    if (first) *first = results.front().sentence;
    if (score) *score = {results.front().probability, results.front().continuation_bonus, results.size()};
    return cost;
}
}

int main(int argc, char** argv) {
    if (argc != 7) return 2;
    try {
        using namespace coral::language_model;
        using namespace coral::phonetics;
        PairBonusModel table;
        std::string error;
        if (!table.load_file(argv[1], error)) throw std::runtime_error(error);
        const auto a = table.word_state("甲"), b = table.word_state("乙");
        if (table.bonus(a, b) != 8 || table.bonus(b, a) != 0 || table.bonus(0, b) != 0) return 3;
        const auto count = table.pair_count();
        if (table.load_file(argv[2], error) || table.pair_count() != count || table.bonus(a,b) != 8) return 4;
        PairBonusModel deleted;
        if (!deleted.load_file(argv[6],error) || deleted.bonus(deleted.word_state("甲"),deleted.word_state("乙")) != 0 ||
            deleted.bonus(deleted.word_state("甲"),deleted.word_state("甲")) != 1 ||
            deleted.bonus(deleted.word_state("乙"),deleted.word_state("丙")) != 2 ||
            deleted.bonus(deleted.word_state("甲乙"),deleted.word_state("丙")) != 1) return 11;
        ContextScorer model, zero, plain, renumbered;
        if (!model.load_pair_bonus_model(argv[1], argv[4], error) ||
            !zero.load_pair_bonus_model(argv[3], argv[4], error) ||
            !renumbered.load_pair_bonus_model(argv[1], argv[5], error)) throw std::runtime_error(error);
        if (zero.pair_bonus_model() || zero.surface_model() || zero.gbin()) return 5;
        if (model.pair_bonus_state(12) != a || renumbered.pair_bonus_state(112) != a ||
            renumbered.pair_bonus_state(12) != 0) return 6;
        if (model.load_pair_bonus_model(argv[2], argv[4], error) || model.pair_bonus_state(12) != a) return 7;
#ifdef _WIN32
        // 人工词库验证安装索引、摘要失配、截断和读取失败不污染已发布结果。
        const auto dir = std::filesystem::path(argv[4]).parent_path() / "index-check";
        std::filesystem::create_directories(dir);
        std::filesystem::copy_file(argv[4], dir / "mainlexicon.coral", std::filesystem::copy_options::overwrite_existing);
        std::filesystem::copy_file(argv[1], dir / "languagemodel.coral", std::filesystem::copy_options::overwrite_existing);
        if (!coral::storage::write_startup_index(dir)) return 30;
        std::ifstream source(argv[4], std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
        LexiconTable primary;
        if (!primary.bind_data(bytes.data(), bytes.size())) return 31;
        std::vector<uint32_t> ordered, cached;
        coral::storage::build_text_index(primary, ordered);
        coral::storage::StartupStates states;
        const auto read_index = [&] {
            return coral::storage::read_startup_index(dir, bytes.data(), bytes.size(), primary.entry_count(), cached, states);
        };
        if (!read_index() || cached != ordered || states.states.at(12) != a) return 32;
        ContextScorer accelerated, changed;
        if (!accelerated.load_pair_bonus_model(argv[1], dir / "unused", error, states) ||
            accelerated.pair_bonus_state(12) != a) return 33;
        if (!changed.load_pair_bonus_model(argv[3], argv[4], error, states) || changed.pair_bonus_state(12)) return 34;
        bytes.back() ^= 1;
        if (read_index()) return 35;
        bytes.back() ^= 1;
        std::filesystem::resize_file(dir / "startup.idx", 90);
        if (read_index() || cached != ordered || states.states.at(12) != a) return 36;
#endif
        std::mt19937 random(20261030);
        const auto expected_bonus = [](uint32_t previous, uint32_t next) {
            if (previous == 12 && next == 13) return 8.;
            if (previous == 12 && next == 12) return 1.;
            if (previous == 13 && next == 14) return 2.;
            if (previous == 15 && next == 14) return 1.;
            if (previous == 0 && next == 13) return .5;
            return 0.;
        };
        for (int trial = 0; trial < 180; ++trial) {
            const int length = 4 + random() % 3;
            std::vector<Edge> edges;
            for (int from = 0; from < length; ++from) {
                for (int size = 1; size <= 2 && from + size <= length; ++size) {
                    for (int k = 0; k < 2; ++k) {
                        const uint32_t id = random() % 5 == 0 ? 99 : 12 + random() % 4;
                        edges.push_back({from, from + size, id, -.1f * float(1 + random() % 35)});
                    }
                }
            }
            const std::string trial_input = trial % 2 ? std::string(length-2,'a')+"ba" : std::string(length,'a');
            if (trial % 2) edges.push_back({length-2,length,16,-.2f});
            const uint32_t condition = trial % 3 ? 12 : kInvalidPhraseId;
            const float influence = trial % 2 ? .7f : 0.f;
            double expected = std::numeric_limits<double>::infinity();
            std::function<void(int,uint32_t,bool,double)> visit = [&](int at, uint32_t previous, bool first, double cost) {
                if (at == length) { expected = std::min(expected, cost); return; }
                for (const auto& edge : edges) if (edge.from == at) {
                    const bool external = first && condition != kInvalidPhraseId && influence > 0;
                    const double reward = expected_bonus(first ? (external ? condition : 0) : previous, edge.id);
                    // 未知词之后只是断开上下文，不能误当作新的句首。
                    const double actual = !first && previous == 99 ? 0 : reward;
                    const double terminal = trial % 2 && edge.to == length && edge.from == length-2 && edge.id == 16 ? 1. : 0.;
                    visit(edge.to, edge.id, false, cost - edge.weight - (external ? influence : 1.) * actual - terminal);
                }
            };
            visit(0,0,true,0);
            const auto actual = decode(edges,length,condition,influence,model,nullptr,trial_input);
            if (std::abs(actual - expected) > 1e-4) {
                std::cerr << "Bonus DAG mismatch " << trial << ' ' << actual << ' ' << expected; return 8;
            }
            std::string baseline, empty;
            const auto base = decode(edges,length,condition,influence,plain,&baseline,trial_input);
            const auto off = decode(edges,length,condition,influence,zero,&empty,trial_input);
            if (base != off || baseline != empty) return 9;
        }
        // 高词对奖励和末尾奖励同时存在时，搜索势差必须精确还原原始总分。
        std::string terminal_first;
        const auto terminal_cost=decode({{0,1,12,-1.f},{1,2,13,-1.f},
            {2,4,16,-.8f},{2,4,17,-.1f}},4,kInvalidPhraseId,1.f,model,&terminal_first,"aaba");
        if (terminal_first!="甲乙吧" || std::abs(terminal_cost+6.2)>1e-4) return 19;
        // 单字母输入不参与整词外部奖励。
        std::string first;
        decode({{0,1,12,-.1f},{0,1,13,-2.f}},1,12,1.f,model,&first);
        if (first != "甲") return 10;
        // 上屏“甲”再打 yi，已有同音词“乙”可凭外部奖励胜出。强势拆分路径不得混入。
        const std::vector<Edge> direct = {{0,2,18,-.1f},{0,2,13,-2.f},{0,1,12,-.1f},{1,2,13,-.1f}};
        FirstScore score{};
        const auto cost = decode(direct,2,12,.7f,model,&first,"yi",&score);
        if (first != "乙" || score.count != 3 || std::abs(cost-.1) > 1e-5 ||
            std::abs(score.probability + 2./3) > 1e-5 || std::abs(score.bonus-5.6/3) > 1e-5)
            throw std::runtime_error("Direct homophone context or dictionary-only path mismatch");
        // 弱条件不足以跨过分差，关闭条件或缺少词对表时保持原有词序。
        for (float influence : {0.f, .2f}) {
            decode(direct,2,12,influence,model,&first,"yi");
            if (first != "已") return 40;
        }
        decode(direct,2,12,.7f,plain,&first,"yi");
        if (first != "已") return 41;
        // 词表包含句首到“乙”的奖励；未知上文和空上文均不能退回句首奖励。
        for (uint32_t condition : {kInvalidPhraseId, uint32_t{99}}) {
            decode({{0,2,18,-.1f},{0,2,13,-.2f}},2,condition,1.f,model,&first,"yi");
            if (first != "已") return 42;
        }
        // 多字母声母仍是简拼，不能仅用字母数判定全拼。
        decode(direct,2,12,.7f,model,&first,"zh");
        if (first != "已") return 43;
        std::cout << "180 exhaustive DAG checks, empty-table replay, dictionary replacement and reload checks passed\n";
        return 0;
    } catch (const std::exception& failure) { std::cerr << failure.what(); return 1; }
}
