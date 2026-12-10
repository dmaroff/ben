#include "ben/embeddings/embedder.hpp"

// The C API only: its function table comes from the loaded library, so nothing here
// depends on a process-wide ONNX Runtime pointer, as the C++ wrapper's manual-init mode
// would.
#include <onnxruntime_c_api.h>

#include <nlohmann/json.hpp>

#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>
#include <utility>

#include "tokenizer.hpp"

namespace ben::embeddings
{

namespace
{

// Closes the runtime library.
struct LibraryCloser
{
    void operator()(void* handle) const noexcept
    {
        dlclose(handle);
    }
};
using LibraryHandle = std::unique_ptr<void, LibraryCloser>;

// Releases an ONNX Runtime object through the function table of the runtime that made it.
struct OrtRelease
{
    const OrtApi* api = nullptr;

    void operator()(OrtEnv* object) const noexcept
    {
        api->ReleaseEnv(object);
    }
    void operator()(OrtSessionOptions* object) const noexcept
    {
        api->ReleaseSessionOptions(object);
    }
    void operator()(OrtSession* object) const noexcept
    {
        api->ReleaseSession(object);
    }
    void operator()(OrtMemoryInfo* object) const noexcept
    {
        api->ReleaseMemoryInfo(object);
    }
    void operator()(OrtValue* object) const noexcept
    {
        api->ReleaseValue(object);
    }
    void operator()(OrtStatus* object) const noexcept
    {
        api->ReleaseStatus(object);
    }
    void operator()(OrtTensorTypeAndShapeInfo* object) const noexcept
    {
        api->ReleaseTensorTypeAndShapeInfo(object);
    }
};

// Owns one ONNX Runtime object.
template <typename T> using OrtOwned = std::unique_ptr<T, OrtRelease>;

std::unexpected<EmbeddingError> failure(std::string message)
{
    return std::unexpected(EmbeddingError{.message = std::move(message)});
}

// Turns an ONNX Runtime status into a result, releasing the status.
std::expected<void, EmbeddingError> check(const OrtApi* api, OrtStatus* status, std::string_view action)
{
    if (status == nullptr)
    {
        return {};
    }
    const OrtOwned<OrtStatus> owned{status, OrtRelease{api}};
    return failure(std::format("ONNX Runtime could not {}: {}", action, api->GetErrorMessage(status)));
}

std::expected<std::string, EmbeddingError> read_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return failure(std::format("cannot read {}", path.string()));
    }
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// The model's input or output names.
std::expected<std::vector<std::string>, EmbeddingError> names(const OrtApi* api, const OrtSession* session, bool inputs)
{
    OrtAllocator* allocator = nullptr; // The default allocator is not owned.
    if (auto ok = check(api, api->GetAllocatorWithDefaultOptions(&allocator), "get its allocator"); !ok)
    {
        return std::unexpected(ok.error());
    }
    std::size_t count = 0;
    if (auto ok = check(
            api, inputs ? api->SessionGetInputCount(session, &count) : api->SessionGetOutputCount(session, &count),
            "count the model's inputs or outputs");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    std::vector<std::string> result;
    for (std::size_t index = 0; index < count; ++index)
    {
        char* name = nullptr;
        if (auto ok = check(api,
                            inputs ? api->SessionGetInputName(session, index, allocator, &name)
                                   : api->SessionGetOutputName(session, index, allocator, &name),
                            "read the model's input or output names");
            !ok)
        {
            return std::unexpected(ok.error());
        }
        result.emplace_back(name);
        // The name was allocated by ONNX Runtime, and goes back to it.
        allocator->Free(allocator, name);
    }
    return result;
}

bool contains(const std::vector<std::string>& values, std::string_view value)
{
    return std::ranges::find(values, value) != values.end();
}

} // namespace

// Members are destroyed in reverse order of declaration. The library is declared first,
// so it is closed last, after every ONNX Runtime object made from it is released.
//
// Closing it unloads it only when no living thread still holds ONNX Runtime's
// thread_local state. Otherwise glibc keeps it loaded until the process exits, which is
// safe; it is never unloaded early.
struct Embedder::Runtime
{
    LibraryHandle library;
    const OrtApi* api = nullptr;
    OrtOwned<OrtEnv> environment{};
    OrtOwned<OrtSession> session{};
    OrtOwned<OrtMemoryInfo> memory{};
    bool needs_token_type_ids = false;
    std::string output_name{};
    Tokenizer tokenizer;
};

Embedder::Embedder(std::unique_ptr<Runtime> runtime) : runtime_(std::move(runtime))
{
}
Embedder::Embedder(Embedder&&) noexcept = default;
Embedder& Embedder::operator=(Embedder&&) noexcept = default;
Embedder::~Embedder() = default;

std::expected<Embedder, EmbeddingError> Embedder::load(const std::filesystem::path& runtime_library,
                                                       const std::filesystem::path& model_dir)
{
    // The model files first, so a missing file is reported before the runtime is loaded.
    auto model = read_file(model_dir / "model_quantized.onnx");
    if (!model)
    {
        return std::unexpected(model.error());
    }
    auto tokenizer_json = read_file(model_dir / "tokenizer.json");
    if (!tokenizer_json)
    {
        return std::unexpected(tokenizer_json.error());
    }
    // As in fastembed, these two must exist and be valid JSON, although
    // nothing in them changes how one text is embedded.
    for (const char* name : {"config.json", "special_tokens_map.json"})
    {
        auto contents = read_file(model_dir / name);
        if (!contents)
        {
            return std::unexpected(contents.error());
        }
        if (nlohmann::json::parse(*contents, nullptr, false).is_discarded())
        {
            return failure(std::format("{} is not valid JSON", (model_dir / name).string()));
        }
    }
    auto tokenizer_config = read_file(model_dir / "tokenizer_config.json");
    if (!tokenizer_config)
    {
        return std::unexpected(tokenizer_config.error());
    }
    auto tokenizer = Tokenizer::from_json(*tokenizer_json, *tokenizer_config);
    if (!tokenizer)
    {
        return std::unexpected(tokenizer.error());
    }

    // RTLD_LOCAL keeps the runtime's symbols out of the rest of the process.
    LibraryHandle library{dlopen(runtime_library.c_str(), RTLD_NOW | RTLD_LOCAL)};
    if (!library)
    {
        return failure(std::format("cannot load the ONNX Runtime library: {}", dlerror()));
    }
    using GetApiBase = const OrtApiBase* (*)();
    auto* get_api_base = reinterpret_cast<GetApiBase>(dlsym(library.get(), "OrtGetApiBase"));
    if (get_api_base == nullptr)
    {
        return failure(std::format("{} is not an ONNX Runtime library", runtime_library.string()));
    }
    const OrtApiBase* api_base = get_api_base();
    // The headers Ben is built with name the API version they describe. A newer runtime
    // still serves older versions; an older one returns null.
    const OrtApi* api = api_base->GetApi(ORT_API_VERSION);
    if (api == nullptr)
    {
        return failure(std::format("ONNX Runtime {} does not support API version {}, which Ben needs",
                                   api_base->GetVersionString(), ORT_API_VERSION));
    }

    auto runtime = std::make_unique<Runtime>(Runtime{
        .library = std::move(library),
        .api = api,
        .tokenizer = std::move(*tokenizer),
    });
    const OrtRelease release{api};

    OrtEnv* environment = nullptr;
    if (auto ok = check(api, api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "ben", &environment), "create its environment");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    runtime->environment = OrtOwned<OrtEnv>{environment, release};

    // As fastembed: all graph optimizations, and one thread per CPU.
    OrtSessionOptions* raw_options = nullptr;
    if (auto ok = check(api, api->CreateSessionOptions(&raw_options), "create session options"); !ok)
    {
        return std::unexpected(ok.error());
    }
    const OrtOwned<OrtSessionOptions> options{raw_options, release};
    if (auto ok = check(api, api->SetSessionGraphOptimizationLevel(options.get(), ORT_ENABLE_ALL),
                        "set the optimization level");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    if (const unsigned threads = std::thread::hardware_concurrency(); threads > 0)
    {
        if (auto ok =
                check(api, api->SetIntraOpNumThreads(options.get(), static_cast<int>(threads)), "set its thread count");
            !ok)
        {
            return std::unexpected(ok.error());
        }
    }

    OrtSession* session = nullptr;
    if (auto ok =
            check(api, api->CreateSessionFromArray(environment, model->data(), model->size(), options.get(), &session),
                  "load the model");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    runtime->session = OrtOwned<OrtSession>{session, release};

    auto inputs = names(api, session, true);
    if (!inputs)
    {
        return std::unexpected(inputs.error());
    }
    for (const std::string& input : *inputs)
    {
        if (input != "input_ids" && input != "attention_mask" && input != "token_type_ids")
        {
            return failure(std::format("the model has an unexpected input `{}`", input));
        }
    }
    if (!contains(*inputs, "input_ids") || !contains(*inputs, "attention_mask"))
    {
        return failure("the model needs `input_ids` and `attention_mask` inputs");
    }
    runtime->needs_token_type_ids = contains(*inputs, "token_type_ids");

    // As fastembed: the only output, or else the first of these that the model has.
    auto outputs = names(api, session, false);
    if (!outputs)
    {
        return std::unexpected(outputs.error());
    }
    if (outputs->size() == 1)
    {
        runtime->output_name = outputs->front();
    }
    else
    {
        for (std::string_view name : {"text_embeds", "last_hidden_state", "sentence_embedding"})
        {
            if (contains(*outputs, name))
            {
                runtime->output_name = name;
                break;
            }
        }
    }
    if (runtime->output_name.empty())
    {
        return failure("the model has no embedding output");
    }

    OrtMemoryInfo* memory = nullptr;
    if (auto ok =
            check(api, api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory), "describe CPU memory");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    runtime->memory = OrtOwned<OrtMemoryInfo>{memory, release};

    return Embedder{std::move(runtime)};
}

std::expected<std::vector<float>, EmbeddingError> Embedder::embed(std::string_view text)
{
    if (!runtime_)
    {
        return failure("the embedder was moved from");
    }
    const OrtApi* api = runtime_->api;
    const OrtRelease release{api};

    auto ids = runtime_->tokenizer.encode(text);
    if (!ids)
    {
        return std::unexpected(ids.error());
    }
    // One text, so no padding: every token is real, and the attention mask is all ones.
    const std::size_t token_count = ids->size();
    std::vector<std::int64_t> attention_mask(token_count, 1);
    std::vector<std::int64_t> token_type_ids(token_count, 0);
    const std::array<std::int64_t, 2> shape{1, static_cast<std::int64_t>(token_count)};

    // The tensors point into the vectors above, which outlive them: they are declared
    // later, so they are released first.
    std::vector<OrtOwned<OrtValue>> tensors;
    std::vector<const char*> input_names;
    const auto add_input = [&](const char* name, std::vector<std::int64_t>& data) -> std::expected<void, EmbeddingError>
    {
        OrtValue* tensor = nullptr;
        if (auto ok = check(api,
                            api->CreateTensorWithDataAsOrtValue(
                                runtime_->memory.get(), data.data(), data.size() * sizeof(std::int64_t), shape.data(),
                                shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &tensor),
                            "create an input tensor");
            !ok)
        {
            return ok;
        }
        tensors.emplace_back(tensor, release);
        input_names.push_back(name);
        return {};
    };
    if (auto ok = add_input("input_ids", *ids); !ok)
    {
        return std::unexpected(ok.error());
    }
    if (auto ok = add_input("attention_mask", attention_mask); !ok)
    {
        return std::unexpected(ok.error());
    }
    if (runtime_->needs_token_type_ids)
    {
        if (auto ok = add_input("token_type_ids", token_type_ids); !ok)
        {
            return std::unexpected(ok.error());
        }
    }
    std::vector<const OrtValue*> inputs;
    for (const OrtOwned<OrtValue>& tensor : tensors)
    {
        inputs.push_back(tensor.get());
    }

    const char* output_name = runtime_->output_name.c_str();
    OrtValue* raw_output = nullptr;
    if (auto ok = check(api,
                        api->Run(runtime_->session.get(), nullptr, input_names.data(), inputs.data(), inputs.size(),
                                 &output_name, 1, &raw_output),
                        "run the model");
        !ok)
    {
        return std::unexpected(ok.error());
    }
    const OrtOwned<OrtValue> output{raw_output, release};

    OrtTensorTypeAndShapeInfo* raw_info = nullptr;
    if (auto ok = check(api, api->GetTensorTypeAndShape(output.get(), &raw_info), "read the output shape"); !ok)
    {
        return std::unexpected(ok.error());
    }
    const OrtOwned<OrtTensorTypeAndShapeInfo> info{raw_info, release};
    ONNXTensorElementDataType element_type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    std::size_t rank = 0;
    if (auto ok = check(api, api->GetTensorElementType(info.get(), &element_type), "read the output type"); !ok)
    {
        return std::unexpected(ok.error());
    }
    if (auto ok = check(api, api->GetDimensionsCount(info.get(), &rank), "read the output rank"); !ok)
    {
        return std::unexpected(ok.error());
    }
    std::vector<std::int64_t> dimensions(rank);
    if (auto ok = check(api, api->GetDimensions(info.get(), dimensions.data(), rank), "read the output shape"); !ok)
    {
        return std::unexpected(ok.error());
    }
    // Either [1, tokens, hidden], to be pooled, or [1, hidden], already pooled.
    const bool needs_pooling = rank == 3;
    if (element_type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || (rank != 2 && rank != 3) || dimensions[0] != 1 ||
        (needs_pooling && dimensions[1] != static_cast<std::int64_t>(token_count)) || dimensions[rank - 1] <= 0)
    {
        return failure("the model's output has an unexpected type or shape");
    }
    float* values = nullptr;
    if (auto ok =
            check(api, api->GetTensorMutableData(output.get(), reinterpret_cast<void**>(&values)), "read the output");
        !ok)
    {
        return std::unexpected(ok.error());
    }

    // Mean pooling: the average of the token vectors (all tokens are real), then scaled to
    // unit length, with fastembed's epsilon against division by zero.
    const auto hidden = static_cast<std::size_t>(dimensions[rank - 1]);
    const std::size_t rows = needs_pooling ? token_count : 1;
    std::vector<float> vector(hidden, 0.0F);
    for (std::size_t row = 0; row < rows; ++row)
    {
        for (std::size_t column = 0; column < hidden; ++column)
        {
            vector[column] += values[row * hidden + column];
        }
    }
    float norm_squared = 0.0F;
    for (float& value : vector)
    {
        value /= static_cast<float>(rows);
        norm_squared += value * value;
    }
    const float scale = std::sqrt(norm_squared) + 1e-12F;
    for (float& value : vector)
    {
        value /= scale;
    }
    return vector;
}

} // namespace ben::embeddings
