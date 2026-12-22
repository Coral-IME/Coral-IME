#pragma once
#ifndef CORAL_INCLUDE_CORAL_COMPOSITION_LOCAL_REPAIR_H_INCLUDED
#define CORAL_INCLUDE_CORAL_COMPOSITION_LOCAL_REPAIR_H_INCLUDED

#include "coral/composition/full_pinyin.h"
#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace coral::composition {

// 只处理一个汉字对应一个完整音节的未上屏部分。选区以右端为锚，不修改原始拼音。
class LocalRepair {
public:
    static bool han(std::wstring_view text) {
        return !text.empty() && std::all_of(text.begin(), text.end(), [](wchar_t ch) {
            return (ch >= 0x3400 && ch <= 0x4dbf) || (ch >= 0x4e00 && ch <= 0x9fff);
        });
    }

    static bool aligned(std::wstring_view raw, std::wstring_view word, std::wstring_view reading) {
        if (word.size() < 2 || !han(word) || reading.empty() || reading.back() == L'\'') return false;
        size_t at = 0, count = 0;
        while (!reading.empty()) {
            const auto split = reading.find(L'\'');
            const auto part = reading.substr(0, split);
            if (part.empty() || part.size() > 6 || raw.substr(at, part.size()) != part) return false;
            char letters[6];
            for (size_t i = 0; i < part.size(); ++i) {
                if (part[i] < L'a' || part[i] > L'z') return false;
                letters[i] = static_cast<char>(part[i]);
            }
            if (!std::binary_search(std::begin(kFullPinyin), std::end(kFullPinyin),
                    std::string_view(letters, part.size()))) return false;
            at += part.size();
            ++count;
            if (split == std::wstring_view::npos) break;
            if (at < raw.size() && raw[at] == L'\'') ++at;
            reading.remove_prefix(split + 1);
        }
        return at == raw.size() && count == word.size();
    }

    LocalRepair(std::wstring word, std::wstring reading)
        : text_(std::move(word)), reading_(std::move(reading)), end_(text_.size()) {
        ends_.push_back(0);
        for (size_t i = 0; i < reading_.size(); ++i)
            if (reading_[i] == L'\'') ends_.push_back(i + 1);
        ends_.push_back(reading_.size() + 1);
    }

    const std::wstring& text() const { return text_; }
    const std::wstring& reading() const { return reading_; }
    size_t start() const { return end_ - width_; }
    size_t width() const { return width_; }
    bool modified() const { return !undo_.empty(); }
    std::wstring selected_reading() const {
        return width_ ? reading_.substr(ends_[start()], ends_[end_] - ends_[start()] - 1) : L"";
    }

    // 位置从 1 开始，0 表示键盘切换或点击入口。
    bool focus(size_t position = 0) {
        if (text_.size() < 2 || ends_.size() != text_.size() + 1 || position > text_.size()) return false;
        if (position && position != end_) width_ = 0;
        if (position) end_ = position;
        width_ = width_ == 1 ? 2 : 1;
        end_ = (std::max)(end_, width_);
        return true;
    }
    bool move(int direction) {
        if (!width_) return false;
        if (direction < 0 && start()) --end_;
        else if (direction > 0 && end_ < text_.size()) ++end_;
        else return false;
        return true;
    }
    bool accepts(std::wstring_view word, std::wstring_view reading) const {
        return width_ && word.size() == width_ && han(word) &&
            text_.compare(start(), width_, word) != 0 && selected_reading() == reading;
    }
    bool replace(const std::wstring& word, const std::wstring& reading) {
        if (!accepts(word, reading)) return false;
        if (undo_.size() == 32) undo_.erase(undo_.begin() + 1);
        undo_.push_back(text_);
        text_.replace(start(), width_, word);
        width_ = 0;
        return true;
    }
    // 返回 false 表示已回到原候选页。
    bool cancel() {
        if (width_) width_ = 0;
        else if (!undo_.empty()) {
            text_ = std::move(undo_.back());
            undo_.pop_back();
        }
        return modified();
    }

private:
    std::wstring text_, reading_;
    size_t end_, width_ = 0;
    std::vector<size_t> ends_;
    std::vector<std::wstring> undo_;
};
}

#endif
