#include "translator.hpp"

#include "languages.hpp"
#include "text.hpp"

#include <chrono>
#include <exception>
#include <utility>

namespace captionear {
namespace {

constexpr std::size_t kContextChars = 200;

}  // namespace

Translator::Translator(std::string into, Loader load, CaptionCallback on_caption, ErrorCallback on_error,
                       std::size_t max_waiting)
    : into_(std::move(into)),
      into_name_(language_name(into_).value_or("English")),
      load_(std::move(load)),
      on_caption_(std::move(on_caption)),
      on_error_(std::move(on_error)),
      max_waiting_(max_waiting),
      thread_([this](std::stop_token stop) { run(std::move(stop)); }) {}

void Translator::submit(const Caption& caption) {
    const auto now = std::chrono::steady_clock::now();
    {
        const std::lock_guard lock(mutex_);
        if (caption.is_final) {
            finals_.push_back({caption, now});
            if (finals_.size() > max_waiting_) finals_.pop_front();
            draft_.reset();  // it was a draft of this
        } else {
            draft_ = {caption, now};
        }
    }
    ready_.notify_one();
}

bool Translator::idle() const {
    const std::lock_guard lock(mutex_);
    return finals_.empty() && !draft_ && !busy_;
}

void Translator::run(std::stop_token stop) {
    try {
        engine_ = &load_();
    } catch (const std::exception& error) {
        on_error_(problem_of(error));
    }
    while (true) {
        Waiting next;
        {
            std::unique_lock lock(mutex_);
            busy_ = false;
            if (!ready_.wait(lock, stop, [this] { return !finals_.empty() || draft_; }) || stop.stop_requested()) return;
            if (!finals_.empty()) {
                next = std::move(finals_.front());
                finals_.pop_front();
            } else {
                next = std::move(*draft_);
                draft_.reset();
            }
            busy_ = true;
        }
        handle(std::move(next), stop);
    }
}

void Translator::handle(Waiting waiting, std::stop_token stop) {
    auto& caption = waiting.caption;
    const auto start = std::chrono::steady_clock::now();
    const bool foreign = !caption.text.empty() && caption.language != into_;
    if (foreign && engine_) {
        try {
            const auto original = caption.text;
            // What was said in another language is no help with this one.
            const auto& context = caption.language == context_language_ ? context_ : std::string();
            auto translated = engine_->translate(original, into_name_, context, stop);
            if (stop.stop_requested()) return;
            if (!translated.empty()) {
                caption.text = std::move(translated);
                if (caption.is_final) {
                    context_ = std::string(tail(original, kContextChars));
                    context_language_ = caption.language;
                }
            }
        } catch (const std::exception& error) {
            engine_ = nullptr;
            on_error_(problem_of(error));
        }
    }

    using std::chrono::milliseconds;
    const auto end = std::chrono::steady_clock::now();
    caption.compute += std::chrono::duration_cast<milliseconds>(end - start);
    if (caption.is_final) {
        caption.delay += std::chrono::duration_cast<milliseconds>(end - waiting.since);  // with the wait for its turn
        caption.stable = caption.text.size();
        last_draft_.clear();
    } else {
        caption.stable = stable_prefix(last_draft_, caption.text);
        last_draft_ = caption.text;
    }
    on_caption_(caption);
}

}  // namespace captionear
