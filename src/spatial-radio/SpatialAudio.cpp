#include <windows.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <xaudio2.h>
#include <wrl.h>
#include <cstdio>
#include <cmath>
#include <array>
#include <algorithm>
#include <vector>
#include <string_view>
#include <atomic>
#include <thread>
#include <tlhelp32.h>
#include "SpatialMix.h"
#include "SpatialBridge.h"
#include "SpatialProcessor.h"
#include "FolderPlayer.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::ClassicCom;

class Completion final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
    IActivateAudioInterfaceCompletionHandler, Microsoft::WRL::FtmBase> {
public:
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result = E_PENDING;
    ComPtr<IAudioClient> client;
    ~Completion() { if (event) CloseHandle(event); }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        ComPtr<IUnknown> device;
        HRESULT activation = E_FAIL;
        const HRESULT status = operation->GetActivateResult(&activation, &device);
        result = FAILED(status) ? status : activation;
        if (SUCCEEDED(result)) result = device.As(&client);
        SetEvent(event);
        return S_OK;
    }
};

bool checkMutedCapture(IAudioClient* capture, IMMDeviceEnumerator* devices, const wchar_t* sink = nullptr) {
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioClient> render;
    const HRESULT endpointStatus = sink ? devices->GetDevice(sink, &endpoint)
                                        : devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint);
    if (FAILED(endpointStatus) ||
        FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                 reinterpret_cast<void**>(render.GetAddressOf())))) return false;
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    constexpr DWORD convert = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    GUID session{};
    CoCreateGuid(&session);
    HRESULT status = render->Initialize(AUDCLNT_SHAREMODE_SHARED, convert, 2000000, 0, &format, &session);
    if (SUCCEEDED(status)) status = capture->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                                      2000000, 0, &format, nullptr);
    std::printf("PCM stream initialization=%08lx\n", status);
    if (FAILED(status)) return false;
    ComPtr<IAudioRenderClient> writer;
    ComPtr<IAudioCaptureClient> reader;
    ComPtr<ISimpleAudioVolume> volume;
    if (FAILED(render->GetService(IID_PPV_ARGS(&writer))) || FAILED(capture->GetService(IID_PPV_ARGS(&reader))) ||
        FAILED(render->GetService(IID_PPV_ARGS(&volume)))) return false;
    UINT32 capacity = 0;
    if (FAILED(render->GetBufferSize(&capacity)) || !capacity) return false;
    if (FAILED(capture->Start())) return false;
    if (FAILED(render->Start())) {
        capture->Stop();
        return false;
    }
    unsigned phase = 0;
    bool audibleCapture = false;
    constexpr BOOL muteStates[]{FALSE, TRUE};
    for (BOOL muted : muteStates) {
        if (sink && muted) break;
        double energy = 0;
        unsigned packets = 0;
        if (FAILED(volume->SetMute(muted, nullptr))) break;
        for (unsigned step=0; step<65; ++step) {
            UINT32 padding = 0;
            BYTE* data = nullptr;
            if (SUCCEEDED(render->GetCurrentPadding(&padding)) && padding <= capacity) {
                const auto queued = capacity-padding;
                if (queued && SUCCEEDED(writer->GetBuffer(queued, &data))) {
                    auto* pcm = reinterpret_cast<short*>(data);
                    for (UINT32 i=0; i<queued; ++i) {
                        const auto sample = static_cast<short>(64.0 * std::sin(phase++ * (6.283185307179586 / 100.0)));
                        pcm[2*i]=pcm[2*i+1]=sample;
                    }
                    writer->ReleaseBuffer(queued, 0);
                }
            }
            UINT32 frames = 0;
            while (SUCCEEDED(reader->GetNextPacketSize(&frames)) && frames) {
                DWORD flags = 0;
                if (FAILED(reader->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                if (step >= 20) {
                    ++packets;
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                        const auto* pcm = reinterpret_cast<const short*>(data);
                        for (UINT32 i=0;i<2*frames;++i) energy += double(pcm[i])*pcm[i];
                    }
                }
                if (FAILED(reader->ReleaseBuffer(frames))) break;
            }
            Sleep(10);
        }
        std::printf("Session muted=%d packets=%u captured energy=%.0f\n", muted, packets, energy);
        if (!muted) audibleCapture = packets && energy > 1000000.0;
    }
    render->Stop();
    capture->Stop();
    return audibleCapture;
}

// [AudioRouting] SourceApp: blank = any app on the silent output, or one exe name. Read at start.
std::wstring g_sourceApp;

