// The commands of a command-generation reply that may be placed on the Bash line (AIR-6).
//
// `ben-ai` checks a reply against its schema, but cannot judge the commands as Bash command
// lines: `CommandLine` is ben-shell's, and ben-ai never depends on ben-shell. Here each
// command is checked as a `CommandLine`. One that fails is dropped: it is never offered and
// does not count among the suggestions. Neither check means a command is correct or safe to
// run; that is the user's judgement, made on the placed command before pressing Enter.
//
// Nothing here places or runs a command.

#pragma once

#include "ben/ai.hpp"
#include "ben/shell/command_line.hpp"

#include <string>
#include <vector>

namespace ben::shell
{

// A command that passed `CommandLine`, with the reply's description of it. The description
// is still untrusted text, to be sanitized before it is shown.
struct Suggestion
{
    CommandLine command;
    std::string description;

    bool operator==(const Suggestion&) const = default;
};

// The commands of `success` that pass `CommandLine`, in the reply's order, best first.
// Empty when none passes.
[[nodiscard]] std::vector<Suggestion> placeable_suggestions(const ai::command_reply::Success& success);

} // namespace ben::shell
