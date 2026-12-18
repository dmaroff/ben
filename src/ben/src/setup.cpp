#include "setup.hpp"

#include "model_choice.hpp"

#include <unistd.h>

#include <atomic>
#include <chrono>
#include <format>
#include <ostream>
#include <thread>
#include <utility>

namespace ben::app
{

namespace
{

constexpr std::string_view kProviderTitle = "Choose an AI provider:";
constexpr std::string_view kKeyTitle = "API key:";
constexpr std::string_view kModelTitle = "Choose a model:";
constexpr std::string_view kNextTitle = "What next?";
// The provider's name in the settings file.
constexpr std::string_view kAnthropicName = "anthropic";
constexpr std::string_view kKeyPrompt = "Anthropic API key (input is hidden; Enter alone goes back): ";
// How often the terminal is checked for `Ctrl+C` while waiting for the provider.
constexpr std::chrono::milliseconds kWatchInterval{50};

// The providers setup offers, in the menu's order. Anthropic is the only one for now; the
// local stand-in is for testing and is never offered.
const std::vector<std::string> kProviders = {"Anthropic"};

// The steps of setup, in order. Esc goes back one.
enum class Step
{
    Provider,
    Key,
    EnterKey,
    Models,
    Model,
    Verify,
};

// What a recovery menu offers.
enum class Next
{
    TryAgain,
    ChooseModel,
    EnterKey,
    Cancel,
};

std::string next_label(Next next)
{
    switch (next)
    {
        case Next::TryAgain:
            return "Try again";
        case Next::ChooseModel:
            return "Choose a different model";
        case Next::EnterKey:
            return "Enter a different API key";
        case Next::Cancel:
            return "Cancel setup";
    }
    std::unreachable();
}

// How a menu of setup ended, once its terminal error is handled.
struct MenuOutcome
{
    // Set when a choice was made.
    std::optional<std::size_t> chosen;
    // Esc.
    bool back = false;
    // Set when setup must end: cancelled or signalled.
    std::optional<SetupResult> end;
};

MenuOutcome outcome_of(const MenuResult& result)
{
    if (const auto* chosen = std::get_if<menu_result::Chosen>(&result))
    {
        return {.chosen = chosen->index, .back = false, .end = std::nullopt};
    }
    if (std::holds_alternative<menu_result::Back>(result))
    {
        return {.chosen = std::nullopt, .back = true, .end = std::nullopt};
    }
    if (const auto* signalled = std::get_if<menu_result::Signalled>(&result))
    {
        return {.chosen = std::nullopt, .back = false, .end = setup_result::Signalled{.signal = signalled->signal}};
    }
    return {.chosen = std::nullopt, .back = false, .end = setup_result::Cancelled{}};
}

SetupResult ended_by(const Interrupted& interrupted)
{
    if (interrupted.signal != 0)
    {
        return setup_result::Signalled{.signal = interrupted.signal};
    }
    return setup_result::Cancelled{};
}

// The settings, tested and saved, and a step-by-step record of what setup chose.
class Setup
{
public:
    Setup(const std::filesystem::path& path, KeyStore& store, const SetupIo& io, std::ostream& messages)
        : path_(path), store_(store), io_(io), messages_(messages)
    {
    }

    std::expected<SetupResult, std::string> run()
    {
        std::expected<std::optional<ben::ai::ApiKey>, StoreError> saved_key = store_.get();
        if (!saved_key)
        {
            return std::unexpected(to_string(saved_key.error()));
        }
        saved_key_ = std::move(*saved_key);
        std::expected<ConfigFile, ConfigError> file = ConfigFile::load(path_);
        if (!file)
        {
            return std::unexpected(to_string(file.error()));
        }
        // An existing file is never given a setting it lacks (D-39): the user adds it.
        const std::optional<std::string_view> shortcut = file->get(Property::AiShortcut);
        if (file->exists() && !shortcut)
        {
            return std::unexpected(missing_ai_shortcut(path_));
        }
        // A new file is created with the default when setup saves.
        ai_shortcut_ = shortcut ? *ai_shortcut_from(*shortcut) : ben::shell::kDefaultAiShortcut;
        hint_color_ = file->hint_color().value_or(ben::shell::kDefaultHintColor);
        shelf_focus_color_ = file->shelf_focus_color().value_or(ben::shell::kDefaultShelfFocusColor);
        focus_shortcut_ = file->focus_shortcut().value_or(ben::shell::kDefaultFocusShortcut);
        shelf_dismiss_key_ = file->shelf_dismiss_key().value_or(ben::shell::kDefaultShelfDismissKey);
        shelf_height_ = file->shelf_height().value_or(ben::shell::kDefaultShelfRows);
        conversation_limit_ = file->conversation_limit().value_or(ben::shell::kDefaultConversationLimit);
        command_insert_delay_ = file->command_insert_delay().value_or(ben::shell::kDefaultCommandInsertDelay);
        if (const std::optional<std::string_view> provider = file->get(Property::Provider))
        {
            saved_provider_ = std::string(*provider);
        }
        if (const std::optional<std::string_view> model = file->get(Property::DefaultModel))
        {
            saved_model_ = std::string(*model);
        }
        model_ = saved_model_;

        Step step = Step::Provider;
        while (true)
        {
            std::expected<std::variant<Step, SetupResult>, std::string> next = run_step(step);
            if (!next)
            {
                return std::unexpected(std::move(next.error()));
            }
            if (auto* result = std::get_if<SetupResult>(&*next))
            {
                return std::move(*result);
            }
            step = std::get<Step>(*next);
        }
    }

private:
    using StepResult = std::expected<std::variant<Step, SetupResult>, std::string>;

