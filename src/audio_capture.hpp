#pragma once

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace captionear {

/// What to listen to: everything the PC plays, one app, or a microphone.
struct CaptureTarget {
    enum class Kind { system, app, microphone };
    Kind kind = Kind::system;
    std::string name;  // of the app, or of the microphone as in MicrophoneInfo. Empty: the default microphone
    bool operator==(const CaptureTarget&) const = default;
};

struct AppInfo {
    std::string name;
    int streams = 0;
};

struct MicrophoneInfo {
    std::string name;   // the system's own, which stays the same
    std::string label;  // for people
};

struct Sources {
    std::vector<AppInfo> apps;  // that have a playback stream open right now
    std::vector<MicrophoneInfo> microphones;
};

/// Listens to an app, the whole system or a microphone: through PipeWire on
/// Linux, through WASAPI on Windows.
///
/// The target is an app *name*, not a single stream. Apps close and reopen
/// their streams on every track change or seek, so each new stream from the
/// app is picked up as it appears. Likewise the system target is the default output
/// plus any other that something plays to, whatever those are at the moment, and
/// the default microphone is followed when it changes. If the
/// target isn't there we wait: this never falls back to other audio, and never
/// opens a microphone unless that is the target.
class AudioCapture {
public:
    using AudioCallback = std::function<void(std::span<const float>)>;
    /// Number of streams currently being listened to.
    using LinkCallback = std::function<void(int)>;

    /// Callbacks run on a thread of its own. Throws std::runtime_error if the
    /// system's sound service can't be reached.
    AudioCapture(CaptureTarget target, AudioCallback on_audio, LinkCallback on_links = {});
    ~AudioCapture();

    AudioCapture(const AudioCapture&) = delete;
    AudioCapture& operator=(const AudioCapture&) = delete;

    /// True once the connection to that service has been lost.
    [[nodiscard]] bool disconnected() const;

    /// What there is to listen to right now.
    [[nodiscard]] static Sources list_sources();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace captionear
