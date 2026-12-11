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
// Keys come from the core's raw keyboard input, decoded here as in Chat: an ESC at the end
// of a read is Esc only if nothing follows within `kEscapeTimeout`, other escape sequences
// are skipped, and nothing typed inside a bracketed paste is a key. Model names and errors
// come from elsewhere, so only characters safe to display are shown (`is_prohibited`), and
// every line is cut to the screen's width.
//
// `ModelDialog` does no I/O: the core passes it input, and writes what `render` returns.

#pragma once

#include "ben/shell/run.hpp"
#include "readline/activation.hpp"
#include "readline/prompt.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ben::shell
{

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

class ModelDialog
{
public:
    // The dialog for `provider`, its name as shown, and the current `model`'s ID.
    ModelDialog(std::string provider, std::string model);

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

    // The screen, for a terminal of `cols` columns and `rows` rows.
    [[nodiscard]] std::string render(std::uint16_t cols, std::uint16_t rows);

private:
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

    std::string provider_;
    std::string model_;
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
