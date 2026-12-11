#include "model_dialog.hpp"

#include <gtest/gtest.h>

#include <string>
#include <variant>

namespace
{

using ben::shell::ModelAction;
using ben::shell::ModelDialog;
using ben::shell::ModelOption;
using ben::shell::ModelOptions;
using ben::shell::readline::Clock;
namespace model_action = ben::shell::model_action;

const Clock::time_point kNow = Clock::now();

ModelOptions three_models(std::size_t default_index = 2)
{
    return ModelOptions{
        .options =
            {
                {.id = "claude-opus-5-5", .label = "Claude Opus 5.5"},
                {.id = "claude-sonnet-5-5", .label = "Claude Sonnet 5.5"},
                {.id = "claude-haiku-5-5", .label = "Claude Haiku 5.5"},
            },
        .default_index = default_index,
    };
}

// A dialog for `model`, past `E`, with `three_models` listed.
ModelDialog listed(const std::string& model)
{
    ModelDialog dialog("Anthropic", model);
    EXPECT_EQ(dialog.input("e", kNow), ModelAction(model_action::List{}));
    dialog.show_models(three_models());
    return dialog;
}

bool contains(const std::string& text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

TEST(ModelDialog, FirstShowsTheProviderAndModelOnly)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5");
    const std::string screen = dialog.render(80, 24);
    EXPECT_TRUE(contains(screen, "AI Model")) << screen;
    EXPECT_TRUE(contains(screen, "Provider: Anthropic")) << screen;
    EXPECT_TRUE(contains(screen, "Model:    claude-sonnet-5-5")) << screen;
    EXPECT_TRUE(contains(screen, "E: Edit     Esc: Close")) << screen;
    // Up, Down and Enter do nothing before `E`.
    EXPECT_EQ(dialog.input("\x1b[A\x1b[B\r", kNow), ModelAction(model_action::Stay{}));
    EXPECT_EQ(dialog.render(80, 24), screen);
}

TEST(ModelDialog, EAsksForTheModelsAndShowsThatItIsReadingThem)
{
    for (const char* key : {"e", "E"})
    {
        ModelDialog dialog("Anthropic", "claude-sonnet-5-5");
        EXPECT_EQ(dialog.input(key, kNow), ModelAction(model_action::List{}));
        EXPECT_TRUE(contains(dialog.render(80, 24), "Reading the models this key may use...")) << key;
        // Only once.
        EXPECT_EQ(dialog.input("e", kNow), ModelAction(model_action::Stay{}));
    }
}

TEST(ModelDialog, TheCurrentModelIsHighlightedOrElseTheDefault)
{
    ModelDialog current = listed("claude-sonnet-5-5");
    EXPECT_EQ(current.input("\r", kNow), ModelAction(model_action::Choose{.model = "claude-sonnet-5-5"}));
    const std::string screen = current.render(80, 24);
    EXPECT_TRUE(contains(screen, "\x1b[7m> Claude Sonnet 5.5\x1b[27m")) << screen;
    EXPECT_TRUE(contains(screen, "  Claude Opus 5.5")) << screen;

    ModelDialog retired = listed("claude-retired");
    EXPECT_EQ(retired.input("\r", kNow), ModelAction(model_action::Choose{.model = "claude-haiku-5-5"}));
}

TEST(ModelDialog, UpAndDownMoveWithinTheListAndEnterChooses)
{
    ModelDialog dialog = listed("claude-sonnet-5-5");
    EXPECT_EQ(dialog.input("\x1b[A\x1b[A\x1b[A", kNow), ModelAction(model_action::Stay{}));
    EXPECT_EQ(dialog.input("\r", kNow), ModelAction(model_action::Choose{.model = "claude-opus-5-5"}));

    dialog = listed("claude-sonnet-5-5");
    // Application mode, and a sequence split across reads.
    EXPECT_EQ(dialog.input("\x1bOB\x1b", kNow), ModelAction(model_action::Stay{}));
    EXPECT_EQ(dialog.input("[B", kNow), ModelAction(model_action::Stay{}));
    EXPECT_FALSE(dialog.check_escape_timeout(kNow + std::chrono::seconds(1))) << "an arrow, not Esc";
    EXPECT_EQ(dialog.input("\n", kNow), ModelAction(model_action::Choose{.model = "claude-haiku-5-5"}));

    // Keys with modifiers, such as Ctrl+Up, do not move the highlight.
    dialog = listed("claude-sonnet-5-5");
    static_cast<void>(dialog.input("\x1b[1;5A", kNow));
    EXPECT_EQ(dialog.input("\r", kNow), ModelAction(model_action::Choose{.model = "claude-sonnet-5-5"}));
}

TEST(ModelDialog, ALoneEscCloseOnlyOnceNothingFollowsInTime)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5");
    EXPECT_FALSE(dialog.check_escape_timeout(kNow + std::chrono::seconds(1))) << "no Esc yet";
    EXPECT_EQ(dialog.input("\x1b", kNow), ModelAction(model_action::Stay{}));
    ASSERT_TRUE(dialog.escape_deadline().has_value());
    EXPECT_FALSE(dialog.check_escape_timeout(kNow));
    EXPECT_TRUE(dialog.check_escape_timeout(*dialog.escape_deadline()));

