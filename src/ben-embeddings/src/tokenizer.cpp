#include "tokenizer.hpp"

#include <utf8proc.h>

#include <algorithm>
#include <format>
#include <optional>

#include <nlohmann/json.hpp>

namespace ben::embeddings
{

namespace
{

using json = nlohmann::json;

// Unicode's White_Space property.
bool is_whitespace(char32_t c)
{
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

// Control (Cc), format (Cf) and private-use (Co) characters, except tab, newline and
// carriage return, which count as whitespace. (Hugging Face's comment also names Cn, but
// its code does not test it, so unassigned characters are kept.)
bool is_control(char32_t c)
{
    if (c == '\t' || c == '\n' || c == '\r')
    {
        return false;
    }
    const utf8proc_category_t category = utf8proc_category(static_cast<utf8proc_int32_t>(c));
    return category == UTF8PROC_CATEGORY_CC || category == UTF8PROC_CATEGORY_CF || category == UTF8PROC_CATEGORY_CO;
}

// The CJK ideograph blocks that BERT splits into single characters.
bool is_chinese(char32_t c)
{
    return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x20000 && c <= 0x2A6DF) ||
           (c >= 0x2A700 && c <= 0x2B73F) || (c >= 0x2B740 && c <= 0x2B81F) || (c >= 0x2B920 && c <= 0x2CEAF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x2F800 && c <= 0x2FA1F);
}

// ASCII punctuation (which includes symbols such as $ and |), or any Unicode punctuation.
bool is_punctuation(char32_t c)
{
    if (c < 0x80)
    {
        return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
    }
    switch (utf8proc_category(static_cast<utf8proc_int32_t>(c)))
    {
        case UTF8PROC_CATEGORY_PC:
        case UTF8PROC_CATEGORY_PD:
        case UTF8PROC_CATEGORY_PS:
        case UTF8PROC_CATEGORY_PE:
        case UTF8PROC_CATEGORY_PI:
        case UTF8PROC_CATEGORY_PF:
        case UTF8PROC_CATEGORY_PO:
            return true;
        default:
            return false;
    }
}

bool is_nonspacing_mark(char32_t c)
{
    return utf8proc_category(static_cast<utf8proc_int32_t>(c)) == UTF8PROC_CATEGORY_MN;
}

void append_utf8(std::string& out, char32_t c)
{
    utf8proc_uint8_t bytes[4];
    const utf8proc_ssize_t size = utf8proc_encode_char(static_cast<utf8proc_int32_t>(c), bytes);
    out.append(reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(size));
}

std::string to_utf8(const std::u32string& text)
{
    std::string out;
    for (char32_t c : text)
    {
        append_utf8(out, c);
    }
    return out;
}

// `std::nullopt` if `text` is not valid UTF-8.
std::optional<std::u32string> decode_utf8(std::string_view text)
{
    std::u32string out;
    const auto* bytes = reinterpret_cast<const utf8proc_uint8_t*>(text.data());
    std::size_t offset = 0;
    while (offset < text.size())
    {
        utf8proc_int32_t c = 0;
        const utf8proc_ssize_t size =
            utf8proc_iterate(bytes + offset, static_cast<utf8proc_ssize_t>(text.size() - offset), &c);
        if (size <= 0)
        {
            return std::nullopt;
        }
        out.push_back(static_cast<char32_t>(c));
        offset += static_cast<std::size_t>(size);
    }
    return out;
}

// Canonical decomposition (NFD), with combining marks in canonical order.
std::u32string decompose(const std::u32string& text)
{
    const std::string utf8 = to_utf8(text);
    const auto* bytes = reinterpret_cast<const utf8proc_uint8_t*>(utf8.data());
    const auto length = static_cast<utf8proc_ssize_t>(utf8.size());
    // The first call measures, the second fills. The input is valid UTF-8 we encoded
    // ourselves, so neither call fails.
    const utf8proc_ssize_t count = utf8proc_decompose(bytes, length, nullptr, 0, UTF8PROC_DECOMPOSE);
    std::vector<utf8proc_int32_t> buffer(static_cast<std::size_t>(std::max<utf8proc_ssize_t>(count, 0)));
    utf8proc_decompose(bytes, length, buffer.data(), count, UTF8PROC_DECOMPOSE);
    return std::u32string(buffer.begin(), buffer.end());
}

// BertNormalizer with clean_text, handle_chinese_chars, strip_accents and lowercase.
std::u32string normalize(const std::u32string& text)
{
    std::u32string cleaned;
    for (char32_t c : text)
    {
        if (c == 0 || c == 0xFFFD || is_control(c))
        {
            continue;
        }
        if (is_whitespace(c))
        { // Includes tab, newline and carriage return.
            cleaned.push_back(U' ');
        }
        else if (is_chinese(c))
        {
            cleaned.append({U' ', c, U' '});
        }
        else
        {
            cleaned.push_back(c);
        }
    }
    std::u32string normalized;
    for (char32_t c : decompose(cleaned))
    {
        if (!is_nonspacing_mark(c))
        {
            normalized.push_back(static_cast<char32_t>(utf8proc_tolower(static_cast<utf8proc_int32_t>(c))));
        }
    }
    return normalized;
}

// The byte length of the last UTF-8 character in `text`, which is not empty.
std::size_t last_char_size(std::string_view text)
{
    std::size_t size = 1;
    while (size < text.size() && (static_cast<unsigned char>(text[text.size() - size]) & 0xC0) == 0x80)
    {
        ++size;
    }
    return size;
}

std::size_t char_count(std::string_view text)
{
    return static_cast<std::size_t>(std::ranges::count_if(text,
                                                          [](char byte)
                                                          {
                                                              return (static_cast<unsigned char>(byte) & 0xC0) != 0x80;
                                                          }));
}

EmbeddingError unsupported(std::string_view what)
{
    return EmbeddingError{.message =
                              std::format("tokenizer.json is not the supported BERT WordPiece tokenizer: {}", what)};
}

} // namespace

std::expected<Tokenizer, EmbeddingError> Tokenizer::from_json(std::string_view tokenizer_json,
                                                              std::string_view tokenizer_config_json)
{
    // `parse` with exceptions off returns a "discarded" value on malformed input.
    const json tokenizer = json::parse(tokenizer_json, nullptr, false);
    const json config = json::parse(tokenizer_config_json, nullptr, false);
    if (tokenizer.is_discarded() || !tokenizer.is_object())
    {
        return std::unexpected(EmbeddingError{"tokenizer.json is not valid JSON"});
    }
    if (config.is_discarded() || !config.is_object())
    {
        return std::unexpected(EmbeddingError{"tokenizer_config.json is not valid JSON"});
    }

    // Only the configuration implemented above is accepted.
    const json& normalizer = tokenizer.value("normalizer", json{});
    if (normalizer.value("type", "") != "BertNormalizer" || normalizer.value("clean_text", false) != true ||
        normalizer.value("handle_chinese_chars", false) != true || normalizer.value("lowercase", false) != true ||
        !normalizer.contains("strip_accents") ||
        !(normalizer["strip_accents"].is_null() || normalizer["strip_accents"] == true))
    {
        return std::unexpected(unsupported("normalizer"));
    }
    if (tokenizer.value("pre_tokenizer", json{}).value("type", "") != "BertPreTokenizer")
    {
        return std::unexpected(unsupported("pre_tokenizer"));
    }
    const json& model = tokenizer.value("model", json{});
    if (model.value("type", "") != "WordPiece" || !model.contains("vocab") || !model["vocab"].is_object())
    {
        return std::unexpected(unsupported("model"));
    }

    Tokenizer result;
    for (const auto& [token, id] : model["vocab"].items())
    {
        if (!id.is_number_integer())
        {
            return std::unexpected(unsupported("vocabulary"));
        }
        result.vocabulary_.emplace(token, id.get<std::int64_t>());
    }
    result.continuing_subword_prefix_ = model.value("continuing_subword_prefix", "##");
    result.max_input_chars_per_word_ = model.value("max_input_chars_per_word", std::size_t{100});

    const auto id_of = [&](const std::string& token) -> std::optional<std::int64_t>
    {
        const auto found = result.vocabulary_.find(token);
        if (found == result.vocabulary_.end())
        {
            return std::nullopt;
        }
        return found->second;
    };
    const auto unknown = id_of(model.value("unk_token", "[UNK]"));
    const auto classifier = id_of("[CLS]");
    const auto separator = id_of("[SEP]");
    if (!unknown || !classifier || !separator)
    {
        return std::unexpected(unsupported("missing [UNK], [CLS] or [SEP]"));
    }
    result.unknown_id_ = *unknown;
    result.classifier_id_ = *classifier;
    result.separator_id_ = *separator;

    for (const json& added : tokenizer.value("added_tokens", json::array()))
    {
        if (added.value("special", false))
        {
            result.special_tokens_.emplace_back(added.value("content", ""), added.value("id", std::int64_t{0}));
        }
    }
    std::ranges::sort(result.special_tokens_,
                      [](const auto& a, const auto& b)
                      {
                          return a.first.size() > b.first.size();
                      });

    // At most 512 ids, or fewer if the model says so.
    const json& model_max_length = config.value("model_max_length", json{});
    if (!model_max_length.is_number())
    {
        return std::unexpected(EmbeddingError{"tokenizer_config.json is missing a numeric `model_max_length` field"});
    }
    // Some models give a huge number here (1e30), so clamp before converting.
    const double model_limit = model_max_length.get<double>();
    result.max_length_ = model_limit >= 512.0 ? 512 : static_cast<std::size_t>(std::max(model_limit, 0.0));
    if (result.max_length_ < 2)
    {
        return std::unexpected(EmbeddingError{"model_max_length leaves no room for [CLS] and [SEP]"});
    }
    return result;
}

std::expected<std::vector<std::int64_t>, EmbeddingError> Tokenizer::encode(std::string_view text) const
{
    std::vector<std::int64_t> content;
    // Special tokens written in the text are matched first, leftmost and longest, on the
    // text as given. The ordinary text between them is decoded and tokenized.
    std::size_t ordinary_start = 0;
    std::size_t position = 0;
    const auto flush_ordinary = [&](std::size_t end) -> bool
    {
        std::optional<std::u32string> decoded = decode_utf8(text.substr(ordinary_start, end - ordinary_start));
        if (!decoded)
        {
            return false;
        }
        encode_ordinary(*decoded, content);
        return true;
    };
    while (position < text.size())
    {
        const auto special =
            std::ranges::find_if(special_tokens_,
                                 [&](const auto& token)
                                 {
                                     return !token.first.empty() && text.substr(position).starts_with(token.first);
                                 });
        if (special == special_tokens_.end())
        {
            ++position;
            continue;
        }
        if (!flush_ordinary(position))
        {
            return std::unexpected(EmbeddingError{"the text is not valid UTF-8"});
        }
        content.push_back(special->second);
        position += special->first.size();
        ordinary_start = position;
    }
    if (!flush_ordinary(text.size()))
    {
        return std::unexpected(EmbeddingError{"the text is not valid UTF-8"});
    }

    // Truncate on the right, leaving room for [CLS] and [SEP].
    if (content.size() > max_length_ - 2)
    {
        content.resize(max_length_ - 2);
    }
    std::vector<std::int64_t> ids;
    ids.reserve(content.size() + 2);
    ids.push_back(classifier_id_);
    ids.insert(ids.end(), content.begin(), content.end());
    ids.push_back(separator_id_);
    return ids;
}

void Tokenizer::encode_ordinary(const std::u32string& text, std::vector<std::int64_t>& ids) const
{
    // Split on whitespace, which is dropped, and around punctuation, which is kept as a
    // word of its own.
    std::string word;
    for (char32_t c : normalize(text))
    {
        if (is_whitespace(c) || is_punctuation(c))
        {
            if (!word.empty())
            {
                encode_word(word, ids);
                word.clear();
            }
            if (!is_whitespace(c))
            {
                std::string punctuation;
                append_utf8(punctuation, c);
                encode_word(punctuation, ids);
            }
        }
        else
        {
            append_utf8(word, c);
        }
    }
    if (!word.empty())
    {
        encode_word(word, ids);
    }
}

void Tokenizer::encode_word(std::string_view word, std::vector<std::int64_t>& ids) const
{
    if (char_count(word) > max_input_chars_per_word_)
    {
        ids.push_back(unknown_id_);
        return;
    }
    // Greedy longest match from the start; every piece after the first carries the prefix.
    std::vector<std::int64_t> pieces;
    std::size_t start = 0;
    while (start < word.size())
    {
        std::size_t end = word.size();
        bool found = false;
        while (start < end)
        {
            std::string piece(word.substr(start, end - start));
            if (start > 0)
            {
                piece.insert(0, continuing_subword_prefix_);
            }
            if (const auto match = vocabulary_.find(piece); match != vocabulary_.end())
            {
                pieces.push_back(match->second);
                found = true;
                break;
            }
            end -= last_char_size(word.substr(start, end - start));
        }
        if (!found)
        {
            // A word that cannot be split completely is unknown as a whole.
            ids.push_back(unknown_id_);
            return;
        }
        start = end;
    }
    ids.insert(ids.end(), pieces.begin(), pieces.end());
}

} // namespace ben::embeddings
