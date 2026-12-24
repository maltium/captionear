// Terminal captions: the first front end for the caption engine.
#include "caption_session.hpp"
#include "languages.hpp"
#include "pipewire_capture.hpp"
#include "steadier.hpp"
#include "wav.hpp"

#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <pthread.h>
#include <string>
#include <thread>

namespace {

using namespace captionear;

constexpr const char* kUsage = R"(Live captions for whatever your PC is playing.

Usage: captionear-cli [options]
  --list             show apps that are playing audio, and microphones, then exit
  --app NAME         caption one app, e.g. --app Vivaldi (default: all audio)
  --mic              caption the default microphone
  --mic=NAME         caption one microphone, with its name from --list
  --lang CODE        spoken language, e.g. en, es, ja (default: detect)
  --translate        show English instead of the original language
  --into CODE        translate into another language instead, e.g. it, fr, ar
  --light            translate with the light model (default: the best installed)
  --pace PACE        fast: every draft at once, words may change
                     steady: words appear once they have settled (default)
                     sentences: only finished sentences
  --model FILE       Whisper model file
  --vad-model FILE   speech detection model file
  --cpu              don't use the GPU (slow)
  --drafts           print every draft on its own line
  --timing           show language, compute time and delay for each line
  --file FILE        caption a 16 kHz mono 16-bit WAV instead, at normal speed
  --help             show this help
)";

struct Options {
    bool list = false, drafts = false, timing = false;
    CaptureTarget source;
    std::string language, translate_into;
    Pace pace = Pace::steady;
    std::filesystem::path file;
    Models models = Models::defaults(usable(SpeechModel::best), usable(TranslationModel::best));
};

Options parse(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&]() -> std::string {
            if (i + 1 >= argc) throw std::invalid_argument(arg + " needs a value");
            return argv[++i];
        };
        if (arg == "--help" || arg == "-h") { std::cout << kUsage; std::exit(0); }
        else if (arg == "--list") options.list = true;
        else if (arg == "--cpu") options.models.use_gpu = false;
        else if (arg == "--drafts") options.drafts = true;
        else if (arg == "--timing") options.timing = true;
        else if (arg == "--translate") options.translate_into = options.translate_into.empty() ? "en" : options.translate_into;
        else if (arg == "--into") options.translate_into = value();
        else if (arg == "--light") options.models.translation = translation_models(TranslationModel::light).front().path();
        else if (arg == "--app") options.source = {CaptureTarget::Kind::app, value()};
        else if (arg == "--mic") options.source = {CaptureTarget::Kind::microphone, {}};
        else if (arg.starts_with("--mic=")) options.source = {CaptureTarget::Kind::microphone, arg.substr(6)};
        else if (arg == "--lang") options.language = value();
        else if (arg == "--pace") {
            const auto pace = value();
            if (pace == "fast") options.pace = Pace::fast;
            else if (pace == "steady") options.pace = Pace::steady;
            else if (pace == "sentences") options.pace = Pace::sentences;
            else throw std::invalid_argument("unknown pace \"" + pace + "\" (fast, steady or sentences)");
        }
        else if (arg == "--model") options.models.whisper = value();
        else if (arg == "--vad-model") options.models.speech_detection = value();
        else if (arg == "--file") options.file = value();
        else throw std::invalid_argument("unknown option " + arg + " (try --help)");
    }
    if (options.language == "auto") options.language.clear();
    if (!options.language.empty() && !WhisperEngine::knows_language(options.language))
        throw std::invalid_argument("unknown language \"" + options.language + "\"");
    if (!options.translate_into.empty() && !language_name(options.translate_into))
        throw std::invalid_argument("can't translate into \"" + options.translate_into + "\"");
    return options;
}

/// Draws the draft in place and prints finished lines above it.
class Terminal {
public:
    Terminal(bool drafts, bool timing) : drafts_(drafts), timing_(timing), live_(isatty(STDOUT_FILENO) != 0 && !drafts) {}

    void show(const Caption& caption) {
        const std::lock_guard lock(mutex_);
        if (live_) std::cout << "\r\033[K";
        if (caption.is_final) {
            if (!caption.text.empty()) std::cout << caption.text << timing(caption) << '\n';
        } else if (live_) {
            // Keep the end in view. Settled words normal, changing words dim.
            const auto visible = tail(caption.text, width() - 1);
            const auto hidden = caption.text.size() - visible.size();
            const auto stable = caption.stable > hidden ? caption.stable - hidden : 0;
            std::cout << visible.substr(0, stable) << "\033[2m" << visible.substr(stable) << "\033[0m";
        } else if (drafts_) {
            std::cout << "  ~ " << caption.text.substr(0, caption.stable) << '|' << caption.text.substr(caption.stable)
                      << timing(caption) << '\n';
        }
        std::cout << std::flush;
    }

    void status(const std::string& text) {
        const std::lock_guard lock(mutex_);
        if (live_) std::cout << "\r\033[K" << std::flush;
        std::cerr << "[" << text << "]" << std::endl;
    }

private:
    [[nodiscard]] std::string timing(const Caption& c) const {
        if (!timing_) return {};
        auto text = "  [" + c.language + " " + std::to_string(c.compute.count()) + " ms";
        if (c.is_final) text += ", delay " + std::to_string(c.delay.count()) + " ms";
        return text + "]";
    }
    static std::size_t width() {
        winsize size{};
        return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 10 ? size.ws_col : 80;
    }

    std::mutex mutex_;
    const bool drafts_, timing_, live_;
};

