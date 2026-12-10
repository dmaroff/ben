// These need the bundled runtime and model, named by two environment variables; without
// them they are skipped:
//   BEN_ORT_LIBRARY          the ONNX Runtime library, libonnxruntime.so.1.31.0
//   BEN_EMBEDDING_MODEL_DIR  the all-MiniLM-L6-v2-quantized folder
//
// tests/data/reference.json holds reference token ids and vectors for the model, made with
// Hugging Face `tokenizers` and fastembed, for comparison.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "ben/embeddings/embedder.hpp"
#include "tokenizer.hpp"

namespace
{

using namespace ben::embeddings;
using json = nlohmann::json;

std::optional<std::filesystem::path> environment_path(const char* name)
{
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0')
    {
        return std::nullopt;
    }
    return std::filesystem::path(value);
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

json reference_data()
{
    return json::parse(read_file(BEN_EMBEDDINGS_TEST_DATA));
}

float cosine_similarity(std::span<const float> a, std::span<const float> b)
{
    float dot = 0.0F;
    float norm_a = 0.0F;
    float norm_b = 0.0F;
    for (std::size_t index = 0; index < a.size(); ++index)
    {
        dot += a[index] * b[index];
        norm_a += a[index] * a[index];
        norm_b += b[index] * b[index];
    }
    return dot / (std::sqrt(norm_a) * std::sqrt(norm_b));
}

class TokenizerTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto model_dir = environment_path("BEN_EMBEDDING_MODEL_DIR");
        if (!model_dir)
        {
            GTEST_SKIP() << "needs BEN_EMBEDDING_MODEL_DIR";
        }
        auto loaded = Tokenizer::from_json(read_file(*model_dir / "tokenizer.json"),
                                           read_file(*model_dir / "tokenizer_config.json"));
        ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
        tokenizer_.emplace(std::move(*loaded));
    }

    std::optional<Tokenizer> tokenizer_;
};

TEST_F(TokenizerTest, MatchesTheReferenceTokenizer)
{
    for (const json& reference : reference_data()["tokens"])
    {
        const std::string text = reference["text"];
        const auto ids = tokenizer_->encode(text);
        ASSERT_TRUE(ids.has_value()) << ids.error().message;
        EXPECT_EQ(*ids, reference["ids"].get<std::vector<std::int64_t>>()) << "text: " << text;
    }
}

TEST_F(TokenizerTest, RejectsInvalidUtf8)
{
    EXPECT_FALSE(tokenizer_->encode("bad \xC3\x28 byte").has_value());
    EXPECT_FALSE(tokenizer_->encode("cut off \xE2\x82").has_value());
}

// Unicode versions. Hugging Face's reference tokenizer classifies characters with Unicode
// 8.0 tables; utf8proc's are Unicode 16.0. Over
// every code point, written between two letters ("a<c>a"), the two disagree on 618 of
// 1,112,064 (see tokenizer.hpp). Ids used below: 101 [CLS], 102 [SEP], 100 [UNK],
// 1037 "a", 9779 "aa".
struct UnicodeCase
{
    const char* text;
    const char* character;
    std::vector<std::int64_t> reference_ids;
    std::vector<std::int64_t> ids;
};

// Characters added after Unicode 8.0 that both tokenizers still treat alike.
TEST_F(TokenizerTest, AgreesWithTheReferenceOnNewerCharactersOutsideTheChangedCategories)
{
    const std::vector<UnicodeCase> cases = {
        {"a\U0001F6F8a", "U+1F6F8 flying saucer, So, Unicode 10", {101, 100, 102}, {}},
        {"a\U0001F9FFa", "U+1F9FF nazar amulet, So, Unicode 11", {101, 100, 102}, {}},
        {"a\U0001FAE8a", "U+1FAE8 shaking face, So, Unicode 15", {101, 100, 102}, {}},
        {"a\u20C0a", "U+20C0 som sign, Sc, Unicode 14", {101, 100, 102}, {}},
        {"a\U00031350a", "U+31350 CJK Extension H, Lo, Unicode 15", {101, 100, 102}, {}},
        {"a\U0002B739a", "U+2B739 CJK Extension C, Lo, BERT's CJK range", {101, 1037, 100, 1037, 102}, {}},
        {"a\u2E3Ba", "U+2E3B three-em dash, Pd, Unicode 8", {101, 1037, 100, 1037, 102}, {}},
        {"a\u1AB0a", "U+1AB0 combining doubled circumflex, Mn, Unicode 7", {101, 9779, 102}, {}},
    };
    for (const UnicodeCase& unicode_case : cases)
    {
        EXPECT_EQ(tokenizer_->encode(unicode_case.text).value(), unicode_case.reference_ids) << unicode_case.character;
    }
}

