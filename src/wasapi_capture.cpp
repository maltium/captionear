#include "audio_capture.hpp"

#include "audio_buffer.hpp"
#include "problem.hpp"
#include "text.hpp"

#include <windows.h>
// After windows.h, which they build on.
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <wrl/implements.h>
// Last: the first of these makes the keys in the second part of this file.
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace captionear {
namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr DWORD kPollMs = 10;       // how often to fetch audio
constexpr DWORD kIdleMs = 100;      // and to look around while there is nothing to fetch it from
constexpr auto kRescan = 250ms;     // Windows doesn't announce every change, so also look for ourselves
constexpr auto kRetry = 2s;         // after something couldn't be opened
constexpr auto kSilentAfter = 60ms;  // an output that plays nothing sends nothing, and mustn't hold up the others
constexpr std::size_t kMaxLead = kSampleRate / 5;    // of one stream on another, as their clocks differ
constexpr REFERENCE_TIME kBuffer = 10'000'000;       // 1 s, in units of 100 ns
constexpr DWORD kActivationMs = 3000;

struct HandleCloser {
    using pointer = HANDLE;
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<HANDLE, HandleCloser>;

struct CoTaskFreer {
    void operator()(void* memory) const { CoTaskMemFree(memory); }
};

/// COM for the current thread. The interface's thread has already set it up in
/// its own way, which is fine too.
class ComScope {
public:
    ComScope() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    HRESULT result_;
};

std::string to_utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    std::string result(static_cast<std::size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), static_cast<int>(result.size()), nullptr, nullptr);
    return result;
}

bool service_gone(HRESULT result) {
    return result == AUDCLNT_E_SERVICE_NOT_RUNNING || result == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
           result == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED) || result == RPC_E_DISCONNECTED;
}

// --- Programs

Handle open_process(DWORD process) { return Handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)); }

std::filesystem::path program_path(DWORD process) {
    const auto handle = open_process(process);
    std::wstring path(32'768, L'\0');
    auto size = static_cast<DWORD>(path.size());
    if (!handle || !QueryFullProcessImageNameW(handle.get(), 0, path.data(), &size)) return {};
    path.resize(size);
    return path;
}

std::optional<ULONGLONG> started(DWORD process) {
    const auto handle = open_process(process);
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!handle || !GetProcessTimes(handle.get(), &created, &exited, &kernel, &user)) return std::nullopt;
    return (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

/// The name a program gives itself, such as "Firefox", or else that of its file.
std::string program_name(const std::filesystem::path& path) {
    DWORD unused = 0;
    if (const auto size = GetFileVersionInfoSizeW(path.c_str(), &unused); size > 0) {
        std::vector<BYTE> info(size);
        struct Translation {
            WORD language, codepage;
        };
        Translation* translation = nullptr;
        UINT bytes = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, size, info.data()) &&
            VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translation), &bytes) &&
            bytes >= sizeof(Translation)) {
            wchar_t key[64];
            swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", translation->language, translation->codepage);
            wchar_t* text = nullptr;
            UINT length = 0;  // with the closing zero
            if (VerQueryValueW(info.data(), key, reinterpret_cast<void**>(&text), &length) && length > 1) {
                const auto utf8 = to_utf8(std::wstring_view(text, wcsnlen(text, length)));
                if (const auto name = trimmed(utf8); !name.empty()) return std::string(name);
            }
        }
    }
    return to_utf8(path.stem().wstring());
}

struct Program {
    std::string name;
    std::vector<DWORD> ancestors;  // the process that started it, the one that started that, and so on
};

Program look_up(DWORD process) {
    std::map<DWORD, DWORD> parents;
    if (const Handle all(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)); all.get() != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL more = Process32FirstW(all.get(), &entry); more; more = Process32NextW(all.get(), &entry))
            parents[entry.th32ProcessID] = entry.th32ParentProcessID;
    }
    Program program;
    auto child_started = started(process);
    for (auto at = parents.find(process); at != parents.end() && at->second != 0; at = parents.find(at->second)) {
        // The number of a parent that has ended may have gone to another process.
        const auto parent_started = started(at->second);
        if (!parent_started || !child_started || *parent_started > *child_started) break;
        if (std::ranges::find(program.ancestors, at->second) != program.ancestors.end()) break;
        program.ancestors.push_back(at->second);
        child_started = parent_started;
    }
    auto path = program_path(process);
    // Apps built on Edge's WebView play through its processes. People know them by their own name.
    for (const auto ancestor : program.ancestors) {
        if (!equals_ignoring_case(to_utf8(path.stem().wstring()), "msedgewebview2")) break;
        if (auto above = program_path(ancestor); !above.empty()) path = std::move(above);
    }
    if (!path.empty()) program.name = program_name(path);
    return program;
}