// The game and this mod are never a source.
bool excludedSource(const wchar_t* exe) {
    const wchar_t* never[] = {L"larp", L"vodka", L"game_scarlett", L"victory", L"darner", L"audiodg",
                              L"SpotifySpatialAudio", L"SpotifyRadioMetadata"};
    for (const wchar_t* prefix : never)
        if (_wcsnicmp(exe, prefix, wcslen(prefix)) == 0) return true;
    return false;
}
bool sourceMatches(const wchar_t* exe) {
    if (excludedSource(exe)) return false;
    if (g_sourceApp.empty()) return true;
    size_t start = 0;  // a list: "Spotify.exe, spotifast.exe"
    while (start <= g_sourceApp.size()) {
        size_t end = g_sourceApp.find(L',', start);
        if (end == std::wstring::npos) end = g_sourceApp.size();
        size_t a = start, b = end;
        while (a < b && iswspace(g_sourceApp[a])) ++a;
        while (b > a && iswspace(g_sourceApp[b - 1])) --b;
        if (b > a && _wcsicmp(exe, g_sourceApp.substr(a, b - a).c_str()) == 0) return true;
        start = end + 1;
    }
    return false;
}

DWORD spotifyParent(DWORD first, DWORD second, const wchar_t* exe) {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    std::vector<std::pair<DWORD, DWORD>> parents;
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    for (BOOL more = Process32FirstW(snapshot, &process); more; more = Process32NextW(snapshot, &process)) {
        if (!_wcsicmp(process.szExeFile, exe)) {
            parents.emplace_back(process.th32ProcessID, process.th32ParentProcessID);
        }
    }
    CloseHandle(snapshot);
    const auto root = [&](DWORD pid) {
        for (size_t depth = 0; depth < parents.size(); ++depth) {
            auto current = std::find_if(parents.begin(), parents.end(), [pid](const auto& entry) {
                return entry.first == pid;
            });
            if (current == parents.end()) return DWORD{0};
            auto parent = std::find_if(parents.begin(), parents.end(), [current](const auto& entry) {
                return entry.first == current->second;
            });
            if (parent == parents.end()) return pid;
            pid = parent->first;
        }
        return DWORD{0};
    };
    const DWORD rootPid = root(first);
    return rootPid == root(second) ? rootPid : 0;
}

DWORD spotifySession(IMMDevice* endpoint, HRESULT& failure) {
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    failure = endpoint->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                 reinterpret_cast<void**>(manager.GetAddressOf()));
    if (SUCCEEDED(failure)) failure = manager->GetSessionEnumerator(&sessions);
    if (FAILED(failure)) return 0xffffffff;
    int count = 0;
    failure = sessions->GetCount(&count);
    if (FAILED(failure)) return 0xffffffff;
    DWORD result = 0;
    wchar_t resultExe[MAX_PATH]{};
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> session;
        ComPtr<IAudioSessionControl2> process;
        DWORD pid = 0, size = MAX_PATH;
        wchar_t path[MAX_PATH]{};
        AudioSessionState state{};
        if (FAILED(sessions->GetSession(i, &session)) || FAILED(session->GetState(&state)) ||
            state != AudioSessionStateActive || FAILED(session.As(&process)) ||
            FAILED(process->GetProcessId(&pid)) || !pid) continue;
        const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!handle) continue;
        const BOOL found = QueryFullProcessImageNameW(handle, 0, path, &size);
        CloseHandle(handle);
        if (!found) continue;
        const wchar_t* slash = wcsrchr(path, L'\\');
        const wchar_t* exe = slash ? slash + 1 : path;
        if (sourceMatches(exe)) {
            if (!result) { result = pid; wcscpy_s(resultExe, exe); }
            else if (result != pid) {
                if (_wcsicmp(resultExe, exe) != 0) return 0xffffffff;  // two different apps: not one clear source
                result = spotifyParent(result, pid, exe);
                if (!result) return 0xffffffff;
            }
        }
    }
    return result;
}

#include "AudioRouting.h"
#include "AudioDiagnostics.h"

HRESULT openProcessCapture(DWORD pid, ComPtr<IAudioClient>& capture) {
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams = {pid, PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE};
    PROPVARIANT args{};
    args.vt = VT_BLOB;
    args.blob = {sizeof(params), reinterpret_cast<BYTE*>(&params)};
    auto completion = Microsoft::WRL::Make<Completion>();
    if (!completion || !completion->event) return E_OUTOFMEMORY;
    ComPtr<IActivateAudioInterfaceAsyncOperation> operation;
    HRESULT status = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
                                                  &args, completion.Get(), &operation);
    if (SUCCEEDED(status)) {
        const DWORD wait = WaitForSingleObject(completion->event, 5000);
        if (wait != WAIT_OBJECT_0) std::printf("[diag] WASAPI activation wait=%lu\n", wait);
        status = wait == WAIT_OBJECT_0 ? completion->result : E_ABORT;
    }
    if (SUCCEEDED(status)) capture = completion->client;
    return status;
}

