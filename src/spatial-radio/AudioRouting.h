#pragma once
#include <endpointvolume.h>
#include <string>

// [AudioRouting] SourceApp: blank = any app on the silent output (never the game), or one exe name such as
// Spotify.exe. Declared in SpatialAudio.cpp (g_sourceApp), set at start.
#include <roapi.h>
#include <string>
#include <tlhelp32.h>

class AudioRouting {
public:
    struct Endpoints {
        std::wstring output;
        std::wstring sink;
        std::wstring observedAlternative;
        DWORD targetProcess = 0;
        DWORD otherProcess = 0;
        bool sessionsComplete = false;
        UINT renderDevices = 0;
        HRESULT scanError = S_OK;
    };

    explicit AudioRouting(const wchar_t* settings, bool recover = true) {
        wchar_t value[512]{};
        GetPrivateProfileStringW(L"AudioRouting", L"SilentEndpointId", L"", value, ARRAYSIZE(value), settings);
        manualSink_ = value;
        GetPrivateProfileStringW(L"AudioRouting", L"OutputEndpointId", L"", value, ARRAYSIZE(value), settings);
        manualOutput_ = value;
        allowUnmuted_ = GetPrivateProfileIntW(L"AudioRouting", L"ConfirmSilentEndpoint", 0, settings) == 1;
        journal_ = settings;
        const auto filename = journal_.find_last_of(L"\\/");
        journal_.resize(filename == std::wstring::npos ? 0 : filename + 1);
        journal_ += L"SpotifyAudioRouteRecovery.ini";
        const DWORD attributes = GetFileAttributesW(journal_.c_str());
        if (recover && attributes != INVALID_FILE_ATTRIBUTES) loadRecovery();
    }

    ~AudioRouting() { restore(); }

    bool autoRouting() const { return manualSink_.empty(); }

    bool confirmAssignedRoute(IMMDeviceEnumerator& devices, const wchar_t* settings) const {
        const auto state = inspect(devices);
        if (!state.sessionsComplete || state.observedAlternative.empty()) {
            std::printf("No single alternate Spotify output could be verified (scan error %08lx). "
                "Play Spotify locally, assign it to a separate silent output, and try again.\n", state.scanError);
            return false;
        }
        // Write approval last. Until it succeeds, the normal mute check applies.
        constexpr wchar_t section[] = L"AudioRouting";
        if (!WritePrivateProfileStringW(section, L"ConfirmSilentEndpoint", L"0", settings) ||
            !WritePrivateProfileStringW(section, L"SilentEndpointId", state.observedAlternative.c_str(), settings) ||
            !WritePrivateProfileStringW(section, L"ConfirmSilentEndpoint", L"1", settings)) {
            std::printf("Could not save the confirmed Spotify output in SpotifyRadio.ini.\n");
            return false;
        }
        std::printf("Confirmed the alternate output used by Spotify. The main Windows output was unchanged.\n");
        return true;
    }

