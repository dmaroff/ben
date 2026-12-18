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
};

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
            if (end - tail >= shape.minimum)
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

bool is_redaction_marker(std::string_view text, std::size_t at)
{
    return starts_with_at(text, at, "[redacted");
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
        cursor = run_end(text, cursor + 1, [](char c) { return is_blank(c) || c == '"' || c == '\''; });
        const std::size_t word_end = run_end(text, cursor, [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
        const std::string_view word = lower_text.substr(cursor, word_end - cursor);
        std::size_t start = cursor;
        std::size_t minimum = 8;
        if (std::ranges::find(kSchemes, word) != std::end(kSchemes) && word_end < text.size() && is_blank(text[word_end]))
        {
            start = run_end(text, word_end, is_blank);
            minimum = 6;
        }
        const std::size_t end = run_end(text, start, is_credential_char);
        if (end - start >= minimum && !is_redaction_marker(text, start))
        {
            spans.push_back({.begin = start, .end = end, .kind = Kind::Token});
        }
    }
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
        while (end < text.size() && end - start < kLongestUserInfo &&
               !is_space(text[end]) && std::string_view("/?#\"'<>").find(text[end]) == std::string_view::npos)
        {
            ++end;
        }
        const std::string_view run = text.substr(start, end - start);
        const std::size_t sign = run.rfind('@');
        const std::size_t colon = run.find(':');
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
    return !text.empty() && std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; });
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
            if (start >= text.size() || (!is_blank(text[start]) && !(flag != "-u" && text[start] == '=')))
            {
                break;
            }
            start = run_end(text, start, [](char c) { return is_blank(c) || c == '='; });
            if (start < text.size() && (text[start] == '"' || text[start] == '\''))
            {
                ++start;
            }
            const std::size_t end = run_end(text, start, [](char c) { return !is_space(c) && c != '"' && c != '\''; });
            const std::string_view value = text.substr(start, end - start);
            const std::size_t colon = value.find(':');
            if (colon != std::string_view::npos && colon + 1 < value.size())
            {
                const std::string_view password = value.substr(colon + 1);
                if (!all_digits(password) && password.front() != '$' && !is_redaction_marker(text, start + colon + 1))
                {
                    spans.push_back({.begin = start + colon + 1, .end = end, .kind = Kind::Password});
                }
            }
            break;
        }
    }
}

// ---- Assignments whose name says secret

struct NameKeyword
{
    std::string_view keyword;
    Kind kind;
};

