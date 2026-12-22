#include "pch.h"
#include "core_operations.h"
#include "runtime_context.h"
#include "preference_registry.h"
#include "coral/composition/session_port.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace coral::composition;

namespace {
void require(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

std::unique_ptr<SessionPort> open_runtime(const std::filesystem::path& runtime, const std::filesystem::path& user, bool sync = true)
{
    require(_putenv_s("CORAL_LANGENGINE_DATA_DIR", runtime.string().c_str()) == 0, "set isolated runtime");
    return make_initialized_session_port(user.string(), sync);
}

void check_candidates(SessionPort& port, const std::string& greeting, const std::string& country, bool u_mode)
{
    const auto token = port.open_session();
    require(token != 0, "new session opened");
    require(coral::Engine::compatInstance().config().isUMode() == u_mode, "runtime configuration rebound");
    SessionSettings settings;
    settings.pinyin_correction = false;
    settings.u_mode = u_mode;
    require(static_cast<bool>(port.apply_settings(token, 1, settings)), "simplified settings");
    auto result = port.query_page(token, 2, "", "nihao", 0, 7, 0);
    require(static_cast<bool>(result) && !result.output.candidates.empty(), "real greeting query");
    if (result.output.candidates.candidates[0].word != greeting)
    {
        std::cerr << "Greeting expected=" << greeting << " returned=";
        for (const auto& candidate : result.output.candidates.candidates) std::cerr << candidate.word << '|';
        std::cerr << '\n';
        throw std::runtime_error("new primary data actually used");
    }
    settings.traditional_chinese = true;
    require(static_cast<bool>(port.apply_settings(token, 3, settings)), "traditional settings");
    result = port.query_page(token, 4, "", "zhongguo", 0, 7, 0);
    require(static_cast<bool>(result) && !result.output.candidates.empty(), "real conversion query");
    require(result.output.candidates.candidates[0].word == country, "new OpenCC directory actually used");
    port.close_session(token);
}
#if CORAL_ENABLE_CHARACTER_MODEL
void check_character_switch(const std::filesystem::path& runtime, const std::filesystem::path& user)
{
    const char* model_path = std::getenv("CORAL_TEST_CHARACTER_MODEL");
    require(model_path && *model_path, "self-authored character fixture provided");
    _putenv_s("CORAL_CHARACTER_MODEL", model_path);
    _putenv_s("CORAL_CHARACTER_WEIGHT", "1");
    std::filesystem::create_directories(user / "config");
    std::filesystem::copy_file(runtime / "config/coralpinyinConfig.ini", user / "config/coralpinyinConfig.ini",
        std::filesystem::copy_options::overwrite_existing);
    const auto trace = user / "character-trace.tsv";
    _putenv_s("CORAL_CHARACTER_TRACE", trace.string().c_str());
    auto trace_size = [&] { return std::filesystem::exists(trace) ? std::filesystem::file_size(trace) : 0; };
    auto query = [](SessionPort& port, const std::string& input) {
        const auto session = port.open_session();
        SessionSettings settings; settings.pinyin_correction = false;
        require(static_cast<bool>(port.apply_settings(session, 1, settings)), "neural switch session settings");
        auto result = port.query_page(session, 2, "", input, 0, 7, 0);
        require(result && !result.output.candidates.empty(), "neural switch real query");
        port.close_session(session);
    };
    auto check_segment = [](SessionPort& port, bool enabled) {
        const auto token = port.open_session();
        SessionSettings settings;
        settings.pinyin_correction = false;
        std::uint64_t request = 0;
        auto first_word = [&](const std::string& context, int mode) {
            auto page = port.query_page(token, ++request, context, "zai", 0, 7, mode);
            require(page && !page.output.candidates.empty() && !page.value, "segment has one stable initial page");
            return page.output.candidates.candidates.front().word;
        };
        require(static_cast<bool>(port.apply_settings(token, ++request, settings)), "segment settings");
        require(first_word("", kModeQuanpin) == u8"在", "no history keeps dictionary order");
        require(first_word(u8"甲", kModeQuanpin) == (enabled ? u8"再" : u8"在"), "segment model follows startup switch");
        const auto query_id = request;
        auto late = port.refine_candidates(token, ++request, query_id, false);
        require(late && !late.value && late.output.candidates.empty(), "no late segment replacement");
        require(first_word(u8"甲", kModeDoublepinyin) == u8"在", "mode change invalidates segment order");
        settings.smart_prediction = false;
        require(static_cast<bool>(port.apply_settings(token, ++request, settings)), "disable context");
        require(first_word(u8"甲", kModeQuanpin) == u8"在", "prediction disabled keeps dictionary order");
        port.close_session(token);
    };
    auto first = open_runtime(runtime, user);
    require(first && first->available() && sConfig->get_smart_candidates(), "smart candidates starts enabled");
    // 人工主词典只含“在/再”两个同音单字，长输入必须走组合路径。
    const std::string input = "zaizaizaizai";
    check_segment(*first, true);
    query(*first, input);
    const auto enabled_size = trace_size();
    require(enabled_size > 0, "default startup actually scores with neural model");
    sConfig->set_smart_candidates(false);
    coral::runtime::refresh_runtime_settings();
    query(*first, input + "zai");
    require(trace_size() > enabled_size, "saving disable does not alter the running engine");
    first.reset();

    auto disabled = open_runtime(runtime, user);
    require(disabled && disabled->available() && !sConfig->get_smart_candidates(), "restart reads saved disable");
    const auto disabled_size = trace_size();
    check_segment(*disabled, false);
    query(*disabled, input);
    query(*disabled, input + "zai");
    require(trace_size() == disabled_size, "disabled startup never scores even with explicit trace");
    sConfig->set_smart_candidates(true);
    coral::runtime::refresh_runtime_settings();
    query(*disabled, input + "zaizai");
    require(trace_size() == disabled_size, "saving enable does not alter the running engine");
    disabled.reset();

    auto enabled = open_runtime(runtime, user, false);
    require(enabled && enabled->available() && sConfig->get_smart_candidates(), "async restart reads saved enable");
    query(*enabled, input);
    require(trace_size() > disabled_size, "restart restores neural scoring for the same input");
    // 逐键输入后立即按空格，上屏内容应与首次返回的首选一致。
    const auto token = enabled->open_session();
    std::uint64_t request = 0;
    SessionSettings settings;
    settings.pinyin_correction = false;
    require(static_cast<bool>(enabled->apply_settings(token, ++request, settings)), "commit settings");
    auto half = enabled->query_page(token, ++request, u8"甲", "zaizaizai", 0, 7, kModeQuanpin);
    require(half && !half.value && !half.output.candidates.empty(), "contextual short phrase has no late rerank");
    for (const char* keys : {"z", "za", "zai"}) {
        auto page = enabled->query_page(token, ++request, u8"甲", keys, 0, 7, kModeQuanpin);
        require(page && !page.value && !page.output.candidates.empty(), "incremental query returns a stable page");
        if (std::string_view(keys) != "zai") continue;
        const auto shown = page.output.candidates.candidates.front().word;
        KeyEvent space;
        space.key = Key::kSpace;
        const auto commit = enabled->send_key(token, ++request, space, {});
        require(commit && commit.output.commit_text == shown && commit.output.composition.empty(),
            "space commits the displayed segment without a second ranking");
    }
    enabled->close_session(token);
    enabled.reset();
    _putenv_s("CORAL_CHARACTER_MODEL", "");
    _putenv_s("CORAL_CHARACTER_WEIGHT", "");
    _putenv_s("CORAL_CHARACTER_TRACE", "");
    std::cout << "Smart candidates persistence, restart-only gating and async loading passed\n";
}
#endif
} // namespace

int main(int argc, char** argv)
{
    if (argc != 5 || !std::getenv("CORAL_TEST_NAMESPACE") || !std::getenv("CORAL_USER_DATA_DIR")) return 2;
    try
    {
        const auto first = std::filesystem::absolute(argv[1]);
        const auto second = std::filesystem::absolute(argv[2]);
        const auto invalid = std::filesystem::absolute(argv[3]);
        const auto user = std::filesystem::absolute(argv[4]);
        auto cold_borrower = make_local_session_port();
        auto owner = open_runtime(first, user / "first");
        require(owner && owner->available(), "first runtime initialized");
        const auto first_generation = coral::runtime::runtime_generation();
        check_candidates(*owner, u8"你好", u8"中國", true);
        require(!cold_borrower->available() && cold_borrower->open_session() == 0, "cold borrower cannot attach later");
        auto old_borrower = make_local_session_port();
        const auto old_token = old_borrower->open_session();
        require(old_token != 0, "old borrower opened");
        require(!coral::runtime::start_runtime((user / "second").string().c_str(), true), "duplicate direct startup rejected");
        require(owner->available(), "duplicate startup preserves owner");

        // 直接序列化的停止可能比持有它的端口存活更久。其析构函数
        // 不得停止之后的运行时，即使旧令牌仍然存在。
        coral::runtime::stop_runtime();
        auto replacement = open_runtime(second, user / "second");
        require(replacement && replacement->available(), "second runtime initialized");
        require(coral::runtime::runtime_generation() > first_generation, "new generation allocated");
        require(!owner->available() && !old_borrower->available(), "old ports remain unavailable after restart");
        require(!old_borrower->flush_history() && old_borrower->open_session() == 0, "old port cannot mutate new runtime");
        require(old_borrower->query_page(old_token, 5, "", "nihao", 0, 7, 0).status == SessionStatus::kUnavailable,
            "old session cannot revive");
        owner.reset();
        require(replacement->available(), "stale owner destruction preserves replacement");
        check_candidates(*replacement, u8"您好", u8"中囯", false);
        replacement.reset();
        require(!coral::runtime::runtime_ready(), "replacement stopped");
        coral::runtime::stop_runtime();

        const auto before_failure = coral::runtime::runtime_generation();
        require(!open_runtime(invalid, user / "failure"), "invalid checksum rejected after successful use");
        require(!coral::runtime::runtime_ready(), "failed runtime fully stopped");
        require(coral::runtime::runtime_generation() == before_failure, "failure does not publish generation");
        // 修复同一用户路径，然后在同一进程内重试。
        std::filesystem::copy_file(first / "config/coralpinyinConfig.ini", user / "failure/config/coralpinyinConfig.ini",
            std::filesystem::copy_options::overwrite_existing);
        auto recovered = open_runtime(first, user / "failure");
        require(recovered && recovered->available(), "failure followed by retry");
        check_candidates(*recovered, u8"你好", u8"中國", true);
        recovered.reset();

        DWORD handles_before = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &handles_before) != FALSE, "read baseline handles");
        for (int round = 0; round < 3; ++round)
        {
            auto asynchronous = open_runtime(first, user / "async", false);
            require(asynchronous && asynchronous->available(), "asynchronous runtime started");
            asynchronous.reset(); // 销毁模型之前必须排空加载。
            auto next = open_runtime(second, user / "second");
            require(next && next->available(), "restart after asynchronous stop");
            check_candidates(*next, u8"您好", u8"中囯", false);
            next.reset();
        }
        DWORD handles_after = 0;
        require(GetProcessHandleCount(GetCurrentProcess(), &handles_after) != FALSE, "read final handles");
        require(handles_after <= handles_before + 2, "repeated restart does not accumulate model handles");
#if CORAL_ENABLE_CHARACTER_MODEL
        const char* character_runtime = std::getenv("CORAL_TEST_CHARACTER_RUNTIME");
        require(character_runtime && *character_runtime, "self-authored character runtime provided");
        check_character_switch(std::filesystem::path(character_runtime), user / "character-switch");
#endif
        old_borrower.reset();
        cold_borrower.reset();
        std::cout << "Runtime paths, model reconstruction, stale ports, failed retry and async restart passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        coral::runtime::stop_runtime();
        std::cerr << error.what() << '\n';
        return 1;
    }
}
