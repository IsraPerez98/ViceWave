// Reuse the production route inspection and WASAPI process activation.
// The packaged mod's game helper is built separately and remains unchanged.
#define main existingSpatialMain
#include "SpatialAudio.cpp"
#undef main

namespace setup_audio {
constexpr WAVEFORMATEX pcmFormat{WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};

std::wstring idOf(IMMDevice* device) {
    if (!device) return {};
    LPWSTR value = nullptr;
    if (FAILED(device->GetId(&value))) return {};
    std::wstring id(value);
    CoTaskMemFree(value);
    return id;
}

std::string nameOf(IMMDevice& device) {
    ComPtr<IPropertyStore> store;
    PROPVARIANT value{};
    std::wstring label;
    if (SUCCEEDED(device.OpenPropertyStore(STGM_READ, &store)) &&
        SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
        label = value.pwszVal;
    PropVariantClear(&value);
    for (auto& ch : label)
        if (ch < 32 || ch == 127) ch = L' ';
    const auto length = WideCharToMultiByte(CP_UTF8, 0, label.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return "(unnamed output)";
    std::string text(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, label.c_str(), -1, text.data(), length, nullptr, nullptr);
    text.pop_back();
    return text;
}

bool spotifyRunning() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        // Any app in [AudioRouting] SourceApp counts (Spotify, Spotifast...); a blank list means any app.
        if (g_sourceApp.empty() ? !excludedSource(entry.szExeFile) : sourceMatches(entry.szExeFile)) { found = true; break; }
    }
    CloseHandle(snapshot);
    return found;
}

int report(unsigned code, HRESULT hr = S_OK, UINT64 played = 0) {
    std::printf("AudioCheck status=%u hr=%08lx played=%llu\n", code, hr, played);
    return static_cast<int>(code);
}

int routeStatus(const AudioRouting::Endpoints& route) {
    if (route.output.empty()) return 20;
    if (!route.sessionsComplete) return 21;
    if (!route.targetProcess && !route.otherProcess) return spotifyRunning() ? 23 : 22;
    if (route.targetProcess && !route.otherProcess) return 0;
    return route.observedAlternative.empty() ? 24 : 25;
}

int inventory(IMMDeviceEnumerator& devices, const AudioRouting::Endpoints& route) {
    std::array<std::wstring, ERole_enum_count> defaults{};
    for (int role = 0; role < ERole_enum_count; ++role) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(devices.GetDefaultAudioEndpoint(eRender, static_cast<ERole>(role), &device)))
            defaults[role] = idOf(device.Get());
    }
    ComPtr<IMMDeviceCollection> endpoints;
    UINT count = 0;
    HRESULT status = devices.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &endpoints);
    if (SUCCEEDED(status)) status = endpoints->GetCount(&count);
    if (FAILED(status)) return report(21, status);
    unsigned alternatives = 0;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(endpoints->Item(i, &device))) continue;
        const auto id = idOf(device.Get());
        if (id.empty()) continue;
        const bool windows = id == defaults[eMultimedia];
        const bool output = id == route.output;
        const bool alternate = !output && std::find(defaults.begin(), defaults.end(), id) == defaults.end();
        const char* role = windows ? "main" : output ? "output" : alternate ? "alternate" : "reserved";
        alternatives += alternate ? 1u : 0u;
        HRESULT sessionStatus = S_OK;
        const auto session = spotifySession(device.Get(), sessionStatus);
        std::printf("Device\t%s\t%d\t%s\n", role,
            session != 0 && session != 0xffffffff && SUCCEEDED(sessionStatus), nameOf(*device.Get()).c_str());
    }
    std::printf("Route spotify=%d devices=%u alternatives=%u spotifyOnSink=%d otherSpotify=%d\n",
        spotifyRunning(), count, alternatives, !!route.targetProcess, !!route.otherProcess);
    const auto routeCode = routeStatus(route);
    report(!alternatives && (routeCode == 24 || routeCode == 25 || routeCode == 0) ? 28 : routeCode, route.scanError);
    return 0; // Inventory also succeeds when the user has not configured audio.
}

