#include "sensitive_data.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <vector>

namespace ben::shell
{

namespace
{

enum class Kind
{
    PrivateKey,
    Token,
    Password,
    Secret,
};

std::string_view marker_of(Kind kind)
{
    switch (kind)
    {
        case Kind::PrivateKey:
            return "[redacted: private key]";
        case Kind::Token:
            return "[redacted: token]";
        case Kind::Password:
            return "[redacted: password]";
        case Kind::Secret:
            return "[redacted: secret]";
    }
    return "[redacted: secret]";
}

// The bytes `begin` to `end` of the text, and what they were.
struct Span
{
    std::size_t begin = 0;
    std::size_t end = 0;
    Kind kind = Kind::Secret;
};

bool is_alnum(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

bool is_upper_or_digit(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

bool is_blank(char c)
{
    return c == ' ' || c == '\t';
}

bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

char lower(char c)
{
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
}

std::string lowered(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(), lower);
    return result;
}

bool starts_with_at(std::string_view text, std::size_t at, std::string_view prefix)
{
    return text.size() - at >= prefix.size() && text.compare(at, prefix.size(), prefix) == 0;
}

// The end of the run of characters that satisfy `accepts`, from `at`.
std::size_t run_end(std::string_view text, std::size_t at, bool (*accepts)(char))
{
    while (at < text.size() && accepts(text[at]))
    {
        ++at;
    }
    return at;
}

// A word starts here: nothing before it, or no letter or digit.
bool at_boundary(std::string_view text, std::size_t at)
{
    return at == 0 || !is_alnum(text[at - 1]);
}

// ---- Private keys

void find_private_keys(std::string_view text, std::vector<Span>& spans)
{
    constexpr std::string_view kBegin = "-----BEGIN ";
    constexpr std::string_view kEnd = "-----END ";
    constexpr std::string_view kLabel = "PRIVATE KEY";
    std::size_t at = 0;
    while ((at = text.find(kBegin, at)) != std::string_view::npos)
    {
        const std::size_t title_end = text.find("-----", at + kBegin.size());
        // The title is one line: from BEGIN to the dashes after it, naming a private key.
        const bool one_line =
            title_end != std::string_view::npos && text.substr(at, title_end - at).find('\n') == std::string_view::npos;
        if (!one_line || text.substr(at, title_end - at).find(kLabel) == std::string_view::npos)
        {
            at += kBegin.size();
            continue;
        }
        // To the end of its END line, or, with none, to the end of the text.
        std::size_t end = text.size();
        const std::size_t stop = text.find(kEnd, title_end);
        if (stop != std::string_view::npos)
        {
            const std::size_t closing = text.find("-----", stop + kEnd.size());
            end = closing == std::string_view::npos ? text.size() : closing + 5;
        }
        spans.push_back({.begin = at, .end = end, .kind = Kind::PrivateKey});
        at = end;
    }
}

// ---- Tokens of known shapes

struct TokenShape
{
    std::string_view prefix;
    // The characters after the prefix, and how many at least.
    bool (*accepts)(char);
    std::size_t minimum;
};

bool is_upper_digit(char c)
{
    return is_upper_or_digit(c);
}

bool is_alnum_only(char c)
{
    return is_alnum(c);
}

bool is_word_dash(char c)
{
    return is_alnum(c) || c == '_' || c == '-';
}

bool is_word(char c)
{
    return is_alnum(c) || c == '_';
}

bool is_word_dash_dot(char c)
{
    return is_alnum(c) || c == '_' || c == '-' || c == '.';
}

bool is_slack(char c)
{
    return is_alnum(c) || c == '-';
}

bool is_path_word(char c)
{
    return is_alnum(c) || c == '_' || c == '-' || c == '/';
}

constexpr TokenShape kTokenShapes[]{
    {"AKIA", is_upper_digit, 16},
    {"ASIA", is_upper_digit, 16},
    {"ABIA", is_upper_digit, 16},
    {"ACCA", is_upper_digit, 16},
    {"ghp_", is_alnum_only, 36},
    {"gho_", is_alnum_only, 36},
    {"ghu_", is_alnum_only, 36},
    {"ghs_", is_alnum_only, 36},
    {"ghr_", is_alnum_only, 36},
    {"github_pat_", is_word, 22},
    {"glpat-", is_word_dash, 20},
    {"xoxb-", is_slack, 10},
    {"xoxa-", is_slack, 10},
    {"xoxp-", is_slack, 10},
    {"xoxr-", is_slack, 10},
    {"xoxs-", is_slack, 10},
    {"AIza", is_word_dash, 35},
    {"sk-", is_word_dash, 20},
    {"sk_live_", is_alnum_only, 16},
    {"sk_test_", is_alnum_only, 16},
    {"rk_live_", is_alnum_only, 16},
    {"rk_test_", is_alnum_only, 16},
    {"npm_", is_alnum_only, 36},
    {"ya29.", is_word_dash_dot, 20},
    {"hooks.slack.com/services/", is_path_word, 20},
    {"xapp-", is_slack, 10},
    {"pypi-", is_word_dash, 40},
    {"hf_", is_alnum_only, 30},
    {"dop_v1_", is_alnum_only, 40},
    {"shpat_", is_alnum_only, 28},
    {"shpca_", is_alnum_only, 28},
    {"shppa_", is_alnum_only, 28},
    {"rubygems_", is_alnum_only, 40},
    {"lin_api_", is_alnum_only, 30},
    {"SG.", is_word_dash_dot, 40},
};

// The most a token still counts for when the text ends in it, or Ben's omission line follows it: the rest
// of it was cut away, and what is left of a secret is still part of it.
constexpr std::size_t kLeastCutToken = 8;

bool at_cut(std::string_view text, std::size_t end)
{
    if (end >= text.size())
    {
        return true;
    }
    std::size_t at = end;
    if (text[at] == '\r')
    {
        ++at;
    }
    if (at < text.size() && text[at] == '\n')
    {
        ++at;
    }
    return starts_with_at(text, at, "[... ");
}

void find_prefixed_tokens(std::string_view text, std::vector<Span>& spans)
{
    for (std::size_t at = 0; at < text.size(); ++at)
    {
        if (!at_boundary(text, at))
        {
            continue;
        }
        for (const TokenShape& shape : kTokenShapes)
        {
            if (!starts_with_at(text, at, shape.prefix))
            {
                continue;
            }
            const std::size_t tail = at + shape.prefix.size();
            const std::size_t end = run_end(text, tail, shape.accepts);
            if (end - tail >= shape.minimum || (end - tail >= kLeastCutToken && at_cut(text, end)))
            {
                spans.push_back({.begin = at, .end = end, .kind = Kind::Token});
                at = end - 1;
                break;
            }
        }
    }
}

// A JSON web token: three dot-separated base64url parts, the first starting `eyJ`.
void find_json_web_tokens(std::string_view text, std::vector<Span>& spans)
{
    std::size_t at = 0;
    while ((at = text.find("eyJ", at)) != std::string_view::npos)
    {
        if (at > 0 && (is_word_dash_dot(text[at - 1])))
        {
            at += 3;
            continue;
        }
        const std::size_t first = run_end(text, at, is_word_dash);
        if (first - at < 10 || first >= text.size() || text[first] != '.')
        {
            at += 3;
            continue;
        }
        const std::size_t second = run_end(text, first + 1, is_word_dash);
        if (second - first - 1 < 8 || second >= text.size() || text[second] != '.')
        {
            at += 3;
            continue;
        }
        const std::size_t third = run_end(text, second + 1, is_word_dash);
        if (third - second - 1 < 8)
        {
            at += 3;
            continue;
        }
        spans.push_back({.begin = at, .end = third, .kind = Kind::Token});
        at = third;
    }
}

// ---- Authorization headers and Bearer values

bool is_credential_char(char c)
{
    return is_alnum(c) || c == '.' || c == '_' || c == '~' || c == '+' || c == '/' || c == '=' || c == '-';
}

// Ben's own marker, whole. A value that only begins `[redacted` is still a value.
bool is_redaction_marker(std::string_view text, std::size_t at)
{
    for (const Kind kind : {Kind::PrivateKey, Kind::Token, Kind::Password, Kind::Secret})
    {
        if (starts_with_at(text, at, marker_of(kind)))
        {
            return true;
        }
    }
    return false;
}

void find_bearer_values(std::string_view text, std::string_view lower_text, std::vector<Span>& spans)
{
    constexpr std::string_view kBearer = "bearer";
    std::size_t at = 0;
    while ((at = lower_text.find(kBearer, at)) != std::string_view::npos)
    {
        const std::size_t after = at + kBearer.size();
        if (at_boundary(text, at) && after < text.size() && is_blank(text[after]))
        {
            const std::size_t start = run_end(text, after, is_blank);
            const std::size_t end = run_end(text, start, is_credential_char);
            if (end - start >= 8 && !is_redaction_marker(text, start))
            {
                spans.push_back({.begin = start, .end = end, .kind = Kind::Token});
            }
        }
        at = after;
    }
}

void find_authorization_values(std::string_view text, std::string_view lower_text, std::vector<Span>& spans)
{
    constexpr std::string_view kHeader = "authorization";
    constexpr std::string_view kSchemes[]{"basic", "digest", "token", "negotiate", "ntlm", "hmac", "bearer"};
    std::size_t at = 0;
    while ((at = lower_text.find(kHeader, at)) != std::string_view::npos)
    {
        const std::size_t after = at + kHeader.size();
        at = after;
        if (!at_boundary(text, after - kHeader.size()))
        {
            continue;
        }
        std::size_t cursor = after;
        if (cursor < text.size() && (text[cursor] == '"' || text[cursor] == '\''))
        {
            ++cursor;
        }
        cursor = run_end(text, cursor, is_blank);
        if (cursor >= text.size() || (text[cursor] != ':' && text[cursor] != '='))
        {
            continue;
        }
        cursor = run_end(
            text, cursor + 1,
            [](char c)
            {
                return is_blank(c) || c == '"' || c == '\'';
            });
        const std::size_t word_end = run_end(
            text, cursor,
            [](char c)
            {
                return std::isalpha(static_cast<unsigned char>(c)) != 0;
            });
        const std::string_view word = lower_text.substr(cursor, word_end - cursor);
        std::size_t start = cursor;
        std::size_t minimum = 8;
        if (word_end < text.size() && is_blank(text[word_end]) && !word.empty())
        {
            // `Basic abc`, and a scheme of any other name: the credential is the word after it.
            const std::size_t next = run_end(text, word_end, is_blank);
            const bool known = std::ranges::find(kSchemes, word) != std::end(kSchemes);
            if (known || run_end(text, next, is_credential_char) - next >= 6)
            {
                start = next;
                minimum = 6;
            }
        }
        const std::size_t end = run_end(text, start, is_credential_char);
        if (end - start >= minimum && !is_redaction_marker(text, start))
        {
            spans.push_back({.begin = start, .end = end, .kind = Kind::Token});
        }
    }
}

// For a `name: value` line, which is as likely a sentence as a secret: the value must look like one.
bool looks_like_secret(std::string_view value)
{
    if (value.size() < 6)
    {
        return false;
    }
    bool digit = false;
    bool upper = false;
    bool lower_case = false;
    bool symbol = false;
    for (const char c : value)
    {
        digit = digit || (c >= '0' && c <= '9');
        upper = upper || (c >= 'A' && c <= 'Z');
        lower_case = lower_case || (c >= 'a' && c <= 'z');
        symbol = symbol || std::string_view("_-+/=@!#$%^&*").find(c) != std::string_view::npos;
    }
    return digit || symbol || (upper && lower_case);
}

// ---- Values

struct Value
{
    std::size_t begin = 0;
    std::size_t end = 0;
    bool quoted = false;
};

bool is_closer(char c)
{
    return std::string_view(",;)]}\"'").find(c) != std::string_view::npos;
}

// The value that starts at `at`: to the closing quote when it opens with one, and otherwise to white space, a
// backslash taking the character after it along (`my\ pass`). An unquoted value drops the closing marks that
// end a sentence or a nesting around it.
Value value_at(std::string_view text, std::size_t at, bool stop_at_ampersand)
{
    // The most a value takes. A name found inside one is looked at too, so the work is a value's length for each
    // name; the cap keeps that bounded. What a secret has beyond it is a blob, which other rules know.
    constexpr std::size_t kMostValue = 2048;
    // `$'text'` and `$"text"`: the value is the text.
    if (at + 1 < text.size() && text[at] == '$' && (text[at + 1] == '\'' || text[at + 1] == '"'))
    {
        ++at;
    }
    if (at < text.size() && (text[at] == '"' || text[at] == '\'' || text[at] == '`'))
    {
        const char quote = text[at];
        Value value{.begin = at + 1, .end = at + 1, .quoted = true};
        while (value.end < text.size() && value.end - value.begin < kMostValue && text[value.end] != quote &&
               text[value.end] != '\n')
        {
            // A backslash keeps a quote of its own kind inside the value.
            value.end +=
                (text[value.end] == '\\' && quote != '\'' && value.end + 1 < text.size() && text[value.end + 1] != '\n')
                    ? 2
                    : 1;
        }
        value.end = std::min(value.end, text.size());
        return value;
    }
    Value value{.begin = at, .end = at, .quoted = false};
    while (value.end < text.size() && value.end - value.begin < kMostValue)
    {
        const char c = text[value.end];
        if (c == '\\' && value.end + 1 < text.size() && text[value.end + 1] != '\n')
        {
            value.end += 2;
            continue;
        }
        // `;` ends a shell command and a field of a connection string alike, and an unquoted value cannot hold
        // a quote of a shell: reading on would swallow the name that follows, and its value with it.
        if (is_space(c) || c == ';' || c == '"' || c == '\'' || c == '`' || (stop_at_ampersand && c == '&'))
        {
            break;
        }
        ++value.end;
    }
    while (value.end > value.begin && is_closer(text[value.end - 1]))
    {
        --value.end;
    }
    return value;
}

// ---- Passwords in URLs and in `-u user:password`

void find_url_passwords(std::string_view text, std::vector<Span>& spans)
{
    constexpr std::size_t kLongestUserInfo = 512;
    std::size_t at = 0;
    while ((at = text.find("://", at)) != std::string_view::npos)
    {
        const std::size_t start = at + 3;
        at = start;
        std::size_t end = start;
        while (end < text.size() && end - start < kLongestUserInfo && !is_space(text[end]) &&
               std::string_view("/?#\"'<>").find(text[end]) == std::string_view::npos)
        {
            ++end;
        }
        const std::string_view run = text.substr(start, end - start);
        const std::size_t sign = run.rfind('@');
        const std::size_t colon = run.find(':');
        if (sign != std::string_view::npos && colon == std::string_view::npos && sign >= 20 &&
            !is_redaction_marker(text, start) && looks_like_secret(run.substr(0, sign)))
        {
            // `https://TOKEN@host`: a token in the place of a user name.
            spans.push_back({.begin = start, .end = start + sign, .kind = Kind::Token});
            continue;
        }
        if (sign == std::string_view::npos || colon == std::string_view::npos || colon > sign)
        {
            continue;
        }
        const std::size_t password = start + colon + 1;
        if (password < start + sign && !is_redaction_marker(text, password))
        {
            spans.push_back({.begin = password, .end = start + sign, .kind = Kind::Password});
        }
    }
}

bool all_digits(std::string_view text)
{
    return !text.empty() && std::ranges::all_of(
                                text,
                                [](char c)
                                {
                                    return c >= '0' && c <= '9';
                                });
}

// The password in `user:password`, when `value` is one: not a number, a variable or a marker.
void add_user_password(std::string_view text, Value value, std::vector<Span>& spans)
{
    const std::string_view user_password = text.substr(value.begin, value.end - value.begin);
    const std::size_t colon = user_password.find(':');
    if (colon == std::string_view::npos || colon + 1 >= user_password.size())
    {
        return;
    }
    const std::string_view password = user_password.substr(colon + 1);
    if (!all_digits(password) && password.front() != '$' && !is_redaction_marker(text, value.begin + colon + 1))
    {
        spans.push_back({.begin = value.begin + colon + 1, .end = value.end, .kind = Kind::Password});
    }
}

void find_user_flag_passwords(std::string_view text, std::vector<Span>& spans)
{
    constexpr std::string_view kFlags[]{"--proxy-user", "--user", "-u"};
    for (std::size_t at = 0; at < text.size(); ++at)
    {
        if (text[at] != '-' || (at > 0 && !is_space(text[at - 1])))
        {
            continue;
        }
        for (const std::string_view flag : kFlags)
        {
            if (!starts_with_at(text, at, flag))
            {
                continue;
            }
            std::size_t start = at + flag.size();
            const bool attached = flag == "-u" && start < text.size() && !is_blank(text[start]) && text[start] != '=' &&
                                  text[start] != '-' && !is_space(text[start]);
            if (start >= text.size() || (!attached && !is_blank(text[start]) && !(flag != "-u" && text[start] == '=')))
            {
                break;
            }
            if (!attached)
            {
                start = run_end(
                    text, start,
                    [](char c)
                    {
                        return is_blank(c) || c == '=';
                    });
            }
            add_user_password(text, value_at(text, start, false), spans);
            break;
        }
    }
}

// ---- Passwords given to programs by a flag

struct FlagRule
{
    std::string_view program;
    std::string_view flag;
    // `-psecret`, with no space, as MySQL takes it.
    bool attached;
    // Another word the command line must hold, such as `login`: `docker run -p 80:80` is no password.
    std::string_view also;
};

constexpr FlagRule kFlagRules[]{
    {"mysql", "-p", true, ""},        {"mysqldump", "-p", true, ""},    {"mysqladmin", "-p", true, ""},
    {"mariadb", "-p", true, ""},      {"mysqlimport", "-p", true, ""},  {"mysqlcheck", "-p", true, ""},
    {"7z", "-p", true, ""},           {"7za", "-p", true, ""},          {"sshpass", "-p", false, ""},
    {"docker", "-p", false, "login"}, {"podman", "-p", false, "login"}, {"redis-cli", "-a", false, ""},
    {"ldapsearch", "-w", false, ""},  {"ldapmodify", "-w", false, ""},  {"ldapadd", "-w", false, ""},
    {"ldapdelete", "-w", false, ""},  {"ldappasswd", "-w", false, ""},  {"zip", "-P", false, ""},
    {"unzip", "-P", false, ""},       {"ssh-keygen", "-N", false, ""},  {"mongo", "-p", false, ""},
    {"mongosh", "-p", false, ""},     {"mongodump", "-p", false, ""},   {"mongorestore", "-p", false, ""},
};

bool has_command_word(std::string_view line, std::string_view word)
{
    for (std::size_t at = line.find(word); at != std::string_view::npos; at = line.find(word, at + 1))
    {
        const auto in_word = [](char c)
        {
            return is_alnum(c) || c == '_' || c == '-' || c == '.';
        };
        const std::size_t after = at + word.size();
        if ((at == 0 || !in_word(line[at - 1])) && (after >= line.size() || !in_word(line[after])))
        {
            return true;
        }
    }
    return false;
}

void find_flag_passwords(std::string_view text, std::string_view lower_text, std::vector<Span>& spans)
{
    std::size_t line_begin = 0;
    while (line_begin < text.size())
    {
        std::size_t line_end = text.find('\n', line_begin);
        line_end = line_end == std::string_view::npos ? text.size() : line_end;
        const std::string_view lower_line = lower_text.substr(line_begin, line_end - line_begin);
        // Flags are case-sensitive (`-p` and `-P`); the programs are looked for in lower case.
        const std::string_view line = text.substr(line_begin, line_end - line_begin);
        for (const FlagRule& rule : kFlagRules)
        {
            if (!has_command_word(lower_line, rule.program) ||
                (!rule.also.empty() && !has_command_word(lower_line, rule.also)))
            {
                continue;
            }
            for (std::size_t at = line.find(rule.flag); at != std::string_view::npos; at = line.find(rule.flag, at + 1))
            {
                if (at > 0 && !is_space(line[at - 1]))
                {
                    continue;
                }
                std::size_t start = line_begin + at + rule.flag.size();
                if (start >= line_end)
                {
                    continue;
                }
                if (!rule.attached)
                {
                    if (!is_blank(text[start]))
                    {
                        continue;
                    }
                    start = run_end(text, start, is_blank);
                }
                else if (is_space(text[start]) || text[start] == '-')
                {
                    // `-p` alone asks for the password; it does not give one.
                    continue;
                }
                const Value value = value_at(text, start, false);
                const std::string_view given = text.substr(value.begin, value.end - value.begin);
                if (!given.empty() && given.front() != '$' && !is_redaction_marker(text, value.begin) &&
                    value.end <= line_end + 1)
                {
                    spans.push_back({.begin = value.begin, .end = value.end, .kind = Kind::Password});
                }
            }
        }
        line_begin = line_end + 1;
    }
}

// ---- Key material without its header: lines of base64, as a private key's body is

bool is_base64_char(char c)
{
    return is_alnum(c) || c == '+' || c == '/' || c == '=';
}

// A line of at least 40 base64 characters, mixed in case: not a hash, a word or a sentence.
bool is_base64_body_line(std::string_view line)
{
    constexpr std::size_t kLeastLine = 40;
    constexpr std::size_t kMostLine = 200;
    if (line.size() < kLeastLine || line.size() > kMostLine || !std::ranges::all_of(line, is_base64_char))
    {
        return false;
    }
    const bool upper = std::ranges::any_of(
        line,
        [](char c)
        {
            return c >= 'A' && c <= 'Z';
        });
    const bool lower_case = std::ranges::any_of(
        line,
        [](char c)
        {
            return c >= 'a' && c <= 'z';
        });
    return upper && lower_case;
}

// Three or more such lines in a row. The output Ben stores keeps only the start and the end of a long
// one, so the body of a key can outlive its `-----BEGIN` line.
void find_key_bodies(std::string_view text, std::vector<Span>& spans)
{
    constexpr std::size_t kLeastLines = 3;
    std::size_t run_begin = 0;
    std::size_t run_end_at = 0;
    std::size_t lines = 0;
    const auto close_run = [&]()
    {
        if (lines >= kLeastLines)
        {
            spans.push_back({.begin = run_begin, .end = run_end_at, .kind = Kind::Secret});
        }
        lines = 0;
    };
    std::size_t at = 0;
    while (at < text.size())
    {
        std::size_t end = text.find('\n', at);
        end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        if (is_base64_body_line(line))
        {
            run_begin = lines == 0 ? at : run_begin;
            run_end_at = at + line.size();
            ++lines;
        }
        else
        {
            // The last line of a body is shorter, and ends in padding.
            if (lines >= kLeastLines && line.size() >= 4 && std::ranges::all_of(line, is_base64_char))
            {
                run_end_at = at + line.size();
            }
            close_run();
        }
        at = end + 1;
    }
    close_run();
}

// ---- Assignments whose name says secret

struct NameKeyword
{
    std::string_view keyword;
    Kind kind;
};

constexpr NameKeyword kNameKeywords[]{
    {"password", Kind::Password},  {"passwd", Kind::Password},    {"passphrase", Kind::Password},
    {"secret", Kind::Secret},      {"credential", Kind::Secret},  {"private_key", Kind::Secret},
    {"signing_key", Kind::Secret}, {"master_key", Kind::Secret},  {"encryption_key", Kind::Secret},
    {"token", Kind::Token},        {"api_key", Kind::Token},      {"apikey", Kind::Token},
    {"access_key", Kind::Token},   {"auth_key", Kind::Token},     {"passin", Kind::Password},
    {"passout", Kind::Password},   {"mysql_pwd", Kind::Password}, {"signature", Kind::Secret},
};

// Names that say a password only when they are the whole name: `pass=` and `Pwd=`, but not `bypass` or `PWD`.
constexpr std::string_view kExactPasswordNames[]{"pass", "pwd", "pw"};

bool is_name_char(char c)
{
    return is_alnum(c) || c == '_' || c == '-' || c == '.';
}

// The kind of secret a name stands for, if it says one. Letters are lower-cased, and `-` and `.` read as `_`.
bool secret_kind_of_name(std::string_view name, Kind& kind)
{
    std::string normal(name);
    for (char& c : normal)
    {
        c = (c == '-' || c == '.') ? '_' : lower(c);
    }
    // `--password-file` and `token_path` name where a secret is, not the secret.
    for (const std::string_view suffix : {"_file", "_path", "_dir", "_name"})
    {
        if (normal.ends_with(suffix))
        {
            return false;
        }
    }
    if (std::ranges::find(kExactPasswordNames, std::string_view(normal)) != std::end(kExactPasswordNames))
    {
        kind = Kind::Password;
        return true;
    }
    for (const NameKeyword& entry : kNameKeywords)
    {
        for (std::size_t at = normal.find(entry.keyword); at != std::string::npos;
             at = normal.find(entry.keyword, at + 1))
        {
            if (entry.keyword == "token")
            {
                // `tokens` and `tokenizer` count words, not secrets.
                const std::string_view after = std::string_view(normal).substr(at + entry.keyword.size());
                if (after.starts_with("s") || after.starts_with("iz"))
                {
                    continue;
                }
            }
            kind = entry.kind;
            return true;
        }
    }
    return false;
}

// Not worth hiding: a reference to a variable, a placeholder, a marker already there, or a word
// that is no secret.
bool is_harmless_value(std::string_view value)
{
    if (value.empty())
    {
        return true;
    }
    // `$NAME`, `${NAME}`, `$(command)` and `$1` name a value; `$ecret` and `$'text'` may be one.
    if (value.front() == '$')
    {
        return value.size() > 1 && (is_alnum(value[1]) || value[1] == '_' || value[1] == '{' || value[1] == '(') &&
               !(is_alnum(value[1]) && std::isdigit(static_cast<unsigned char>(value[1])) != 0 && value.size() > 2);
    }
    // `%NAME%`.
    if (value.front() == '%')
    {
        return value.size() >= 3 && value.back() == '%';
    }
    if (value.front() == '<' && value.back() == '>')
    {
        return true;
    }
    if (std::ranges::all_of(
            value,
            [](char c)
            {
                return c == '*' || c == 'x' || c == 'X' || c == '.' || c == '-';
            }))
    {
        return true;
    }
    const std::string word = lowered(value);
    constexpr std::string_view kWords[]{"null",   "none",     "nil",    "true", "false", "undefined",
                                        "(null)", "required", "string", "yes",  "no"};
    return std::ranges::find(kWords, word) != std::end(kWords);
}

// The name is a keyword on its own, such as `password` or `api_key`, with nothing around it.
bool is_bare_name(std::string_view name)
{
    std::string normal = lowered(name);
    std::ranges::replace(normal, '-', '_');
    std::ranges::replace(normal, '.', '_');
    return std::ranges::any_of(
        kNameKeywords,
        [&](const NameKeyword& entry)
        {
            return entry.keyword == normal;
        });
}

// Nothing before the name on its line but white space, a list dash and a quote.
bool begins_line(std::string_view text, std::size_t at)
{
    while (at > 0 && (is_blank(text[at - 1]) || text[at - 1] == '-' || text[at - 1] == '"' || text[at - 1] == '\''))
    {
        --at;
    }
    return at == 0 || text[at - 1] == '\n';
}

// The word before the name is `set`: `aws configure set NAME VALUE`.
bool follows_set_word(std::string_view text, std::size_t name_start)
{
    // The name may have a prefix on it: `//registry/:_authToken`.
    std::size_t at = name_start;
    while (at > 0 && !is_space(text[at - 1]))
    {
        --at;
    }
    while (at > 0 && is_blank(text[at - 1]))
    {
        --at;
    }
    return at >= 3 && text.compare(at - 3, 3, "set") == 0 && (at == 3 || !is_alnum(text[at - 4]));
}

void find_secret_assignments(std::string_view text, std::vector<Span>& spans)
{
    std::size_t at = 0;
    while (at < text.size())
    {
        if (!is_name_char(text[at]))
        {
            ++at;
            continue;
        }
        const std::size_t name_start = at;
        const std::size_t name_end = run_end(text, at, is_name_char);
        const std::string_view name = text.substr(at, name_end - at);
        at = name_end;
        Kind kind = Kind::Secret;
        if (!secret_kind_of_name(name, kind))
        {
            continue;
        }
        std::size_t cursor = name_end;
        if (cursor < text.size() && (text[cursor] == '"' || text[cursor] == '\''))
        {
            ++cursor;
        }
        const std::size_t after_name = cursor;
        cursor = run_end(text, cursor, is_blank);
        char separator = 0;
        if (cursor < text.size() && (text[cursor] == '=' || text[cursor] == ':'))
        {
            separator = text[cursor];
            ++cursor;
        }
        else if (
            name.starts_with("--") && cursor > after_name && cursor < text.size() && text[cursor] != '-' &&
            text[cursor] != '\n')
        {
            // `--password value`.
            separator = ' ';
        }
        if (separator == 0 && cursor > after_name && cursor < text.size() && text[cursor] != '\n' &&
            follows_set_word(text, name_start))
        {
            // `aws configure set aws_secret_access_key VALUE`.
            separator = ' ';
        }
        if (separator == 0)
        {
            continue;
        }
        cursor = run_end(text, cursor, is_blank);
        if (cursor >= text.size() || text[cursor] == '\n' || text[cursor] == '\r')
        {
            continue;
        }
        const Value found = value_at(text, cursor, true);
        const std::string_view value = text.substr(found.begin, found.end - found.begin);
        // A configuration line, `password: word` on a line of its own, is no sentence, whatever the word.
        const std::size_t after_value = run_end(text, found.end + (found.quoted ? 1 : 0), is_blank);
        const bool ends_line = after_value >= text.size() || text[after_value] == '\n' || text[after_value] == '#';
        const bool config_shape = is_bare_name(name) && begins_line(text, name_start) && ends_line;
        if (found.end == found.begin || is_harmless_value(value) || is_redaction_marker(text, found.begin) ||
            (separator == ':' && !found.quoted && !config_shape && !looks_like_secret(value)) ||
            (kind == Kind::Password && name.size() <= 3 && value.front() == '/'))
        {
            continue;
        }
        spans.push_back({.begin = found.begin, .end = found.end, .kind = kind});
    }
}

// ---- The result

std::vector<Span> find_all(std::string_view text)
{
    std::vector<Span> spans;
    const std::string lower_text = lowered(text);
    find_private_keys(text, spans);
    find_prefixed_tokens(text, spans);
    find_json_web_tokens(text, spans);
    find_authorization_values(text, lower_text, spans);
    find_bearer_values(text, lower_text, spans);
    find_url_passwords(text, spans);
    find_user_flag_passwords(text, spans);
    find_flag_passwords(text, lower_text, spans);
    find_key_bodies(text, spans);
    find_secret_assignments(text, spans);
    // The earliest first, the longest of equals; spans that overlap become one.
    std::ranges::stable_sort(
        spans,
        [](const Span& left, const Span& right)
        {
            return left.begin != right.begin ? left.begin < right.begin : left.end > right.end;
        });
    std::vector<Span> kept;
    for (const Span& span : spans)
    {
        if (span.end <= span.begin)
        {
            continue;
        }
        if (kept.empty() || span.begin >= kept.back().end)
        {
            kept.push_back(span);
        }
        else
        {
            // Overlapping, and reaching further: what lies beyond the first is as secret as it.
            kept.back().end = std::max(kept.back().end, span.end);
        }
    }
    return kept;
}

} // namespace

Redaction redact_sensitive(std::string_view text)
{
    const std::vector<Span> spans = find_all(text);
    Redaction result;
    result.text.reserve(text.size());
    std::size_t copied = 0;
    for (const Span& span : spans)
    {
        result.text.append(text, copied, span.begin - copied);
        result.text.append(marker_of(span.kind));
        copied = span.end;
    }
    result.text.append(text, copied, std::string_view::npos);
    result.count = spans.size();
    return result;
}

std::size_t count_sensitive(std::string_view text)
{
    return find_all(text).size();
}

// ---- Commands that print secrets

namespace
{

// The words of one simple command, with quotes and expansions' marks taken off.
using Words = std::vector<std::string>;

std::vector<Words> segments_of(std::string_view command)
{
    std::vector<Words> segments(1);
    std::string word;
    const auto end_word = [&]()
    {
        if (!word.empty())
        {
            segments.back().push_back(std::move(word));
            word.clear();
        }
    };
    const auto end_segment = [&]()
    {
        end_word();
        if (!segments.back().empty())
        {
            segments.emplace_back();
        }
    };
    for (const char c : command)
    {
        if (c == ';' || c == '|' || c == '&' || c == '\n' || c == '(' || c == ')' || c == '`')
        {
            end_segment();
        }
        else if (is_space(c) || c == '<' || c == '>')
        {
            end_word();
        }
        else if (c != '"' && c != '\'' && c != '\\')
        {
            word += c;
        }
    }
    end_segment();
    std::erase_if(
        segments,
        [](const Words& words)
        {
            return words.empty();
        });
    return segments;
}

bool has_word(const Words& words, std::size_t from, std::string_view wanted)
{
    return std::ranges::find(
               words.begin() + static_cast<std::ptrdiff_t>(std::min(from, words.size())), words.end(), wanted) !=
           words.end();
}

std::string_view basename_of(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool ends_with_any(std::string_view text, std::initializer_list<std::string_view> suffixes)
{
    return std::ranges::any_of(
        suffixes,
        [text](std::string_view suffix)
        {
            return text.size() > suffix.size() && text.ends_with(suffix);
        });
}

// A word that names a file of keys, passwords or the like.
bool is_secret_path(std::string_view word)
{
    constexpr std::string_view kNames[]{
        ".env",
        ".netrc",
        "_netrc",
        ".pgpass",
        ".git-credentials",
        ".npmrc",
        ".pypirc",
        ".htpasswd",
        "htpasswd",
        "credentials",
        "credentials.json",
        "credentials.toml",
        "secrets.yml",
        "secrets.yaml",
        "secrets.json",
        "secrets.toml",
        "id_rsa",
        "id_dsa",
        "id_ecdsa",
        "id_ed25519",
        "shadow",
        "gshadow",
        "master.key",
        "terraform.tfstate",
        "wp-config.php",
        "secret_token.rb",
        ".vault-token",
        ".s3cfg",
        ".boto",
        ".my.cnf",
        ".authinfo",
        ".authinfo.gpg",
        ".dockercfg",
        "rclone.conf",
        "kubeconfig",
        "hosts.yml",
        "service-account.json",
        "terraform.tfstate.backup",
        ".terraformrc"};
    // A public key is not a secret.
    if (word.ends_with(".pub"))
    {
        return false;
    }
    const std::string_view base = basename_of(word);
    if (std::ranges::find(kNames, base) != std::end(kNames) || base.starts_with(".env.") ||
        ends_with_any(
            base, {".pem", ".key", ".pfx", ".p12", ".kdbx", ".keystore", ".jks", ".ppk", ".tfvars", ".tfstate"}))
    {
        return true;
    }
    // Whatever lies in these, and so `cat ~/.ssh/*` too. Only files known to hold no key are left out.
    for (const std::string_view directory :
         {".ssh/", ".aws/", ".gnupg", ".kube/", ".azure/", ".password-store", "/keyrings"})
    {
        if (word.find(directory) != std::string_view::npos)
        {
            const bool plain =
                (directory == ".ssh/" && (base == "known_hosts" || base == "config" || base == "authorized_keys")) ||
                (directory == ".aws/" && base == "config");
            return !plain;
        }
    }
    return word.find(".docker/config.json") != std::string_view::npos ||
           word.find(".config/gcloud") != std::string_view::npos ||
           word.find(".config/gh/") != std::string_view::npos ||
           word.find(".config/rclone") != std::string_view::npos ||
           word.find(".terraform.d/credentials") != std::string_view::npos ||
           (word.find("/proc/") != std::string_view::npos && base == "environ");
}

bool segment_prints_secrets(const Words& all);

// `echo $API_TOKEN` prints the secret the variable holds.
bool names_secret_variable(std::string_view word)
{
    for (std::size_t dollar = word.find('$'); dollar != std::string_view::npos; dollar = word.find('$', dollar + 1))
    {
        std::size_t at = dollar + 1;
        if (at < word.size() && word[at] == '{')
        {
            ++at;
        }
        const std::size_t end = run_end(word, at, is_word);
        Kind kind = Kind::Secret;
        if (end > at && secret_kind_of_name(word.substr(at, end - at), kind))
        {
            return true;
        }
    }
    return false;
}

// The words from `from` on, as a command of their own.
bool rest_prints_secrets(const Words& all, std::size_t from)
{
    // A shell, `ssh host`, `find -exec`: the command may begin at any of the first few words.
    constexpr std::size_t kMostStarts = 32;
    for (std::size_t start = from; start < all.size() && start < from + kMostStarts; ++start)
    {
        if (segment_prints_secrets(Words(all.begin() + static_cast<std::ptrdiff_t>(start), all.end())))
        {
            return true;
        }
    }
    return false;
}

bool segment_prints_secrets(const Words& all)
{
    // The program is the first word that is no wrapper, option or assignment.
    constexpr std::string_view kWrappers[]{"sudo",  "doas", "nohup",  "time",    "command", "exec",  "builtin", "nice",
                                           "xargs", "env",  "stdbuf", "timeout", "watch",   "!",     "{",       "}",
                                           "if",    "then", "else",   "elif",    "do",      "while", "until"};
    // Options of the wrappers that take a value with them.
    constexpr std::string_view kValueOptions[]{"-u", "-g", "-h", "-p", "-C", "-r", "-t",
                                               "-U", "-T", "-D", "-S", "-n", "-s", "-k"};
    std::size_t first = 0;
    std::string_view wrapper;
    while (first < all.size())
    {
        const std::string_view word = all[first];
        const std::string_view base = basename_of(word);
        if (std::ranges::find(kWrappers, base) != std::end(kWrappers))
        {
            wrapper = base;
            ++first;
        }
        else if (word.starts_with("-") && !wrapper.empty())
        {
            first += std::ranges::find(kValueOptions, word) != std::end(kValueOptions) && wrapper != "xargs" ? 2 : 1;
        }
        else if (word.find('=') != std::string_view::npos && word.front() != '-' && first + 1 < all.size())
        {
            ++first;
        }
        else if (
            !wrapper.empty() && (wrapper == "timeout" || wrapper == "watch") && !word.empty() &&
            std::isdigit(static_cast<unsigned char>(word.front())) != 0)
        {
            ++first;
        }
        else
        {
            break;
        }
    }
    if (first >= all.size())
    {
        // `env` and `sudo env` alone print the environment.
        return wrapper == "env";
    }
    const std::string_view program = basename_of(all[first]);
    const std::size_t arguments = all.size() - first - 1;
    const auto has = [&](std::string_view word)
    {
        return has_word(all, first + 1, word);
    };
    if (program == "printenv" || program == "history" || program == "pass" || program == "gopass")
    {
        return true;
    }
    if (program == "echo" || program == "printf" || program == "print")
    {
        return std::ranges::any_of(all, names_secret_variable);
    }
    if (program == "env" || program == "export" || program == "set" || program == "declare" || program == "typeset")
    {
        // On its own or listing, they print the environment; `export X=1` and `env cmd` do not.
        return arguments == 0 || (arguments == 1 && (has("-p") || has("-x") || has("-xp") || has("-px")));
    }
    if (program == "bash" || program == "sh" || program == "zsh" || program == "dash" || program == "ksh" ||
        program == "fish" || program == "eval" || program == "ssh" || program == "find" || program == "su" ||
        program == "script" || program == "busybox")
    {
        return rest_prints_secrets(all, first + 1);
    }
    if (program == "op")
    {
        return has("read") || has("item") || has("document") || has("inject");
    }
    if (program == "vault")
    {
        return has("read") || has("kv");
    }
    if (program == "aws")
    {
        return (has("configure") && has("get")) || has("get-secret-value") || has("get-parameter") ||
               has("get-parameters") || has("get-session-token") || has("assume-role") || has("create-access-key") ||
               has("get-login-password");
    }
    if (program == "gcloud")
    {
        return has("print-access-token") || has("print-identity-token") || (has("secrets") && has("access"));
    }
    if (program == "az")
    {
        return has("get-access-token") || (has("keyvault") && has("secret")) || has("list-keys");
    }
    if (program == "kubectl" || program == "oc" || program == "helm" || program == "docker" || program == "podman")
    {
        if (has("exec") && (has("env") || has("printenv")))
        {
            return true;
        }
        if (program == "docker" || program == "podman")
        {
            return has("inspect") || (has("compose") && has("config"));
        }
        return has("secret") || has("secrets") || (has("config") && has("--raw")) ||
               (program == "helm" && has("get") && has("values"));
    }
    if (program == "gpg" || program == "gpg2")
    {
        return has("--decrypt") || has("-d") || has("--export-secret-keys") || has("--export-secret-subkeys") ||
               has("--decrypt-files");
    }
    if (program == "sops" || program == "age")
    {
        return has("-d") || has("--decrypt") || has("decrypt");
    }
    if (program == "security")
    {
        return has("find-generic-password") || has("find-internet-password");
    }
    if (program == "secret-tool")
    {
        return has("lookup") || has("search");
    }
    if (program == "keyctl")
    {
        return has("print") || has("pipe") || has("read");
    }
    if (program == "gh")
    {
        return has("auth") && (has("token") || has("--show-token") || has("-t"));
    }
    if (program == "heroku")
    {
        return has("config") || has("config:get") || has("auth:token");
    }
    if (program == "doppler")
    {
        return has("secrets");
    }
    if (program == "terraform" || program == "tofu")
    {
        return has("output") || has("show") || has("state") || has("console");
    }
    if (program == "pulumi")
    {
        return has("config") || has("export") || (has("stack") && has("output"));
    }
    if (program == "npm" || program == "yarn" || program == "pnpm")
    {
        return has("token") || (has("config") && (has("get") || has("list") || has("ls")));
    }
    return false;
}

} // namespace

bool withholds_output(std::string_view command)
{
    for (const Words& segment : segments_of(command))
    {
        if (segment_prints_secrets(segment) || std::ranges::any_of(
                                                   segment,
                                                   [](const std::string& word)
                                                   {
                                                       return is_secret_path(word);
                                                   }))
        {
            return true;
        }
    }
    return false;
}

} // namespace ben::shell
