#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <span>
#include <stop_token>
#include <vector>

namespace captionear {

inline constexpr int kSampleRate = 16000;

/// Hands mono 16 kHz audio from the capture thread to the caption thread.
/// Bounded: if captions fall behind, the oldest audio is dropped so that
/// subtitles stay live instead of lagging further and further.
class AudioBuffer {
public:
    explicit AudioBuffer(std::size_t max_samples = kSampleRate * 30);

    void push(std::span<const float> samples);

    /// Says that no more audio will come, as at the end of a recording.
    void close();
    [[nodiscard]] bool closed() const;

    /// Waits until audio arrives, the timeout passes, the buffer is closed or a
    /// stop is requested. Returns everything queued, which may be nothing.
    [[nodiscard]] std::vector<float> pop_all(std::stop_token stop, std::chrono::milliseconds timeout);

    /// Samples dropped since the last call.
    [[nodiscard]] std::size_t take_dropped();

private:
    const std::size_t max_samples_;
    mutable std::mutex mutex_;
    std::condition_variable_any ready_;
    std::vector<float> samples_;
    std::size_t dropped_ = 0;
    bool closed_ = false;
};

}  // namespace captionear
