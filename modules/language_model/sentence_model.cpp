#include "coral/language_model/sentence_model.h"
#include "coral/language_model/pair_bonus_model.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace coral::language_model {
namespace {
constexpr size_t kAlphabet = 8192;
constexpr size_t kUnigrams = 16 + 65536 * 2;
constexpr size_t kOffsets = kUnigrams + kAlphabet * 4;
constexpr size_t kHeaderSize = kOffsets + (11 * kAlphabet + 4) * 4;
constexpr size_t kMaxBytes = 9040887;
constexpr size_t kBeam = 16;
constexpr size_t kFinalists = 4;
constexpr unsigned kWidth[] = {2, 3, 3, 3};
constexpr unsigned kBits[] = {6, 6, 6, 8};
constexpr double kScale[] = {3.6, 4, 4, 48};
using Features = std::array<double, 8>;

uint32_t read32(const uint8_t *p) {
    return p[0] | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// 三、四字分表，使用同一散列的高 31 位。二字和远距搭配保留完整键。
uint64_t fingerprint(uint64_t key) {
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9ULL;
    key = (key ^ (key >> 27)) * 0x94d049bb133111ebULL;
    return (key ^ (key >> 31)) >> 33;
}

struct Hypothesis {
    SentencePath path;
    uint64_t tail = 1;
    uint32_t pair_state = 0;
    double prefix = 0, score = 0;
    Features features{};
};

bool higher(const Hypothesis &a, const Hypothesis &b) { return a.score > b.score; }

void prune(std::vector<Hypothesis> &row) {
    std::stable_sort(row.begin(), row.end(), higher);
    std::unordered_set<std::string> seen;
    size_t count = 0;
    for (size_t i = 0; i < row.size() && count < kBeam; ++i) {
        if (!seen.insert(row[i].path.text).second)
            continue;
        if (i != count)
            row[count] = std::move(row[i]);
        ++count;
    }
    row.resize(count);
}

// 对汉字表以外的字符使用未知字编号。无效文本放弃补搜。
template <class Visitor> bool visit_text(std::string_view text, Visitor visit) {
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = uint8_t(text[i++]);
        if (lead < 128) {
            if (!visit(lead))
                return false;
            continue;
        }
        if (lead < 0xc2 || lead > 0xf4)
            return false;
        const unsigned extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        uint32_t value = lead & (63u >> extra);
        if (text.size() - i < extra)
            return false;
        for (unsigned j = 0; j < extra; ++j) {
            uint8_t next = uint8_t(text[i++]);
            if ((next & 192) != 128)
                return false;
            value = (value << 6) | (next & 63);
        }
        if ((extra == 2 && value < 2048) || (extra == 3 && value < 65536) || value > 0x10ffff ||
            (value >= 0xd800 && value <= 0xdfff) || !visit(value))
            return false;
    }
    return true;
}

double smooth(double prior, double context, double count, int order) {
    if (context <= 0)
        return prior;
    const double strength = (order == 1 ? 4. : order == 2 ? 2.5 : 2.) * std::sqrt(context);
    if (count > 0)
        return (std::min(count, context) + strength * prior) / (context + strength);
    // 被裁剪的组合仍有可能出现，按阶数限制缺项惩罚。
    double limit = order == 1 ? .12 : order == 2 ? .5 : .85;
    double threshold = .3 * (order == 1 ? 10 : order == 2 ? 100 : 275);
    return prior * std::max(strength / (context + strength),
                            std::min(limit, threshold / (threshold + context * prior)));
}
}