/// Waits for Ctrl+C or SIGTERM. True if one arrived before the timeout.
bool wait_for_quit(const sigset_t& signals, std::chrono::milliseconds timeout) {
    const timespec time{timeout.count() / 1000, (timeout.count() % 1000) * 1'000'000};
    return sigtimedwait(&signals, nullptr, &time) > 0;
}

bool have_models(const Models& models) {
    std::error_code error;
    if (std::filesystem::exists(models.whisper, error) && std::filesystem::exists(models.speech_detection, error)) return true;
    std::cerr << "The speech models aren't installed. Start Captionear to download them.\n";
    return false;
}

/// Captions a recording as if it were playing now.
int caption_file(const Options& options, Terminal& terminal, const sigset_t& signals) {
    const auto samples = read_wav(options.file);
    terminal.status("loading model");
    WhisperEngine engine(options.models.whisper, options.models.use_gpu);
    SpeechDetector detector(options.models.speech_detection);
    AudioBuffer audio(samples.size() + 1);  // room for all of it: nothing in a file has to be skipped
    std::atomic<bool> failed = false;
    Steadier steadier(options.pace);
    const auto show = [&](const Caption& caption) {
        if (const auto shown = steadier.pass(caption)) terminal.show(*shown);
    };
    std::unique_ptr<TranslationEngine> translation;
    std::optional<Translator> translator;
    if (!options.translate_into.empty()) {
        translator.emplace(
            options.translate_into,
            [&]() -> TranslationEngine& {
                terminal.status("loading translation model");
                translation = std::make_unique<TranslationEngine>(options.models.translation, options.models.use_gpu);
                return *translation;
            },
            show,
            [&](const Problem& problem) { terminal.status("can't translate: " + problem.text()); },
            Translator::kSkipNothing);
    }
    const Captioner captioner(
        audio, engine, detector, options.language, options.pace != Pace::sentences,
        [&](const Caption& caption) { translator ? translator->submit(caption) : show(caption); },
        [](bool) {}, [&](const Problem& problem) {
            terminal.status("error: " + problem.text());
            failed = true;
        });

    constexpr std::size_t chunk = kSampleRate / 50;
    auto due = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < samples.size() && !failed; i += chunk) {
        audio.push(std::span(samples).subspan(i, std::min(chunk, samples.size() - i)));
        due += std::chrono::milliseconds(20);
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(due - std::chrono::steady_clock::now());
        if (wait_for_quit(signals, std::max(left, std::chrono::milliseconds(0)))) return 0;
    }
    audio.close();
    while (!captioner.done() || (translator && !translator->idle())) {
        if (wait_for_quit(signals, std::chrono::milliseconds(50))) return 0;
    }
    return failed ? 1 : 0;
}

int run(int argc, char** argv) {
    const auto options = parse(argc, argv);
    if (options.list) {
        const auto [apps, microphones] = PipeWireCapture::list_sources();
        if (apps.empty()) std::cout << "No app has audio open right now.\n";
        for (const auto& app : apps)
            std::cout << app.name << (app.streams > 1 ? " (" + std::to_string(app.streams) + " streams)" : "") << '\n';
        if (!microphones.empty()) std::cout << "\nMicrophones:\n";
        for (const auto& microphone : microphones) std::cout << microphone.name << "  (" << microphone.label << ")\n";
        return 0;
    }

    if (!have_models(options.models)) return 1;

    // Blocked before any thread starts, so only wait_for_quit() receives them.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);

    Terminal terminal(options.drafts, options.timing);
    if (!options.file.empty()) return caption_file(options, terminal, signals);

    const bool microphone = options.source.kind == CaptureTarget::Kind::microphone;
    const std::string source = !options.source.name.empty() ? options.source.name : microphone ? "the default microphone" : "all audio";
    std::atomic<bool> failed = false;
    std::atomic<bool> loading = false;
    const auto show = [&](const Caption& caption) { terminal.show(caption); };
    const auto ignore = [](const Caption&) {};
    CaptionSession session(
        options.models, !options.translate_into.empty() ? CaptionSession::CaptionCallback(ignore) : show, show,
        [&](const Status& status) {
            loading = status.kind == Status::Kind::loading;
            switch (status.kind) {
                case Status::Kind::off:
                case Status::Kind::loaded:
                case Status::Kind::speaking:
                case Status::Kind::quiet: break;
                case Status::Kind::loading: terminal.status("loading model"); break;
                case Status::Kind::waiting: terminal.status("waiting for " + source + (microphone ? "" : " to play something")); break;
                case Status::Kind::listening: terminal.status("listening to " + source); break;
                case Status::Kind::loading_translation: terminal.status("loading translation model"); break;
                case Status::Kind::untranslated: terminal.status("can't translate: " + status.problem.text()); break;
                case Status::Kind::reconnecting: terminal.status(status.problem.text() + ", reconnecting"); break;
                case Status::Kind::fell_behind: terminal.status("fell behind, " + status.problem.text()); break;
                case Status::Kind::failed:
                    terminal.status("error: " + status.problem.text());
                    failed = true;
                    break;
            }
        });
    session.start({options.source, options.language, options.translate_into, options.pace});
    while (!failed) {
        if (!wait_for_quit(signals, std::chrono::milliseconds(200))) continue;
        if (loading) std::_Exit(130);  // can't be interrupted, and nothing needs saving
        return 0;
    }
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    captionear::use_own_gpu_cache();
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "captionear-cli: " << error.what() << '\n';
        return 1;
    }
}