int preview(IMMDeviceEnumerator& devices, AudioRouting& routing, const AudioRouting::Endpoints& route) {
    if (const int code = routeStatus(route)) return report(code, route.scanError);
    ComPtr<IAudioClient> capture;
    ComPtr<IAudioCaptureClient> reader;
    HRESULT hr = openProcessCapture(route.targetProcess, capture);
    if (SUCCEEDED(hr)) hr = capture->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
        2000000, 0, &pcmFormat, nullptr);
    if (SUCCEEDED(hr)) hr = capture->GetService(IID_PPV_ARGS(&reader));
    if (FAILED(hr)) return report(30, hr);

    ComPtr<IXAudio2> audio;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* voice = nullptr;
    // Keep the PCM slots alive until DestroyVoice has released the queue.
    std::array<std::array<short, 16384>, 4> slots{};
    hr = XAudio2Create(&audio);
    if (SUCCEEDED(hr)) hr = audio->CreateMasteringVoice(&master, 2, 44100, 0, route.output.c_str());
    if (SUCCEEDED(hr)) hr = audio->CreateSourceVoice(&voice, &pcmFormat);
    if (SUCCEEDED(hr)) hr = voice->Start();
    int result = FAILED(hr) ? 31 : 0;
    if (!result && FAILED(hr = capture->Start())) result = 30;
    unsigned queued = 0;
    unsigned activeFrames = 0;
    const auto start = GetTickCount64();
    ULONGLONG nextCheck = start;
    while (!result && GetTickCount64() - start < 3500) {
        const auto now = GetTickCount64();
        if (now >= nextCheck) {
            const auto current = routing.inspect(devices);
            if (!current.sessionsComplete || current.output != route.output ||
                current.sink != route.sink || current.targetProcess != route.targetProcess || current.otherProcess) {
                hr = current.scanError;
                result = 32;
                break;
            }
            nextCheck = now + 250;
        }
        UINT32 frames = 0;
        while (SUCCEEDED(hr = reader->GetNextPacketSize(&frames)) && frames) {
            BYTE* packet = nullptr;
            DWORD flags = 0;
            hr = reader->GetBuffer(&packet, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) { result = 30; break; }
            XAUDIO2_VOICE_STATE state{};
            voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            HRESULT submit = S_OK;
            auto& slot = slots[queued % slots.size()];
            if (state.BuffersQueued < 3 && frames <= slot.size() / 2 && packet && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                const auto* pcm = reinterpret_cast<const short*>(packet);
                // Keep the real stereo signal with a low test level.
                const auto samples = frames * 2;
                bool signal = false;
                for (UINT32 i = 0; i < samples; ++i) {
                    slot[i] = static_cast<short>(pcm[i] * 0.18f);
                    signal = signal || std::abs(int(pcm[i])) > 8;
                }
                if (signal) {
                    XAUDIO2_BUFFER buffer{};
                    buffer.AudioBytes = frames * pcmFormat.nBlockAlign;
                    buffer.pAudioData = reinterpret_cast<const BYTE*>(slot.data());
                    submit = voice->SubmitSourceBuffer(&buffer);
                    if (SUCCEEDED(submit)) { ++queued; activeFrames += frames; }
                }
            }
            hr = reader->ReleaseBuffer(frames);
            if (FAILED(submit)) { result = 31; hr = submit; break; }
            if (FAILED(hr)) { result = 30; break; }
        }
        if (FAILED(hr) && !result) result = 30;
        if (!result) Sleep(10);
    }
    if (capture) capture->Stop();
    XAUDIO2_VOICE_STATE state{};
    if (voice) {
        voice->GetState(&state);
        voice->DestroyVoice();
    }
    if (master) master->DestroyVoice();
    if (!result && activeFrames < 2205) result = 33;
    if (!result && state.SamplesPlayed < 2205) result = 34;
    return report(result, hr, state.SamplesPlayed);
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    const std::wstring_view action(argv[1]);
    if (action != L"--inventory" && action != L"--preview" && action != L"--confirm") return 2;
    {
        wchar_t source[MAX_PATH]{};
        GetPrivateProfileStringW(L"AudioRouting", L"SourceApp", L"", source, MAX_PATH, argv[2]);
        g_sourceApp = source;
        while (!g_sourceApp.empty() && (g_sourceApp.back() == L' ' || g_sourceApp.back() == L'\t')) g_sourceApp.pop_back();
    }
    auto hr = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(hr)) return setup_audio::report(21, hr);
    int result = 0;
    {
        AudioRouting routing(argv[2], false);
        ComPtr<IMMDeviceEnumerator> devices;
        hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices));
        if (FAILED(hr)) result = setup_audio::report(21, hr);
        else {
            const auto route = routing.inspect(*devices.Get());
            if (action == L"--inventory") result = setup_audio::inventory(*devices.Get(), route);
            else if (action == L"--confirm") {
                const bool confirmed = routing.confirmAssignedRoute(*devices.Get(), argv[2]);
                const auto code = setup_audio::routeStatus(route);
                result = setup_audio::report(confirmed ? 0 : code == 22 || code == 23 || code == 24 ? code : 26,
                                             route.scanError);
            } else result = setup_audio::preview(*devices.Get(), routing, route);
        }
    }
    RoUninitialize();
    return result;
}