    // Esc in the list cancels the same way, with nothing chosen.
    ModelDialog list = listed("claude-sonnet-5-5");
    EXPECT_EQ(list.input("\x1b[B\x1b", kNow), ModelAction(model_action::Stay{}));
    EXPECT_TRUE(list.check_escape_timeout(kNow + std::chrono::seconds(1)));

    // `Alt` and a key is not Esc.
    ModelDialog alt("Anthropic", "claude-sonnet-5-5");
    static_cast<void>(alt.input("\x1bx", kNow));
    EXPECT_FALSE(alt.check_escape_timeout(kNow + std::chrono::seconds(1)));
}

TEST(ModelDialog, NothingPastedIsAKey)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5");
    EXPECT_EQ(dialog.input("\x1b[200~e\r\x1b\x1b[201~", kNow), ModelAction(model_action::Stay{}));
    EXPECT_FALSE(dialog.check_escape_timeout(kNow + std::chrono::seconds(1)));
    EXPECT_EQ(dialog.input("e", kNow), ModelAction(model_action::List{}));
}

TEST(ModelDialog, ErrorsAreShownAndTheListStays)
{
    ModelDialog dialog = listed("claude-sonnet-5-5");
    dialog.show_error("could not save: Permission denied");
    std::string screen = dialog.render(80, 24);
    EXPECT_TRUE(contains(screen, "could not save: Permission denied")) << screen;
    EXPECT_TRUE(contains(screen, "Claude Opus 5.5")) << screen;
    // Moving clears it, and the list still works.
    static_cast<void>(dialog.input("\x1b[A", kNow));
    EXPECT_FALSE(contains(dialog.render(80, 24), "Permission denied"));
    EXPECT_EQ(dialog.input("\r", kNow), ModelAction(model_action::Choose{.model = "claude-opus-5-5"}));

    // A list that could not be read replaces the text.
    ModelDialog failed("Anthropic", "claude-sonnet-5-5");
    static_cast<void>(failed.input("e", kNow));
    failed.show_error("Anthropic rejected the API key");
    screen = failed.render(80, 24);
    EXPECT_TRUE(contains(screen, "Anthropic rejected the API key")) << screen;
    EXPECT_FALSE(contains(screen, "Reading the models")) << screen;
    EXPECT_EQ(failed.input("\r", kNow), ModelAction(model_action::Stay{}));

    // No model at all.
    ModelDialog none("Anthropic", "claude-sonnet-5-5");
    static_cast<void>(none.input("e", kNow));
    none.show_models({});
    EXPECT_TRUE(contains(none.render(80, 24), "No model this key may use works with Ben.")) << none.render(80, 24);
    EXPECT_EQ(none.input("\r", kNow), ModelAction(model_action::Stay{}));
}

TEST(ModelDialog, TextFromElsewhereIsShownSafelyAndCutToTheScreen)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5");
    static_cast<void>(dialog.input("e", kNow));
    dialog.show_models(
        ModelOptions{
            .options = {{.id = "claude-x", .label = "Claude \x1b[2JX\xe2\x80\xae\x07 \xff" + std::string(200, 'y')}},
            .default_index = 0,
        });
    dialog.show_error("bad\x1b]0;title\x07 news");
    const std::string screen = dialog.render(40, 24);
    EXPECT_FALSE(contains(screen, "\x1b[2JX")) << screen;
    EXPECT_FALSE(contains(screen, "\x07")) << screen;
    EXPECT_FALSE(contains(screen, "\xe2\x80\xae")) << screen;
    EXPECT_TRUE(contains(screen, "Claude [2JX ")) << screen;
    // 39 columns: "> " and 37 characters of the label.
    EXPECT_FALSE(contains(screen, std::string(38, 'y'))) << screen;
    // `\033` is ESC: a hexadecimal escape would take the `b` after it as a digit.
    EXPECT_EQ(ben::shell::displayable("a\033b\xc3\xa9\xc3"), "ab\xc3\xa9");
    EXPECT_EQ(ben::shell::cut_to_width("\xc3\xa9\xc3\xa9\xc3\xa9", 2), "\xc3\xa9\xc3\xa9");
}

TEST(ModelDialog, ALongListScrollsToKeepTheHighlightInView)
{
    ModelOptions many;
    for (int index = 0; index < 30; ++index)
    {
        many.options.push_back({.id = "claude-m-" + std::to_string(index), .label = "Model " + std::to_string(index)});
    }
    ModelDialog dialog("Anthropic", "claude-m-25");
    static_cast<void>(dialog.input("e", kNow));
    dialog.show_models(many);
    // 10 rows: the title, two blank lines and the keys leave 6 for models.
    const std::string screen = dialog.render(80, 10);
    EXPECT_TRUE(contains(screen, "Choose a model (26 of 30):")) << screen;
    EXPECT_TRUE(contains(screen, "> Model 25")) << screen;
    EXPECT_FALSE(contains(screen, "Model 19\r")) << screen;
    EXPECT_TRUE(contains(screen, "Up/Down: Move")) << screen;
}

} // namespace
