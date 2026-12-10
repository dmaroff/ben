// The BERT WordPiece tokenizer the model was trained with, as Hugging Face `tokenizers`
// defines it. Private to ben-embeddings.
//
// It implements exactly the configuration in the model's tokenizer.json, and refuses any
// other, so a different model cannot be tokenized wrongly without notice:
// 1. Special tokens written in the text, such as "[CLS]", are matched first, unchanged.
// 2. BertNormalizer: drop control characters, turn whitespace into spaces, put spaces
//    around CJK ideographs, strip accents (NFD, then drop nonspacing marks), lowercase.
// 3. BertPreTokenizer: split on whitespace, and split off each punctuation character.
// 4. WordPiece: longest vocabulary match first, continuations prefixed with "##"; a word
//    that cannot be split, or is over 100 characters, becomes "[UNK]".
// 5. "[CLS]" ... "[SEP]" around the tokens, truncated to at most `max_length` ids.
//
// Unicode versions. Character categories come from utf8proc 2.10 (Unicode 16.0). Hugging
// Face's reference tokenizer classifies control and format characters, punctuation and
// nonspacing marks with Unicode 8.0 tables. Whitespace, NFD and lowercasing agree. Tested over every code point written
// between two letters ("a<c>a"), 618 of 1,112,064 tokenize differently, all of them characters added or reclassified
// after Unicode 8.0:
// - 455 nonspacing marks (Mn): stripped here with the accents; kept by the reference.
// - 140 punctuation characters (Po, Ps, Pe, Pd): split off here; part of the word in the
//   reference.
// - 20 format characters (Cf): removed here; kept by the reference.
// - 3 reclassified: U+1734 and U+1171E (Mn to Mc), kept here, stripped by the reference;
//   U+166D (Po to So), not split here, split by the reference; U+111C9 (Po to Mn) counts in
//   the 455.
// In each case one tokenizer gives [UNK] or a split where the other does not. These
// characters are rare in shell text, and embeddings are only compared with others made by
// the same tokenizer (the database lives only as long as the process). The tests pin one
// example of each kind (TokenizerTest.FollowsCurrentUnicodeWhereItChangedAfterVersion8).

#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "ben/embeddings/embedder.hpp"

namespace ben::embeddings
{

class Tokenizer
{
public:
    // From the contents of tokenizer.json and tokenizer_config.json.
    [[nodiscard]] static std::expected<Tokenizer, EmbeddingError> from_json(std::string_view tokenizer_json,
                                                                            std::string_view tokenizer_config_json);

    // The token ids for `text`, starting with [CLS] and ending with [SEP].
    [[nodiscard]] std::expected<std::vector<std::int64_t>, EmbeddingError> encode(std::string_view text) const;

private:
    Tokenizer() = default;

    // Appends the WordPiece ids of one pre-tokenized word.
    void encode_word(std::string_view word, std::vector<std::int64_t>& ids) const;
    // Appends the ids of text that holds no special token.
    void encode_ordinary(const std::u32string& text, std::vector<std::int64_t>& ids) const;

    std::unordered_map<std::string, std::int64_t> vocabulary_;
    // Special tokens matched in the raw text, longest first: (content, id).
    std::vector<std::pair<std::string, std::int64_t>> special_tokens_;
    std::string continuing_subword_prefix_;
    std::size_t max_input_chars_per_word_ = 0;
    std::size_t max_length_ = 0;
    std::int64_t unknown_id_ = 0;
    std::int64_t classifier_id_ = 0;
    std::int64_t separator_id_ = 0;
};

} // namespace ben::embeddings