int checkSpotifyRoute(AudioRouting& routing, SpatialBridge* spatial, HANDLE game, int& previousStatus,
                      std::wstring& checkedSink, bool& sinkCaptures) {
    ComPtr<IMMDeviceEnumerator> devices;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&devices)))) return 1;
    const auto endpoints = routing.inspect(*devices.Get());
    if (!endpoints.sessionsComplete) {
        if (previousStatus != 4) std::printf("Spatial Spotify disabled: endpoint sessions could not be verified (%08lx).\n",
                                            endpoints.scanError);
        previousStatus = 4;
        return 3;
    }
    if (!routing.releaseIfDifferent(endpoints.sink)) return 3;
    if (endpoints.output.empty() || endpoints.sink.empty()) {
        if (previousStatus != 3)
            std::printf("Spatial Spotify disabled: no verified silent output. If Spotify is assigned to a separate "
                        "physically silent output, close LARP and run the audio setup step in README.txt.\n");
        previousStatus = 3;
        return 3;
    }
    if (endpoints.otherProcess || !endpoints.targetProcess) {
        if (endpoints.otherProcess && !endpoints.targetProcess && routing.autoRouting()) {
            if (checkedSink != endpoints.sink) {
                checkedSink = endpoints.sink;
                ComPtr<IAudioClient> capture;
                sinkCaptures = SUCCEEDED(openProcessCapture(GetCurrentProcessId(), capture)) &&
                    checkMutedCapture(capture.Get(), devices.Get(), endpoints.sink.c_str());
                if (!sinkCaptures) std::printf("Muted endpoint did not preserve process capture. Spotify route unchanged.\n");
            }
            const auto confirmed = routing.inspect(*devices.Get());
            if (sinkCaptures && confirmed.sessionsComplete && confirmed.sink == endpoints.sink &&
                confirmed.otherProcess == endpoints.otherProcess && !confirmed.targetProcess &&
                WaitForSingleObject(game, 0) == WAIT_TIMEOUT) {
                routing.redirect(endpoints.otherProcess, endpoints.sink);
            }
        }
        if (previousStatus != 2)
            std::printf("Waiting for an exclusive Spotify session on the silent endpoint.\n");
        previousStatus = 2;
        return 3;
    }
    const DWORD spotify = endpoints.targetProcess;
    previousStatus = 0;
    logMixFormat(*devices.Get(), endpoints.output, "output");
    logMixFormat(*devices.Get(), endpoints.sink, "alternate");
    ComPtr<IXAudio2> audio;
    IXAudio2MasteringVoice* master = nullptr;
    HRESULT status = XAudio2Create(&audio);
    if (SUCCEEDED(status)) status = audio->CreateMasteringVoice(&master, 2, 44100, 0, endpoints.output.c_str());
    if (FAILED(status)) {
        std::printf("Could not open the main Windows output for XAudio2 (%08lx).\n", status);
        return 4;
    }
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    IXAudio2SourceVoice* source = nullptr;
    status = audio->CreateSourceVoice(&source, &format);
    unsigned captured = 0, submitted = 0;
    double energy = 0;
    if (SUCCEEDED(status)) {
        ComPtr<IAudioClient> capture;
        status = openProcessCapture(spotify, capture);
        ComPtr<IAudioCaptureClient> reader;
        if (SUCCEEDED(status)) status = capture->Initialize(AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, &format, nullptr);
        if (SUCCEEDED(status)) status = capture->GetService(IID_PPV_ARGS(&reader));
        if (SUCCEEDED(status)) {
            UINT32 bufferFrames = 0;
            REFERENCE_TIME devicePeriod = 0, minimumPeriod = 0;
            const auto bufferResult = capture->GetBufferSize(&bufferFrames);
            const auto periodResult = capture->GetDevicePeriod(&devicePeriod, &minimumPeriod);
            std::printf("[diag] capture_pcm hz=%lu channels=%u bits=%u master_input_hz=44100 "
                "captureBufferFrames=%u bufferHr=%08lx period100ns=%lld periodHr=%08lx "
                "renderQueueLimit=3 renderSlotFrames=8192\n", format.nSamplesPerSec, format.nChannels,
                format.wBitsPerSample, bufferFrames, bufferResult, devicePeriod, periodResult);
            status = capture->Start();
        }
        if (SUCCEEDED(status)) status = source->Start();
        if (SUCCEEDED(status)) std::printf("Spatial Spotify active: verified alternate source and main Windows output.\n");
        std::array<std::array<short, 16384>, 4> buffers{};
        spotify_radio::StereoGain previous{};
        spotify_radio::SpatialProcessor processor(spatial ? spotify_radio::SpatialSettings::load()
                                                          : spotify_radio::SpatialSettings{});
        bool receiverMuted = false;
        AudioDiagnostics diagnostics;
        const HANDLE spotifyProcess = OpenProcess(SYNCHRONIZE, FALSE, spotify);
        const HANDLE stopRouteCheck = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<bool> routeValid{true};
        std::atomic<UINT64> lastRouteUs{0};
        std::thread routeCheck;
        if (SUCCEEDED(status) && stopRouteCheck) {
            try {
                routeCheck = std::thread([&] {
                    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
                        routeValid.store(false, std::memory_order_release);
                        return;
                    }
                    {
                        ComPtr<IMMDeviceEnumerator> routeDevices;
                        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                                   IID_PPV_ARGS(&routeDevices)))) {
                            routeValid.store(false, std::memory_order_release);
                        } else {
                            do {
                                const auto start = AudioDiagnostics::now();
                                const auto current = routing.inspect(*routeDevices.Get());
                                const auto elapsed = diagnostics.micros(AudioDiagnostics::now() - start);
                                lastRouteUs.store(elapsed, std::memory_order_relaxed);
                                if (!current.sessionsComplete || current.sink != endpoints.sink ||
                                    current.output != endpoints.output || current.targetProcess != spotify ||
                                    current.otherProcess) {
                                    routeValid.store(false, std::memory_order_release);
                                    std::printf("[diag] route_abort scanComplete=%d scanHr=%08lx sinkChanged=%d outputChanged=%d "
                                        "spotifyMissing=%d spotifyChanged=%d otherSpotify=%d scanUs=%llu\n",
                                        current.sessionsComplete, current.scanError, current.sink != endpoints.sink,
                                        current.output != endpoints.output, !current.targetProcess,
                                        current.targetProcess && current.targetProcess != spotify, !!current.otherProcess, elapsed);
                                    break;
                                }
                            } while (WaitForSingleObject(stopRouteCheck, 150) == WAIT_TIMEOUT);
                        }
                    }
                    RoUninitialize();
                });
            } catch (...) {
                status = E_FAIL;
            }
        } else if (SUCCEEDED(status)) {
            status = HRESULT_FROM_WIN32(GetLastError());
        }
        for (unsigned step = 0; SUCCEEDED(status) &&
             (game ? WaitForSingleObject(game, 0) == WAIT_TIMEOUT : step < 650); ++step) {
            diagnostics.beginLoop(spatial);
            const auto scanUs = lastRouteUs.exchange(0, std::memory_order_relaxed);
            diagnostics.count.maxRouteUs = (std::max)(diagnostics.count.maxRouteUs, scanUs);
            diagnostics.report();
            if (spatial) {  // RadioVolume can change while playing: the player card's volume control writes it
                static ULONGLONG nextCheck = 0;
                static FILETIME seen{};
                const ULONGLONG now = GetTickCount64();
                if (now >= nextCheck) {
                    nextCheck = now + 400;
                    const auto file = moduleDirectory(nullptr) + L"SpotifyRadio.ini";
                    WIN32_FILE_ATTRIBUTE_DATA attributes{};
                    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attributes) &&
                        CompareFileTime(&attributes.ftLastWriteTime, &seen) != 0) {
                        seen = attributes.ftLastWriteTime;
                        processor.setRadioVolume(spotify_radio::SpatialSettings::load().radioVolume);
                    }
                }
            }
            const bool powerOff = spatial &&
                (InterlockedCompareExchange(&spatial->mode, 0, 0) & receiverOffMode) != 0;
            if (powerOff != receiverMuted) {
                source->SetVolume(powerOff ? 0.0f : 1.0f);
                receiverMuted = powerOff;
            }
            if (spotifyProcess && WaitForSingleObject(spotifyProcess, 0) != WAIT_TIMEOUT) {
                std::printf("[diag] Spotify process exited; capture will be reopened.\n");
                break;
            }
            if (!routeValid.load(std::memory_order_acquire)) {
                status = E_ABORT;
                break;
            }
            UINT32 frames = 0;
            HRESULT nextPacket = S_OK;
            while (SUCCEEDED(nextPacket = reader->GetNextPacketSize(&frames)) && frames) {
                BYTE* data = nullptr;
                DWORD flags = 0;
                UINT64 position = 0;
                status = reader->GetBuffer(&data, &frames, &flags, &position, nullptr);
                if (FAILED(status)) {
                    ++diagnostics.count.captureErrors;
                    std::printf("[diag] WASAPI GetBuffer failed hr=%08lx\n", status);
                    break;
                }
                diagnostics.packet(position, frames, flags);
                ++captured;
                XAUDIO2_VOICE_STATE voice{};
                source->GetState(&voice, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                auto& pcm = buffers[submitted % buffers.size()];
                if (voice.BuffersQueued < 3 && frames <= pcm.size()/2) {
                    const auto gain = spatial ? currentSpatial(*spatial) : spotify_radio::spatialGain(
                        {step < 325 ? -5.0f : 5.0f, 2, 0}, {}, {}, {1,0,0}, false, true);
                    const bool silent = !data || (flags & AUDCLNT_BUFFERFLAGS_SILENT);
                    const auto* input = reinterpret_cast<const short*>(data);
                    if (spatial) {
                        if (!processor.render(silent ? nullptr : input, pcm.data(), frames, gain,
                                              InterlockedCompareExchange(&spatial->mode, 0, 0))) {
                            ++diagnostics.count.quiet;
                            if (FAILED(reader->ReleaseBuffer(frames))) ++diagnostics.count.captureErrors;
                            continue;
                        }
                    } else for (UINT32 frame = 0; frame < frames; ++frame) {
                        const float mono = silent ? 0.0f : (float(input[2*frame]) + input[2*frame+1]) * 0.5f;
                        energy += mono * mono;
                        const float mix = float(frame + 1) / frames;
                        const float left = previous.left + (gain.left - previous.left) * mix;
                        const float right = previous.right + (gain.right - previous.right) * mix;
                        pcm[2*frame] = static_cast<short>(mono * left * 0.15f);
                        pcm[2*frame+1] = static_cast<short>(mono * right * 0.15f);
                    }
                    previous = gain;
                    XAUDIO2_BUFFER buffer{};
                    buffer.AudioBytes = frames * 4;
                    buffer.pAudioData = reinterpret_cast<const BYTE*>(pcm.data());
                    diagnostics.queued(voice.BuffersQueued, powerOff);
                    if (SUCCEEDED(source->SubmitSourceBuffer(&buffer))) {
                        ++submitted;
                        diagnostics.accepted();
                    } else {
                        ++diagnostics.count.submitErrors;
                        diagnostics.count.droppedFrames += frames;
                    }
                } else {
                    diagnostics.queued(voice.BuffersQueued, powerOff);
                    if (voice.BuffersQueued >= 3) ++diagnostics.count.queueFull;
                    else ++diagnostics.count.oversized;
                    diagnostics.count.droppedFrames += frames;
                }
                if (FAILED(reader->ReleaseBuffer(frames))) ++diagnostics.count.captureErrors;
            }
            if (FAILED(nextPacket)) ++diagnostics.count.captureErrors;
            Sleep(10);
        }
        if (stopRouteCheck) SetEvent(stopRouteCheck);
        if (spotifyProcess) CloseHandle(spotifyProcess);
        if (capture) capture->Stop();
        source->DestroyVoice();
        if (routeCheck.joinable()) routeCheck.join();
        if (stopRouteCheck) CloseHandle(stopRouteCheck);
        diagnostics.report(true);
    }
    master->DestroyVoice();
    std::printf("Spotify WASAPI -> XAudio2: hr=%08lx capture=%u output=%u energy=%.0f\n",
                status, captured, submitted, energy);
    return SUCCEEDED(status) && submitted && (spatial || energy > 0) ? 0 : 5;
}