    StepResult run_step(Step step)
    {
        switch (step)
        {
            case Step::Provider:
                return choose_provider();
            case Step::Key:
                return choose_key();
            case Step::EnterKey:
                return enter_key();
            case Step::Models:
                return read_models();
            case Step::Model:
                return choose_model();
            case Step::Verify:
                return verify_and_save();
        }
        std::unreachable();
    }

    // A menu, with Esc going to `back`.
    std::expected<MenuOutcome, std::string> menu(
        std::string_view title,
        const std::vector<std::string>& labels,
        std::size_t selected)
    {
        std::expected<MenuResult, std::string> result = io_.choose(title, labels, selected);
        if (!result)
        {
            return std::unexpected(std::move(result.error()));
        }
        return outcome_of(*result);
    }

    StepResult choose_provider()
    {
        std::expected<MenuOutcome, std::string> outcome = menu(kProviderTitle, kProviders, 0);
        if (!outcome)
        {
            return std::unexpected(std::move(outcome.error()));
        }
        if (outcome->end)
        {
            return std::move(*outcome->end);
        }
        // Esc at the first step cancels setup.
        if (outcome->back)
        {
            return SetupResult(setup_result::Cancelled{});
        }
        return Step::Key;
    }

    // The saved key, or a new one. Without a saved key, straight to the prompt.
    StepResult choose_key()
    {
        if (!saved_key_)
        {
            return Step::EnterKey;
        }
        std::expected<MenuOutcome, std::string> outcome =
            menu(kKeyTitle, {"Use the saved API key", "Enter a new API key"}, 0);
        if (!outcome)
        {
            return std::unexpected(std::move(outcome.error()));
        }
        if (outcome->end)
        {
            return std::move(*outcome->end);
        }
        if (outcome->back)
        {
            return Step::Provider;
        }
        if (*outcome->chosen == 0)
        {
            key_ = saved_key_;
            key_entered_ = false;
            return Step::Models;
        }
        return Step::EnterKey;
    }

    // The hidden prompt. Enter with no key goes back, since the prompt has no Esc.
    StepResult enter_key()
    {
        std::expected<Outcome, std::string> outcome = io_.read_key(kKeyPrompt);
        if (!outcome)
        {
            return std::unexpected(std::move(outcome.error()));
        }
        if (const auto* signalled = std::get_if<outcome::Signalled>(&*outcome))
        {
            return SetupResult(setup_result::Signalled{.signal = signalled->signal});
        }
        if (std::holds_alternative<outcome::Cancelled>(*outcome))
        {
            return SetupResult(setup_result::Cancelled{});
        }
        std::optional<ben::ai::ApiKey> key = ben::ai::ApiKey::create(std::get<outcome::Entered>(*outcome).text);
        if (!key)
        {
            return saved_key_ ? Step::Key : Step::Provider;
        }
        key_ = std::move(key);
        key_entered_ = true;
        return Step::Models;
    }

    StepResult read_models()
    {
        messages_ << "Reading the models this key may use...\n" << std::flush;
        ListedModels listed = io_.list_models(*key_);
        if (const auto* interrupted = std::get_if<Interrupted>(&listed))
        {
            return ended_by(*interrupted);
        }
        if (const auto* error = std::get_if<ben::ai::ProviderError>(&listed))
        {
            messages_ << "Could not read the models: " << error->message << '\n' << std::flush;
            return recover({Next::TryAgain, Next::EnterKey, Next::Cancel}, Step::Models, Step::Key);
        }
        menu_ = model_menu(std::get<std::vector<ben::ai::ModelInfo>>(listed));
        if (!menu_)
        {
            messages_ << "None of the models this key may use supports structured outputs, which Ben needs.\n"
                      << std::flush;
            return recover({Next::EnterKey, Next::Cancel}, Step::Models, Step::Key);
        }
        return Step::Model;
    }

