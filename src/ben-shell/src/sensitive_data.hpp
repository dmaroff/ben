// Best-effort detection of secrets in text that may leave Ben (S6b; D-75 proposal, SEC-10).
// Private to ben-shell.
//
// This is a second defence behind the user's own review, never a guarantee of confidentiality:
// it knows the shapes of some secrets and nothing else. A secret in a shape no rule knows, a
// password typed at a visible prompt, a value split across lines, or a command that prints a
// secret under another name all pass through. The preview, and Review in the user's editor,
// are where the user decides; the README says so.
//
// What it does, with no dependency and no regular-expression engine (one pass of hand-written
// scanners, linear in the text):
//   - `redact_sensitive` replaces each value it recognizes with `[redacted: <kind>]`, keeping
//     the rest of the line, so a failure stays readable. The text it is given is never changed;
//     stored history is not touched (HIST-11).
//   - `withholds_output` says whether a command reads or prints a known secret store, whose
//     output Ben leaves out whole (`[output withheld ...]`). There is no switch to turn it off.
//
// What it recognizes:
//   private keys     `-----BEGIN ... PRIVATE KEY-----` to its END line, or to the end of the text
//   tokens           AWS, GitHub, GitLab, Slack, Google, Anthropic and OpenAI style keys, Stripe,
//                    npm, JSON web tokens, `Authorization:` values, `Bearer` values, Slack webhooks
//   passwords        `password=`, `passwd: ...`, `--password value`, `user:password@` in a URL,
//                    `curl -u user:password`
//   secrets          assignments whose name says secret, token, key, credential and the like, in
//                    `NAME=value`, `NAME: value`, `"name": "value"` and `--name value` forms
// A value that is a reference (`$TOKEN`), a placeholder (`<your-token>`), already redacted, or
// plainly not a secret (`null`, `true`) is left alone. Running it again on its own output changes
// nothing.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace ben::shell
{

struct Redaction
{
    // The text with each recognized value replaced by a marker.
    std::string text{};
    // How many values were replaced.
    std::size_t count = 0;
};

[[nodiscard]] Redaction redact_sensitive(std::string_view text);

// How many values `redact_sensitive` would replace in `text`, which is not changed. For text the
// user edited, which Ben reports on but does not alter.
[[nodiscard]] std::size_t count_sensitive(std::string_view text);

// Whether `command` reads or prints a known store of secrets: key and credential files, the
// environment, a password manager or a cloud secret store. Its output is then not sent.
[[nodiscard]] bool withholds_output(std::string_view command);

} // namespace ben::shell
