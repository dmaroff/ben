#include "model_dialog.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <variant>
#include <vector>

#include "utf8.hpp"

namespace
{

using ben::shell::Charset;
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
    ModelDialog dialog("Anthropic", model, Charset::Utf8);
    EXPECT_EQ(dialog.input("e", kNow), ModelAction(model_action::List{}));
    dialog.show_models(three_models());
    return dialog;
}

bool contains(const std::string& text, std::string_view part)
{
    return text.find(part) != std::string::npos;
}

// What a terminal of `columns` and `rows` shows after `screen`: one string per row, blank
// cells as spaces. It follows what `render` writes: cursor positions, clearing the screen,
// and SGR and cursor-visibility sequences, which change no text. `overflow` is set if text
// is written into the last column, or outside the screen.
struct Shown
{
    std::vector<std::string> rows;
    bool overflow = false;
};

Shown show(const std::string& screen, std::size_t columns, std::size_t rows)
{
    std::vector<std::vector<std::string>> cells(rows, std::vector<std::string>(columns, " "));
    Shown shown;
    std::size_t row = 0;
    std::size_t column = 0;
    std::size_t offset = 0;
    while (offset < screen.size())
    {
        if (screen[offset] == '\x1b' && offset + 1 < screen.size() && screen[offset + 1] == '[')
        {
            std::size_t end = offset + 2;
            while (end < screen.size() && !(screen[end] >= 0x40 && screen[end] <= 0x7e))
            {
                ++end;
            }
            const std::string parameters = screen.substr(offset + 2, end - offset - 2);
            if (end < screen.size() && screen[end] == 'H')
            {
                const std::size_t separator = parameters.find(';');
                row = parameters.empty() ? 0 : std::stoul(parameters.substr(0, separator)) - 1;
                column = separator == std::string::npos ? 0 : std::stoul(parameters.substr(separator + 1)) - 1;
            }
            offset = end + 1;
            continue;
        }
        const std::optional<ben::shell::DecodedCharacter> decoded = ben::shell::decode_utf8(screen, offset);
        const std::size_t size = decoded ? decoded->size : 1;
        if (row >= rows || column + 1 >= columns)
        {
            shown.overflow = true;
        }
        else
        {
            cells[row][column] = screen.substr(offset, size);
        }
        ++column;
        offset += size;
    }
    for (const std::vector<std::string>& line : cells)
    {
        std::string text;
        for (const std::string& cell : line)
        {
            text += cell;
        }
        shown.rows.push_back(text);
    }
    return shown;
}

// The rows of `shown` that are not blank, and the first and last columns any of them uses.
struct Extent
{
    std::size_t first_row = 0;
    std::size_t last_row = 0;
    std::size_t first_column = 0;
    std::size_t last_column = 0;
};

Extent extent(const Shown& shown)
{
    Extent result{.first_row = shown.rows.size(), .last_row = 0, .first_column = 1000, .last_column = 0};
    for (std::size_t row = 0; row < shown.rows.size(); ++row)
    {
        // Counted in characters: the border's are three bytes each.
        std::vector<std::string> cells;
        const std::string& text = shown.rows[row];
        for (std::size_t offset = 0; offset < text.size();)
        {
            const std::size_t size = ben::shell::decode_utf8(text, offset)->size;
            cells.push_back(text.substr(offset, size));
            offset += size;
        }
        for (std::size_t column = 0; column < cells.size(); ++column)
        {
            if (cells[column] != " ")
            {
                result.first_row = std::min(result.first_row, row);
                result.last_row = std::max(result.last_row, row);
                result.first_column = std::min(result.first_column, column);
                result.last_column = std::max(result.last_column, column);
            }
        }
    }
    return result;
}