constexpr NameKeyword kNameKeywords[]{
    {"password", Kind::Password},    {"passwd", Kind::Password},         {"passphrase", Kind::Password},
    {"secret", Kind::Secret},        {"credential", Kind::Secret},       {"private_key", Kind::Secret},
    {"signing_key", Kind::Secret},   {"master_key", Kind::Secret},       {"encryption_key", Kind::Secret},
    {"token", Kind::Token},          {"api_key", Kind::Token},           {"apikey", Kind::Token},
    {"access_key", Kind::Token},     {"auth_key", Kind::Token},
};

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
    for (const NameKeyword& entry : kNameKeywords)
    {
        for (std::size_t at = normal.find(entry.keyword); at != std::string::npos; at = normal.find(entry.keyword, at + 1))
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
    if (value.empty() || value.front() == '$' || value.front() == '%' || is_redaction_marker(value, 0))
    {
        return true;
    }
    if (value.front() == '<' && value.back() == '>')
    {
        return true;
    }
    if (std::ranges::all_of(value, [](char c) { return c == '*' || c == 'x' || c == 'X' || c == '.' || c == '-'; }))
    {
        return true;
    }
    const std::string word = lowered(value);
    constexpr std::string_view kWords[]{"null", "none", "nil", "true", "false", "undefined", "(null)", "required", "string", "yes", "no"};
    return std::ranges::find(kWords, word) != std::end(kWords);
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
        else if (name.starts_with("--") && cursor > after_name && cursor < text.size() && text[cursor] != '-' &&
                 text[cursor] != '\n')
        {
            // `--password value`.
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
        std::size_t begin = cursor;
        std::size_t end = cursor;
        bool quoted = false;
        if (text[cursor] == '"' || text[cursor] == '\'' || text[cursor] == '`')
        {
            const char quote = text[cursor];
            begin = cursor + 1;
            end = begin;
            while (end < text.size() && text[end] != quote && text[end] != '\n')
            {
                ++end;
            }
            quoted = true;
        }
        else
        {
            end = run_end(text, cursor, [](char c) { return !is_space(c) && c != '&'; });
            while (end > begin && std::string_view(",;)]}\"'").find(text[end - 1]) != std::string_view::npos)
            {
                --end;
            }
        }
        const std::string_view value = text.substr(begin, end - begin);
        if (is_harmless_value(value) || (separator == ':' && !quoted && !looks_like_secret(value)))
        {
            continue;
        }
        spans.push_back({.begin = begin, .end = end, .kind = kind});
        at = std::max(at, end);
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
    find_secret_assignments(text, spans);
    // The earliest first, the longest of equals, and nothing that overlaps what was kept.
    std::ranges::stable_sort(
        spans,
        [](const Span& left, const Span& right)
        {
            return left.begin != right.begin ? left.begin < right.begin : left.end > right.end;
        });
    std::vector<Span> kept;
    for (const Span& span : spans)
    {
        if (span.end > span.begin && (kept.empty() || span.begin >= kept.back().end))
        {
            kept.push_back(span);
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
    std::erase_if(segments, [](const Words& words) { return words.empty(); });
    return segments;
}

bool has_word(const Words& words, std::size_t from, std::string_view wanted)
{
    return std::ranges::find(words.begin() + static_cast<std::ptrdiff_t>(std::min(from, words.size())), words.end(), wanted) != words.end();
}

std::string_view basename_of(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool ends_with_any(std::string_view text, std::initializer_list<std::string_view> suffixes)
{
    return std::ranges::any_of(suffixes, [text](std::string_view suffix) { return text.size() > suffix.size() && text.ends_with(suffix); });
}

// A word that names a file of keys, passwords or the like.
bool is_secret_path(std::string_view word)
{
    constexpr std::string_view kNames[]{
        ".env",         ".netrc",        "_netrc",           ".pgpass",         ".git-credentials", ".npmrc",
        ".pypirc",      ".htpasswd",     "credentials",      "credentials.json", "secrets.yml",      "secrets.yaml",
        "secrets.json", "secrets.toml",  "id_rsa",           "id_dsa",          "id_ecdsa",         "id_ed25519",
        "shadow",       "gshadow",       "master.key",       "terraform.tfstate", "wp-config.php",   "secret_token.rb"};
    // A public key is not a secret.
    if (word.ends_with(".pub"))
    {
        return false;
    }
    const std::string_view base = basename_of(word);
    if (std::ranges::find(kNames, base) != std::end(kNames) || base.starts_with(".env.") ||
        ends_with_any(base, {".pem", ".key", ".pfx", ".p12", ".kdbx", ".keystore", ".jks", ".ppk", ".tfvars"}))
    {
        return true;
    }
    return word.find(".aws/credentials") != std::string_view::npos || word.find(".docker/config.json") != std::string_view::npos ||
           word.find(".kube/config") != std::string_view::npos || word.find(".gnupg") != std::string_view::npos ||
           word.find(".config/gcloud") != std::string_view::npos || word.find(".ssh/id_") != std::string_view::npos ||
           (word.find("/proc/") != std::string_view::npos && base == "environ");
}

bool segment_prints_secrets(const Words& all)
{
    // The program is the first word that is not a wrapper or an assignment.
    std::size_t first = 0;
    constexpr std::string_view kWrappers[]{"sudo", "doas", "nohup", "time", "command", "exec", "builtin", "nice", "xargs"};
    while (first < all.size() && (std::ranges::find(kWrappers, all[first]) != std::end(kWrappers) ||
                                  (all[first].find('=') != std::string::npos && all[first].front() != '-' && first + 1 < all.size()) ||
                                  all[first].starts_with("-")))
    {
        ++first;
    }
    if (first >= all.size())
    {
        return false;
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
    if (program == "env" || program == "export" || program == "set" || program == "declare" || program == "typeset")
    {
        // On its own or listing, they print the environment; `export X=1` and `env cmd` do not.
        const bool listing = arguments == 0 || (arguments == 1 && (has("-p") || has("-x") || has("-xp") || has("-px")));
        return listing;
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
        return (has("configure") && has("get")) || has("get-secret-value") || has("get-parameter") || has("get-parameters") ||
               has("get-session-token") || has("assume-role") || has("create-access-key") || has("get-login-password");
    }
    if (program == "gcloud")
    {
        return has("print-access-token") || has("print-identity-token") || (has("secrets") && has("access"));
    }
    if (program == "az")
    {
        return has("get-access-token") || (has("keyvault") && has("secret")) || has("list-keys");
    }
    if (program == "kubectl" || program == "oc" || program == "helm")
    {
        return has("secret") || has("secrets") || (has("config") && has("--raw")) || (program == "helm" && has("get") && has("values"));
    }
    if (program == "gpg" || program == "gpg2")
    {
        return has("--decrypt") || has("-d") || has("--export-secret-keys") || has("--export-secret-subkeys") || has("--decrypt-files");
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
    return false;
}

} // namespace

bool withholds_output(std::string_view command)
{
    for (const Words& segment : segments_of(command))
    {
        if (segment_prints_secrets(segment) || std::ranges::any_of(segment, [](const std::string& word) { return is_secret_path(word); }))
        {
            return true;
        }
    }
    return false;
}

} // namespace ben::shell
