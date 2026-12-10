// LARP native-loader prototype. New runtime entry; no archive or save writes.
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include <thread>

#ifdef LARP_VISE
#define LR_IMPORT
#else
#define LR_IMPORT __declspec(dllimport)
#endif
extern "C" {
LR_IMPORT void scriptRegister(HMODULE, void (*)());
LR_IMPORT void scriptWait(DWORD);
LR_IMPORT uint32_t getGameVersion();
LR_IMPORT void* getGameBase();
LR_IMPORT BOOL nativeExists(uint64_t);
LR_IMPORT void nativeInit(uint64_t);
LR_IMPORT void nativePush64(uint64_t);
LR_IMPORT uint64_t* nativeCall();
LR_IMPORT void logLine(const char*);
LR_IMPORT void showNotification(const char*);
}

#include "DesktopBridge.h"
#include "../spatial-radio/VehiclePosition.h"
#include "../spatial-radio/SpatialSettings.h"
#include "GameSoundProbe.h"
namespace {
constexpr uint32_t xboxBuild = 1794606036;
constexpr uint32_t spotifyKey = 0x8aa15692; // WKTT
constexpr uint32_t spotifyIndex = 20;
uintptr_t replacementStation = 0;
constexpr uint32_t templateKey = 0xc774fde1;
constexpr uint32_t templateCategory = 0x10;
constexpr uint32_t templateTracks = 0;
constexpr size_t templateSize = 80;
constexpr uint32_t noStation = 255;
constexpr uint32_t stockCount = 141;
constexpr uint32_t stockUnlocked = 22;
constexpr uint32_t categoryMask = 0x3c;

constexpr uintptr_t managerGlobal = 0xab5cdf8;
constexpr uintptr_t nativeLock = 0xaad44e0;
constexpr uintptr_t enterLockCode = 0x4b40;
constexpr uintptr_t leaveLockCode = 0x4d9dab0;
constexpr uintptr_t stationAllocator = 0x4f97130;
constexpr uintptr_t stationConstructor = 0x1984410;
constexpr uintptr_t stationInitializer = 0x242ecb0;
constexpr size_t tableOffset = 0x40;
constexpr size_t tableCountOffset = 0x840;
constexpr size_t unlockedOffset = 0x964;
constexpr size_t tableCapacity = (tableCountOffset - tableOffset) / sizeof(uintptr_t);
static_assert(stockCount + 1 <= tableCapacity);
constexpr size_t stationMetadataOffset = 0x360;
constexpr size_t metadataFlagsOffset = 1;
constexpr size_t metadataKeyOffset = 8;
constexpr size_t metadataOrderOffset = 12;
constexpr size_t metadataTrackCountOffset = 0x3c;
constexpr size_t stationSize = 0x660;
constexpr uint64_t countNative = 0xAF1FE2180E9DF134ull;
constexpr uint64_t indexNative = 0x3F95236C1750883Bull;
constexpr uint64_t nameNative = 0xFB9357464D7135EAull;
constexpr uint64_t retuningNative = 0xB5DEB19A5EAE58C6ull;
constexpr uint64_t pedNative = 0x6471F11FF69D8A77ull;
constexpr uint64_t seatedNative = 0x124601077D955A79ull;

template <class T>
bool read(uintptr_t address, T& result) {
    SIZE_T got = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
                                         &result, sizeof(result), &got) && got == sizeof(result);
}

template <size_t N>
bool matches(uintptr_t address, const uint8_t (&wanted)[N]) {
    uint8_t actual[N]{};
    return read(address, actual) && std::memcmp(actual, wanted, N) == 0;
}

#include "MetadataPreview.h"

bool supported(uintptr_t base) {
    constexpr uint8_t count[]{0x48,0x8b,0x05,0x61,0x4a,0xf5,0x05,0x8b,0x80,0x64,0x09,0,0,0xc3};
    constexpr uint8_t lookup[]{0x39,0x91,0x40,0x08,0,0,0x76,0x08,0x89,0xd0,0x48,0x8b,0x44,0xc1,0x40,0xc3,0x31,0xc0,0xc3};
    constexpr uint8_t allocate[]{0xba,0x10,0,0,0,0xe9,0x36,0x50,0xe0,0xff};
    constexpr uint8_t construct[]{0x41,0x56,0x56,0x57,0x53,0x48,0x83,0xec,0x38,0xc5,0xf8,0x29,0x74,0x24,0x20,0x48,0x89,0xd7,0x48,0x89,0xce,0xe8};
    constexpr uint8_t initialize[]{0x41,0x57,0x41,0x56,0x41,0x54,0x56,0x57,0x55,0x53,0x48,0x81,0xec,0x80,0,0,0,0xc5,0xf9,0x7f,0x7c,0x24,0x70,0xc5};
    constexpr uint8_t append[]{0x48,0x63,0x87,0x40,0x08,0,0,0x8d,0x48,0x01,0x89,0x8f,0x40,0x08,0,0,0x4c,0x89,0x64,0xc7,0x40};
    constexpr uint8_t enter[]{0x41,0x57,0x41,0x56,0x56,0x57,0x55,0x53,0x48,0x83,0xec,0x28,0x8b,0x69,0x1c,0x48};
    constexpr uint8_t leave[]{0x48,0x8b,0x01,0xff,0x49,0x10,0x75,0x2a,0x49,0xb8,0,0,0,0,0xff,0xff};
    return base && getGameVersion() == xboxBuild &&
        matches(base + 0x4c08390, count) && matches(base + 0x5335960, lookup) &&
        matches(base + stationAllocator, allocate) && matches(base + stationConstructor, construct) &&
        matches(base + stationInitializer, initialize) && matches(base + 0x19843c9, append) &&
        matches(base + enterLockCode, enter) && matches(base + leaveLockCode, leave) &&
        nativeExists(countNative) && nativeExists(indexNative) && nativeExists(nameNative) &&
        nativeExists(retuningNative) && nativeExists(pedNative) && nativeExists(seatedNative);
}