    StepResult choose_model()
    {
        std::vector<std::string> labels;
        std::size_t selected = menu_->default_index;
        for (std::size_t index = 0; index < menu_->choices.size(); ++index)
        {
            labels.push_back(menu_label(menu_->choices[index]));
            // The model chosen last, or saved, when it is offered.
            if (model_ && menu_->choices[index].model.id == *model_)
            {
                selected = index;
            }
        }
        std::expected<MenuOutcome, std::string> outcome = menu(kModelTitle, labels, selected);
        if (!outcome)
        {
            return std::unexpected(std::move(outcome.error()));
        }
        if (outcome->end)
        {
            return std::move(*outcome->end);
        }
        if (outcome->back)
        {
            return Step::Key;
        }
        model_ = menu_->choices[*outcome->chosen].model.id;
        return Step::Verify;
    }

    StepResult verify_and_save()
    {
        messages_ << "Testing selected model...\n" << std::flush;
        const Verification verification = io_.verify(*key_, *model_);
        if (const auto* interrupted = std::get_if<Interrupted>(&verification))
        {
            return ended_by(*interrupted);
        }
        if (const auto* error = std::get_if<ben::ai::ProviderError>(&verification))
        {
            messages_ << "The test did not work: " << error->message << '\n' << std::flush;
            return recover(
                {Next::TryAgain, Next::ChooseModel, Next::EnterKey, Next::Cancel}, Step::Verify, Step::Model);
        }
        return save();
    }

    // The provider and the model first, then the key, each only when it changed. A failure is
    // reported and ends setup; what was saved before it stays saved.
    StepResult save()
    {
        const bool provider_changed = saved_provider_ != kAnthropicName;
        const bool model_changed = saved_model_ != model_;
        if (provider_changed || model_changed)
        {
            std::expected<ConfigFile, ConfigError> file = ConfigFile::load(path_);
            std::expected<void, ConfigError> saved;
            if (!file)
            {
                saved = std::unexpected(file.error());
            }
            if (saved && provider_changed)
            {
                saved = file->set(Property::Provider, kAnthropicName);
            }
            if (saved && model_changed)
            {
                saved = file->set(Property::DefaultModel, *model_);
            }
            if (!saved)
            {
                return std::unexpected(
                    std::format(
                        "the test worked, but the provider and model could not be saved: "
                        "{}. Setup is not complete.",
                        to_string(saved.error())));
            }
        }
        if (key_entered_)
        {
            if (std::expected<void, StoreError> stored = store_.set(*key_); !stored)
            {
                return std::unexpected(
                    std::format(
                        "the test worked, but the API key could not be saved: {}. Setup "
                        "is not complete.",
                        to_string(stored.error())));
            }
        }
        messages_ << "Setup complete. The API key is saved in the OS credential store, and the provider and model in "
                  << path_.string() << ".\n"
                  << std::flush;
        return SetupResult(
            setup_result::Completed{
                .settings = ben::shell::ChatSettings{
                    .provider = ben::shell::ChatProvider::Anthropic,
                    .model = *model_,
                    .api_key = *key_,
                    .hint_color = hint_color_,
                    .ai_shortcut = ai_shortcut_,
                    .shelf_focus_color = shelf_focus_color_,
                    .focus_shortcut = focus_shortcut_,
                    .shelf_dismiss_key = shelf_dismiss_key_,
                    .shelf_height = shelf_height_,
                    .conversation_limit = conversation_limit_,
                    .command_insert_delay = command_insert_delay_,
                }});
    }

    // Offers `choices` after a failure. Trying again goes to `retry`, and Esc to `back`.
    StepResult recover(const std::vector<Next>& choices, Step retry, Step back)
    {
        std::vector<std::string> labels;
        for (const Next next : choices)
        {
            labels.push_back(next_label(next));
        }
        std::expected<MenuOutcome, std::string> outcome = menu(kNextTitle, labels, 0);
        if (!outcome)
        {
            return std::unexpected(std::move(outcome.error()));
        }
        if (outcome->end)
        {
            return std::move(*outcome->end);
        }
        if (outcome->back)
        {
            return back;
        }
        switch (choices[*outcome->chosen])
        {
            case Next::TryAgain:
                return retry;
            case Next::ChooseModel:
                return Step::Model;
            case Next::EnterKey:
                return Step::EnterKey;
            case Next::Cancel:
                return SetupResult(setup_result::Cancelled{});
        }
        std::unreachable();
    }