// The text of `shown` without its blank rows and the spaces around each row.
std::vector<std::string> trimmed(const Shown& shown)
{
    std::vector<std::string> rows;
    for (const std::string& row : shown.rows)
    {
        const std::size_t first = row.find_first_not_of(' ');
        if (first != std::string::npos)
        {
            rows.push_back(row.substr(first, row.find_last_not_of(' ') - first + 1));
        }
    }
    return rows;
}

TEST(ModelDialog, FirstShowsTheProviderAndModelOnly)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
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
        ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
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
    // The highlight spans the box's text.
    EXPECT_TRUE(contains(screen, "\x1b[7m> Claude Sonnet 5.5          ")) << screen;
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
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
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
    ModelDialog alt("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    static_cast<void>(alt.input("\x1bx", kNow));
    EXPECT_FALSE(alt.check_escape_timeout(kNow + std::chrono::seconds(1)));
}

TEST(ModelDialog, NothingPastedIsAKey)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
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
    ModelDialog failed("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    static_cast<void>(failed.input("e", kNow));
    failed.show_error("Anthropic rejected the API key");
    screen = failed.render(80, 24);
    EXPECT_TRUE(contains(screen, "Anthropic rejected the API key")) << screen;
    EXPECT_FALSE(contains(screen, "Reading the models")) << screen;
    EXPECT_EQ(failed.input("\r", kNow), ModelAction(model_action::Stay{}));

    // No model at all.
    ModelDialog none("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    static_cast<void>(none.input("e", kNow));
    none.show_models({});
    EXPECT_TRUE(contains(none.render(80, 24), "No model this key may use works with Ben.")) << none.render(80, 24);
    EXPECT_EQ(none.input("\r", kNow), ModelAction(model_action::Stay{}));
}

TEST(ModelDialog, TextFromElsewhereIsShownSafelyAndCutToTheScreen)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    static_cast<void>(dialog.input("e", kNow));
    dialog.show_models(
        ModelOptions{
            .options = {{.id = "claude-x", .label = "Claude \x1b[2JX\xe2\x80\xae\x07 \xff" + std::string(200, 'y')}},
            .default_index = 0,
        });
    dialog.show_error("bad\x1b]0;title\x07 news");
    const std::string screen = dialog.render(40, 24);
    EXPECT_FALSE(show(screen, 40, 24).overflow) << screen;
    EXPECT_FALSE(contains(screen, "\x1b[2JX")) << screen;
    EXPECT_FALSE(contains(screen, "\x07")) << screen;
    EXPECT_FALSE(contains(screen, "\xe2\x80\xae")) << screen;
    EXPECT_TRUE(contains(screen, "Claude [2JX ")) << screen;
    // 33 columns of text inside the border and padding: "> ", the 12 characters shown of
    // "Claude ...", and 19 of the `y`s.
    EXPECT_TRUE(contains(screen, std::string(19, 'y'))) << screen;
    EXPECT_FALSE(contains(screen, std::string(20, 'y'))) << screen;
    // `\033` is ESC: a hexadecimal escape would take the `b` after it as a digit.
    EXPECT_EQ(ben::shell::displayable("a\033b\xc3\xa9\xc3"), "ab\xc3\xa9");
    EXPECT_EQ(ben::shell::cut_to_width("\xc3\xa9\xc3\xa9\xc3\xa9", 2), "\xc3\xa9\xc3\xa9");
}