bool checkSpatialProcessor() {
    using namespace spotify_radio;
    const auto config = SpatialSettings::load();
    const auto left = spatialGain({-3, 0, 0}, {}, {}, {1, 0, 0}, false, true, config.range);
    const auto right = spatialGain({3, 0, 0}, {}, {}, {1, 0, 0}, false, true, config.range);
    const auto distant = spatialGain({config.range * 0.8f, 0, 0}, {}, {}, {1, 0, 0}, false, true, config.range);
    if (!(left.left > left.right && right.right > right.left && distant.right < right.right)) return false;
    if (spatialGain({config.range, 0, 0}, {}, {}, {1, 0, 0}, false, true, config.range).right != 0) return false;

    std::array<short, 882> input{}, output{};
    for (size_t i = 0; i < input.size(); i += 2) {
        input[i] = 32767;
        input[i + 1] = -32767;
    }
    auto stressSettings = config;
    stressSettings.interior = 2;
    stressSettings.radioVolume = 1;
    SpatialProcessor processor(stressSettings);
    if (processor.render(input.data(), output.data(), 441, {}, 1)) return false;
    if (!processor.render(input.data(), output.data(), 441, {1, 1}, 1) ||
        std::abs(output[0]) >= std::abs(output[880])) return false;
    for (int block = 0; block < 200; ++block) {
        if (!processor.render(input.data(), output.data(), 441, {1, 1}, 1)) return false;
        if (std::any_of(output.begin(), output.end(), [](short sample) { return std::abs(sample) > 30802; })) return false;
    }
    if (!(output[880] > 0 && output[881] < 0)) return false;
    for (int block = 0; block < 360; ++block) {
        if (!processor.render(input.data(), output.data(), 441, {}, 0)) return true;
    }
    return false;
}

