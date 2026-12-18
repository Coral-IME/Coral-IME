#include "startup_index.h"
#include "lexicon_table.h"
#include "coral/language_model/pair_bonus_model.h"
#include <algorithm>
#include <fstream>
#include <numeric>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

namespace coral::storage {
void build_text_index(const phonetics::LexiconTable& table, std::vector<uint32_t>& index) {
    const auto* entries = table.entries();
    index.resize(table.entry_count());
    std::iota(index.begin(), index.end(), 0u);
    const auto less = [&](uint32_t a, uint32_t b) {
        const auto wa = table.entry_word(entries[a]), wb = table.entry_word(entries[b]);
        if (wa != wb) return wa < wb;
        const auto pa = table.entry_pinyin(entries[a]), pb = table.entry_pinyin(entries[b]);
        if (pa != pb) return pa < pb;
        return entries[a].weight > entries[b].weight;
    };
    std::sort(index.begin(), index.end(), less);
    index.erase(std::unique(index.begin(), index.end(), [&](uint32_t a, uint32_t b) {
        return table.entry_word(entries[a]) == table.entry_word(entries[b]) &&
            table.entry_pinyin(entries[a]) == table.entry_pinyin(entries[b]);
    }), index.end());
}

#ifdef _WIN32
namespace {
using Bytes = std::vector<uint8_t>;
using Digest = std::array<uint8_t, 32>;
namespace fs = std::filesystem;
// CIDX0001：小端序。主词库摘要、二元表载荷摘要、两组数量、下标及编号对、全文件校验。
constexpr size_t kHeader = 80;
constexpr size_t kLimit = 128u << 20;

Digest digest(const void* data, size_t size) {
    struct Provider {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        ~Provider() {
            if (hash) BCryptDestroyHash(hash);
            if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
        }
    } provider;
    Digest result{};
    if (size > UINT32_MAX ||
        BCryptOpenAlgorithmProvider(&provider.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
        BCryptCreateHash(provider.algorithm, &provider.hash, nullptr, 0, nullptr, 0, 0) < 0 ||
        BCryptHashData(provider.hash, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0) < 0 ||
        BCryptFinishHash(provider.hash, result.data(), static_cast<ULONG>(result.size()), 0) < 0)
        throw std::runtime_error("SHA256 failed");
    return result;
}

Bytes read_bytes(const fs::path& path, size_t limit) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    auto length = file.tellg();
    if (length <= 0 || uint64_t(length) > limit) throw std::runtime_error("Invalid resource size");
    Bytes data(static_cast<size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(data.data()), data.size()) || file.peek() != EOF)
        throw std::runtime_error("Incomplete resource");
    return data;
}

void append(Bytes& bytes, uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(uint8_t(value >> shift));
}
uint32_t number(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
}

bool write_startup_index(const fs::path& directory) {
    try {
        const auto data = read_bytes(directory / "mainlexicon.coral", 1u << 30);
        phonetics::LexiconTable table;
        if (!table.bind_data(data.data(), data.size())) return false;
        std::vector<uint32_t> index;
        build_text_index(table, index);
        StartupStates cache;
        auto model = read_bytes(directory / "languagemodel.coral", 512u << 20);
        if (model.size() >= 80 && !std::memcmp(model.data(), "CBGN0001", 8)) {
            language_model::PairBonusModel pairs;
            std::string error;
            if (!pairs.load(model.data(), model.size(), error)) return false;
            cache.model_digest = pairs.payload_digest();
            for (uint32_t i = 0; i < table.entry_count(); ++i) {
                const auto& entry = table.entries()[i];
                const auto state = pairs.word_state(table.entry_word(entry));
                if (state && cache.states.emplace(entry.phrase_id, state).first->second != state) return false;
            }
        }
        const auto length = kHeader + 4ull * index.size() + 8ull * cache.states.size() + 32;
        if (length > kLimit) return false;
        const auto hash = digest(data.data(), data.size());
        Bytes bytes{'C','I','D','X','0','0','0','1'};
        bytes.reserve(static_cast<size_t>(length));
        bytes.insert(bytes.end(), hash.begin(), hash.end());
        bytes.insert(bytes.end(), cache.model_digest.begin(), cache.model_digest.end());
        append(bytes, static_cast<uint32_t>(index.size()));
        append(bytes, static_cast<uint32_t>(cache.states.size()));
        for (const auto id : index) append(bytes, id);
        for (const auto& item : cache.states) { append(bytes, item.first); append(bytes, item.second); }
        const auto checksum = digest(bytes.data(), bytes.size());
        bytes.insert(bytes.end(), checksum.begin(), checksum.end());
        const auto target = directory / L"startup.idx";
        const auto temp = directory / (L"startup.idx." + std::to_wstring(GetCurrentProcessId()));
        HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        DWORD written = 0;
        const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
            && written == bytes.size() && FlushFileBuffers(file);
        CloseHandle(file);
        if (ok && MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(temp.c_str());
    } catch (...) {}
    return false;
}

bool read_startup_index(const fs::path& directory, const void* data, size_t size,
    uint32_t entries, std::vector<uint32_t>& index, StartupStates& states) {
    try {
        const auto bytes = read_bytes(directory / "startup.idx", kLimit);
        const auto* p = bytes.data();
        if (bytes.size() < kHeader + 32 || std::memcmp(p, "CIDX0001", 8)) return false;
        const auto count = number(p + 72), pairs = number(p + 76);
        if (!count || count > entries || pairs > entries ||
            kHeader + 4ull * count + 8ull * pairs + 32 != bytes.size()) return false;
        const auto checksum = digest(p, bytes.size() - 32);
        if (std::memcmp(checksum.data(), p + bytes.size() - 32, 32) ||
            std::memcmp(digest(data, size).data(), p + 8, 32)) return false;
        StartupStates cache;
        std::copy_n(p + 40, 32, cache.model_digest.begin());
        p += kHeader;
        std::vector<uint32_t> result(count);
        for (auto& id : result) {
            id = number(p);
            if (id >= entries) return false;
            p += 4;
        }
        cache.states.reserve(pairs);
        for (uint32_t i = 0; i < pairs; ++i, p += 8) {
            const auto state = number(p + 4);
            if (!state || state > 2000000 || !cache.states.emplace(number(p), state).second) return false;
        }
        states = std::move(cache);
        index.swap(result);
        return true;
    } catch (...) { return false; }
}
#else
bool write_startup_index(const std::filesystem::path&) { return false; }
bool read_startup_index(const std::filesystem::path&, const void*, size_t, uint32_t,
    std::vector<uint32_t>&, StartupStates&) { return false; }
#endif
}