// --- Devices

std::wstring id_of(IMMDevice& device) {
    LPWSTR id = nullptr;
    if (FAILED(device.GetId(&id))) return {};
    const std::unique_ptr<wchar_t, CoTaskFreer> owner(id);
    return id;
}

std::wstring property(IMMDevice& device, const PROPERTYKEY& key) {
    ComPtr<IPropertyStore> store;
    if (FAILED(device.OpenPropertyStore(STGM_READ, &store))) return {};
    PROPVARIANT value;
    PropVariantInit(&value);
    std::wstring text;
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal) text = value.pwszVal;
    PropVariantClear(&value);
    return text;
}

std::vector<ComPtr<IMMDevice>> devices(IMMDeviceEnumerator& enumerator, EDataFlow flow) {
    std::vector<ComPtr<IMMDevice>> result;
    ComPtr<IMMDeviceCollection> all;
    UINT count = 0;
    if (FAILED(enumerator.EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &all)) || FAILED(all->GetCount(&count))) return result;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(all->Item(i, &device))) result.push_back(std::move(device));
    }
    return result;
}

std::wstring default_device(IMMDeviceEnumerator& enumerator, EDataFlow flow) {
    ComPtr<IMMDevice> device;
    return SUCCEEDED(enumerator.GetDefaultAudioEndpoint(flow, eConsole, &device)) ? id_of(*device.Get()) : std::wstring();
}

struct Session {
    DWORD process = 0;
    bool active = false;  // sound is going through it, or could be: it isn't paused
};

/// What programs have open on a device, except for ourselves and Windows' own beeps.
std::vector<Session> sessions(IAudioSessionManager2& manager) {
    std::vector<Session> result;
    ComPtr<IAudioSessionEnumerator> all;
    int count = 0;
    if (FAILED(manager.GetSessionEnumerator(&all)) || FAILED(all->GetCount(&count))) return result;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> control;
        ComPtr<IAudioSessionControl2> details;
        AudioSessionState state = AudioSessionStateExpired;
        DWORD process = 0;
        if (FAILED(all->GetSession(i, &control)) || FAILED(control.As(&details)) || FAILED(control->GetState(&state))) continue;
        if (state == AudioSessionStateExpired || details->IsSystemSoundsSession() == S_OK) continue;
        if (FAILED(details->GetProcessId(&process)) || process == 0 || process == GetCurrentProcessId()) continue;
        result.push_back({process, state == AudioSessionStateActive});
    }
    return result;
}

ComPtr<IMMDeviceEnumerator> make_enumerator() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))))
        throw Failure(TRANSLATABLE("Problem", "could not reach the Windows sound service"));
    // This is what fails when the service has been stopped.
    ComPtr<IMMDeviceCollection> all;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all)))
        throw Failure(TRANSLATABLE("Problem", "could not reach the Windows sound service"));
    return enumerator;
}

// --- Callbacks from Windows, on threads of its own

struct Signals {
    Handle wake{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<bool> devices_changed = true;
    std::atomic<bool> sessions_changed = true;
};

class Listener : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                     Microsoft::WRL::FtmBase, IMMNotificationClient, IAudioSessionNotification> {
public:
    explicit Listener(std::shared_ptr<Signals> signals) : signals_(std::move(signals)) {}

    IFACEMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return devices_changed(); }
    IFACEMETHODIMP OnDeviceAdded(LPCWSTR) override { return devices_changed(); }
    IFACEMETHODIMP OnDeviceRemoved(LPCWSTR) override { return devices_changed(); }
    IFACEMETHODIMP OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { return devices_changed(); }
    IFACEMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    IFACEMETHODIMP OnSessionCreated(IAudioSessionControl*) override {
        signals_->sessions_changed = true;
        SetEvent(signals_->wake.get());
        return S_OK;
    }

private:
    HRESULT devices_changed() {
        signals_->devices_changed = true;
        SetEvent(signals_->wake.get());
        return S_OK;
    }

    std::shared_ptr<Signals> signals_;
};

class Activation : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                                       Microsoft::WRL::FtmBase, IActivateAudioInterfaceCompletionHandler> {
public:
    IFACEMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override {
        SetEvent(done_.get());
        return S_OK;
    }
    [[nodiscard]] bool wait() const { return WaitForSingleObject(done_.get(), kActivationMs) == WAIT_OBJECT_0; }

private:
    Handle done_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
};