#include "PauseSignal.h"

uint32_t call(uint64_t id) {
    nativeInit(id);
    return static_cast<uint32_t>(nativeCall()[0]);
}

uint32_t selectedName(uint32_t index) {
    nativeInit(nameNative);
    nativePush64(index);
    return static_cast<uint32_t>(nativeCall()[0]);
}

using LockRoutine = void (*)(void*);
using Allocate = void* (*)(size_t);
using Construct = void* (*)(void*, const void*);
using Initialize = void (*)(void*);

class RadioLock {
public:
    explicit RadioLock(uintptr_t base)
        : release(reinterpret_cast<LockRoutine>(base + leaveLockCode)),
          object(reinterpret_cast<void*>(base + nativeLock)) {
        reinterpret_cast<LockRoutine>(base + enterLockCode)(object);
    }
    ~RadioLock() { release(object); }
    RadioLock(const RadioLock&) = delete;
    RadioLock& operator=(const RadioLock&) = delete;
private:
    LockRoutine release;
    void* object;
};

struct MetadataHeader {
    uint32_t flags;
    uint32_t key;
    uint32_t order;
};

bool readHeader(uintptr_t station, uintptr_t& address, MetadataHeader& out) {
    uint8_t classId = 0;
    return read(station + stationMetadataOffset, address) && address &&
        read(address, classId) && classId == 0x10 &&
        read(address + metadataFlagsOffset, out.flags) &&
        read(address + metadataKeyOffset, out.key) &&
        read(address + metadataOrderOffset, out.order);
}

template <class T>
void store(void* address, size_t offset, const T& value) {
    std::memcpy(static_cast<uint8_t*>(address) + offset, &value, sizeof(value));
}

bool replaceWktt(uintptr_t base, uintptr_t manager) {
    RadioLock guard(base);
    uintptr_t currentManager = 0;
    uint32_t total = 0, unlocked = 0;
    std::array<uintptr_t, stockCount> stations{};
    if (!read(base + managerGlobal, currentManager) || currentManager != manager) {
        logLine("[RadioTrial] Radio manager changed while entering the native lock.");
        return false;
    }
    if (!read(manager + tableCountOffset, total) || total != stockCount ||
        !read(manager + unlockedOffset, unlocked) || unlocked != stockUnlocked) {
        logLine("[RadioTrial] Station counts changed while entering the native lock.");
        return false;
    }
    if (!read(manager + tableOffset, stations)) {
        logLine("[RadioTrial] Could not read the active station pointers.");
        return false;
    }

    std::array<uint8_t, templateSize> descriptor{};
    uintptr_t templateAddress = 0;
    uint32_t order = 0;
    for (uint32_t i = 0; i < total; ++i) {
        uintptr_t data = 0;
        MetadataHeader header{};
        if (!stations[i] || !readHeader(stations[i], data, header) || (header.key == spotifyKey) != (i == spotifyIndex) ||
            (i < unlocked && (header.flags & categoryMask) != 0)) {
            char detail[160]{};
            std::snprintf(detail, sizeof(detail),
                "[RadioTrial] Registry identity/category check failed: index=%u key=%08x flags=%08x.",
                i, header.key, header.flags);
            logLine(detail);
            return false;
        }
        if (i == spotifyIndex) order = header.order;
        if (header.key == templateKey && (header.flags & categoryMask) == templateCategory) {
            uint32_t tracks = UINT32_MAX;
            if (read(data + metadataTrackCountOffset, tracks) && tracks == templateTracks &&
                read(data, descriptor)) {
                templateAddress = data;
            }
        }
    }
    if (!templateAddress || order != 22000) return false;

    // Keep our descriptor alive until process exit, including after script reload.
    void* metadata = VirtualAlloc(nullptr, descriptor.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!metadata) return false;
    std::memcpy(metadata, descriptor.data(), descriptor.size());
    uint32_t flags = 0;
    std::memcpy(&flags, descriptor.data() + metadataFlagsOffset, sizeof(flags));
    flags &= ~categoryMask; // use the same broadcast category as the 22 originals
    store(metadata, metadataFlagsOffset, flags);
    store(metadata, metadataKeyOffset, spotifyKey);
    store(metadata, metadataOrderOffset, order);

    void* station = reinterpret_cast<Allocate>(base + stationAllocator)(stationSize);
    if (!station) {
        VirtualFree(metadata, 0, MEM_RELEASE);
        return false;
    }
    reinterpret_cast<Construct>(base + stationConstructor)(station, metadata);
    reinterpret_cast<Initialize>(base + stationInitializer)(station);

    auto* table = reinterpret_cast<uintptr_t*>(manager + tableOffset);
    replacementStation = reinterpret_cast<uintptr_t>(station);
    table[spotifyIndex] = replacementStation;
    return true;
}