// Characters added or reclassified after Unicode 8.0, one per kind: the tokenizer follows
// current Unicode (utf8proc). Each case also records what the reference tokenizer gives,
// for comparison only; the known differences are documented in tokenizer.hpp.
TEST_F(TokenizerTest, FollowsCurrentUnicodeWhereItChangedAfterVersion8)
{
    const std::vector<UnicodeCase> cases = {
        // A nonspacing mark (Mn) added later: stripped with the accents here; the reference
        // keeps it, so the word is unknown.
        {"a\U0001E944a", "U+1E944 Adlam alif lengthener, Mn, Unicode 9", {101, 100, 102}, {101, 9779, 102}},
        {"a\u0897a", "U+0897 Arabic pepet, Mn, Unicode 14", {101, 100, 102}, {101, 9779, 102}},
        // A format character (Cf) added later: removed here; the reference keeps it.
        {"a\u0890a", "U+0890 Arabic pound mark above, Cf, Unicode 14", {101, 100, 102}, {101, 9779, 102}},
        {"a\U000110CDa", "U+110CD Kaithi number sign above, Cf, Unicode 11", {101, 100, 102}, {101, 9779, 102}},
        // Punctuation (Pd, Ps, Pe) added later: split off here; the reference leaves one word.
        {"a\u2E5Da", "U+2E5D oblique hyphen, Pd, Unicode 14", {101, 100, 102}, {101, 1037, 100, 1037, 102}},
        {"a\u2E55a",
         "U+2E55 left square bracket with stroke, Ps, Unicode 14",
         {101, 100, 102},
         {101, 1037, 100, 1037, 102}},
        // Characters whose category changed: Mn to Mc, Po to So, Po to Mn.
        {"a\u1734a", "U+1734 Hanunoo sign pamudpod, now Mc", {101, 9779, 102}, {101, 100, 102}},
        {"a\u166Da", "U+166D Canadian syllabics chi sign, now So", {101, 1037, 100, 1037, 102}, {101, 100, 102}},
        {"a\U000111C9a", "U+111C9 Sharada sandhi mark, now Mn", {101, 1037, 100, 1037, 102}, {101, 9779, 102}},
    };
    for (const UnicodeCase& unicode_case : cases)
    {
        const std::vector<std::int64_t> ids = tokenizer_->encode(unicode_case.text).value();
        EXPECT_EQ(ids, unicode_case.ids) << unicode_case.character;
    }
}

TEST(Tokenizer, RefusesAnotherTokenizerConfiguration)
{
    const json tokenizer = {
        {"normalizer", {{"type", "NFC"}}},
        {"pre_tokenizer", {{"type", "BertPreTokenizer"}}},
        {"model", {{"type", "WordPiece"}, {"vocab", {{"[UNK]", 0}}}}},
    };
    const auto loaded = Tokenizer::from_json(tokenizer.dump(), R"({"model_max_length": 512})");

    ASSERT_FALSE(loaded.has_value());
    EXPECT_NE(loaded.error().message.find("normalizer"), std::string::npos);
}

class EmbedderTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        library_ = environment_path("BEN_ORT_LIBRARY");
        model_dir_ = environment_path("BEN_EMBEDDING_MODEL_DIR");
        if (!library_ || !model_dir_)
        {
            GTEST_SKIP() << "needs BEN_ORT_LIBRARY and BEN_EMBEDDING_MODEL_DIR";
        }
    }

    Embedder load_embedder() const
    {
        return Embedder::load(*library_, *model_dir_).value();
    }

    std::optional<std::filesystem::path> library_;
    std::optional<std::filesystem::path> model_dir_;
};

TEST_F(EmbedderTest, EmbedsTextWithExpectedDimensions)
{
    Embedder embedder = load_embedder();

    const std::vector<float> vector = embedder.embed("list files sorted by date").value();

    EXPECT_EQ(vector.size(), kDimensions);
}