    static void listEndpoints(IMMDeviceEnumerator& devices) {
        ComPtr<IMMDeviceCollection> collection;
        UINT count = 0;
        if (FAILED(devices.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) ||
            FAILED(collection->GetCount(&count))) return;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            ComPtr<IPropertyStore> properties;
            PROPVARIANT name{};
            if (FAILED(collection->Item(i, &device))) continue;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)))
                properties->GetValue(PKEY_Device_FriendlyName, &name);
            std::printf("%ls | %ls | mute=%d\n", name.vt == VT_LPWSTR ? name.pwszVal : L"",
                        endpointId(*device.Get()).c_str(), muted(*device.Get()));
            PropVariantClear(&name);
        }
    }

    Endpoints inspect(IMMDeviceEnumerator& devices) const {
        Endpoints state;
        ComPtr<IMMDevice> primary;
        if (manualOutput_.empty()) {
            if (FAILED(devices.GetDefaultAudioEndpoint(eRender, eMultimedia, &primary))) return state;
        } else if (FAILED(devices.GetDevice(manualOutput_.c_str(), &primary))) return state;
        state.output = endpointId(*primary.Get());
        DWORD mode = 0;
        if (FAILED(primary->GetState(&mode)) || mode != DEVICE_STATE_ACTIVE) return {};

        // Also exclude the live defaults for every role. They can change
        // independently of the endpoint chosen for the spatial voice.
        std::array<std::wstring, 3> defaults;
        for (int role = eConsole; role < ERole_enum_count; ++role) {
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(devices.GetDefaultAudioEndpoint(eRender, static_cast<ERole>(role), &device))) {
                defaults[role] = endpointId(*device.Get());
            }
        }

        ComPtr<IMMDeviceCollection> collection;
        UINT count = 0;
        if (FAILED(devices.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) ||
            FAILED(collection->GetCount(&count))) return state;
        state.renderDevices = count;

        std::wstring firstSafe;
        std::vector<std::pair<std::wstring, DWORD>> sessions;
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> device;
            if (FAILED(collection->Item(i, &device))) return state;
            auto id = endpointId(*device.Get());
            if (id.empty()) return state;
            auto session = spotifySession(device.Get(), state.scanError);
            if (session == 0xffffffff) {
                if (SUCCEEDED(state.scanError)) state.scanError = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
                return state;
            }
            const bool alternative = id != state.output &&
                std::find(defaults.begin(), defaults.end(), id) == defaults.end();
            const bool trusted = alternative &&
                (manualSink_.empty() || id == manualSink_) &&
                (muted(*device.Get()) || (!manualSink_.empty() && allowUnmuted_));
            if (trusted) {
                if (firstSafe.empty() || id < firstSafe) firstSafe = id;
                if (session) state.sink = id;
            }
            if (session && g_sourceApp.empty() && !alternative) session = 0;  // any app: only the silent output
            if (session) sessions.emplace_back(std::move(id), session);
        }
        if (state.sink.empty()) state.sink = firstSafe;
        if (sessions.size() == 1 && sessions.front().first != state.output &&
            std::find(defaults.begin(), defaults.end(), sessions.front().first) == defaults.end()) {
            state.observedAlternative = sessions.front().first;
        }
        for (const auto& [id, pid] : sessions) {
            if (id == state.sink) state.targetProcess = pid;
            else if (state.otherProcess && state.otherProcess != pid) state.otherProcess = 0xffffffff;
            else state.otherProcess = pid;
        }
        state.sessionsComplete = true;
        return state;
    }

    bool redirect(DWORD pid, const std::wstring& sink) {
        if (!pid || pid == 0xffffffff || sink.empty() || !manualSink_.empty()) return false;
        const auto image = spotifyImage(pid);
        if (image.empty()) return false;
        if (changed_) return sink == sink_ && image == image_;
        if (!activatePolicy()) return false;
        target_ = LR"(\\?\SWD#MMDEVAPI#)" + sink + L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}";
        pid_ = pid;
        image_ = image;
        sink_ = sink;
        for (int role = eConsole; role <= eMultimedia; ++role) {
            if (!get(pid, static_cast<ERole>(role), original_[role])) return false;
        }
        for (int role = eConsole; role <= eMultimedia; ++role) {
            if (original_[role] != target_) changed_ |= 1u << role;
        }
        if (changed_ && !saveRecovery()) {
            changed_ = 0;
            DeleteFileW(journal_.c_str());
            return false;
        }
        for (int role = eConsole; role <= eMultimedia; ++role) {
            if (original_[role] == target_) continue;
            if (!set(pid, static_cast<ERole>(role), target_)) {
                restore();
                return false;
            }
        }
        return true;
    }

    bool releaseIfDifferent(const std::wstring& sink) {
        return !recoveryInvalid_ && (!changed_ || (!sink_.empty() && sink_ == sink) || restore());
    }

    bool restore() {
        if (!changed_) return !recoveryInvalid_;
        if (!activatePolicy()) return false;
        const DWORD pid = restorationProcess();
        if (pid) {
            for (int role = eConsole; role <= eMultimedia; ++role) {
                const unsigned bit = 1u << role;
                std::wstring current;
                if (!(changed_ & bit) || !get(pid, static_cast<ERole>(role), current)) continue;
                if (current != target_ || set(pid, static_cast<ERole>(role), original_[role])) changed_ &= ~bit;
            }
        }
        if (!changed_) {
            DeleteFileW(journal_.c_str());
        } else if (!reportedRecovery_) {
            std::printf("Spotify route restoration pending. Recovery can resume once Spotify is running again.\n");
            reportedRecovery_ = true;
        }
        return !changed_;
    }

    bool activatePolicy() {
        if (policy_) return true;
        // Internal WinRT app-routing ABI, as catalogued by EarTrumpet.
        // Query these exact interface IDs before using the vtable.
        constexpr GUID current{0xab3d4648,0xe242,0x459f,{0xb0,0x2f,0x54,0x1c,0x70,0x30,0x63,0x24}};
        constexpr GUID older{0x2a59116d,0x6c4f,0x45e0,{0xa7,0x4f,0x70,0x7e,0x3f,0xef,0x92,0x58}};
        HSTRING name = nullptr;
        constexpr wchar_t type[] = L"Windows.Media.Internal.AudioPolicyConfig";
        if (FAILED(WindowsCreateString(type, ARRAYSIZE(type) - 1, &name))) return false;
        HRESULT result = RoGetActivationFactory(name, current, reinterpret_cast<void**>(policy_.GetAddressOf()));
        if (FAILED(result)) result = RoGetActivationFactory(name, older, reinterpret_cast<void**>(policy_.GetAddressOf()));
        WindowsDeleteString(name);
        return SUCCEEDED(result) && policy_;
    }