/// The sound of one process and those it started, whichever output it goes to.
HRESULT activate_process(DWORD process, ComPtr<IAudioClient>& client) {
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = process;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE;
    PROPVARIANT value{};
    value.vt = VT_BLOB;
    value.blob.cbSize = sizeof(params);
    value.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    const auto handler = Microsoft::WRL::Make<Activation>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    if (const auto result = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &value,
                                                        handler.Get(), &operation);
        FAILED(result))
        return result;
    if (!handler->wait()) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    HRESULT outcome = E_FAIL;
    ComPtr<IUnknown> made;
    if (const auto result = operation->GetActivateResult(&outcome, &made); FAILED(result)) return result;
    return FAILED(outcome) ? outcome : made.As(&client);
}

}  // namespace

// Everything here is only used on the thread, except where it says otherwise.
struct AudioCapture::Impl {
    AudioCallback on_audio;
    LinkCallback on_links;
    CaptureTarget target;
    std::shared_ptr<Signals> signals = std::make_shared<Signals>();
    std::atomic<bool> lost = false;  // read from anywhere

    /// A device, and a way to see what programs do with it.
    struct Device {
        std::wstring id;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioSessionManager2> manager;
        std::wstring adapter;  // the same for the two ends of a virtual cable
        bool physical = true;
    };

    /// Something we listen to.
    struct Stream {
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> reader;
        std::vector<float> waiting;  // to be mixed with the others
        Clock::time_point heard;
    };

    /// What a stream comes from: a device, or a process.
    struct Origin {
        std::wstring device;
        DWORD process = 0;
        auto operator<=>(const Origin&) const = default;
    };

    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<Listener> listener;
    std::vector<Device> outputs;
    std::vector<Device> inputs;
    std::wstring default_output;
    std::wstring default_input;
    std::map<DWORD, Program> programs;  // that have a session
    std::map<Origin, Stream> streams;
    std::map<Origin, Clock::time_point> failed;  // when to try again
    std::vector<float> mix;
    Clock::time_point scanned;
    int reported_links = -1;

    std::jthread thread;  // last: it ends before the rest goes away

    Impl(CaptureTarget t, AudioCallback audio, LinkCallback links)
        : on_audio(std::move(audio)), on_links(std::move(links)), target(std::move(t)) {
        std::promise<void> ready;
        auto connected = ready.get_future();
        thread = std::jthread([this, ready = std::move(ready)](const std::stop_token& stop) mutable {
            const ComScope com;
            try {
                connect();
            } catch (...) {
                enumerator.Reset();
                ready.set_exception(std::current_exception());
                return;
            }
            ready.set_value();
            run(stop);
            disconnect();
        });
        connected.get();
    }

    ~Impl() {
        thread.request_stop();
        SetEvent(signals->wake.get());
        thread.join();
    }

    void connect() {
        enumerator = make_enumerator();
        listener = Microsoft::WRL::Make<Listener>(signals);
        enumerator->RegisterEndpointNotificationCallback(listener.Get());
    }

    void disconnect() {
        streams.clear();
        forget(outputs);
        forget(inputs);
        enumerator->UnregisterEndpointNotificationCallback(listener.Get());
        listener.Reset();
        enumerator.Reset();
    }

    void run(const std::stop_token& stop) {
        while (!stop.stop_requested() && !lost) {
            const bool changed = signals->devices_changed || signals->sessions_changed;
            if (changed || Clock::now() - scanned >= kRescan) {
                scanned = Clock::now();
                signals->sessions_changed = false;
                if (signals->devices_changed.exchange(false)) list_devices();
                update_streams();
            }
            for (auto stream = streams.begin(); stream != streams.end();) {
                if (read(stream->second)) {
                    ++stream;
                } else {  // unplugged, or set to another format: see what there is now
                    stream = streams.erase(stream);
                    signals->devices_changed = true;
                }
            }
            deliver();
            WaitForSingleObject(signals->wake.get(), streams.empty() ? kIdleMs : kPollMs);
        }
    }

    void forget(std::vector<Device>& list) {
        for (const auto& each : list)
            if (each.manager) each.manager->UnregisterSessionNotification(listener.Get());
        list.clear();
    }