[[maybe_unused]] bool isSeated() {
    nativeInit(pedNative);
    const auto* cells = nativeCall();
    const auto first = cells[0], second = cells[1];
    if (!first && !second) return false;
    nativeInit(seatedNative);
    nativePush64(first);
    nativePush64(second);
    return (nativeCall()[0] & 0xff) != 0;
}

constexpr uintptr_t resolveRadioEntity = 0x350170;
constexpr uintptr_t resolveEntityReceiver = 0x1be5130;
constexpr uintptr_t vehicleRadioCanPlay = 0x51235f0;
constexpr uintptr_t vehicleEngineAudioBit = 0x260400;

struct EntryRadioSample {
    int engineAudio = -1;
    int receiverEnabled = -1;
    int powerRequest = -1;
    int stockCanPlay = -1;
    uint32_t stationKey = 0;
    bool spotifyReceiver = false;
    bool receiverAllowed = false;
};

bool receiverSupported(uintptr_t base) {
    constexpr uint8_t entity[]{0x56,0x48,0x83,0xec,0x20,0xe8,0x56,0x71,0x0e,0x00};
    constexpr uint8_t receiver[]{0x0f,0xb6,0x41,0x30,0x49,0x89,0xc8,0x83,0xf8,0x02,0x75,0x08};
    constexpr uint8_t enabled[]{0x8a,0x80,0xd7,0x03,0,0};
    constexpr uint8_t station[]{0x48,0x8b,0x80,0xc0,0x01,0,0,0x48,0x85,0xc0};
    return matches(base + resolveRadioEntity, entity) && matches(base + resolveEntityReceiver, receiver) &&
           matches(base + 0x4c083d2, enabled) && matches(base + 0x4c087fe, station);
}

bool vehicleRadioPowerSupported(uintptr_t base) {
    constexpr uint8_t stockCall[]{0xe8,0x6b,0xe0,0x0c,0x05,0x84,0xc0,0x74,0x38};
    constexpr uint8_t predicate[]{0x56,0x57,0x48,0x83,0xec,0x28,0x48,0x85,0xc9,0x74,0x3f};
    constexpr uint8_t powerPath[]{0x8b,0x80,0x00,0x02,0x00,0x00,0x85,0xc0,0x0f,0x45,0xf8};
    return matches(base + 0x55580, stockCall) && matches(base + vehicleRadioCanPlay, predicate) &&
           matches(base + 0x5123651, powerPath);
}

bool spotifyReceiverOn(uintptr_t base, const vehicle_position::Entity& handle, bool& off,
                       bool seated, bool canCheckVehiclePower, bool canReadEngineAudio,
                       bool& powerSuppressed, EntryRadioSample& sample) {
    // These are the same read-only lookups used by the title's per-entity radio query.
    RadioLock guard(base);
    uintptr_t manager = 0;
    if (!read(base + managerGlobal, manager) || !manager) return false;
    using ResolveEntity = uintptr_t (*)(const vehicle_position::Entity*);
    using ResolveReceiver = uintptr_t (*)(uintptr_t);
    const auto entity = reinterpret_cast<ResolveEntity>(base + resolveRadioEntity)(&handle);
    if (!entity) return false;
    using Query = uint8_t (*)(uintptr_t);
    if (seated && canReadEngineAudio) {
        sample.engineAudio = reinterpret_cast<Query>(base + vehicleEngineAudioBit)(entity) != 0;
    }
    if (seated && canCheckVehiclePower) {
        sample.stockCanPlay = reinterpret_cast<Query>(base + vehicleRadioCanPlay)(entity) != 0;
    }
    const auto receiver = reinterpret_cast<ResolveReceiver>(base + resolveEntityReceiver)(entity);
    uint8_t enabled = 0;
    if (!receiver || !read(receiver + 0x3d7, enabled)) return false;
    sample.receiverEnabled = enabled;
    uint32_t powerRequest = 0;
    if (seated && read(receiver + 0x200, powerRequest) && powerRequest <= 2) {
        sample.powerRequest = static_cast<int>(powerRequest);
    }
    off = enabled != 1;
    uintptr_t station = 0, descriptor = 0;
    uint32_t key = 0;
    const bool hasStation = read(receiver + 0x1c0, station) && station &&
        read(station + stationMetadataOffset, descriptor) && descriptor &&
        read(descriptor + metadataKeyOffset, key);
    if (hasStation) sample.stationKey = key;
    sample.spotifyReceiver = hasStation && station == replacementStation && key == spotifyKey;
    if (off || !sample.spotifyReceiver) return false;
    if (seated) {
        // The station and enabled flag can be retained while the stock
        // receiver is unable to emit. Require a definite positive sample.
        powerSuppressed = sample.stockCanPlay != 1;
    } else if (canCheckVehiclePower) {
        powerSuppressed = !reinterpret_cast<Query>(base + vehicleRadioCanPlay)(entity);
    }
    sample.receiverAllowed = !powerSuppressed;
    return sample.receiverAllowed;
}

