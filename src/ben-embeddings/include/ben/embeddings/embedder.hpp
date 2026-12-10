// Local text embeddings.
//
// Turns text into a 384-dimension vector with the all-MiniLM-L6-v2 (quantized) model,
// running on the ONNX Runtime library bundled with Ben. Nothing is downloaded, and
// nothing leaves the machine: embeddings of captured output are derived from sensitive
// data, and stay local like the history.
//
// The pipeline is the model's standard one, as fastembed runs it: BERT WordPiece tokens, at most 512, the
// model's `last_hidden_state` averaged over the tokens, then scaled to unit length.

#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ben::embeddings
{

// Stored with each embedding, so vectors from different models are never compared.
inline constexpr std::string_view kModelId = "all-MiniLM-L6-v2-quantized";
inline constexpr std::size_t kDimensions = 384;

// Why loading or embedding failed.
struct EmbeddingError
{
    std::string message;
};

// The loaded runtime, model and tokenizer. Move-only.
class Embedder
{
public:
    // Loads the ONNX Runtime from `runtime_library` and the model files from `model_dir`.
    // Nothing is downloaded.
    [[nodiscard]] static std::expected<Embedder, EmbeddingError> load(const std::filesystem::path& runtime_library,
                                                                      const std::filesystem::path& model_dir);

    Embedder(Embedder&&) noexcept;
    Embedder& operator=(Embedder&&) noexcept;
    ~Embedder();

    // The vector for `text`, which must be valid UTF-8.
    [[nodiscard]] std::expected<std::vector<float>, EmbeddingError> embed(std::string_view text);

private:
    // Everything that comes from ONNX Runtime, and the library itself. Defined in
    // embedder.cpp, so users of this header do not see the ONNX Runtime headers, and so a
    // move only moves one pointer.
    struct Runtime;

    explicit Embedder(std::unique_ptr<Runtime> runtime);

    std::unique_ptr<Runtime> runtime_;
};

} // namespace ben::embeddings