private:
    bool saveRecovery() const {
        constexpr wchar_t section[] = L"PendingSpotifyRestore";
        const bool written = WritePrivateProfileStringW(section, L"Image", image_.c_str(), journal_.c_str()) &&
               WritePrivateProfileStringW(section, L"Target", target_.c_str(), journal_.c_str()) &&
               WritePrivateProfileStringW(section, L"Console", original_[eConsole].c_str(), journal_.c_str()) &&
               WritePrivateProfileStringW(section, L"Multimedia", original_[eMultimedia].c_str(), journal_.c_str()) &&
               WritePrivateProfileStringW(section, L"Roles", std::to_wstring(changed_).c_str(), journal_.c_str());
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, journal_.c_str());
        return written;
    }

    void loadRecovery() {
        constexpr wchar_t section[] = L"PendingSpotifyRestore";
        const auto readSetting = [&](const wchar_t* key) {
            wchar_t value[512]{};
            GetPrivateProfileStringW(section, key, L"", value, ARRAYSIZE(value), journal_.c_str());
            return std::wstring(value);
        };
        image_ = readSetting(L"Image");
        target_ = readSetting(L"Target");
        original_[eConsole] = readSetting(L"Console");
        original_[eMultimedia] = readSetting(L"Multimedia");
        const unsigned roles = GetPrivateProfileIntW(section, L"Roles", 0, journal_.c_str());
        if (image_.empty() || target_.empty() || !roles || roles > 3) {
            recoveryInvalid_ = true;
            std::printf("Spotify route recovery data is incomplete. Automatic routing is disabled.\n");
            return;
        }
        changed_ = roles;
    }

    static std::wstring endpointId(IMMDevice& device) {
        LPWSTR id = nullptr;
        if (FAILED(device.GetId(&id))) return {};
        std::wstring result(id);
        CoTaskMemFree(id);
        return result;
    }

    static bool muted(IMMDevice& device) {
        ComPtr<IAudioEndpointVolume> volume;
        BOOL mute = FALSE;
        return SUCCEEDED(device.Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                reinterpret_cast<void**>(volume.GetAddressOf()))) &&
            SUCCEEDED(volume->GetMute(&mute)) && mute;
    }

    static std::wstring spotifyImage(DWORD pid) {
        wchar_t image[MAX_PATH]{};
        DWORD size = ARRAYSIZE(image);
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return {};
        const BOOL read = QueryFullProcessImageNameW(process, 0, image, &size);
        CloseHandle(process);
        const auto base = wcsrchr(image, L'\\');
        return read && base && !_wcsicmp(base + 1, L"Spotify.exe") ? image : L"";
    }

    DWORD restorationProcess() const {
        if (!_wcsicmp(spotifyImage(pid_).c_str(), image_.c_str())) return pid_;
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W candidate{};
        candidate.dwSize = sizeof(candidate);
        DWORD result = 0;
        for (BOOL more = Process32FirstW(snapshot, &candidate); more && !result; more = Process32NextW(snapshot, &candidate)) {
            if (!_wcsicmp(candidate.szExeFile, L"Spotify.exe") &&
                !_wcsicmp(spotifyImage(candidate.th32ProcessID).c_str(), image_.c_str())) result = candidate.th32ProcessID;
        }
        CloseHandle(snapshot);
        return result;
    }

    bool get(DWORD pid, ERole role, std::wstring& route) const {
        using Get = HRESULT (STDMETHODCALLTYPE*)(IUnknown*, DWORD, EDataFlow, ERole, HSTRING*);
        HSTRING value = nullptr;
        auto table = *reinterpret_cast<void***>(policy_.Get());
        const auto result = reinterpret_cast<Get>(table[26])(policy_.Get(), pid, eRender, role, &value);
        if (SUCCEEDED(result)) route = value ? WindowsGetStringRawBuffer(value, nullptr) : L"";
        WindowsDeleteString(value);
        return SUCCEEDED(result);
    }

    bool set(DWORD pid, ERole role, const std::wstring& route) const {
        using Set = HRESULT (STDMETHODCALLTYPE*)(IUnknown*, DWORD, EDataFlow, ERole, HSTRING);
        HSTRING value = nullptr;
        if (!route.empty() && FAILED(WindowsCreateString(route.c_str(), static_cast<UINT32>(route.size()), &value))) return false;
        auto table = *reinterpret_cast<void***>(policy_.Get());
        const auto result = reinterpret_cast<Set>(table[25])(policy_.Get(), pid, eRender, role, value);
        WindowsDeleteString(value);
        return SUCCEEDED(result);
    }

    std::wstring manualSink_, manualOutput_, target_, sink_, image_, journal_;
    std::array<std::wstring, 2> original_;
    ComPtr<IUnknown> policy_;
    DWORD pid_ = 0;
    unsigned changed_ = 0;
    bool allowUnmuted_ = false;
    bool recoveryInvalid_ = false;
    bool reportedRecovery_ = false;
};