// ---- On-foot listening: world radios and headphones --------------------------------------------------------------------
// Offsets from read-only probe builds on retail 1.0.2.1 (the build `supported()` pins). The Spotify station object lists the
// receivers tuned to it: station+0x268 -> holder, holder+0xe8 -> array of receiver pointers. The first qword of a receiver is
// its class pointer. Car, world radio and headphone receivers are three classes with the layout spotifyReceiverOn reads
// (station at +0x1c0 and again at +0x1d0, enabled byte at +0x3d7, power request at +0x200). A receiver's place in the world
// is receiver+0x3e8 -> anchor, anchor+0x38 -> entity, three floats at entity+0x90 (the same chain gives a car's position).
constexpr uintptr_t worldReceiverClass = 0x61d96f0;
constexpr uintptr_t headphoneReceiverClass = 0x61d9010;
constexpr size_t stationReceiversOffset = 0x268;
constexpr size_t receiverArrayOffset = 0xe8;
constexpr size_t receiverArraySlots = 16;
constexpr size_t receiverStationOffset = 0x1c0;
constexpr size_t receiverStationCopyOffset = 0x1d0;
constexpr size_t receiverEnabledOffset = 0x3d7;
constexpr size_t receiverPowerOffset = 0x200;
constexpr size_t receiverAnchorOffset = 0x3e8;
constexpr size_t anchorEntityOffset = 0x38;
constexpr size_t entityPositionOffset = 0x90;
// A world radio's volume setting is a float at (receiver+0xe8)+0x138, read with a diagnostic build on retail 1.0.2.1: 0.0 on a radio
// never touched, 0.25 once set to Low, 0.75 for Medium and 1.0 for High.
constexpr size_t receiverStateOffset = 0xe8;
constexpr size_t stateVolumeOffset = 0x138;
constexpr float volumeSpanDb = 12.0f;   // shortcut: Low plays this many dB under High; the game's own curve is unmeasured
constexpr size_t managerHeadphoneSlot = 0xfa8;   // radio manager -> object whose +0x18 is the headphone receiver
constexpr size_t headphoneSlotReceiver = 0x18;
constexpr size_t maxWorldRadios = 4;

struct TunedReceivers {
    bool headphones = false;              // the headphone receiver holds Spotify Radio and is on (enabled, power requested)
    bool headphonesTuned = false;         // the headphone receiver holds Spotify Radio, on or off
    size_t worlds = 0;                    // world radios holding Spotify Radio, playing, with a readable position
    size_t unplaced = 0;                  // world radios holding Spotify Radio whose position could not be read
    std::array<spotify_radio::Position, maxWorldRadios> position{};
    std::array<float, maxWorldRadios> volume{};   // each world radio's volume level 0..1, or -1 when it cannot be read
    bool headphoneKnown = false;          // for the log: what the headphone receiver says about any station
    uint32_t headphoneKey = 0;
    uint32_t headphonePower = 0;
    uint8_t headphoneEnabled = 0;
};

bool receiverHoldsSpotify(uintptr_t receiver) {
    uintptr_t station = 0, copy = 0;
    return read(receiver + receiverStationOffset, station) && station == replacementStation &&
           read(receiver + receiverStationCopyOffset, copy) && copy == replacementStation;
}

uint32_t receiverStationKey(uintptr_t receiver) {
    uintptr_t station = 0, descriptor = 0;
    uint32_t key = 0;
    if (read(receiver + receiverStationOffset, station) && station &&
        read(station + stationMetadataOffset, descriptor) && descriptor)
        read(descriptor + metadataKeyOffset, key);
    return key;
}

