#pragma once
// Experimental, off by default ([Experimental] GameSound=1).
// Phase 1 of game-sound mode: watch the game's audio decoder and log what it decodes. Nothing is changed.
// The log tells us whether the radio's packets can be told apart before any sample is replaced.
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace game_sound_probe {
constexpr uintptr_t kEnqueueIatRva = 0x6794158;   // xapu.dll!XApuEnqueueCommand slot in the 1.0.2.1 import table
using EnqueueFn = HRESULT (*)(void*, const uint8_t*, uint32_t*);
inline EnqueueFn g_next = nullptr;
inline void** g_slot = nullptr;
inline std::atomic<unsigned> g_activate{0}, g_deactivate{0}, g_process{0};
inline std::atomic<unsigned long long> g_frames{0};
inline void (*g_log)(const char*) = nullptr;

inline bool readable(const void* p, size_t n, bool exec) {
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(p, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    if (exec && !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    return static_cast<const uint8_t*>(p) + n <= static_cast<const uint8_t*>(m.BaseAddress) + m.RegionSize;
}

inline HRESULT hooked(void* h, const uint8_t* cmd, uint32_t* total) {
    const HRESULT hr = g_next(h, cmd, total);
    uint32_t c[16]{};
    if (cmd && readable(cmd, sizeof c, false)) {
        memcpy(c, cmd, sizeof c);
        if (c[0] == 1) ++g_activate; else if (c[0] == 2) ++g_deactivate;
        else if (c[0] == 3) { ++g_process; g_frames += c[9]; }   // Process: frame_count at +36
    }
    return hr;
}

inline bool install(uint8_t* base, void (*log)(const char*)) {
    g_log = log;
    auto** slot = reinterpret_cast<void**>(base + kEnqueueIatRva);
    if (!readable(slot, sizeof(void*), false) || !readable(*slot, 1, true)) {
        log("[GameSound] The audio decoder import is not where expected. Another game version? Staying off.");
        return false;
    }
    DWORD prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &prot)) { log("[GameSound] Could not unprotect the import."); return false; }
    g_next = reinterpret_cast<EnqueueFn>(InterlockedExchangePointer(slot, reinterpret_cast<void*>(&hooked)));
    DWORD ignored = 0; VirtualProtect(slot, sizeof(void*), prot, &ignored);
    g_slot = slot;
    log("[GameSound] Probe installed. It only counts decoder packets; no audio is changed.");
    return true;
}

inline void report() {
    static unsigned lastProcess = 0;
    const unsigned p = g_process.load();
    if (p == lastProcess) return;
    lastProcess = p;
    char m[160];
    std::snprintf(m, sizeof m, "[GameSound] activate=%u deactivate=%u process=%u frames=%llu",
                  g_activate.load(), g_deactivate.load(), p, g_frames.load());
    g_log(m);
}
}
