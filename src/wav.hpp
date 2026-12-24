#pragma once

#include "audio_buffer.hpp"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace captionear {

/// Reads a 16 kHz mono 16-bit PCM WAV file, for testing without live audio.
inline std::vector<float> read_wav(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("could not open " + path.string());
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
    const auto read = [&]<typename T>(std::size_t at, T) {
        T value{};
        if (at + sizeof(T) > bytes.size()) throw std::runtime_error("truncated WAV file");
        std::memcpy(&value, bytes.data() + at, sizeof(T));
        return value;
    };
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        throw std::runtime_error("not a WAV file: " + path.string());

    bool supported = false;
    for (std::size_t at = 12; at + 8 <= bytes.size();) {
        const std::size_t size = read(at + 4, std::uint32_t{});
        const std::size_t body = at + 8;
        if (std::memcmp(bytes.data() + at, "fmt ", 4) == 0) {
            supported = read(body, std::uint16_t{}) == 1 && read(body + 2, std::uint16_t{}) == 1 &&
                        read(body + 4, std::uint32_t{}) == kSampleRate && read(body + 14, std::uint16_t{}) == 16;
        } else if (std::memcmp(bytes.data() + at, "data", 4) == 0) {
            if (!supported) break;
            std::vector<float> samples(std::min(size, bytes.size() - body) / 2);
            for (std::size_t i = 0; i < samples.size(); ++i)
                samples[i] = static_cast<float>(read(body + i * 2, std::int16_t{})) / 32768.0F;
            return samples;
        }
        at = body + size + size % 2;
    }
    throw std::runtime_error("need a 16 kHz mono 16-bit WAV: " + path.string());
}

}  // namespace captionear