    void list_devices() {
        forget(outputs);
        forget(inputs);
        default_output = default_device(*enumerator.Get(), eRender);
        default_input = default_device(*enumerator.Get(), eCapture);
        const auto fill = [&](std::vector<Device>& list, EDataFlow flow, bool with_sessions) {
            for (auto& found : devices(*enumerator.Get(), flow)) {
                Device entry;
                entry.id = id_of(*found.Get());
                entry.adapter = property(*found.Get(), PKEY_DeviceInterface_FriendlyName);
                const auto bus = property(*found.Get(), PKEY_Device_EnumeratorName);
                entry.physical = bus != L"ROOT" && bus != L"SWD";
                if (with_sessions && SUCCEEDED(found->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &entry.manager))) {
                    entry.manager->RegisterSessionNotification(listener.Get());
                    (void)sessions(*entry.manager.Get());  // it only starts to tell us about new ones after this
                }
                entry.device = std::move(found);
                list.push_back(std::move(entry));
            }
        };
        const bool microphone = target.kind == CaptureTarget::Kind::microphone;
        fill(outputs, eRender, !microphone);
        fill(inputs, eCapture, target.kind == CaptureTarget::Kind::system);
    }

    [[nodiscard]] std::set<Origin> wanted() {
        switch (target.kind) {
            case CaptureTarget::Kind::system: return wanted_outputs();
            case CaptureTarget::Kind::app: return wanted_processes();
            case CaptureTarget::Kind::microphone: break;
        }
        for (const auto& input : inputs) {
            const auto label = to_utf8(property(*input.device.Get(), PKEY_Device_FriendlyName));
            if (target.name.empty() ? input.id == default_input
                                    : to_utf8(input.id) == target.name || equals_ignoring_case(label, target.name))
                return {{input.id, 0}};
        }
        return {};
    }

    /// The default output, and others while something plays to them.
    [[nodiscard]] std::set<Origin> wanted_outputs() const {
        std::map<std::wstring, std::set<DWORD>> playing;  // by output
        for (const auto& output : outputs) {
            if (!output.manager) continue;
            for (const auto& session : sessions(*output.manager.Get()))
                if (session.active) playing[output.id].insert(session.process);
        }
        std::set<Origin> result;
        for (const auto& output : outputs) {
            if (output.id == default_output) {
                result.insert({output.id, 0});
                continue;
            }
            const auto passed_on = relays(output, playing);
            if (std::ranges::any_of(playing[output.id], [&](DWORD process) { return !passed_on.contains(process); }))
                result.insert({output.id, 0});
        }
        return result;
    }

    /// The programs that hand on to `output` what is played to a virtual one, as
    /// mixers and equalisers do: they record from the virtual device's other end.
    /// We hear that sound where it goes in, so hearing it here too would repeat it.
    [[nodiscard]] std::set<DWORD> relays(const Device& output, const std::map<std::wstring, std::set<DWORD>>& playing) const {
        std::set<DWORD> result;
        for (const auto& input : inputs) {
            if (input.physical || !input.manager) continue;
            const bool fed = std::ranges::any_of(outputs, [&](const Device& other) {
                return other.id != output.id && other.adapter == input.adapter && (other.id == default_output || playing.contains(other.id));
            });
            if (!fed) continue;
            for (const auto& session : sessions(*input.manager.Get()))
                if (session.active) result.insert(session.process);
        }
        return result;
    }

    /// Those of the app that have sound open, even if it's paused: starting to
    /// listen takes a moment, and we'd miss the first words.
    [[nodiscard]] std::set<Origin> wanted_processes() {
        std::set<DWORD> present;
        for (const auto& output : outputs) {
            if (!output.manager) continue;
            for (const auto& session : sessions(*output.manager.Get())) present.insert(session.process);
        }
        std::erase_if(programs, [&](const auto& program) { return !present.contains(program.first); });
        std::set<DWORD> chosen;
        for (const auto process : present) {
            auto known = programs.find(process);
            if (known == programs.end()) known = programs.emplace(process, look_up(process)).first;
            if (equals_ignoring_case(known->second.name, target.name)) chosen.insert(process);
        }
        std::set<Origin> result;
        for (const auto process : chosen) {
            // Listening to a process includes those it started.
            const auto& ancestors = programs.at(process).ancestors;
            if (std::ranges::none_of(ancestors, [&](DWORD ancestor) { return chosen.contains(ancestor); })) result.insert({{}, process});
        }
        return result;
    }

    /// Makes the streams match the target. Safe to call at any time.
    void update_streams() {
        const auto origins = wanted();
        std::erase_if(streams, [&](const auto& stream) { return !origins.contains(stream.first); });
        std::erase_if(failed, [&](const auto& entry) { return !origins.contains(entry.first) || Clock::now() >= entry.second; });
        for (const auto& origin : origins) {
            if (streams.contains(origin) || failed.contains(origin)) continue;
            Stream stream;
            if (const auto result = open(origin, stream); SUCCEEDED(result)) {
                streams.emplace(origin, std::move(stream));
            } else {
                if (service_gone(result)) lost = true;
                failed[origin] = Clock::now() + kRetry;
            }
        }
        if (const int count = static_cast<int>(streams.size()); count != reported_links) {
            reported_links = count;
            if (on_links) on_links(count);
        }
    }

    HRESULT open(const Origin& origin, Stream& stream) const {
        // Windows converts, and mixes down to one channel, by itself.
        DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        HRESULT result = E_FAIL;
        if (origin.process != 0) {
            result = activate_process(origin.process, stream.client);
            flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        } else {
            const bool microphone = target.kind == CaptureTarget::Kind::microphone;
            const auto& list = microphone ? inputs : outputs;
            const auto found = std::ranges::find(list, origin.device, &Device::id);
            if (found == list.end()) return E_FAIL;
            result = found->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &stream.client);
            if (!microphone) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
        }
        if (FAILED(result)) return result;
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 1;
        format.nSamplesPerSec = kSampleRate;
        format.wBitsPerSample = 32;
        format.nBlockAlign = sizeof(float);
        format.nAvgBytesPerSec = kSampleRate * sizeof(float);
        if (result = stream.client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBuffer, 0, &format, nullptr); FAILED(result)) return result;
        if (result = stream.client->GetService(IID_PPV_ARGS(&stream.reader)); FAILED(result)) return result;
        return stream.client->Start();
    }

    /// Fetches what has arrived. False if the stream has ended.
    bool read(Stream& stream) {
        while (true) {
            UINT32 frames = 0;
            BYTE* data = nullptr;
            DWORD flags = 0;
            const auto result = stream.reader->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (result == AUDCLNT_S_BUFFER_EMPTY) return true;
            if (FAILED(result)) {
                if (service_gone(result)) lost = true;
                return false;
            }
            const auto* samples = reinterpret_cast<const float*>(data);
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT) stream.waiting.insert(stream.waiting.end(), frames, 0.0F);
            else stream.waiting.insert(stream.waiting.end(), samples, samples + frames);
            if (frames > 0) stream.heard = Clock::now();
            stream.reader->ReleaseBuffer(frames);
        }
    }

    /// Adds the streams up, as far as all that are playing have arrived.
    void deliver() {
        const auto now = Clock::now();
        std::optional<std::size_t> ready;
        std::size_t most = 0;
        for (const auto& [_, stream] : streams) {
            most = std::max(most, stream.waiting.size());
            if (stream.waiting.empty() && now - stream.heard > kSilentAfter) continue;
            ready = std::min(ready.value_or(stream.waiting.size()), stream.waiting.size());
        }
        const auto size = std::max(ready.value_or(0), most > kMaxLead ? most - kMaxLead : 0);
        if (size == 0) return;
        mix.assign(size, 0.0F);
        for (auto& [_, stream] : streams) {
            const auto part = std::min(size, stream.waiting.size());
            for (std::size_t i = 0; i < part; ++i) mix[i] += stream.waiting[i];
            stream.waiting.erase(stream.waiting.begin(), stream.waiting.begin() + static_cast<std::ptrdiff_t>(part));
        }
        if (on_audio) on_audio(mix);
    }
};

