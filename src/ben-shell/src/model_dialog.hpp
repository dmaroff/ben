// The model dialog, opened with Alt+M at the prompt (ARCHITECTURE.md, "Model dialog").
// Private to ben-shell.
//
// It first shows the current provider and model, with `E: Edit` and `Esc: Close`. `E` asks
// the core for the models the key may use and shows "Reading the models..." until they
// arrive. Then Up and Down move the highlight, which starts on the current model; Enter
// chooses the highlighted one, and Esc closes the dialog with nothing changed. If the core
// cannot read the list or save the choice, the dialog shows why and stays open; the current
// model is unchanged.
//
// Keys come from the core's raw keyboard input, decoded here: an ESC at the end
// of a read is Esc only if nothing follows within `kEscapeTimeout`, other escape sequences
// are skipped, and nothing typed inside a bracketed paste is a key. Model names and errors
// come from elsewhere, so only characters safe to display are shown (`is_prohibited`), and
// every line is cut to the screen's width.
//
// It is drawn as a box with a subtle border and the title "Ben — AI Model", centred on the
// alternate screen and sized to its text and the terminal. Leaving the alternate screen
// restores the shell's screen, line and cursor exactly, so nothing behind the box is drawn.
// When the terminal is too small for the box, the padding goes first, then the border.
// Outside UTF-8 locales the border and title use ASCII.
//
// `ModelDialog` does no I/O: the core passes it input, and writes what `render` returns.

#pragma once

#include "ben/shell/run.hpp"
#include "readline/activation.hpp"
#include "readline/prompt.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ben::shell
{

// How long after an ESC the rest of a terminal sequence may arrive. A terminal sends a
// sequence in one write, so a split one completes within a few milliseconds; a person takes
// far longer to press another key.
inline constexpr std::chrono::milliseconds kEscapeTimeout{100};

// The alternatives of `ModelAction`.
namespace model_action
{

// The dialog stays open. Redraw it.
struct Stay
{
    bool operator==(const Stay&) const = default;
};

// `E`: the core reads the models and passes them to `show_models`.
struct List
{
    bool operator==(const List&) const = default;
};

// Enter in the list: the core saves `model`, and closes the dialog if that worked.
struct Choose
{
    std::string model;
    bool operator==(const Choose&) const = default;
};

} // namespace model_action

using ModelAction = std::variant<model_action::Stay, model_action::List, model_action::Choose>;

// The characters the terminal can show: Unicode in UTF-8 locales, otherwise ASCII.
enum class Charset
{
    Utf8,
    Ascii,
};

// The charset of the locale that the first non-empty one of `LC_ALL`, `LC_CTYPE` and `LANG`
// names, as the C library chooses it: UTF-8 when its name says so, otherwise ASCII.
[[nodiscard]] Charset locale_charset(std::string_view lc_all, std::string_view lc_ctype, std::string_view lang);

// Shows the cursor again. `render` hides it while the dialog is shown, and the alternate
// screen does not keep it.
inline constexpr std::string_view kShowCursor = "\x1b[?25h";

class ModelDialog
{
public:
    // The dialog for `provider`, its name as shown, and the current `model`'s ID, drawn with
    // `charset`.
    ModelDialog(std::string provider, std::string model, Charset charset);

    // Handles keys typed while the dialog is open, read at `now`. Keys after `E` or Enter in
    // the same read are dropped. Esc is known only once nothing follows it in time, so it
    // closes the dialog through `check_escape_timeout`.
    [[nodiscard]] ModelAction input(std::string_view bytes, readline::Clock::time_point now);

    // When `check_escape_timeout` next has something to do.
    [[nodiscard]] std::optional<readline::Clock::time_point> escape_deadline() const
    {
        return escape_deadline_;
    }

    // Whether a pending ESC has become the Esc key, because nothing followed in time. If so,
    // the dialog closes.
    [[nodiscard]] bool check_escape_timeout(readline::Clock::time_point now);

    // After `List`: the models, with the highlight on the current model if it is offered,
    // otherwise on `options.default_index`.
    void show_models(ModelOptions options);

    // Why the list could not be read, or the choice saved. In the list it is shown below
    // the models, which stay; otherwise it replaces the dialog's text.
    void show_error(std::string_view message);

    // The screen, for a terminal of `cols` columns and `rows` rows: the box, centred.
    [[nodiscard]] std::string render(std::uint16_t cols, std::uint16_t rows);

private:
    // A line of the box's text, and whether it is highlighted.
    struct Line
    {
        std::string text;
        bool highlighted = false;
    };
    // Reads the private state in the unit tests.
    friend struct ModelDialogTestAccess;

    // What the dialog shows.
    enum class View
    {
        Summary,
        Loading,
        List,
        // The list could not be read.
        Failed,
    };

    // A key the dialog knows, decoded from the input.
    enum class Key
    {
        None,
        Up,
        Down,
        Enter,
        Edit,
    };

    // Where the decoder is in an escape sequence.
    enum class Escape
    {
        None,
        // After ESC.
        Started,
        // Inside a control sequence (`ESC [`), until its final byte.
        Csi,
        // After `ESC O`, one more byte.
        Ss3,
    };

    // The key that `byte` completes, if any.
    [[nodiscard]] Key decode(unsigned char byte);

    // The columns the current view's text takes, unwrapped.
    [[nodiscard]] std::size_t natural_width() const;

    // The current view's text, wrapped to `width` columns. A list shows as many models as
    // fit in `height` rows, and at least one; it scrolls to keep the highlight in view.
    [[nodiscard]] std::vector<Line> lines(std::size_t width, std::size_t height);

    std::string provider_;
    std::string model_;
    Charset charset_;
    View view_ = View::Summary;
    ModelOptions models_;
    // The highlighted model, an index into `models_.options`, and the first one in view.
    std::size_t highlighted_ = 0;
    std::size_t top_ = 0;
    // The latest error, shown until the next action.
    std::string error_;
    Escape escape_ = Escape::None;
    // Whether the control sequence so far has no parameters, as Up and Down have none.
    bool csi_plain_ = true;
    std::optional<readline::Clock::time_point> escape_deadline_;
    // Pastes in the dialog's input: nothing pasted is a key.
    readline::PasteTracker paste_;
};

// `text` with only the characters that are safe to display: invalid UTF-8 and the
// characters `is_prohibited` names are dropped.
[[nodiscard]] std::string displayable(std::string_view text);

// `text`, valid UTF-8, cut to at most `columns` characters.
[[nodiscard]] std::string cut_to_width(std::string_view text, std::size_t columns);

} // namespace ben::shell