// ---- folder music ([Source] Mode=folder) ------------------------------------------------------------------------------
// The station plays the audio files of a folder instead of recording another app: no silent output needed. The files
// are decoded by FolderPlayer.h and go through the same spatial mixer. The card's buttons reach this over a shared
// memory block, and the song goes back to the card and to the radio wheel's song lines.
bool folderModeSelected(const std::wstring& ini) {
    wchar_t mode[16]{};
    GetPrivateProfileStringW(L"Source", L"Mode", L"app", mode, 16, ini.c_str());
    return _wcsicmp(mode, L"folder") == 0;
}

std::wstring sourceFolder(const std::wstring& ini) {
    wchar_t raw[MAX_PATH]{}, expanded[MAX_PATH]{};
    GetPrivateProfileStringW(L"Source", L"Folder", L"", raw, MAX_PATH, ini.c_str());
    std::wstring s = raw;
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'"')) s.pop_back();
    size_t a = 0;
    while (a < s.size() && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'"')) ++a;
    s = s.substr(a);
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    if (s.empty()) return s;
    return ExpandEnvironmentStringsW(s.c_str(), expanded, MAX_PATH) ? std::wstring(expanded) : s;
}

// The station script's block of the title and artist for the radio wheel (the same layout DesktopBridge.h has).
struct WheelBridge {
    uint32_t magic;
    volatile LONG active;
    volatile LONG64 tick;
    volatile LONG sequence;
    uint32_t titleSize, artistSize;
    volatile LONG pauseStatus;
    char title[192], artist[192];
};
static_assert(sizeof(WheelBridge) == 416 && offsetof(WheelBridge, title) == 32 && offsetof(WheelBridge, artist) == 224);