    const std::filesystem::path& path_;
    KeyStore& store_;
    const SetupIo& io_;
    std::ostream& messages_;

    // What was saved when setup started.
    std::optional<ben::ai::ApiKey> saved_key_;
    std::optional<std::string> saved_provider_;
    std::optional<std::string> saved_model_;
    // From the file, which setup does not change.
    ben::shell::Rgb hint_color_ = ben::shell::kDefaultHintColor;
    ben::shell::Rgb shelf_focus_color_ = ben::shell::kDefaultShelfFocusColor;
    ben::shell::AiShortcut focus_shortcut_ = ben::shell::kDefaultFocusShortcut;
    char shelf_dismiss_key_ = ben::shell::kDefaultShelfDismissKey;
    std::uint16_t shelf_height_ = ben::shell::kDefaultShelfRows;
    std::size_t conversation_limit_ = ben::shell::kDefaultConversationLimit;
    std::chrono::milliseconds command_insert_delay_ = ben::shell::kDefaultCommandInsertDelay;
    ben::shell::AiShortcut ai_shortcut_ = ben::shell::kDefaultAiShortcut;

    std::optional<ben::ai::ApiKey> key_;
    // Whether `key_` was typed in this run, rather than the saved key.
    bool key_entered_ = false;
    std::optional<ModelMenu> menu_;
    // The model chosen last, or the saved one until a model is chosen.
    std::optional<std::string> model_;
};

} // namespace

std::expected<SetupResult, std::string> run_setup(
    const std::filesystem::path& path,
    KeyStore& store,
    const SetupIo& io,
    std::ostream& messages)
{
    return Setup(path, store, io, messages).run();
}

std::expected<std::optional<Interrupted>, std::string> run_until_cancelled(
    const std::function<void(std::stop_token)>& work)
{
    RawTerminal terminal;
    if (!terminal.is_open() || !terminal.start())
    {
        // Nothing to watch: only finishing ends the work.
        terminal.restore();
        work(std::stop_token{});
        return std::nullopt;
    }
    std::atomic<bool> done = false;
    // Joined before `done` and `work` go away, on every path out of this function.
    std::jthread worker(
        [&work, &done](std::stop_token stop)
        {
            work(std::move(stop));
            done = true;
        });
    std::optional<Interrupted> interrupted;
    std::optional<std::string> error;
    while (!done)
    {
        std::expected<TerminalInput, std::string> input = terminal.read(kWatchInterval);
        if (!input)
        {
            error = std::move(input.error());
            break;
        }
        // A signal, or the terminal went away.
        if (input->finished)
        {
            interrupted = Interrupted{.signal = terminal.signal()};
            break;
        }
        if (input->bytes.find('\x03') != std::string::npos)
        {
            interrupted = Interrupted{.signal = 0};
            break;
        }
    }
    worker.request_stop();
    worker.join();
    if (error)
    {
        return std::unexpected(std::move(*error));
    }
    return interrupted;
}

namespace
{

// Runs `list` until it finishes or `Ctrl+C` stops it.
ListedModels list_until_cancelled(const std::function<ben::ai::ModelListResult(std::stop_token)>& list)
{
    std::optional<ben::ai::ModelListResult> listed;
    const std::expected<std::optional<Interrupted>, std::string> waited = run_until_cancelled(
        [&list, &listed](std::stop_token stop)
        {
            listed = list(std::move(stop));
        });
    if (!waited)
    {
        return ben::ai::ProviderError{.message = waited.error()};
    }
    if (*waited)
    {
        return **waited;
    }
    if (!*listed)
    {
        return listed->error();
    }
    return std::move(**listed);
}

} // namespace

ListedModels list_models_until_cancelled(const ben::ai::ApiKey& key)
{
    return list_until_cancelled(
        [&key](std::stop_token stop)
        {
            return ben::ai::list_anthropic_models(key, std::move(stop));
        });
}

ListedModels list_models_until_cancelled(const ben::ai::ApiKey& key, const ben::ai::Transport& transport)
{
    return list_until_cancelled(
        [&key, &transport](std::stop_token stop)
        {
            return ben::ai::list_anthropic_models(key, transport, std::move(stop));
        });
}

Verification verify_until_cancelled(const ben::ai::ApiKey& key, const std::string& model)
{
    ben::ai::AnthropicProvider provider(key, model, ben::ai::kDefaultMaxTokens);
    return verify_until_cancelled(provider);
}

Verification verify_until_cancelled(ben::ai::AnthropicProvider& provider)
{
    std::optional<ben::ai::ClassificationResult> reply;
    const std::expected<std::optional<Interrupted>, std::string> waited = run_until_cancelled(
        [&provider, &reply](std::stop_token stop)
        {
            // Nothing is sent if the stop came first.
            reply = ben::ai::RequestClassifier(provider).classify(std::string(kTestRequest), std::move(stop));
        });
    if (!waited)
    {
        return ben::ai::ProviderError{.message = waited.error()};
    }
    if (*waited)
    {
        return **waited;
    }
    if (!*reply)
    {
        return reply->error();
    }
    return Verified{};
}

namespace
{

// The dialog's options for `listed`: setup's model menu, as IDs and labels.
ben::shell::ModelOptions model_options(const std::vector<ben::ai::ModelInfo>& listed)
{
    ben::shell::ModelOptions options;
    const std::optional<ModelMenu> menu = model_menu(listed);
    if (!menu)
    {
        return options;
    }
    for (const ModelChoice& choice : menu->choices)
    {
        options.options.push_back({.id = choice.model.id, .label = menu_label(choice)});
    }
    options.default_index = menu->default_index;
    return options;
}

// `session_model_editing`, through `transport` when it is given.
ben::shell::ModelEditing model_editing(std::filesystem::path path, const ben::ai::Transport* transport)
{
    return ben::shell::ModelEditing{
        .list = [transport](const ben::ai::ApiKey& key, std::stop_token stop)
            -> std::expected<ben::shell::ModelOptions, std::string>
        {
            const ben::ai::ModelListResult listed = transport != nullptr
                                                        ? ben::ai::list_anthropic_models(key, *transport, stop)
                                                        : ben::ai::list_anthropic_models(key, stop);
            if (!listed)
            {
                return std::unexpected(listed.error().message);
            }
            return model_options(*listed);
        },
        .save = [path = std::move(path)](const std::string& model) -> std::expected<void, std::string>
        {
            std::expected<ConfigFile, ConfigError> file = ConfigFile::load(path);
            if (!file)
            {
                return std::unexpected(to_string(file.error()));
            }
            if (std::expected<void, ConfigError> saved = file->set(Property::DefaultModel, model); !saved)
            {
                return std::unexpected(to_string(saved.error()));
            }
            return {};
        },
    };
}

} // namespace

ben::shell::ModelEditing session_model_editing(std::filesystem::path path)
{
    return model_editing(std::move(path), nullptr);
}

ben::shell::ModelEditing session_model_editing(std::filesystem::path path, const ben::ai::Transport& transport)
{
    return model_editing(std::move(path), &transport);
}

SetupIo terminal_setup_io()
{
    return SetupIo{
        // Esc in setup's menus goes back a step.
        .choose =
            [](std::string_view title, const std::vector<std::string>& labels, std::size_t selected)
        {
            return choose(title, labels, selected, EscapeLabel::Back);
        },
        .read_key = read_hidden,
        // Lambdas pick the overload: a function's name alone would be ambiguous.
        .list_models =
            [](const ben::ai::ApiKey& key)
        {
            return list_models_until_cancelled(key);
        },
        .verify =
            [](const ben::ai::ApiKey& key, const std::string& model)
        {
            return verify_until_cancelled(key, model);
        },
    };
}

bool can_run_setup()
{
    return ::isatty(STDIN_FILENO) == 1 && ::isatty(STDOUT_FILENO) == 1 && RawTerminal().is_open();
}

int launch_or_set_up(
    const std::expected<std::filesystem::path, ConfigError>& path,
    KeyStore& store,
    const std::optional<SetupIo>& setup,
    const ShellStarter& start_shell,
    std::ostream& messages,
    std::ostream& errors)
{
    if (!setup || !path)
    {
        return launch(path, store, start_shell, errors);
    }
    std::expected<ben::shell::ChatSettings, std::vector<std::string>> settings = launch_settings(path, store);
    if (settings)
    {
        return start_session(*settings, start_shell, errors);
    }
    // A broken settings file, an existing one without `ai-shortcut`, or an unreachable store
    // is reported by setup before it asks anything.
    std::expected<SetupResult, std::string> result = run_setup(*path, store, *setup, messages);
    if (!result)
    {
        errors << "ben: " << result.error() << '\n';
        return kExitError;
    }
    if (auto* completed = std::get_if<setup_result::Completed>(&*result))
    {
        return start_session(completed->settings, start_shell, errors);
    }
    errors << "ben: setup was cancelled; nothing was saved.\n";
    if (const auto* signalled = std::get_if<setup_result::Signalled>(&*result))
    {
        return 128 + signalled->signal;
    }
    return kExitError;
}

} // namespace ben::app