bool receiverPosition(uintptr_t receiver, spotify_radio::Position& place) {
    uintptr_t anchor = 0, entity = 0;
    float xyz[3]{};
    if (!read(receiver + receiverAnchorOffset, anchor) || !anchor || !read(anchor + anchorEntityOffset, entity) || !entity ||
        !read(entity + entityPositionOffset, xyz) || !std::isfinite(xyz[0]) || !std::isfinite(xyz[1]) || !std::isfinite(xyz[2]))
        return false;
    place = {xyz[0], xyz[1], xyz[2]};
    return true;
}

// The volume setting of a world radio: 0 is Low, 1 is High. -1 when the state block or the value cannot be read.
float worldVolumeLevel(uintptr_t receiver) {
    uintptr_t state = 0;
    float level = -1.0f;
    if (!read(receiver + receiverStateOffset, state) || !state || !read(state + stateVolumeOffset, level) || !(level >= 0.0f && level <= 1.0f))
        return -1.0f;
    return level;
}

// How much quieter than High a volume level plays: linear in dB from -volumeSpanDb at 0 to 0 dB at 1. Unknown plays at full.
float volumeScale(float level) {
    if (!(level >= 0.0f && level <= 1.0f)) return 1.0f;
    return std::pow(10.0f, -volumeSpanDb * (1.0f - level) / 20.0f);
}

// Reads the receivers tuned to Spotify Radio. Everything read is checked: a slot past the live part of the array, a freed
// receiver or a receiver of another class fails the class or station test and is ignored.
TunedReceivers tunedReceivers(uintptr_t base) {
    TunedReceivers result;
    RadioLock guard(base);
    uintptr_t manager = 0, slot = 0, headphone = 0, holder = 0, list = 0;
    if (read(base + managerGlobal, manager) && manager && read(manager + managerHeadphoneSlot, slot) && slot &&
        read(slot + headphoneSlotReceiver, headphone) && headphone) {
        uintptr_t type = 0;
        if (read(headphone, type) && type == base + headphoneReceiverClass) {
            result.headphoneKnown = true;
            result.headphoneKey = receiverStationKey(headphone);
            read(headphone + receiverEnabledOffset, result.headphoneEnabled);
            read(headphone + receiverPowerOffset, result.headphonePower);
        }
    }
    if (!replacementStation || !read(replacementStation + stationReceiversOffset, holder) || !holder ||
        !read(holder + receiverArrayOffset, list) || !list) return result;
    std::array<uintptr_t, receiverArraySlots> seen{};
    for (size_t i = 0; i < receiverArraySlots; ++i) {
        uintptr_t receiver = 0, type = 0;
        if (!read(list + i * sizeof(uintptr_t), receiver) || !receiver || !read(receiver, type)) continue;
        if (std::find(seen.begin(), seen.begin() + i, receiver) != seen.begin() + i) continue;
        seen[i] = receiver;
        if (type == base + headphoneReceiverClass) {
            if (!receiverHoldsSpotify(receiver)) continue;
            // Turning the headphones off or taking them off leaves the station on the receiver and only drops enabled to 0 and
            // the power request to 2 (measured in game: 0/2 at off and at taken off, 1/1 at on and at put on).
            uint8_t enabled = 0;
            uint32_t power = 0;
            result.headphonesTuned = true;
            if (read(receiver + receiverEnabledOffset, enabled) && enabled == 1 &&
                read(receiver + receiverPowerOffset, power) && power == 1)
                result.headphones = true;
        } else if (type == base + worldReceiverClass && receiverHoldsSpotify(receiver)) {
            uint8_t enabled = 0;
            uint32_t power = 0;
            if (!read(receiver + receiverEnabledOffset, enabled) || enabled != 1 ||
                !read(receiver + receiverPowerOffset, power) || power != 1) continue;
            spotify_radio::Position place{};
            if (!receiverPosition(receiver, place)) ++result.unplaced;
            else if (result.worlds < maxWorldRadios) {
                result.volume[result.worlds] = worldVolumeLevel(receiver);
                result.position[result.worlds++] = place;
            }
        }
    }
    return result;
}

float loudness(spotify_radio::StereoGain gain) { return gain.left + gain.right; }

SpatialBridge* startSpatial() {
    const auto pid = std::to_wstring(GetCurrentProcessId());
    const auto name = L"Local\\LarpSpotifySpatial-" + pid;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        sizeof(SpatialBridge), name.c_str());
    if (!mapping) return nullptr;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mapping); return nullptr; }
    auto* bridge = static_cast<SpatialBridge*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(SpatialBridge)));
    wchar_t modulePath[MAX_PATH]{};
    const auto length = GetModuleFileNameW(radioModule, modulePath, MAX_PATH);
    if (bridge && length && length < MAX_PATH) {
        const std::wstring full(modulePath, length);
        const auto slash = full.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            const auto executable = full.substr(0, slash) + L"\\SpotifySpatialAudio.exe";
            auto command = L"\"" + executable + L"\" " + pid;
            STARTUPINFOW startup{sizeof(STARTUPINFOW)};
            PROCESS_INFORMATION process{};
            if (CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                               nullptr, nullptr, &startup, &process)) {
                CloseHandle(process.hThread);
                CloseHandle(process.hProcess);
                return bridge;
            }
        }
    }
    if (bridge) UnmapViewOfFile(bridge);
    CloseHandle(mapping);
    return nullptr;
}