AudioCapture::AudioCapture(CaptureTarget target, AudioCallback on_audio, LinkCallback on_links)
    : impl_(std::make_unique<Impl>(std::move(target), std::move(on_audio), std::move(on_links))) {}

AudioCapture::~AudioCapture() = default;

bool AudioCapture::disconnected() const { return impl_->lost; }

Sources AudioCapture::list_sources() {
    const ComScope com;
    const auto enumerator = make_enumerator();
    std::map<std::string, int> counts;
    std::map<DWORD, std::string> names;
    for (const auto& output : devices(*enumerator.Get(), eRender)) {
        ComPtr<IAudioSessionManager2> manager;
        if (FAILED(output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager))) continue;
        for (const auto& session : sessions(*manager.Get())) {
            auto name = names.find(session.process);
            if (name == names.end()) name = names.emplace(session.process, look_up(session.process).name).first;
            if (!name->second.empty()) ++counts[name->second];
        }
    }
    Sources sources;
    for (const auto& [name, streams] : counts) sources.apps.push_back({name, streams});
    for (const auto& input : devices(*enumerator.Get(), eCapture))
        sources.microphones.push_back({to_utf8(id_of(*input.Get())), to_utf8(property(*input.Get(), PKEY_Device_FriendlyName))});
    std::ranges::sort(sources.microphones, {}, &MicrophoneInfo::label);
    return sources;
}

}  // namespace captionear