TEST_F(EmbedderTest, RelatedTextIsCloserThanUnrelatedText)
{
    Embedder embedder = load_embedder();
    const std::vector<float> sort = embedder.embed("sort files by modification time").value();
    const std::vector<float> order = embedder.embed("order files by date").value();
    const std::vector<float> unrelated = embedder.embed("play music in the background").value();

    EXPECT_GT(cosine_similarity(sort, order), cosine_similarity(sort, unrelated));
}

TEST_F(EmbedderTest, MatchesTheReferenceEmbeddings)
{
    Embedder embedder = load_embedder();
    for (const json& reference : reference_data()["embeddings"])
    {
        const std::string text = reference["text"];
        const auto expected = reference["vector"].get<std::vector<float>>();

        const std::vector<float> actual = embedder.embed(text).value();

        ASSERT_EQ(actual.size(), expected.size());
        float largest_difference = 0.0F;
        for (std::size_t index = 0; index < actual.size(); ++index)
        {
            largest_difference = std::max(largest_difference, std::abs(actual[index] - expected[index]));
        }
        // Only floating-point rounding may differ.
        EXPECT_LT(largest_difference, 1e-4F) << "text: " << text.substr(0, 40);
        EXPECT_GT(cosine_similarity(actual, expected), 0.99999F) << "text: " << text.substr(0, 40);
    }
}

TEST_F(EmbedderTest, LoadsAgainAfterTheFirstEmbedderIsDestroyed)
{
    std::vector<float> first;
    {
        Embedder embedder = load_embedder();
        first = embedder.embed("list files sorted by date").value();
    } // Every ONNX Runtime object is released here, then the library is closed.

    Embedder again = load_embedder();
    EXPECT_EQ(again.embed("list files sorted by date").value(), first);
}

TEST_F(EmbedderTest, AMovedFromEmbedderRefusesToEmbed)
{
    Embedder original = load_embedder();
    Embedder moved = std::move(original);

    EXPECT_TRUE(moved.embed("still works").has_value());
    // A moved-from object must not be used; if it is, it fails instead of crashing.
    EXPECT_FALSE(original.embed("moved away").has_value()); // NOLINT(bugprone-use-after-move)
}

TEST_F(EmbedderTest, ReportsAMissingRuntimeOrModel)
{
    const auto no_runtime = Embedder::load("/nonexistent/libonnxruntime.so", *model_dir_);
    ASSERT_FALSE(no_runtime.has_value());
    EXPECT_NE(no_runtime.error().message.find("cannot load the ONNX Runtime library"), std::string::npos);

    const auto no_model = Embedder::load(*library_, "/nonexistent/model");
    ASSERT_FALSE(no_model.has_value());
    EXPECT_NE(no_model.error().message.find("cannot read"), std::string::npos);
}

// config.json and special_tokens_map.json must exist and be valid JSON, though
// embedding does not use them. Each case builds a model folder of links to the real files,
// with one file missing or replaced.
TEST_F(EmbedderTest, RequiresConfigAndSpecialTokensMap)
{
    const std::vector<std::string> model_files = {"model_quantized.onnx", "tokenizer.json", "config.json",
                                                  "special_tokens_map.json", "tokenizer_config.json"};
    const std::filesystem::path folder = std::filesystem::path(::testing::TempDir()) / "ben-embeddings-model";

    for (const std::string& required : {std::string("config.json"), std::string("special_tokens_map.json")})
    {
        for (const bool missing : {true, false})
        {
            std::filesystem::remove_all(folder);
            std::filesystem::create_directories(folder);
            for (const std::string& file : model_files)
            {
                if (file != required)
                {
                    std::filesystem::create_symlink(*model_dir_ / file, folder / file);
                }
            }
            if (!missing)
            {
                std::ofstream(folder / required) << "{ not json";
            }

            const auto loaded = Embedder::load(*library_, folder);

            ASSERT_FALSE(loaded.has_value()) << required << (missing ? " missing" : " invalid");
            const std::string expected = missing ? "cannot read" : "is not valid JSON";
            EXPECT_NE(loaded.error().message.find(expected), std::string::npos) << loaded.error().message;
            EXPECT_NE(loaded.error().message.find(required), std::string::npos) << loaded.error().message;
        }
    }

    // With all five files present, the same folder loads.
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    for (const std::string& file : model_files)
    {
        std::filesystem::create_symlink(*model_dir_ / file, folder / file);
    }
    EXPECT_TRUE(Embedder::load(*library_, folder).has_value());
    std::filesystem::remove_all(folder);
}

} // namespace