struct SentenceModel::Data {
    const uint8_t *bytes = nullptr;
    const uint8_t *index[4]{};
    double counts[4][256]{};
    double total = 0;
#ifdef _WIN32
    ~Data() {
        if (bytes)
            UnmapViewOfFile(bytes);
    }
#else
    std::vector<uint8_t> storage;
#endif
    bool load(const std::filesystem::path &path) {
#ifdef _WIN32
        HANDLE file =
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER length{};
        bool valid = GetFileSizeEx(file, &length) && length.QuadPart >= static_cast<LONGLONG>(kHeaderSize) &&
                     length.QuadPart <= static_cast<LONGLONG>(kMaxBytes);
        HANDLE mapping = valid ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
        CloseHandle(file);
        if (!mapping)
            return false;
        bytes = static_cast<const uint8_t *>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        CloseHandle(mapping);
        if (!bytes)
            return false;
        size_t size = static_cast<size_t>(length.QuadPart);
#else
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() < std::streamoff(kHeaderSize) || file.tellg() > std::streamoff(kMaxBytes))
            return false;
        size_t size = static_cast<size_t>(file.tellg());
        storage.resize(size);
        file.seekg(0);
        if (!file.read(reinterpret_cast<char *>(storage.data()), size))
            return false;
        bytes = storage.data();
#endif
        if (read32(bytes) != 0x374c4d43 || read32(bytes + 4) != size || !read32(bytes + 12))
            return false;
        uint32_t hash = 2166136261u;
        for (size_t i = 12; i < size; ++i)
            hash = (hash ^ bytes[i]) * 16777619u;
        if (hash != read32(bytes + 8))
            return false;
        total = read32(bytes + 12) + 2000.;
        for (unsigned c = 0; c < 65536; ++c)
            if (symbol(c) >= kAlphabet)
                return false;
        size_t pos = kHeaderSize;
        const uint8_t *cursor = bytes + kOffsets;
        for (unsigned d = 0; d < 4; ++d) {
            index[d] = cursor;
            if (read32(cursor) != pos)
                return false;
            size_t rows = d ? kAlphabet : kAlphabet * 8;
            for (size_t j = 0; j <= rows; ++j, cursor += 4) {
                size_t next = read32(cursor);
                if (next < pos || next > size || (next - pos) % kWidth[d])
                    return false;
                pos = next;
            }
            for (unsigned i = 0; i < (1u << kBits[d]); ++i)
                counts[d][i] = d == 3 ? i / kScale[d] : std::exp(i / kScale[d]);
        }
        return pos == size;
    }
    uint32_t symbol(uint32_t c) const {
        if (c > 65535)
            return 0;
        const auto *p = bytes + 16 + 2 * c;
        return p[0] | (uint32_t(p[1]) << 8);
    }
    double unigram(uint32_t id) const { return read32(bytes + kUnigrams + 4 * id); }
    template <unsigned D> double lookup(uint32_t first, uint64_t rest) const {
        if (!first)
            return 0;
        constexpr unsigned width = kWidth[D], bits = kBits[D], shift = width * 8 - bits;
        uint64_t key;
        if constexpr (D == 0)
            key = (first << 13) | rest;
        else if constexpr (D == 3)
            key = (first << 16) | rest;
        else
            key = fingerprint((uint64_t(first) << (13 * (D + 1))) | rest);
        const auto *offsets = index[D] + 4 * (key >> shift);
        const size_t start = read32(offsets);
        uint32_t target = uint32_t(key) & ((1u << shift) - 1);
        size_t lo = 0, hi = (read32(offsets + 4) - start) / width;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            const auto *p = bytes + start + mid * width;
            uint32_t value = p[0] | (uint32_t(p[1]) << 8);
            if constexpr (width == 3)
                value |= uint32_t(p[2]) << 16;
            if ((value >> bits) == target)
                return counts[D][value & ((1u << bits) - 1)];
            if ((value >> bits) < target)
                lo = mid + 1;
            else
                hi = mid;
        }
        return 0;
    }
    // 尾部按每字 13 位保存，只需最近三个字。
    double step(uint64_t tail, uint32_t x) const {
        uint32_t a = tail & 8191, b = (tail >> 13) & 8191, c = (tail >> 26) & 8191;
        double p = smooth((unigram(x) + .1) / total, unigram(a), lookup<0>(a, x), 1);
        if (a && b) {
            p = smooth(p, lookup<0>(b, a), lookup<1>(b, (a << 13) | x), 2);
            if (c)
                p = smooth(p, lookup<1>(c, (b << 13) | a), lookup<2>(c, (uint64_t(b) << 26) | (a << 13) | x),
                           3);
        }
        return std::log(p);
    }

    bool evaluate(Hypothesis &item) const {
        uint32_t ids[64] = {1};
        size_t n = 1;
        if (!visit_text(item.path.text, [&](uint32_t ch) {
                if (n >= 62)
                    return false;
                ids[n++] = symbol(ch);
                return true;
            }))
            return false;
        ids[n++] = 2;
        double grams[64][4]{};
        auto &f = item.features;
        f[0] = item.path.base;
        for (size_t i = 0; i < n; ++i) {
            uint32_t k = ids[i];
            grams[i][0] = unigram(k);
            if (i + 1 < n)
                grams[i][1] = lookup<0>(k, ids[i + 1]);
            if (i + 2 < n)
                grams[i][2] = lookup<1>(k, (ids[i + 1] << 13) | ids[i + 2]);
            if (i + 3 < n)
                grams[i][3] = lookup<2>(k, (uint64_t(ids[i + 1]) << 26) | (ids[i + 2] << 13) | ids[i + 3]);
            if (i)
                for (size_t j = i + 4; j < n - 1 && j <= i + 12; ++j)
                    f[4] += lookup<3>(k, ids[j]);
        }
        // 分别从左右两端计算条件概率，特征只记录升阶后的增量。
        double score = 0;
        for (int i = 0; i < int(n); ++i)
            for (int dir : {-1, 1}) {
                if (i + dir < 0 || i + dir >= int(n))
                    continue;
                double p = (grams[i][0] + .1) / total, prev = 0;
                for (int d = 1; d <= 3 && i + d * dir >= 0 && i + d * dir < int(n); ++d) {
                    double den = grams[dir < 0 ? i - d : i + 1][d - 1];
                    if (!den)
                        break;
                    p = smooth(p, den, grams[dir < 0 ? i - d : i][d], d);
                    double current = std::log(p);
                    f[d] += .5 * (current - prev);
                    prev = current;
                }
                score += .5 * std::log(p);
            }
        item.score = .32 * f[0] + .52 * score + .28 * f[4];
        return std::isfinite(item.score);
    }

    bool search(const SentenceSearch &request, std::vector<Hypothesis> &pool,
                const std::function<bool()> &cancelled) const {
        const size_t end = request.end;
        std::vector<std::vector<const SentenceArc *>> outgoing(end);
        for (const auto &arc : request.graph) {
            if (arc.from < 0 || arc.to <= arc.from || size_t(arc.to) > end || arc.word.empty() ||
                !std::isfinite(arc.weight))
                return false;
            outgoing[arc.from].push_back(&arc);
        }
        std::vector<std::vector<Hypothesis>> rows(end + 1);
        rows[0].emplace_back();
        if (request.pair_bonus)
            rows[0].back().pair_state = request.pair_bonus->word_state("<s>");
        std::unordered_map<uint64_t, double> cache;
        auto advance = [&](uint64_t tail, uint32_t next) {
            auto [it, inserted] = cache.try_emplace((tail << 13) | next);
            if (inserted)
                it->second = step(tail, next);
            return it->second;
        };
        // 给每个拼音位置单独保留不同文本。限制极端歧义输入的临时内存。
        size_t expanded = 0;
        for (size_t i = 0; i < end; ++i) {
            if (rows[i].empty())
                continue;
            prune(rows[i]);
            for (auto arc : outgoing[i]) {
                if (cancelled && cancelled())
                    return false;
                for (const auto &prev : rows[i]) {
                    if (++expanded > 65536)
                        return false;
                    auto path = prev;
                    path.path.base += arc->weight;
                    if (request.pair_bonus)
                        path.path.base += request.pair_bonus->bonus(prev.pair_state, arc->state);
                    path.pair_state = arc->state;
                    if (!visit_text(arc->word, [&](uint32_t ch) {
                            auto id = symbol(ch);
                            path.prefix += advance(path.tail, id);
                            path.tail = ((path.tail << 13) | id) & ((1ULL << 39) - 1);
                            return true;
                        }))
                        return false;
                    path.score =
                        path.path.base + path.prefix + (size_t(arc->to) == end ? advance(path.tail, 2) : 0.);
                    path.path.arcs.push_back(arc->id);
                    path.path.text += arc->word;
                    rows[arc->to].push_back(std::move(path));
                }
            }
            std::vector<Hypothesis>().swap(rows[i]);
        }
        prune(rows.back());
        std::unordered_set<std::string> seen;
        for (const auto &path : request.paths) {
            seen.insert(path.text);
            Hypothesis item;
            item.path = path;
            item.features[5] = 1;
            item.features[6] = pool.empty() ? 1. : 0.;
            pool.push_back(std::move(item));
        }
        for (auto &item : rows.back())
            if (seen.insert(item.path.text).second)
                pool.push_back(std::move(item));
        return pool.size() >= 2;
    }
};

