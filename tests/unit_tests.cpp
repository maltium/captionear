#include "audio_buffer.hpp"
#include "languages.hpp"
#include "problem.hpp"
#include "segmenter.hpp"
#include "steadier.hpp"
#include "text.hpp"
#include "translator.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace captionear;

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::cerr << __FILE__ << ':' << __LINE__ << ": " << #condition << '\n'; \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

/// Feeds `count` frames filled with a running number, so lost or repeated
/// audio shows up. Returns the utterances that finished.
struct Feeder {
    Segmenter segmenter;
    float next = 1.0F;

    std::vector<Segmenter::Utterance> feed(int count, float probability) {
        std::vector<Segmenter::Utterance> done;
        for (int i = 0; i < count; ++i) {
            std::array<float, Segmenter::kFrame> frame;
            frame.fill(next++);
            if (auto utterance = segmenter.feed(frame, probability)) done.push_back(std::move(*utterance));
        }
        return done;
    }
};

void test_segmenter() {
    {
        Feeder f;
        CHECK(f.feed(50, 0.1F).empty());
        CHECK(!f.segmenter.in_speech() && f.segmenter.current().empty());
        CHECK(f.feed(1, 0.9F).empty());  // a single click isn't speech
        CHECK(f.feed(5, 0.1F).empty());
        CHECK(!f.segmenter.in_speech());
    }
    {
        Feeder f;
        f.feed(50, 0.1F);
        f.feed(40, 0.9F);
        CHECK(f.segmenter.in_speech());
        CHECK(f.feed(10, 0.1F).empty());  // a short pause doesn't end it
        CHECK(f.feed(10, 0.9F).empty());
        const auto done = f.feed(16, 0.1F);
        CHECK(done.size() == 1);
        CHECK(done[0].audio.front() == 41.0F);  // 10 frames of pre-roll
        CHECK(done[0].audio.back() == 126.0F);
        CHECK(done[0].trailing_quiet == 16 * Segmenter::kFrame);
        CHECK(!f.segmenter.in_speech());
    }
    {
        Feeder f;  // a long utterance ends at a mere breath
        f.feed(200, 0.9F);
        CHECK(f.feed(6, 0.1F).size() == 1);
    }
    {
        Feeder f;  // no pause at all: cut at the dip, lose nothing
        f.feed(320, 0.9F);
        f.feed(1, 0.4F);
        const auto done = f.feed(54, 0.9F);
        CHECK(done.size() == 1);
        CHECK(done[0].audio.back() == 320.0F);
        CHECK(f.segmenter.in_speech());
        CHECK(f.segmenter.current().front() == 321.0F);
        CHECK(f.segmenter.current().size() == 55 * Segmenter::kFrame);
    }
}

void test_text() {
    CHECK(trimmed("  a b \n") == "a b");
    CHECK(trimmed("  ").empty());
    CHECK(equals_ignoring_case("Vivaldi", "vivaldi"));
    CHECK(!equals_ignoring_case("Vivaldi", "vivald"));

    CHECK(stable_prefix("", "hello") == 0);
    CHECK(stable_prefix("hello wor", "hello world") == 5);
    CHECK(stable_prefix("hello there", "hello world") == 5);
    CHECK(stable_prefix("hello", "hello") == 5);
    CHECK(stable_prefix("hel", "hello") == 0);
    CHECK(stable_prefix("こんに", "こんにちは") == 9);
    CHECK(stable_prefix("こんな", "こんにちは") == 6);

    CHECK(tail("hello", 3) == "llo");
    CHECK(tail("こんにちは", 2) == "ちは");
    CHECK(tail("hi", 10) == "hi");

    const Confidence sure{0.01F, -0.15F}, unsure{0.5F, -0.7F};
    CHECK(looks_invented("", sure));
    CHECK(looks_invented("... !", sure));
    CHECK(!looks_invented("Thank you.", sure));
    CHECK(looks_invented("Thank you.", unsure));
    CHECK(!looks_invented("We should leave before noon.", unsure));
    CHECK(looks_invented("Something mumbled", {0.1F, -1.4F}));
    CHECK(looks_invented("Subtitles by the Amara.org community", sure));
    CHECK(looks_invented("I love it so I love it so I love it so I love it so I love it so", sure));
    CHECK(!looks_invented("こんにちは", sure));
    CHECK(looks_invented("Sous-titrage Société Radio-Canada", sure));
    CHECK(looks_invented("Субтитры сделал DimaTorzok", sure));
    CHECK(looks_invented("Untertitel im Auftrag des ZDF für funk, 2017", sure));
    CHECK(!looks_invented("Ich schaue Filme immer mit Untertiteln.", sure));
}