void publishWheel(WheelBridge& wheel, const std::string& title, const std::string& artist) {
    const LONG sequence = wheel.sequence;
    InterlockedExchange(&wheel.sequence, sequence + 1);  // odd: being written
    MemoryBarrier();
    folder_radio::copyText(wheel.title, sizeof wheel.title, title);
    folder_radio::copyText(wheel.artist, sizeof wheel.artist, artist);
    wheel.titleSize = static_cast<uint32_t>(std::strlen(wheel.title));
    wheel.artistSize = static_cast<uint32_t>(std::strlen(wheel.artist));
    MemoryBarrier();
    InterlockedExchange(&wheel.sequence, sequence + 2);
}

int runFolderMode(DWORD pid, HANDLE game, SpatialBridge* spatial, const std::wstring& ini) {
    std::printf("Folder music mode.\n");
    wchar_t name[80]{};
    swprintf_s(name, L"Local\\LarpRadioFolder-%lu", pid);
    const HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                              sizeof(folder_radio::Bridge), name);
    auto* bridge = mapping ? static_cast<folder_radio::Bridge*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0,
                                                                              sizeof(folder_radio::Bridge))) : nullptr;
    if (!bridge) { std::printf("Could not create the folder bridge (%lu).\n", GetLastError()); return 1; }
    bridge->magic = folder_radio::kMagic;
    wchar_t wheelName[80]{};
    swprintf_s(wheelName, L"Local\\LarpSpotifyRadio-%lu", pid);
    const HANDLE wheelMap = OpenFileMappingW(FILE_MAP_WRITE, FALSE, wheelName);
    auto* wheel = wheelMap ? static_cast<WheelBridge*>(MapViewOfFile(wheelMap, FILE_MAP_WRITE, 0, 0, sizeof(WheelBridge))) : nullptr;
    if (wheel && wheel->magic != 0x53505231) { UnmapViewOfFile(wheel); wheel = nullptr; }

    ComPtr<IXAudio2> audio;
    IXAudio2MasteringVoice* master = nullptr;
    IXAudio2SourceVoice* source = nullptr;
    HRESULT status = XAudio2Create(&audio);
    if (SUCCEEDED(status)) status = audio->CreateMasteringVoice(&master, 2, 44100);
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    if (SUCCEEDED(status)) status = audio->CreateSourceVoice(&source, &format);
    if (SUCCEEDED(status)) status = source->Start();
    if (FAILED(status)) {
        std::printf("Could not open the Windows output for XAudio2 (%08lx).\n", status);
        if (master) master->DestroyVoice();
        return 1;
    }

    folder_radio::Player player;
    spotify_radio::SpatialProcessor processor(spotify_radio::SpatialSettings::load());
    const auto applyIni = [&] {
        const bool shuffle = GetPrivateProfileIntW(L"Source", L"Shuffle", 1, ini.c_str()) != 0;
        const bool sub = GetPrivateProfileIntW(L"Source", L"Subfolders", 1, ini.c_str()) != 0;
        const auto folder = sourceFolder(ini);
        player.configure(folder, shuffle, sub);
        processor.setRadioVolume(spotify_radio::SpatialSettings::load().radioVolume);
        std::printf("Folder: %ls (shuffle=%d subfolders=%d)\n", folder.empty() ? L"(not set)" : folder.c_str(), shuffle, sub);
    };
    applyIni();
    player.start();

    std::array<std::array<short, 4096>, 6> buffers{};
    std::vector<short> input(2 * 882);
    unsigned submitted = 0;
    ULONGLONG nextIni = 0, nextPublish = 0;
    FILETIME seen{};
    std::string wheelTitle = "\x01", wheelArtist;
    bool pausedByGame = false, receiverMuted = false;
    constexpr unsigned frames = 882;  // 20 ms
    while (WaitForSingleObject(game, 0) == WAIT_TIMEOUT) {
        const ULONGLONG now = GetTickCount64();
        if (now >= nextIni) {
            nextIni = now + 400;
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if (GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &attributes) &&
                CompareFileTime(&attributes.ftLastWriteTime, &seen) != 0) {
                const bool first = seen.dwLowDateTime == 0 && seen.dwHighDateTime == 0;
                seen = attributes.ftLastWriteTime;
                if (!first) applyIni();
            }
        }
        const LONG cmd = InterlockedExchange(&bridge->cmd, 0);
        if (cmd) {
            player.command(cmd);
            if (cmd & (folder_radio::kPlay | folder_radio::kPause)) pausedByGame = false;  // the player took over
        }
        if (wheel) {  // the game's pause or map screen pauses the music, and resumes it only if we paused it
            const LONG screen = wheel->pauseStatus;
            if (screen == 2 && player.playing() && !pausedByGame) { player.command(folder_radio::kPause); pausedByGame = true; }
            else if (screen == 1 && pausedByGame) { player.command(folder_radio::kPlay); pausedByGame = false; }
        }
        if (now >= nextPublish) {
            nextPublish = now + 100;
            player.publish(*bridge);
            if (wheel) {
                std::string title, artist;
                player.current(title, artist);
                if (title != wheelTitle || artist != wheelArtist) {
                    publishWheel(*wheel, title, artist);
                    wheelTitle = title; wheelArtist = artist;
                }
            }
        }
        const bool powerOff = (InterlockedCompareExchange(&spatial->mode, 0, 0) & receiverOffMode) != 0;
        if (powerOff != receiverMuted) { source->SetVolume(powerOff ? 0.0f : 1.0f); receiverMuted = powerOff; }

        XAUDIO2_VOICE_STATE voice{};
        source->GetState(&voice, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        while (voice.BuffersQueued < 4) {
            const auto gain = currentSpatial(*spatial);
            const LONG mode = InterlockedCompareExchange(&spatial->mode, 0, 0);
            const bool audible = (gain.left > 0 || gain.right > 0) && !powerOff;
            size_t got = 0;
            if (audible) {  // out of range or off: the track waits instead of playing to nobody
                got = player.read(input.data(), frames);
                if (got < frames) std::fill(input.begin() + 2 * got, input.end(), short(0));
            }
            auto& pcm = buffers[submitted % buffers.size()];
            if (!processor.render(got ? input.data() : nullptr, pcm.data(), frames, gain, mode)) break;
            XAUDIO2_BUFFER buffer{};
            buffer.AudioBytes = frames * 4;
            buffer.pAudioData = reinterpret_cast<const BYTE*>(pcm.data());
            if (FAILED(source->SubmitSourceBuffer(&buffer))) break;
            ++submitted;
            ++voice.BuffersQueued;
        }
        Sleep(5);
    }
    source->DestroyVoice();
    master->DestroyVoice();
    if (wheel) UnmapViewOfFile(wheel);
    if (wheelMap) CloseHandle(wheelMap);
    UnmapViewOfFile(bridge);
    CloseHandle(mapping);
    return 0;
}

