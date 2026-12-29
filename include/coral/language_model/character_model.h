#ifndef CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_CHARACTER_MODEL_H_INCLUDED
#define CORAL_INCLUDE_CORAL_LANGUAGE_MODEL_CHARACTER_MODEL_H_INCLUDED

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace coral::language_model {

// 外置字符因果模型；实例拥有权重和最近一次有效前文的推理状态，不缓存候选结果。
class CharacterModel {
public:
    CharacterModel();
    ~CharacterModel();
    CharacterModel(CharacterModel&&) noexcept;
    CharacterModel& operator=(CharacterModel&&) noexcept;
    CharacterModel(const CharacterModel&) = delete;
    CharacterModel& operator=(const CharacterModel&) = delete;
    bool load_file(const std::filesystem::path& path, std::string& error);
    bool valid() const noexcept;
    // 常驻权重数组的字节数，不包含词表哈希表与单次评分工作区。
    std::size_t weight_bytes() const noexcept;
    // 不支持的候选返回 NaN；资源预算失败返回 false，调用方保留原排序。
    bool score_candidates(std::string_view context, const std::vector<std::string_view>& texts,
        std::vector<double>& scores, const std::function<bool()>& cancelled = {}) const;
    // 同一名单只比较发音切分一致的短片段，词格筛选和模型入口共用上限。
    static constexpr std::size_t kMaxSegmentCandidates = 8;
    static constexpr std::size_t kMaxSegmentCharacters = 7;
    // 未知字断开历史。返回实际可用的连续字符数，不执行神经推理。
    std::size_t context_length(std::string_view context) const;
    // 连续输入短名单专用：在整段条件分上复核远处话题，普通组句和原始概率接口不参与。
    bool score_segment(std::string_view context, const std::vector<std::string_view>& texts,
        std::vector<double>& scores, const std::function<bool()>& cancelled = {}) const;
private:
    bool score_impl(std::string_view context, const std::vector<std::string_view>& texts,
        std::vector<double>& scores, const std::function<bool()>& cancelled, bool segment) const;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // 命名空间 coral::language_model 结束
#endif