TEST(ModelDialog, ALongListScrollsToKeepTheHighlightInViewAndShowsMoreWhenTheScreenGrows)
{
    ModelOptions many;
    for (int index = 0; index < 30; ++index)
    {
        many.options.push_back({.id = "claude-m-" + std::to_string(index), .label = "Model " + std::to_string(index)});
    }
    ModelDialog dialog("Anthropic", "claude-m-25", Charset::Utf8);
    static_cast<void>(dialog.input("e", kNow));
    dialog.show_models(many);
    // 10 rows: the border, the padding, the heading, two blank lines and the keys leave 2
    // for models.
    const std::string screen = dialog.render(80, 10);
    EXPECT_TRUE(contains(screen, "Choose a model (26 of 30):")) << screen;
    EXPECT_TRUE(contains(screen, "> Model 25")) << screen;
    EXPECT_TRUE(contains(screen, "  Model 24 ")) << screen;
    EXPECT_FALSE(contains(screen, "Model 23")) << screen;
    EXPECT_TRUE(contains(screen, "Up/Down: Move")) << screen;
    EXPECT_FALSE(show(screen, 80, 10).overflow) << screen;

    // Taller, the list shows as many models as fit, 22, ending with the last.
    const std::string taller = dialog.render(80, 30);
    EXPECT_TRUE(contains(taller, "Choose a model (26 of 30):")) << taller;
    EXPECT_TRUE(contains(taller, "  Model 29 ")) << taller;
    EXPECT_TRUE(contains(taller, "  Model 8 ")) << taller;
    EXPECT_FALSE(contains(taller, "  Model 7 ")) << taller;
    EXPECT_TRUE(contains(taller, "> Model 25")) << taller;
    // With room for all of them, the count is not needed.
    EXPECT_TRUE(contains(dialog.render(80, 40), "Choose a model:"));
}

TEST(ModelDialog, IsACentredBoxWithASubtleBorderAndTheTitle)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    const std::string screen = dialog.render(80, 24);
    EXPECT_TRUE(screen.starts_with("\x1b[?25l")) << "the cursor is hidden";
    // The border is faint, the title is not.
    EXPECT_TRUE(contains(screen, "\x1b[2m\u250c\u2500\x1b[22m Ben \u2014 AI Model \x1b[2m\u2500")) << screen;
    const Shown shown = show(screen, 80, 24);
    EXPECT_FALSE(shown.overflow);
    const std::vector<std::string> rows = trimmed(shown);
    ASSERT_EQ(rows.size(), 8U) << screen;
    EXPECT_TRUE(rows[0].starts_with("\u250c\u2500 Ben \u2014 AI Model \u2500")) << rows[0];
    EXPECT_TRUE(rows[0].ends_with("\u2500\u2510")) << rows[0];
    EXPECT_EQ(rows[1], "\u2502" + std::string(40, ' ') + "\u2502");
    EXPECT_EQ(rows[2], "\u2502  Provider: Anthropic" + std::string(19, ' ') + "\u2502");
    EXPECT_EQ(rows[3], "\u2502  Model:    claude-sonnet-5-5" + std::string(11, ' ') + "\u2502");
    EXPECT_EQ(rows[5], "\u2502  E: Edit     Esc: Close" + std::string(16, ' ') + "\u2502");
    EXPECT_TRUE(rows[7].starts_with("\u2514\u2500")) << rows[7];

    // Centred: as many blank columns on each side, and rows above and below, give or take
    // one. The last column is never used.
    const Extent box = extent(shown);
    EXPECT_EQ(box.last_column - box.first_column + 1, 42U);
    const auto left = static_cast<int>(box.first_column);
    const auto right = 80 - 1 - static_cast<int>(box.last_column);
    EXPECT_LE(std::abs(left - right), 1) << left << " " << right;
    const auto above = static_cast<int>(box.first_row);
    const auto below = 24 - 1 - static_cast<int>(box.last_row);
    EXPECT_LE(std::abs(above - below), 1) << above << " " << below;
}

TEST(ModelDialog, TheListIsTheSameBoxSizedToTheModels)
{
    ModelDialog dialog = listed("claude-sonnet-5-5");
    const Shown shown = show(dialog.render(100, 30), 100, 30);
    EXPECT_FALSE(shown.overflow);
    const std::vector<std::string> rows = trimmed(shown);
    ASSERT_GE(rows.size(), 10U);
    EXPECT_TRUE(rows[0].starts_with("\u250c\u2500 Ben \u2014 AI Model \u2500")) << rows[0];
    EXPECT_TRUE(
        std::ranges::any_of(
            rows,
            [](const std::string& row)
            {
                return row.starts_with("\u2502  > Claude Sonnet 5.5 ");
            }));
    // Wide enough for the keys, with padding on each side.
    EXPECT_TRUE(
        std::ranges::any_of(
            rows,
            [](const std::string& row)
            {
                return row == "\u2502  Up/Down: Move     Enter: Select     Esc: Cancel  \u2502";
            }));
}

