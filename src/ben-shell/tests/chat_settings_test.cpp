#include "ben/shell/chat_settings.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ben::ai::ApiKey;
using ben::shell::AiShortcut;
using ben::shell::AiShortcutKey;
using ben::shell::ChatProvider;
using ben::shell::ChatSettings;
using ben::shell::kAiShortcuts;

template <typename T> std::string printed(const T& value)
{
    std::ostringstream stream;
    stream << value;
    return stream.str();
}

ChatSettings settings(ChatProvider provider)
{
    return ChatSettings{
        .provider = provider,
        .model = "claude-haiku-5-5",
        .api_key = ApiKey::create("sk-ant-from-the-store").value(),
    };
}

TEST(ChatSettings, HoldsWhatItWasGiven)
{
    const ChatSettings local = settings(ChatProvider::Local);
    EXPECT_EQ(local.provider, ChatProvider::Local);
    EXPECT_EQ(local.model, "claude-haiku-5-5");
    EXPECT_EQ(local.api_key->secret(), "sk-ant-from-the-store");
}

// The printed form never shows the key.
TEST(ChatSettings, ThePrintedFormHidesTheKey)
{
    EXPECT_EQ(printed(ChatProvider::Anthropic), "Anthropic");
    EXPECT_EQ(printed(ChatProvider::Local), "Local");
    const std::string expected =
        "ChatSettings { provider: Anthropic, model: \"claude-haiku-5-5\", api_key: ApiKey(hidden) }";
    EXPECT_EQ(printed(settings(ChatProvider::Anthropic)), expected);
    // What GoogleTest shows when an assertion on settings fails.
    EXPECT_EQ(testing::PrintToString(settings(ChatProvider::Anthropic)), expected);

    ChatSettings without_key = settings(ChatProvider::Local);
    without_key.api_key.reset();
    EXPECT_EQ(printed(without_key), "ChatSettings { provider: Local, model: \"claude-haiku-5-5\", api_key: none }");
}

TEST(AiShortcuts, AreTheMeasuredKeysWithCtrlRightBracketFirstAndTheDefault)
{
    std::vector<std::string_view> names;
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        names.push_back(key.name);
    }
    EXPECT_EQ(
        names, (std::vector<std::string_view>{
                   "Ctrl+]", "Ctrl+Space", "Ctrl+^", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9"}));
    EXPECT_EQ(ben::shell::kDefaultAiShortcut, AiShortcut::CtrlBracket);
    EXPECT_EQ(ChatSettings{}.ai_shortcut, AiShortcut::CtrlBracket);
    EXPECT_EQ(ben::shell::ai_shortcut_names(), "Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9");
    // Each key once, each found by its own value, and printed as its name.
    std::set<AiShortcut> shortcuts;
    std::set<std::string_view> bytes;
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        shortcuts.insert(key.shortcut);
        bytes.insert(key.bytes);
        EXPECT_EQ(&ben::shell::ai_shortcut_key(key.shortcut), &key);
        EXPECT_EQ(printed(key.shortcut), key.name);
    }
    EXPECT_EQ(shortcuts.size(), kAiShortcuts.size());
    EXPECT_EQ(bytes.size(), kAiShortcuts.size());
    EXPECT_EQ(kAiShortcuts[1].bytes, std::string_view("\0", 1)) << "Ctrl+Space is one NUL byte";
}

TEST(AiShortcuts, NamesAreReadWithoutRegardToCaseOrSpacesAroundThePlus)
{
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        EXPECT_EQ(ben::shell::ai_shortcut_from_name(key.name), key.shortcut) << key.name;
    }
    EXPECT_EQ(ben::shell::ai_shortcut_from_name("ctrl + space"), AiShortcut::CtrlSpace);
    EXPECT_EQ(ben::shell::ai_shortcut_from_name("CTRL+]"), AiShortcut::CtrlBracket);
    EXPECT_EQ(ben::shell::ai_shortcut_from_name("Ctrl +^"), AiShortcut::CtrlCaret);
    EXPECT_EQ(ben::shell::ai_shortcut_from_name("f5"), AiShortcut::F5);
    for (const std::string_view other :
         {"", "Alt+Enter", "F1", "F10", "F11", "F12", "F 5", " F5", "F5 ", "Ctrl+Sp ace", "ctrl-space", "Ctrl+\\",
          "Ctrl+_", "Ctrl+5", "Alt+M", "Ctrl+Up", "Ctrl++]"})
    {
        EXPECT_EQ(ben::shell::ai_shortcut_from_name(other), std::nullopt) << other;
    }
}

// The bytes readline's notation stands for: `\C-x` is the control character of `x` (`\C-@`
// is NUL), and `\e` is ESC.
std::string readline_bytes(std::string_view notation)
{
    std::string bytes;
    for (std::size_t index = 0; index < notation.size(); ++index)
    {
        if (notation.substr(index).starts_with("\\C-"))
        {
            bytes.push_back(static_cast<char>(notation[index + 3] & 0x1f));
            index += 3;
        }
        else if (notation.substr(index).starts_with("\\e"))
        {
            bytes.push_back('\x1b');
            index += 1;
        }
        else
        {
            bytes.push_back(notation[index]);
        }
    }
    return bytes;
}

TEST(AiShortcuts, BashsBindingIsTheSameKeyAsTheBytesBenRecognizes)
{
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        EXPECT_EQ(readline_bytes(key.readline), key.bytes) << key.name;
    }
}

TEST(AiShortcuts, NoShortcutSendsAByteThatCouldSubmitTheLineOrSignalAProgram)
{
    // Enter (CR, LF), readline's `operate-and-get-next` (Ctrl+O), vi-command's `#`, which
    // comments the line out and accepts it, and `v`, which edits and then runs it; and the
    // terminal's Ctrl+C, Ctrl+D, Ctrl+Z and Ctrl+\, which act on a running program.
    constexpr std::string_view kForbidden("\r\n\x0f#v\x03\x04\x1a\x1c", 9);
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        EXPECT_EQ(key.bytes.find_first_of(kForbidden), std::string_view::npos) << key.name;
        EXPECT_FALSE(key.bytes.empty()) << key.name;
    }
}

TEST(AiShortcuts, NoShortcutIsOrOverlapsAnotherOrOneOfBensOwnKeys)
{
    // Ben's other keys: Alt+M; Up and Down, which carry the restore; Ctrl+Up and Ctrl+Down,
    // which cycle; and the private sequences Ben sends bash.
    const std::vector<std::string_view> bens_keys = {"\x1bm",    "\x1b[A",    "\x1b[B",    "\x1bOA",
                                                     "\x1bOB",   "\x1b[1;5A", "\x1b[1;5B", "\x18\x06",
                                                     "\x18\x0e", "\x18\x01",  "\x18\x02"};
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        for (const std::string_view other : bens_keys)
        {
            EXPECT_FALSE(key.bytes.starts_with(other) || other.starts_with(key.bytes)) << key.name;
        }
        for (const AiShortcutKey& other : kAiShortcuts)
        {
            if (other.shortcut != key.shortcut)
            {
                EXPECT_FALSE(key.bytes.starts_with(other.bytes)) << key.name << " and " << other.name;
            }
        }
        // Esc cancels a pending request when a read ends with it: no shortcut ends that way.
        EXPECT_FALSE(key.bytes.ends_with('\x1b')) << key.name;
    }
}

} // namespace
