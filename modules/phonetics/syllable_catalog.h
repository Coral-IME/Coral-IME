#pragma once
#ifndef CORAL_MODULES_PHONETICS_SYLLABLE_CATALOG_H_INCLUDED
#define CORAL_MODULES_PHONETICS_SYLLABLE_CATALOG_H_INCLUDED

#include "coral/composition/full_pinyin.h"
#include <iterator>
#include <string_view>
#include <unordered_set>

inline std::unordered_set<std::string_view> validPinyinCombines
{
    std::begin(coral::composition::kFullPinyin), std::end(coral::composition::kFullPinyin)
};


#endif // VALIDPINYINCOMBINES_H
