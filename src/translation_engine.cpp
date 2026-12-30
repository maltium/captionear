#include "translation_engine.hpp"

#include "models.hpp"
#include "problem.hpp"
#include "text.hpp"

#include <llama.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace captionear {
namespace {

constexpr int kContextTokens = 2048;
constexpr std::uint64_t kWorkingMemory = 400'000'000;  // on the graphics card, besides the model itself

struct ModelDeleter {
    void operator()(llama_model* model) const { llama_model_free(model); }
};
struct ContextDeleter {
    void operator()(llama_context* context) const { llama_free(context); }
};
struct SamplerDeleter {
    void operator()(llama_sampler* sampler) const { llama_sampler_free(sampler); }
};
struct BatchDeleter {
    void operator()(llama_batch_ext* batch) const { llama_batch_ext_free(batch); }
};

void start_backend() {
    static const bool done = [] {
        llama_log_set([](ggml_log_level, const char*, void*) {}, nullptr);
        llama_backend_init();
        return true;
    }();
    (void)done;
}

}  // namespace

struct TranslationEngine::Impl {
    std::unique_ptr<llama_model, ModelDeleter> model;
    std::unique_ptr<llama_context, ContextDeleter> context;
    std::unique_ptr<llama_sampler, SamplerDeleter> sampler;
    std::unique_ptr<llama_batch_ext, BatchDeleter> batch;
    const llama_vocab* vocab = nullptr;
    std::string chat_template;

    [[nodiscard]] std::string as_chat(const std::string& request) const {
        const llama_chat_message message{"user", request.c_str()};
        std::string prompt(request.size() + 256, '\0');
        const auto size = llama_chat_apply_template(chat_template.c_str(), &message, 1, true, prompt.data(),
                                                    static_cast<std::int32_t>(prompt.size()));
        if (size < 0 || static_cast<std::size_t>(size) > prompt.size())
            throw Failure(TRANSLATABLE("Problem", "the translation model's chat format isn't supported"));
        prompt.resize(static_cast<std::size_t>(size));
        return prompt;
    }

    [[nodiscard]] std::vector<llama_token> tokens(const std::string& text) const {
        std::vector<llama_token> result(text.size() + 16);
        const auto count = llama_tokenize(vocab, text.data(), static_cast<std::int32_t>(text.size()), result.data(),
                                          static_cast<std::int32_t>(result.size()), false, true);
        if (count < 0) throw Failure(TRANSLATABLE("Problem", "could not read text for translation"));
        result.resize(static_cast<std::size_t>(count));
        return result;
    }

    void run(const std::vector<llama_token>& input, llama_pos first) {
        llama_batch_ext_clear(batch.get());
        for (std::size_t i = 0; i < input.size(); ++i) {
            const auto index = llama_batch_ext_add_token(batch.get(), 0, input[i]);
            if (index < 0) throw Failure(TRANSLATABLE("Problem", "text too long to translate"));
            const llama_pos position = first + static_cast<llama_pos>(i);
            llama_batch_ext_set_pos(batch.get(), index, &position);
        }
        llama_batch_ext_set_output_logits(batch.get(), static_cast<std::int32_t>(input.size()) - 1, true);
        if (llama_process(context.get(), LLAMA_PROCESS_TYPE_DECODE, batch.get()) != 0)
            throw Failure(TRANSLATABLE("Problem", "translation failed"));
    }

    [[nodiscard]] std::string complete(const std::string& request, std::stop_token stop) {
        const auto prompt = tokens(as_chat(request));
        // A translation is about as long as its source. More means it's rambling.
        const int limit = std::min<int>(static_cast<int>(prompt.size()) * 2 + 32,
                                        kContextTokens - static_cast<int>(prompt.size()));
        if (limit <= 0) throw Failure(TRANSLATABLE("Problem", "text too long to translate"));

        llama_memory_clear(llama_get_memory(context.get()), false);
        llama_sampler_reset(sampler.get());
        run(prompt, 0);
        std::string output;
        for (int i = 0; i < limit; ++i) {
            if (stop.stop_requested()) return {};
            const auto token = llama_sampler_sample(sampler.get(), context.get(), -1);
            if (llama_vocab_is_eog(vocab, token)) break;
            std::array<char, 256> piece;
            const auto size =
                llama_token_to_piece(vocab, token, piece.data(), static_cast<std::int32_t>(piece.size()), 0, false);
            if (size > 0) output.append(piece.data(), static_cast<std::size_t>(size));
            run({token}, static_cast<llama_pos>(prompt.size()) + i);
        }
        return output;
    }
};

TranslationEngine::TranslationEngine(const std::filesystem::path& model, bool use_gpu)
    : impl_(std::make_unique<Impl>()) {
    start_backend();
    if (use_gpu) require_gpu_memory(model, kWorkingMemory);
    auto model_params = llama_model_default_params();
    model_params.n_gpu_layers = use_gpu ? -1 : 0;
#ifdef _WIN32
    model_params.load_mode = LLAMA_LOAD_MODE_NONE;  // a file that is mapped into memory can't be removed there
#endif
    impl_->model.reset(llama_model_load_from_file(model.string().c_str(), model_params));
    if (!impl_->model) throw Failure(TRANSLATABLE("Problem", "could not load the translation model %1"), model.string());
    impl_->vocab = llama_model_get_vocab(impl_->model.get());
    if (const char* chat = llama_model_chat_template(impl_->model.get(), nullptr)) impl_->chat_template = chat;

    auto context_params = llama_context_default_params();
    context_params.n_ctx = kContextTokens;
    context_params.n_batch = kContextTokens;
    impl_->context.reset(llama_init_from_model(impl_->model.get(), context_params));
    if (!impl_->context) throw Failure(TRANSLATABLE("Problem", "not enough GPU memory for the translation model"));
    impl_->batch.reset(llama_batch_ext_init(impl_->context.get()));

    // Always the likeliest word: a draft that grows by a word should keep the
    // same translation up to there, not be reworded at random.
    impl_->sampler.reset(llama_sampler_chain_init(llama_sampler_chain_default_params()));
    llama_sampler_chain_add(impl_->sampler.get(), llama_sampler_init_penalties(llama_vocab_n_tokens(impl_->vocab), 64,
                                                                               1.05F, 0.0F, 0.0F));
    llama_sampler_chain_add(impl_->sampler.get(), llama_sampler_init_greedy());

    (void)translate("Bonjour.", "English", {}, {});  // warm up the GPU now, not on someone's first words
}

TranslationEngine::~TranslationEngine() = default;

std::string TranslationEngine::translate(const std::string& text, std::string_view into, const std::string& context,
                                         std::stop_token stop) {
    const std::string task = "ranslate the following text into " + std::string(into);
    // Wording from the model's own instructions.
    const std::string request =
        context.empty()
            ? "T" + task + ". Note that you should only output the translated result "
              "without any additional explanation:\n\n" + text
            : "[Background Information]\n" + context +
                  "\n\nPlease t" + task + ", taking the provided background information "
                  "into consideration.\n\n[Source Text]\n" + text;
    auto result = impl_->complete(request, std::move(stop));
    std::ranges::replace(result, '\n', ' ');
    return std::string(trimmed(result));
}

}  // namespace captionear
