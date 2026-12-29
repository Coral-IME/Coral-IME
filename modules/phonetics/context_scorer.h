/*
* @author: xuxiang
* @date: 2021-6-10 11:30:25
* @brief: 二元语言模型。按独立 magic 选择旧静态图或表面词概率模型。
*/
#pragma once
#ifndef CORAL_MODULES_PHONETICS_CONTEXT_SCORER_H_INCLUDED
#define CORAL_MODULES_PHONETICS_CONTEXT_SCORER_H_INCLUDED

#include <thirdparty/parallel_hashmap/phmap.h>
#include <marisa.h>
#include "bigram_table.h"
#include "../storage/startup_index.h"
#include "../storage/phrase_archive_view.hpp"
#include "verified_resource.h"
#include "coral/language_model/surface_model.h"
#include "coral/language_model/pair_bonus_model.h"
#include "coral/language_model/candidate_ranker.h"
#if CORAL_ENABLE_CHARACTER_MODEL
#include "coral/language_model/character_model.h"
#include "coral/language_model/sentence_model.h"
#endif
#include <cmath>
#include <unordered_map>

namespace coral::phonetics {
class ContextScorer
{
public:
	ContextScorer();
	~ContextScorer();
	bool build_g_bin_only(const filesystem::path& modelBigramFile,
		const filesystem::path& unigramSourceFile);
	// 点查兼容包装（拼音纠错等点查场景）：
	// 从 start 态模拟一次组合转移，命中返回二元 log 概率，未命中返回 backoff 平滑结果，
	// 前词不在模型中返回 LOG_INFINITE_SIMAL（与旧 wsfa 语义一致）。
	coral::phonetics::Score get_bigram(const uint32_t prevId, const uint32_t successor_id) const;
	bool load_g_bin_only(const coral::phonetics::ResourceLocation& gbinFile,
		const string& versionId, coral::storage::StartupStates cache = {});

	// 组合解码接口：直接暴露 languagemodel.coral 模型视图
	const coral::phonetics::BigramTable* gbin() const {
        return !pair_bonus_loaded_ && !surface_model_.valid() && gbin_view_.valid() ? &gbin_view_.model() : nullptr;
    }
    const coral::language_model::SurfaceModel* surface_model() const {
        return surface_model_.valid() ? &surface_model_ : nullptr;
    }
    bool load_surface_model(const filesystem::path& model, const filesystem::path& lexicon,
        std::string& error);
    bool load_pair_bonus_model(const filesystem::path& model, const filesystem::path& lexicon,
        std::string& error, coral::storage::StartupStates cache = {});
    const coral::language_model::PairBonusModel* pair_bonus_model() const {
        return pair_bonus_loaded_ && pair_bonus_ && pair_bonus_->max_bonus() > 0 ? pair_bonus_.get() : nullptr;
    }
    std::shared_ptr<const coral::language_model::PairBonusModel> shared_pair_bonus_model() const {
        return pair_bonus_model() ? std::static_pointer_cast<const coral::language_model::PairBonusModel>(pair_bonus_)
                                  : nullptr;
    }
    uint32_t pair_bonus_state(uint32_t phrase_id) const {
        const auto found = pair_bonus_states_.find(phrase_id);
        return found == pair_bonus_states_.end() ? 0 : found->second;
    }
    // 读音是输入观测，不改变词面语言模型的一元、二元或回退概率。
    double reading_log_prior(uint32_t phrase_id) const {
        const auto found = reading_log_priors_.find(phrase_id);
        return found == reading_log_priors_.end() ? 0.0 : found->second;
    }
#if CORAL_ENABLE_CHARACTER_MODEL
    void configure_character_model(const std::filesystem::path& default_path, bool enabled = true);
    const coral::language_model::CharacterModel* character_model() const {
        return character_model_.get();
    }
    std::shared_ptr<const coral::language_model::CharacterModel> shared_character_model() const { return character_model_; }
    std::shared_ptr<const coral::language_model::SentenceModel> sentence_model() const { return sentence_model_; }
    const coral::language_model::SentenceModel* short_sentence_model() const { return short_sentence_model_.get(); }
    double character_weight() const { return character_weight_; }
    const coral::language_model::CandidateRanker* candidate_ranker() const {
        return candidate_ranker_.valid() ? &candidate_ranker_ : nullptr;
    }
    bool load_candidate_ranker(const filesystem::path& path, std::string& error) {
        return candidate_ranker_.load_file(path, error);
    }
    bool load_character_model(const filesystem::path& path, double weight, std::string& error) {
        if (!std::isfinite(weight) || weight < 0 || weight > 8) return false;
        auto model = std::make_shared<coral::language_model::CharacterModel>();
        if (!model->load_file(path, error)) return false;
        candidate_ranker_ = {};
        sentence_model_.reset();
        character_model_ = std::move(model);
        character_weight_ = weight; return true;
    }
#endif

private:
	coral::storage::BigramMappedView gbin_view_;
    coral::language_model::SurfaceModel surface_model_;
    std::unordered_map<uint32_t, double> reading_log_priors_;
    std::shared_ptr<coral::language_model::PairBonusModel> pair_bonus_;
    std::unordered_map<uint32_t, uint32_t> pair_bonus_states_;
    bool pair_bonus_loaded_ = false;
#if CORAL_ENABLE_CHARACTER_MODEL
    std::shared_ptr<const coral::language_model::CharacterModel> character_model_;
    std::shared_ptr<const coral::language_model::SentenceModel> sentence_model_;
    std::unique_ptr<coral::language_model::SentenceModel> short_sentence_model_;
    double character_weight_ = 0;
    coral::language_model::CandidateRanker candidate_ranker_;
#endif
};
} // 命名空间 coral::phonetics 结束（批次 2）


#endif // LANGUAGEMODEL_H