// --folder-test <folder> [seconds]: plays nothing, only decodes: tags, cover, duration, position, skip.
int folderTest(const std::wstring& folder, int seconds) {
    folder_radio::Player player;
    player.configure(folder, false, true);
    player.start();
    player.command(folder_radio::kPlay);
    std::vector<short> input(2 * 882);
    long long total = 0;
    std::string last;
    folder_radio::Bridge bridge{};
    bool skipped = false;
    for (int tick = 0; tick < seconds * 50; ++tick) {  // 20 ms steps, a bit faster than real time is fine
        const size_t got = player.read(input.data(), 882);
        total += static_cast<long long>(got);
        if (tick % 5 == 0) {
            player.publish(bridge);
            if (bridge.title != last) {
                last = bridge.title;
                std::printf("track: '%s' by '%s' cover=%ls dur=%lldms files=%ld\n", bridge.title, bridge.artist,
                            bridge.cover[0] ? bridge.cover : L"(none)", static_cast<long long>(bridge.durMs), bridge.tracks);
            }
        }
        if (!skipped && tick == seconds * 25) { skipped = true; std::printf("-> next\n"); player.command(folder_radio::kNext); }
        Sleep(20);
    }
    std::printf("decoded frames=%lld (%.1f s of audio in %d s) status=%ld\n", total, total / 44100.0, seconds, bridge.status);
    return total > 44100 ? 0 : 1;
}

