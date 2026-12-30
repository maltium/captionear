// Plays a 16 kHz mono 16-bit WAV file, for the capture tests on Windows. Copies of
// this program under other names count as other apps.
// Usage: play_wav FILE [part of an output's name]
#include "wav.hpp"

#include <windows.h>
// After windows.h, which they build on.
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
// Last: the first of these makes the keys in the second part of this file.
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using Microsoft::WRL::ComPtr;

void check(HRESULT result, const char* what) {
    if (FAILED(result)) throw std::runtime_error(std::string(what) + " failed: " + std::to_string(result));
}

ComPtr<IMMDevice> output(const std::wstring& part_of_name) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)), "the sound service");
    ComPtr<IMMDevice> device;
    if (part_of_name.empty()) {
        check(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device), "the default output");
        return device;
    }
    ComPtr<IMMDeviceCollection> all;
    UINT count = 0;
    check(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all), "listing the outputs");
    check(all->GetCount(&count), "listing the outputs");
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IPropertyStore> properties;
        PROPVARIANT name;
        PropVariantInit(&name);
        check(all->Item(i, &device), "an output");
        check(device->OpenPropertyStore(STGM_READ, &properties), "an output's name");
        check(properties->GetValue(PKEY_Device_FriendlyName, &name), "an output's name");
        const bool found = name.vt == VT_LPWSTR && std::wstring(name.pwszVal).find(part_of_name) != std::wstring::npos;
        PropVariantClear(&name);
        if (found) return device;
    }
    throw std::runtime_error("there is no such output");
}

void play(const std::vector<float>& samples, IMMDevice& device) {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> writer;
    check(device.Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client), "opening the output");
    WAVEFORMATEX format{};
    format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
    format.nChannels = 1;
    format.nSamplesPerSec = captionear::kSampleRate;
    format.wBitsPerSample = 32;
    format.nBlockAlign = sizeof(float);
    format.nAvgBytesPerSec = captionear::kSampleRate * sizeof(float);
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             5'000'000, 0, &format, nullptr), "setting up the output");
    check(client->GetService(IID_PPV_ARGS(&writer)), "setting up the output");
    UINT32 size = 0;
    check(client->GetBufferSize(&size), "setting up the output");
    check(client->Start(), "playing");
    for (std::size_t done = 0; done < samples.size();) {
        UINT32 queued = 0;
        check(client->GetCurrentPadding(&queued), "playing");
        const auto part = static_cast<UINT32>(std::min<std::size_t>(size - queued, samples.size() - done));
        BYTE* data = nullptr;
        if (part > 0) {
            check(writer->GetBuffer(part, &data), "playing");
            std::memcpy(data, samples.data() + done, part * sizeof(float));
            check(writer->ReleaseBuffer(part, 0), "playing");
            done += part;
        }
        Sleep(50);
    }
    for (UINT32 queued = 1; queued > 0; Sleep(20)) check(client->GetCurrentPadding(&queued), "playing");
    check(client->Stop(), "playing");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "COM");
    try {
        play(captionear::read_wav(argv[1]), *output(argc > 2 ? argv[2] : L"").Get());
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
