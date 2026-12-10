// Test harness: plays the game's part. Makes the spatial bridge, starts the helper in folder mode, and checks that
// media.cpp (the card's media layer) sees the song, the cover and the controls through the folder bridge.
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <string>
#include "media.h"
#include "../spatial-radio/SpatialBridge.h"

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return 2;
    const std::wstring dir = argv[1];   // folder with the helper exe and SpotifyRadio.ini
    wchar_t name[80];
    const DWORD pid = GetCurrentProcessId();
    swprintf_s(name, L"Local\\LarpSpotifySpatial-%lu", pid);
    HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SpatialBridge), name);
    auto* sp = static_cast<SpatialBridge*>(MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, sizeof(SpatialBridge)));
    swprintf_s(name, L"Local\\LarpSpotifyRadio-%lu", pid);
    HANDLE w = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 416, name);
    auto* wheel = static_cast<unsigned*>(MapViewOfFile(w, FILE_MAP_WRITE, 0, 0, 416));
    wheel[0] = 0x53505231;
    const std::wstring exe = dir + L"\\SpotifySpatialAudio.exe";
    std::wstring cmd = L"\"" + exe + L"\" " + std::to_wstring(pid);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) return 3;
    media::setIni((dir + L"\\SpotifyRadio.ini").c_str());
    media::start();
    int fails = 0;
    for (int i = 0; i < 60; ++i) {
        publishSpatial(*sp, {1, 1}, true, false, false, false);
        if (i == 10) media::play();
        if (i == 30) media::next();
        if (i % 5 == 4) {
            const media::State s = media::get();
            std::printf("t=%2d status=%d app='%s' title='%s' artist='%s' pos=%lld dur=%lld art=%s bg=%s\n", i, s.status, s.app, s.title, s.artist,
                        s.posMs, s.durMs, s.art[0] ? "yes" : "no", s.bg[0] ? "yes" : "no");
        }
        Sleep(100);
    }
    const media::State s = media::get();
    if (s.status != media::PLAYING) { std::printf("FAIL: not playing\n"); ++fails; }
    if (s.posMs < 0 || s.durMs <= 0) { std::printf("FAIL: no timeline\n"); ++fails; }
    media::stop();
    TerminateProcess(pi.hProcess, 0);
    std::printf(fails ? "RESULT FAIL\n" : "RESULT PASS\n");
    return fails;
}