SentenceModel::SentenceModel(std::filesystem::path file) : file_(std::move(file)) {}
SentenceModel::~SentenceModel() = default;

bool SentenceModel::rerank(SentenceSearch &request, const CharacterModel &neural,
                           const std::function<bool()> &cancelled) const {
    request.winner = {};
    if (request.end < 1 || request.end > 512 || request.pinyin.empty() || request.pinyin.size() > 50 ||
        request.paths.empty() || request.paths.size() > 128 || request.graph.size() > 8192 ||
        (cancelled && cancelled()))
        return false;
    std::call_once(once_, [this] {
        auto data = std::make_unique<Data>();
        if (data->load(file_))
            data_ = std::move(data);
    });
    if (!data_ || (cancelled && cancelled()))
        return false;
    std::vector<Hypothesis> pool;
    if (!data_->search(request, pool, cancelled))
        return false;
    for (auto &item : pool) {
        if ((cancelled && cancelled()) || !data_->evaluate(item))
            return false;
    }
    std::stable_sort(pool.begin(), pool.end(), higher);
    if (pool.size() > kFinalists)
        pool.resize(kFinalists);
    std::vector<std::string_view> texts;
    for (const auto &item : pool)
        texts.emplace_back(item.path.text);
    std::vector<double> scores;
    if (!neural.score_candidates({}, texts, scores, cancelled) || scores.size() != pool.size())
        return false;
    double best = -1e100;
    for (double s : scores)
        if (std::isfinite(s))
            best = std::max(s, best);
    // 全部文本都含字符模型未收录的字时，统一按缺失特征处理，仍由统计证据决定顺序。
    // 基础分、二至四字增量、远距搭配、原路径、原首选、相对神经分。
    constexpr Features weights = {.23706056840958073, .2070478275671815,  .36905093814646694,
                                  .49761524420342496, .18456243487900448, -.23770506115857545,
                                  .11638836661034979, .4214010477318323};
    for (size_t i = 0; i < pool.size(); ++i) {
        auto &item = pool[i];
        item.features[7] = std::isfinite(scores[i]) ? std::clamp(scores[i] - best, -16., 0.) : -2.;
        item.score = 0;
        for (size_t j = 0; j < weights.size(); ++j)
            item.score += weights[j] * item.features[j];
    }
    if (cancelled && cancelled())
        return false;
    request.winner = std::move(std::min_element(pool.begin(), pool.end(), higher)->path);
    return true;
}

bool SentenceArc::operator==(const SentenceArc &other) const {
    return id == other.id && from == other.from && to == other.to && state == other.state &&
           weight == other.weight && word == other.word;
}
bool SentencePath::operator==(const SentencePath &other) const {
    return text == other.text && base == other.base && arcs == other.arcs;
}
bool SentenceSearch::matches(const SentenceSearch &other) const {
    return end == other.end && model == other.model && pair_bonus == other.pair_bonus &&
           pinyin == other.pinyin && paths == other.paths && graph == other.graph;
}
}