int main(int argc, char** argv) {
    const auto directory = moduleDirectory();
    if (directory.empty()) return 1;
    const auto logPath = directory + L"SpotifySpatialAudio.log";
    FILE* output = nullptr;
    if (_wfreopen_s(&output, logPath.c_str(), L"w", stdout)) return 1;
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc >= 3 && std::string_view(argv[1]) == "--folder-test") {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        wchar_t wide[MAX_PATH]{};
        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, wide, MAX_PATH);
        return folderTest(wide, argc > 3 ? std::atoi(argv[3]) : 6);
    }
    if (argc == 2 && std::string_view(argv[1]) == "--self-test-spatial") {
        const bool verified = checkSpatialProcessor();
        std::printf("Spatial DSP: stereo direction, distance, peak limit and fade: %s\n", verified ? "PASS" : "FAIL");
        return verified ? 0 : 1;
    }
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 1;
    const auto ini = directory + L"SpotifyRadio.ini";
    {
        wchar_t source[MAX_PATH]{};
        GetPrivateProfileStringW(L"AudioRouting", L"SourceApp", L"", source, MAX_PATH, ini.c_str());
        g_sourceApp = source;
        while (!g_sourceApp.empty() && (g_sourceApp.back() == L' ' || g_sourceApp.back() == L'\t')) g_sourceApp.pop_back();
    }
    if (argc == 2 && std::string_view(argv[1]) == "--probe-mixer") {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IAudioClient> capture;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&devices))) &&
            SUCCEEDED(openProcessCapture(GetCurrentProcessId(), capture))) checkMutedCapture(capture.Get(), devices.Get());
        capture.Reset();
        devices.Reset();
        RoUninitialize();
        return 0;
    }
    const auto option = argc == 2 ? std::string_view(argv[1]) : std::string_view{};
    if (option == "--probe-route" || option == "--list-endpoints" || option == "--confirm-silent-route") {
        int result = 1;
        {
            AudioRouting routing(ini.c_str(), false);
            ComPtr<IMMDeviceEnumerator> devices;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&devices)))) {
                result = 0;
                if (option == "--list-endpoints") AudioRouting::listEndpoints(*devices.Get());
                else if (option == "--confirm-silent-route") {
                    result = routing.confirmAssignedRoute(*devices.Get(), ini.c_str()) ? 0 : 3;
                }
                else {
                    const auto endpoints = routing.inspect(*devices.Get());
                    std::printf("ManualRoute=%d Output=%d verifiedSilentEndpoint=%d SpotifyOnSink=%d otherSpotify=%d policyAvailable=%d renderDevices=%u sessionsComplete=%d scanError=%08lx\n",
                        !routing.autoRouting(), !endpoints.output.empty(), !endpoints.sink.empty(), endpoints.targetProcess != 0,
                        endpoints.otherProcess != 0, routing.activatePolicy(), endpoints.renderDevices, endpoints.sessionsComplete,
                        endpoints.scanError);
                }
            }
        }
        RoUninitialize();
        return result;
    }
    if (argc != 2) return 2;
    const auto pid = static_cast<DWORD>(std::strtoul(argv[1], nullptr, 10));
    const HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid);
    wchar_t name[70]{};
    swprintf_s(name, L"Local\\LarpSpotifySpatial-%lu", pid);
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
    auto* spatial = mapping ? static_cast<SpatialBridge*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0,
                                                                         sizeof(SpatialBridge))) : nullptr;
    if (game && spatial && folderModeSelected(ini)) {
        runFolderMode(pid, game, spatial, ini);
    } else if (game && spatial) {
        SetLastError(ERROR_SUCCESS);
        const HANDLE owner = CreateMutexW(nullptr, TRUE, L"Local\\LarpSpotifyAudioRouteOwner");
        if (owner && GetLastError() != ERROR_ALREADY_EXISTS) {
            AudioRouting routing(ini.c_str());
            int previousStatus = 0;
            std::wstring checkedSink;
            bool sinkCaptures = false;
            while (WaitForSingleObject(game, 0) == WAIT_TIMEOUT) {
                checkSpotifyRoute(routing, spatial, game, previousStatus, checkedSink, sinkCaptures);
                if (WaitForSingleObject(game, 2000) != WAIT_TIMEOUT) break;
            }
        }
        if (owner) CloseHandle(owner);
    }
    if (spatial) UnmapViewOfFile(spatial);
    if (mapping) CloseHandle(mapping);
    if (game) CloseHandle(game);
    const int result = (game && spatial) ? 0 : 3;
    RoUninitialize();
    return result;
}