TEST(ModelDialog, SmallTerminalsLoseThePaddingThenTheBorderAndNothingSpillsOver)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Utf8);

    // Too narrow for the padding: the border stays, with one column inside it.
    std::vector<std::string> rows = trimmed(show(dialog.render(30, 8), 30, 8));
    ASSERT_FALSE(rows.empty());
    EXPECT_TRUE(rows[0].starts_with("\u250c\u2500 Ben")) << rows[0];
    EXPECT_TRUE(rows[1].starts_with("\u2502 Provider: Anthropic")) << rows[1];

    // Too small for a border: plain text, the title first.
    rows = trimmed(show(dialog.render(16, 5), 16, 5));
    ASSERT_FALSE(rows.empty());
    EXPECT_EQ(rows[0], "Ben \u2014 AI Model");
    EXPECT_FALSE(contains(dialog.render(16, 5), "\u2502"));

    // Every view, at every size: nothing is written into the last column or off the screen.
    ModelDialog list = listed("claude-sonnet-5-5");
    list.show_error("The model could not be saved: Permission denied (os error 13)");
    ModelDialog failed("Anthropic", "claude-sonnet-5-5", Charset::Utf8);
    static_cast<void>(failed.input("e", kNow));
    failed.show_error("Anthropic rejected the API key (401)");
    for (ModelDialog* shown : {&dialog, &list, &failed})
    {
        for (std::uint16_t columns = 2; columns <= 90; ++columns)
        {
            for (std::uint16_t height = 1; height <= 26; ++height)
            {
                EXPECT_FALSE(show(shown->render(columns, height), columns, height).overflow)
                    << columns << "x" << height;
            }
        }
    }
    // And a terminal that reports no size at all.
    EXPECT_FALSE(dialog.render(0, 0).empty());
}

TEST(ModelDialog, OutsideUtf8TheBorderIsAscii)
{
    ModelDialog dialog("Anthropic", "claude-sonnet-5-5", Charset::Ascii);
    const std::string screen = dialog.render(80, 24);
    const std::vector<std::string> rows = trimmed(show(screen, 80, 24));
    ASSERT_EQ(rows.size(), 8U);
    EXPECT_TRUE(rows[0].starts_with("+- Ben - AI Model -")) << rows[0];
    EXPECT_TRUE(rows[0].ends_with("-+")) << rows[0];
    EXPECT_TRUE(rows[2].starts_with("|  Provider: Anthropic")) << rows[2];
    EXPECT_TRUE(
        std::ranges::all_of(
            screen,
            [](char character)
            {
                return static_cast<unsigned char>(character) < 0x80;
            }))
        << screen;
}

TEST(ModelDialog, TheLocaleChoosesTheCharsetAsTheCLibraryWould)
{
    using ben::shell::locale_charset;
    EXPECT_EQ(locale_charset("", "", "en_US.UTF-8"), Charset::Utf8);
    EXPECT_EQ(locale_charset("", "de_DE.utf8", "C"), Charset::Utf8);
    // `LC_ALL` comes first, then `LC_CTYPE`, whatever `LANG` says.
    EXPECT_EQ(locale_charset("C", "", "en_US.UTF-8"), Charset::Ascii);
    EXPECT_EQ(locale_charset("", "POSIX", "en_US.UTF-8"), Charset::Ascii);
    EXPECT_EQ(locale_charset("", "", "en_US.ISO-8859-1"), Charset::Ascii);
    EXPECT_EQ(locale_charset("", "", ""), Charset::Ascii);
}

} // namespace