void test_audio_buffer() {
    using namespace std::chrono_literals;
    AudioBuffer buffer(4);
    const std::array<float, 3> a{1, 2, 3};
    buffer.push(a);
    buffer.push(a);
    CHECK((buffer.pop_all({}, 0ms) == std::vector<float>{3, 1, 2, 3}));
    CHECK(buffer.take_dropped() == 2);
    CHECK(buffer.take_dropped() == 0);
    CHECK(buffer.pop_all({}, 1ms).empty());

    // A stop request must wake a waiting reader straight away.
    const auto start = std::chrono::steady_clock::now();
    { std::jthread reader([&](std::stop_token stop) { (void)buffer.pop_all(stop, 10s); }); }
    CHECK(std::chrono::steady_clock::now() - start < 5s);
}

void test_steadier() {
    const auto draft = [](std::string text) {
        Caption caption;
        caption.text = std::move(text);
        return caption;
    };
    const auto shown = [&](Steadier& steadier, std::string text) {
        const auto result = steadier.pass(draft(std::move(text)));
        return result ? result->text : std::string("-");
    };
    Steadier steady(Pace::steady);
    CHECK(shown(steady, "The train") == "-");
    CHECK(shown(steady, "The train has closed") == "-");
    CHECK(shown(steady, "The train has left now") == "The");
    CHECK(shown(steady, "The train has left now for good") == "The train has");
    CHECK(shown(steady, "The brain") == "The train has");  // one odd draft changes nothing
    CHECK(shown(steady, "The brain has left") == "The train has");
    CHECK(shown(steady, "The brain has left now for good") == "The train has");
    CHECK(shown(steady, "The brain has left now for good today") == "The brain has");
    CHECK(shown(steady, "The brain has left now for good today") == "The brain has left now for");
    auto last = draft("The end.");
    last.is_final = true;
    CHECK(steady.pass(last)->text == "The end.");
    CHECK(shown(steady, "The end. Another") == "-");  // starts over

    Steadier fast(Pace::fast);
    CHECK(shown(fast, "The train") == "The train");
    Steadier sentences(Pace::sentences);
    CHECK(shown(sentences, "The train") == "-");
    CHECK(sentences.pass(last)->text == "The end.");
}

void test_problems() {
    const Problem named{"could not load %1", "a.bin"};
    CHECK(named.text() == "could not load a.bin");
    CHECK(named.text("%1 fehlt") == "a.bin fehlt");
    CHECK((Problem{"it failed", "why"}.text() == "it failed (why)"));
    CHECK((Problem{"it failed", ""}.text() == "it failed"));
    // Caught as any exception, it can still be translated.
    try {
        throw Failure("could not load %1", "a.bin");
    } catch (const std::exception& error) {
        CHECK(std::string(error.what()) == "could not load a.bin");
        CHECK(problem_of(error).what == "could not load %1");
    }
    CHECK(problem_of(std::runtime_error("other")).text() == "other");
}

void test_languages() {
    CHECK(language_name("it") == "Italian");
    CHECK(!language_name("xx"));
    CHECK(std::ranges::is_sorted(kLanguages, {}, &Language::name));
}

void test_closing_audio() {
    using namespace std::chrono_literals;
    AudioBuffer audio;
    audio.push(std::array{1.0F, 2.0F});
    CHECK(!audio.closed());
    audio.close();
    CHECK(audio.closed() && audio.pop_all({}, 10s).size() == 2);  // what was there still comes
    const auto start = std::chrono::steady_clock::now();
    CHECK(audio.pop_all({}, 10s).empty() && std::chrono::steady_clock::now() - start < 5s);
}

/// Submits ten captions while the engine is still loading. It then fails to, so
/// what comes out is what would have been translated.
std::vector<Caption> translate_ten(std::size_t max_waiting) {
    using namespace std::chrono_literals;
    std::vector<Caption> shown;
    std::promise<void> loaded;
    Translator translator("en", [&]() -> TranslationEngine& { loaded.get_future().wait(); throw std::runtime_error("none"); },
                          [&](const Caption& caption) { shown.push_back(caption); }, [](const Problem&) {}, max_waiting);
    for (int i = 0; i < 10; ++i) translator.submit({std::to_string(i), "fr", true, 0, {}, 5ms});
    std::this_thread::sleep_for(100ms);
    CHECK(!translator.idle());
    loaded.set_value();
    for (int i = 0; i < 500 && !translator.idle(); ++i) std::this_thread::sleep_for(10ms);
    CHECK(translator.idle());
    return shown;
}

void test_translation_backlog() {
    using namespace std::chrono_literals;
    const auto live = translate_ten(Translator::kLiveBacklog);
    CHECK(live.size() == 3 && live.front().text == "7" && live.back().text == "9");
    for (const auto& caption : live) CHECK(caption.delay >= 100ms && caption.compute < 100ms);  // waiting isn't computing
    const auto file = translate_ten(Translator::kSkipNothing);
    CHECK(file.size() == 10 && file.front().text == "0" && file.back().text == "9");
}

}  // namespace

int main() {
    test_languages();
    test_problems();
    test_segmenter();
    test_text();
    test_audio_buffer();
    test_steadier();
    test_closing_audio();
    test_translation_backlog();
    if (failures == 0) std::cout << "all tests passed\n";
    return failures == 0 ? 0 : 1;
}
