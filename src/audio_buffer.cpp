#include "audio_buffer.hpp"

#include <utility>

namespace captionear {

AudioBuffer::AudioBuffer(std::size_t max_samples) : max_samples_(max_samples) {}

void AudioBuffer::push(std::span<const float> samples) {
    {
        const std::lock_guard lock(mutex_);
        samples_.insert(samples_.end(), samples.begin(), samples.end());
        if (samples_.size() > max_samples_) {
            const auto excess = samples_.size() - max_samples_;
            samples_.erase(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(excess));
            dropped_ += excess;
        }
    }
    ready_.notify_one();
}

void AudioBuffer::close() {
    {
        const std::lock_guard lock(mutex_);
        closed_ = true;
    }
    ready_.notify_one();
}

bool AudioBuffer::closed() const {
    const std::lock_guard lock(mutex_);
    return closed_;
}

std::vector<float> AudioBuffer::pop_all(std::stop_token stop, std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    ready_.wait_for(lock, stop, timeout, [this] { return !samples_.empty() || closed_; });
    return std::exchange(samples_, {});
}

std::size_t AudioBuffer::take_dropped() {
    const std::lock_guard lock(mutex_);
    return std::exchange(dropped_, 0);
}

}  // namespace captionear