void trial() {
    const auto base = reinterpret_cast<uintptr_t>(getGameBase());
    if (!supported(base)) {
        logLine("[RadioTrial] Build/signature check failed. Registry unchanged.");
        return;
    }
    if (!vehicle_position::available() || !receiverSupported(base)) {
        logLine("[RadioSpatial] Camera, vehicle or receiver check failed.");
        return;
    }
    auto* spatial = startSpatial();
    if (!spatial) {
        logLine("[RadioSpatial] Could not launch spatial audio helper.");
        return;
    }
    vehicle_position::Emitter emitter;
    constexpr uint8_t cameraFrameSignature[]{
        0xc5,0xf9,0x6f,0x15,0xd8,0x11,0xe2,0x04,0xc5,0xfc,0x10,0x05,0xb0,0x11,0xe2,0x04,
        0xc5,0xfc,0x10,0x1d,0x98,0x11,0xe2,0x04
    };
    const bool hasCameraFrame = matches(base + vehicle_position::cameraFrameCode, cameraFrameSignature);
    if (!hasCameraFrame) logLine("[RadioSpatial] Camera transform unavailable. Exterior pan is centered.");
    const auto readCamera = [base, hasCameraFrame] {
        vehicle_position::CameraFrame frame{};
        if (hasCameraFrame) {
            // Match the game's camera native, which holds this lock around the accessor.
            RadioLock guard(base);
            using GetFrame = void (*)(vehicle_position::CameraFrame*);
            reinterpret_cast<GetFrame>(base + vehicle_position::cameraFrameCode)(&frame);
        }
        return frame;
    };
    bool lastReceiverOff = false;
    bool lastPowerSuppressed = false;
    int lastHeadphones = 0;   // 0 not tuned to Spotify Radio, 1 tuned but off, 2 on and playing
    bool lastWorldAudible = false;
    int lastWorlds = -1, lastUnplaced = -1, lastVolume = -2;
    uint64_t lastHeadphoneState = ~0ull;
    const bool canCheckVehiclePower = vehicleRadioPowerSupported(base);
    constexpr uint8_t engineBitSignature[]{
        0x8a,0x40,0x10,0x24,0x04,0xc0,0xe8,0x02
    };
    const bool canReadEngineAudio = matches(base + 0x260419, engineBitSignature);
    if (!canCheckVehiclePower) logLine("[RadioSpatial] Vehicle radio power predicate unavailable.");
    const float radioRange = spotify_radio::SpatialSettings::load(radioModule).range;
    bool gameSoundProbe = false;
    {
        wchar_t ini[MAX_PATH]{};
        const DWORD n = GetModuleFileNameW(radioModule, ini, MAX_PATH);
        std::wstring dir(ini, n);
        const auto slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos && GetPrivateProfileIntW(L"Experimental", L"GameSound", 0, (dir.substr(0, slash + 1) + L"SpotifyRadio.ini").c_str()) == 1)
            gameSoundProbe = game_sound_probe::install(reinterpret_cast<uint8_t*>(base), logLine);
    }
    constexpr uint64_t dialogueNative = 0x0FE6A1905D353621ull;
    constexpr uint64_t cinematicNative = 0xCE552407408387F8ull;
    const bool canReadDialogue = nativeExists(dialogueNative) != FALSE;
    const bool canReadCinematic = nativeExists(cinematicNative) != FALSE;
    logLine(canReadDialogue && canReadCinematic ? "[RadioSpatial] Dialogue and cinematic signals available."
                                               : "[RadioSpatial] A dialogue or cinematic signal is unavailable.");

    logLine("[RadioSpatial] On-foot listening enabled: world radios and headphones.");
    logLine("[RadioTrial] Armed. Waiting for the original registry and no active station.");
    for (;;) {
        uintptr_t manager = 0;
        uint32_t total = 0;
        if (read(base + managerGlobal, manager) && manager &&
            read(manager + tableCountOffset, total) && total == stockCount &&
            call(countNative) == stockUnlocked && call(indexNative) == noStation) {
            if (selectedName(spotifyIndex) != spotifyKey || !replaceWktt(base, manager)) {
                logLine("[RadioTrial] Registration refused; no entry published.");
                return;
            }
            break;
        }
        scriptWait(250);
    }

    char message[128]{};
    std::snprintf(message, sizeof(message), "[RadioTrial] Replaced WKTT at runtime (0x%08x), index %u, native unlocked=%u.",
                  spotifyKey, spotifyIndex, call(countNative));
    logLine(message);
    if (!metadata_preview::install(base)) {
        logLine("[SpotifyMetadataPreview] Native UI verification failed.");
    } else if (!metadata_preview::installUiPass(base)) {
        logLine("[SpotifyMetadataPreview] Live refresh unavailable on this executable.");
    }
    auto* bridge = startDesktop();
    metadata_preview::desktop.store(bridge, std::memory_order_release);
    if (!bridge) logLine("[RadioTrial] Spotify desktop audio is unavailable.");
    if (bridge && pause_signal::supported(base)) {
        try {
            std::thread(pause_signal::run, base, bridge).detach();
        } catch (...) {
            logLine("[RadioTrial] Could not start pause synchronization.");
        }
    }
    LONG displayedSequence = 0;
    bool wasSelected = false;
    bool wasSeated = false;
    uint32_t lastStationIndex = noStation;
    std::array<int64_t, 11> previousEntryState{};
    for (;;) {
        const uint32_t index = call(indexNative);
        const bool selected = index == spotifyIndex && selectedName(index) == spotifyKey;
        const bool seated = isSeated();
        bool receiverOff = false;
        bool powerSuppressed = false;
        EntryRadioSample sample;
        const bool retuning = (call(retuningNative) & 0xff) != 0;
        auto gain = emitter.update(seated, selected, retuning, radioRange, receiverOff,
            [&](const auto& vehicle, bool& off) {
                return spotifyReceiverOn(base, vehicle, off, seated, canCheckVehiclePower, canReadEngineAudio,
                    powerSuppressed, sample);
            }, readCamera);
        // On foot: the headphones play flat stereo; a world radio tuned to Spotify Radio plays from where it stands.
        // Neither moves the player's station index, so they are read from the receivers tuned to the station.
        bool cabin = seated;
        const auto tuned = tunedReceivers(base);
        if (tuned.headphoneKnown) {
            const uint64_t state = (uint64_t(tuned.headphoneKey) << 16) | (uint64_t(tuned.headphoneEnabled) << 8) |
                                   (tuned.headphonePower & 0xff);
            if (state != lastHeadphoneState) {
                char text[160]{};
                std::snprintf(text, sizeof(text), "[RadioSpatial] Headphone receiver: station key=%08x enabled=%u power=%u.",
                              tuned.headphoneKey, tuned.headphoneEnabled, tuned.headphonePower);
                logLine(text);
                lastHeadphoneState = state;
            }
        }
        const int headphoneMode = tuned.headphones ? 2 : tuned.headphonesTuned ? 1 : 0;
        if (headphoneMode != lastHeadphones) {
            logLine(headphoneMode == 2 ? "[RadioSpatial] Headphones are on and tuned to Spotify Radio; playing flat stereo."
                    : headphoneMode == 1 ? "[RadioSpatial] Headphones tuned to Spotify Radio are off; Spotify output not used for them."
                                         : "[RadioSpatial] Headphones are no longer tuned to Spotify Radio.");
            lastHeadphones = headphoneMode;
        }
        bool worldAudible = false;
        float nearestWorld = -1.0f, nearestLevel = -1.0f;
        // In a car the car's own radio decides what is heard (the headphones keep their station when you get in).
        if (tuned.headphones && !seated) {
            gain = {1, 1};
            cabin = true;
            receiverOff = false;
        } else if (!seated && tuned.worlds) {
            const auto ped = vehicle_position::call<vehicle_position::Entity>(vehicle_position::player);
            if (ped) {
                const auto player = vehicle_position::call<vehicle_position::Vector>(vehicle_position::coords, ped.a, ped.b, 1ull).xyz();
                const auto camera = readCamera();
                spotify_radio::StereoGain world{};
                for (size_t i = 0; i < tuned.worlds; ++i) {
                    const auto& place = tuned.position[i];
                    const float metres = std::sqrt((place.x - player.x) * (place.x - player.x) +
                                                   (place.y - player.y) * (place.y - player.y) +
                                                   (place.z - player.z) * (place.z - player.z));
                    if (nearestWorld < 0 || metres < nearestWorld) {
                        nearestWorld = metres;
                        nearestLevel = tuned.volume[i];
                    }
                    const auto heard = spotify_radio::spatialGain(place, player, camera.position.xyz(), camera.right.xyz(),
                                                                  false, true, radioRange);
                    const float scale = volumeScale(tuned.volume[i]);
                    const spotify_radio::StereoGain quieter{heard.left * scale, heard.right * scale};
                    if (loudness(quieter) > loudness(world)) world = quieter;
                }
                if (loudness(world) > loudness(gain)) {
                    gain = world;
                    receiverOff = false;
                }
                worldAudible = loudness(world) > 0;
            }
        }
        if (static_cast<int>(tuned.worlds) != lastWorlds || static_cast<int>(tuned.unplaced) != lastUnplaced ||
            worldAudible != lastWorldAudible) {
            char text[200]{};
            std::snprintf(text, sizeof(text),
                "[RadioSpatial] World radios tuned to Spotify Radio: %zu playing, %zu without a readable position; nearest %.1f m; %s.",
                tuned.worlds, tuned.unplaced, nearestWorld, worldAudible ? "audible" : "out of range or not used");
            logLine(text);
            lastWorlds = static_cast<int>(tuned.worlds);
            lastUnplaced = static_cast<int>(tuned.unplaced);
            lastWorldAudible = worldAudible;
        }
        if (nearestWorld >= 0) {
            const int level = nearestLevel < 0 ? -1 : static_cast<int>(std::lround(nearestLevel * 100.0f));
            if (level != lastVolume) {
                char text[160]{};
                if (level < 0) std::snprintf(text, sizeof(text), "[RadioSpatial] Nearest world radio volume level unreadable; full volume.");
                else std::snprintf(text, sizeof(text), "[RadioSpatial] Nearest world radio volume level %.2f; Spotify plays x%.2f.",
                                   nearestLevel, volumeScale(nearestLevel));
                logLine(text);
                lastVolume = level;
            }
        }
        if (powerSuppressed && !lastPowerSuppressed) {
            logLine(seated ? "[RadioSpatial] Stock vehicle radio predicate blocked cabin playback."
                           : "[RadioSpatial] Stock vehicle radio predicate blocked exterior playback.");
        }
        lastPowerSuppressed = powerSuppressed;
        metadata_preview::receiverOff.store(receiverOff, std::memory_order_relaxed);
        if (receiverOff != lastReceiverOff) {
            logLine(receiverOff ? "[RadioSpatial] Native receiver off; Spotify output muted."
                                : "[RadioSpatial] Native receiver mute cleared.");
            lastReceiverOff = receiverOff;
        }
        const bool audible = gain.left > 0 || gain.right > 0;
        if (seated) {
            const std::array<int64_t, 11> state{sample.engineAudio, sample.receiverEnabled,
                sample.powerRequest, sample.stockCanPlay, sample.stationKey, index, selected,
                sample.spotifyReceiver, sample.receiverAllowed, retuning, audible};
            if (!wasSeated || state != previousEntryState) {
                char entryLog[480]{};
                std::snprintf(entryLog, sizeof(entryLog),
                    "[RadioEntryDiag] %s lastIndex=%u engineAudio=%d receiverEnabled=%d powerRequest=%d "
                    "stockCanPlay=%d receiverKey=%08x nativeIndex=%u selected=%d spotifyReceiver=%d allowed=%d "
                    "retuning=%d spatial=%d bridgeActive=%d Emitter::update=%s",
                    wasSeated ? "state" : "entry", lastStationIndex, sample.engineAudio, sample.receiverEnabled,
                    sample.powerRequest, sample.stockCanPlay, sample.stationKey, index, selected,
                    sample.spotifyReceiver, sample.receiverAllowed, retuning, audible, bridge && audible,
                    audible ? "cabin_gain_1: receiverAllowed+selected+notRetuning" : "silent");
                logLine(entryLog);
                previousEntryState = state;
            }
        }
        if (index != noStation) lastStationIndex = index;
        wasSeated = seated;
        const bool dialogue = audible && canReadDialogue &&
            (vehicle_position::call<uint32_t>(dialogueNative, 0ull) & 0xff) != 0;
        const bool cinematic = audible && canReadCinematic && (call(cinematicNative) & 0xff) != 0;
        publishSpatial(*spatial, gain, cabin, dialogue, cinematic, receiverOff);
        if (bridge) {
            metadata_preview::diagnosticSelected.store(selected, std::memory_order_relaxed);
            metadata_preview::queueTrackChange(*bridge, selected && seated && !receiverOff);
            const bool active = gain.left > 0 || gain.right > 0;
            InterlockedExchange(&bridge->active, active ? 1 : 0);
            InterlockedExchange64(&bridge->tick, static_cast<LONG64>(GetTickCount64()));
            // The track notice is left to the Spotify Radio Kerosene addon's player card.
            if (!selected) displayedSequence = 0;
        }
        if (selected && !wasSelected) {
            logLine("[RadioTrial] Confirmed selection: spotify_radio.");
            showNotification("Spotify Radio");
        } else if (!selected && wasSelected) {
            logLine("[RadioTrial] Left spotify_radio.");
        }
        wasSelected = selected;
        if (gameSoundProbe) {
            static ULONGLONG nextReport = 0;
            if (GetTickCount64() >= nextReport) { nextReport = GetTickCount64() + 10000; game_sound_probe::report(); }
        }
        scriptWait(50);
    }
}
}

void startPlayerCard(HMODULE module);  // src/player-card/card.cpp

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        radioModule = module;
        scriptRegister(module, trial);
        startPlayerCard(module);
    }
    return TRUE;
}
