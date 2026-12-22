// Best-effort detection of secrets in text that may leave Ben (S6b; D-75, SEC-10, SEC-15).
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
//   private keys     `-----BEGIN ... PRIVATE KEY-----` to its END line, or to the end of the text; and
//                    three or more lines of mixed-case base64, as the body of a key that lost its header
//                    when Ben stored only the start and the end of a long output
//   tokens           AWS, GitHub, GitLab, Slack, Google, Anthropic and OpenAI style keys, Stripe, npm,
//                    PyPI, Hugging Face, DigitalOcean, Shopify, SendGrid, JSON web tokens, `Authorization:`
//                    values of any scheme, `Bearer` values, Slack webhooks, a token as a URL's user. What
//                    is left of one where the stored output was cut (at its end, or before Ben's omission
//                    line) is hidden from eight characters on.
//   passwords        `password=`, `passwd: ...`, `--password value`, `user:password@` in a URL, `curl -u
//                    user:password`, and the flags of mysql, sshpass, docker login, redis-cli, ldap tools,
//                    zip and a few more (`-psecret`, `-p secret`)
//   secrets          assignments whose name says secret, token, key, credential, signature and the like,
//                    in `NAME=value`, `NAME: value`, `"name": "value"`, `--name value` and `set NAME value`
//                    forms; quoted values whole, backslash-escaped spaces included
// A value that is a reference (`$TOKEN`), a placeholder (`<your-token>`), already redacted, or plainly
// not a secret (`null`, `true`) is left alone. Running it again on its own output changes nothing.
//
// What it cannot know, and the reader of the preview must:
//   - a secret in a shape no rule knows, or in a free-text sentence: `the password is hunter two`
//   - a password piped in or typed (`echo pw | sudo -S`, `read -s`), or one held in a variable that a
//     command prints under a name that does not say so
//   - a name that evades the keywords: another script (`ＰＡＳＳＷＯＲＤ=`), a homoglyph, a secret kept in
//     a file whose name is not on the list, or a path built from a variable or a glob (`cat .e*`)
//   - the start of a token that lies in the part of a long output Ben did not keep, or the middle of
//     one that is cut at a place with no omission line after it
//   - any value longer than 2048 bytes, beyond that length
// Zero-width and other invisible characters are removed before this runs (`clean_for_context`), so they
// cannot split a secret from it.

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

// How many values `redact_sensitive` would replace in `text`, which is not changed. `prepare_context`
// uses it as a last check that nothing recognizable is left in the text, and sends nothing if there is.
[[nodiscard]] std::size_t count_sensitive(std::string_view text);

// Whether `command` reads or prints a known store of secrets: key and credential files, the
// environment, a password manager or a cloud secret store. Its output is then not sent.
[[nodiscard]] bool withholds_output(std::string_view command);

} // namespace ben::shell
