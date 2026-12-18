#ifndef CORAL_MODULES_STORAGE_STARTUP_INDEX_H_INCLUDED
#define CORAL_MODULES_STORAGE_STARTUP_INDEX_H_INCLUDED

#include <array>
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace coral::phonetics { class LexiconTable; }

namespace coral::storage {
struct StartupStates {
    std::array<uint8_t, 32> model_digest{};
    std::unordered_map<uint32_t, uint32_t> states;
};

void build_text_index(const phonetics::LexiconTable& table, std::vector<uint32_t>& index);
bool write_startup_index(const std::filesystem::path& directory);
bool read_startup_index(const std::filesystem::path& directory, const void* data, size_t size,
    uint32_t entries, std::vector<uint32_t>& index, StartupStates& states);
}
#endif
