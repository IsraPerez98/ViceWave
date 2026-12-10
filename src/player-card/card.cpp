// Spotify Radio player card: a small Spotify-style card over the game while the Spotify Radio station plays (cover,
// title, artist, progress, over a blurred copy of the cover), plus pad controls: hold the right stick in and press the
// d-pad up (play / pause), right (next), left (previous) or down (volume). Keyboard: Ctrl+Alt+Space, Ctrl+Alt+Right /
// Left, Ctrl+Alt+Up / Down.
//
// Runs as a second ViceHook script in zSpotifyRadioTrial.dll. Settings: [Card] in SpotifyRadio.ini, read again
// whenever the file changes, so the card can be placed with the game running.
// GPL-3.0-or-later, like the rest of this project.
#define NOMINMAX
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "natives.h"  // ViceHook SDK: natives, drawing, getPadState, blockGameInput
#include "media.h"

namespace {

// ---- settings ([Card] in SpotifyRadio.ini) ----------------------------------------------------------------------------
struct Settings {
    int show = 1;          // 0 off, 1 a few seconds after a change, 2 always while the station plays,
                           // 3 always in a car, 4 always (on foot too)
    int position = 0;      // 0 top right, 1 top left, 2 top centre, 3 bottom right, 4 bottom left, 5 bottom centre
    int moveRight = 0;     // percent of the window
    int moveDown = 0;
    float x = -1, y = -1;  // exact spot: top-left corner of the card in percent of the window; -1 = use Position/Move
    int size = 100;        // percent
    int opacity = 100;     // percent, 20 to 100
    int buttons = 1;       // 1: right stick + d-pad, 0: off
    int keys = 1;          // 1: Ctrl+Alt shortcuts, 0: off
    int autoPlay = 1;      // play Spotify when you tune to Spotify Radio
    int pauseOnLeave = 1;  // pause it once the station goes quiet (tuned away, engine off, walked out of range)
};
Settings g_set;
wchar_t g_ini[MAX_PATH] = L"";
FILETIME g_iniTime{};

void readSettings() {
    auto get = [](const wchar_t* key, int def, int lo, int hi) {
        const int v = static_cast<int>(GetPrivateProfileIntW(L"Card", key, def, g_ini));
        return v < lo ? lo : (v > hi ? hi : v);
    };
    g_set.show = get(L"Show", 1, 0, 4);
    g_set.position = get(L"Position", 0, 0, 5);
    g_set.moveRight = get(L"MoveRight", 0, -50, 50);
    g_set.moveDown = get(L"MoveDown", 0, -50, 50);
    auto getf = [](const wchar_t* key) {
        wchar_t raw[32]{};
        GetPrivateProfileStringW(L"Card", key, L"", raw, 32, g_ini);
        wchar_t* end = nullptr;
        const float v = wcstof(raw, &end);
        return (end == raw || !(v == v)) ? -1.0f : (v < 0 ? 0.0f : (v > 100 ? 100.0f : v));
    };
    g_set.x = getf(L"X");
    g_set.y = getf(L"Y");
    g_set.size = get(L"Size", 100, 50, 200);
    g_set.opacity = get(L"Opacity", 100, 20, 100);
    g_set.buttons = get(L"Buttons", 1, 0, 1);
    g_set.keys = get(L"Keys", 1, 0, 1);
    g_set.autoPlay = get(L"AutoPlay", 1, 0, 1);
    g_set.pauseOnLeave = get(L"PauseOnLeave", 1, 0, 1);
}

// Re-reads the settings when the file changed. Returns true when it did.
bool refreshSettings() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!g_ini[0] || !GetFileAttributesExW(g_ini, GetFileExInfoStandard, &a)) return false;
    if (CompareFileTime(&a.ftLastWriteTime, &g_iniTime) == 0) return false;
    g_iniTime = a.ftLastWriteTime;
    readSettings();
    return true;
}

// ---- state -----------------------------------------------------------------------------------------------------------
double g_clock = 0, g_showUntil = 0, g_previewUntil = 0;
media::State g_st{};
char g_lastTrack[192] = "";
int g_lastStatus = -9;
bool g_inCar = false, g_onStation = false, g_played = false;
double g_quietSince = -1;
unsigned short g_prevButtons = 0;
float g_W = 2560, g_H = 1440;
double g_winCheck = -10, g_iniCheck = -10;

struct Pad { unsigned short buttons; unsigned char lt, rt; short lx, ly, rx, ry; };
typedef BOOL (*GetPadFn)(Pad*);
GetPadFn g_getPad = nullptr;
constexpr unsigned short kRS = 0x0080, kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008;

void showCard(double secs = 6.0);

// ---- volume: [Spatial] RadioVolume, which the audio helper picks up while playing --------------------------------------
double g_volFlashUntil = 0;
int g_volPct = -1;
int readVolume() {
    wchar_t raw[32]{};
    GetPrivateProfileStringW(L"Spatial", L"RadioVolume", L"1.0", raw, 32, g_ini);
    wchar_t* end = nullptr;
    const double v = wcstod(raw, &end);
    const int pct = end == raw ? 100 : static_cast<int>(v * 100.0 + 0.5);
    return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
}
void setVolume(int pct) {
    pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    wchar_t raw[16];
    swprintf(raw, 16, L"%.2f", pct / 100.0);
    WritePrivateProfileStringW(L"Spatial", L"RadioVolume", raw, g_ini);
    WIN32_FILE_ATTRIBUTE_DATA a{};  // our own write: not a settings change to preview
    if (GetFileAttributesExW(g_ini, GetFileExInfoStandard, &a)) g_iniTime = a.ftLastWriteTime;
    g_volPct = pct;
    g_volFlashUntil = g_clock + 1.6;
    showCard();
}
void stepVolume(int d) { setVolume((g_volPct >= 0 ? g_volPct : readVolume()) + d); }
// The pad has only d-pad down for volume: it steps 100 > 75 > 50 > 25 and back to 100.
void cycleVolume() {
    const int v = g_volPct >= 0 ? g_volPct : readVolume();
    setVolume(v > 75 ? 75 : v > 50 ? 50 : v > 25 ? 25 : 100);
}

void showCard(double secs) { g_showUntil = g_clock + secs; }

// The station script says through "Local\LarpSpotifyRadio-<pid>" when Spotify Radio is the station you hear.
struct StationBridge { uint32_t magic; volatile LONG active; volatile LONG64 tick; };
const StationBridge* g_bridge = nullptr;
double g_bridgeRetry = 0;
bool stationPlaying() {
    if (!g_bridge) {
        if (g_clock < g_bridgeRetry) return false;
        g_bridgeRetry = g_clock + 2.0;
        wchar_t name[64];
        swprintf(name, 64, L"Local\\LarpSpotifyRadio-%lu", GetCurrentProcessId());
        HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
        if (!m) return false;
        g_bridge = static_cast<const StationBridge*>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof(StationBridge)));
        CloseHandle(m);
        if (!g_bridge) return false;
    }
    if (g_bridge->magic != 0x53505231) return false;
    const unsigned long long t = static_cast<unsigned long long>(g_bridge->tick), now = GetTickCount64();
    return g_bridge->active == 1 && t != 0 && t <= now && now - t < 3000;
}

bool safeNow() {
    if (!PLAYER::PLAYER_PED_ID().valid()) return false;
    if (DLC::GET_IS_LOADING_SCREEN_ACTIVE()) return false;
    if (!CAM::IS_SCREEN_FADED_IN()) return false;
    return true;
}

// ---- the game window -------------------------------------------------------------------------------------------------
struct FindWin { DWORD pid; long area; float w, h; };
BOOL CALLBACK enumWin(HWND h, LPARAM l) {
    auto* f = reinterpret_cast<FindWin*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h)) return TRUE;
    RECT r;
    if (!GetClientRect(h, &r)) return TRUE;
    const long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) { f->area = a; f->w = float(r.right - r.left); f->h = float(r.bottom - r.top); }
    return TRUE;
}
void readWindow() {
    FindWin f{GetCurrentProcessId(), 0, 0, 0};
    EnumWindows(enumWin, reinterpret_cast<LPARAM>(&f));
    if (f.area > 0 && f.w > 100 && f.h > 100) {
        if (f.w != g_W || f.h != g_H) {
            char m[96];
            snprintf(m, sizeof m, "[SpotifyRadio] Card uses a %.0f x %.0f window.", f.w, f.h);
            logLine(m);
        }
        g_W = f.w; g_H = f.h;
    }
}

// ---- drawing in pixels -----------------------------------------------------------------------------------------------
float g_alpha = 1.0f;
uint32_t col(uint32_t rgb, float a = 1.0f) {
    const float v = a * g_alpha * 255.0f + 0.5f;
    return (rgb << 8) | static_cast<uint32_t>(v < 1.0f ? 1.0f : (v > 255.0f ? 255.0f : v));
}
void rectPx(float x, float y, float w, float h, uint32_t c) {
    const float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f), x1 = floorf(x + w + 0.5f), y1 = floorf(y + h + 0.5f);
    if (x1 <= x0 || y1 <= y0) return;
    drawRect(x0 / g_W, y0 / g_H, (x1 - x0) / g_W, (y1 - y0) / g_H, c);
}
void imagePx(int tex, float x, float y, float w, float h, float a) {
    const float x0 = floorf(x + 0.5f), y0 = floorf(y + 0.5f);
    drawImage(tex, x0 / g_W, y0 / g_H, floorf(w + 0.5f) / g_W, floorf(h + 0.5f) / g_H, a * g_alpha);
}
void roundPx(float x, float y, float w, float h, float r, uint32_t c) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    const int rows = static_cast<int>(ceilf(r));
    for (int i = 0; i < rows; ++i) {
        const float dy = r - (i + 0.5f);
        const float in = r - sqrtf(r * r - dy * dy > 0 ? r * r - dy * dy : 0);
        rectPx(x + in, y + i, w - 2 * in, 1, c);
        rectPx(x + in, y + h - i - 1, w - 2 * in, 1, c);
    }
    rectPx(x, y + rows, w, h - 2 * rows, c);
}
void textPx(const char* t, float x, float y, float size, uint32_t c, int align) {
    drawText(t, x / g_W, y / g_H, size / g_H, c, align);
}

void clip(char* dst, size_t cap, const char* src, int maxChars) {
    size_t i = 0;
    int chars = 0;
    while (src[i] && chars < maxChars) {
        ++i;
        while ((static_cast<unsigned char>(src[i]) & 0xC0) == 0x80) ++i;
        ++chars;
    }
    if (!src[i] && i < cap) { memcpy(dst, src, i + 1); return; }
    if (i + 4 > cap) i = cap - 4;
    while (i > 0 && (static_cast<unsigned char>(src[i]) & 0xC0) == 0x80) --i;
    memcpy(dst, src, i);
    memcpy(dst + i, "...", 4);
}

void fmtTime(char* out, size_t cap, long long ms) {
    const long long s = ms / 1000;
    if (s >= 3600) snprintf(out, cap, "%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(out, cap, "%lld:%02lld", s / 60, s % 60);
}

struct ArtTex { char path[260]; int tex; };
ArtTex g_arts[128];  // ViceHook can't free a texture: each file is loaded once and kept (64 tracks a session)
int g_artCount = 0;
int artTexture(const char* path) {
    if (!path[0]) return -1;
    for (int i = 0; i < g_artCount; ++i)
        if (strcmp(g_arts[i].path, path) == 0) return g_arts[i].tex;
    if (g_artCount >= 128) return -1;
    ArtTex& a = g_arts[g_artCount++];
    snprintf(a.path, sizeof a.path, "%s", path);
    a.tex = createTexture(path);
    return a.tex;
}

void drawCard() {
    const bool preview = g_clock < g_previewUntil;
    // Shown for a few seconds after any change in a car (play, pause, skip, volume, a new song), whatever the radio
    // plays; with Show=2 it also stays while Spotify Radio plays.
    const bool flash = g_clock < g_showUntil;
    const bool stays = (g_set.show == 2 && g_onStation) || (g_set.show == 3 && g_inCar) || g_set.show == 4;
    if (!preview) {
        if (g_set.show == 0 || (!g_inCar && g_set.show != 4)) return;
        if (!flash && !stays) return;
    }
    g_alpha = 1.0f;
    if (!preview && !stays && g_showUntil - g_clock < 0.4) g_alpha = static_cast<float>((g_showUntil - g_clock) / 0.4);
    g_alpha *= g_set.opacity / 100.0f;

    const float s = (g_H / 1080.0f) * (g_set.size / 100.0f);
    const float W = 380 * s, H = 112 * s, margin = 28 * s;
    float x = 0, y = 0;
    switch (g_set.position) {
        case 0: x = g_W - margin - W; y = margin; break;
        case 1: x = margin;           y = margin; break;
        case 2: x = (g_W - W) / 2;    y = margin; break;
        case 3: x = g_W - margin - W; y = g_H - margin - H; break;
        case 4: x = margin;           y = g_H - margin - H; break;
        default: x = (g_W - W) / 2;   y = g_H - margin - H; break;
    }
    if (g_set.x >= 0 && g_set.y >= 0) {  // exact: X and Y are where the card's top-left corner sits, in percent of the window
        x = g_W * g_set.x / 100.0f;
        y = g_H * g_set.y / 100.0f;
        if (x > g_W - W) x = g_W - W;
        if (y > g_H - H) y = g_H - H;
    } else {
        x += g_W * g_set.moveRight / 100.0f;
        y += g_H * g_set.moveDown / 100.0f;
    }
    {
        static float lx = -1, ly = -1;
        if (x != lx || y != ly) {
            lx = x; ly = y;
            char m[128];
            snprintf(m, sizeof m, "[SpotifyRadio] Card at %.0f, %.0f px (%.0f x %.0f) in %.0f x %.0f.", x, y, W, H, g_W, g_H);
            logLine(m);
        }
    }
    auto X = [&](float px) { return x + px * s; };
    auto Y = [&](float px) { return y + px * s; };

    const media::State& st = g_st;
    const bool none = st.status == media::NOT_RUNNING;

    const int bg = none ? -1 : artTexture(st.bg);
    if (bg >= 0) imagePx(bg, x, y, W, H, 1.0f);
    else roundPx(x, y, W, H, 8 * s, col(0x181818, 0.97f));

    const int tex = none ? -1 : artTexture(st.art);
    if (tex >= 0) imagePx(tex, X(12), Y(12), 88 * s, 88 * s, 1.0f);
    else roundPx(X(12), Y(12), 88 * s, 88 * s, 4 * s, col(0xFFFFFF, 0.08f));

    const float tx = X(112), tw = 256;
    char title[200], artist[120];
    clip(title, sizeof title, none ? "Nothing playing" : (st.title[0] ? st.title : st.track), static_cast<int>(tw / (16 * 0.56f)));
    if (g_clock < g_volFlashUntil) snprintf(artist, sizeof artist, "Volume %d%%", g_volPct);
    else clip(artist, sizeof artist, none ? "Play something on your PC" : (st.artist[0] ? st.artist : st.app),
              static_cast<int>(tw / (13.5f * 0.52f)));
    textPx(title, tx, Y(15), 16 * s, col(0xFFFFFF), 0);
    textPx(artist, tx, Y(37), 13.5f * s, col(0xFFFFFF, 0.70f), 0);

    const float cx = X(112 + tw / 2), cy = Y(70);
    static int icons[4] = {-2, -2, -2, -2};
    if (icons[0] == -2 && media::icon(0)[0])
        for (int i = 0; i < 4; ++i) icons[i] = createTexture(media::icon(i));
    const bool playing = st.status == media::PLAYING;
    const int btn = icons[playing ? media::ICON_PAUSE : media::ICON_PLAY];
    if (btn >= 0 && icons[media::ICON_PREV] >= 0 && icons[media::ICON_NEXT] >= 0) {
        imagePx(icons[media::ICON_PREV], cx - 51 * s, cy - 7 * s, 14 * s, 14 * s, 0.80f);
        imagePx(icons[media::ICON_NEXT], cx + 37 * s, cy - 7 * s, 14 * s, 14 * s, 0.80f);
        imagePx(btn, cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 1.0f);
    } else {
        roundPx(cx - 16 * s, cy - 16 * s, 32 * s, 32 * s, 16 * s, col(0xFFFFFF));
    }

    const float by = Y(97), bx0 = X(146), bx1 = X(334);
    float frac = 0;
    if (!none && st.durMs > 0 && st.posMs >= 0) {
        long long pos = st.posMs;
        if (playing) pos += static_cast<long long>(GetTickCount64() - st.stamp);
        if (pos > st.durMs) pos = st.durMs;
        frac = static_cast<float>(pos) / static_cast<float>(st.durMs);
        char a[16], b[16];
        fmtTime(a, sizeof a, pos);
        fmtTime(b, sizeof b, st.durMs);
        textPx(a, X(140), Y(91), 11 * s, col(0xFFFFFF, 0.65f), 2);
        textPx(b, X(340), Y(91), 11 * s, col(0xFFFFFF, 0.65f), 0);
    }
    roundPx(bx0, by, bx1 - bx0, 4 * s, 2 * s, col(0xFFFFFF, 0.25f));
    if (frac > 0) roundPx(bx0, by, (bx1 - bx0) * frac, 4 * s, 2 * s, col(0xFFFFFF));
}

void togglePlay() {
    const media::State st = media::get();
    if (st.status == media::NOT_RUNNING) { showNotification("Spotify Radio: play something on your PC first."); return; }
    if (st.status == media::PLAYING) media::pause(); else media::play();
}

// Hold the right stick in and press the d-pad. The game doesn't see the d-pad while the stick is held.
void readButtons() {
    if (!g_getPad || g_set.buttons == 0) return;
    Pad p{};
    if (!g_getPad(&p)) { g_prevButtons = 0; return; }
    const unsigned short now = p.buttons, pressed = now & ~g_prevButtons;
    g_prevButtons = now;
    if (!g_inCar || !(now & kRS)) return;
    blockGameInput(VH_BLOCK_PAD_NAV);
    if (pressed & kUp)    { togglePlay(); g_played = true; showCard(); }
    if (pressed & kRight) { media::next(); showCard(); }
    if (pressed & kLeft)  { media::prev(); showCard(); }
    if (pressed & kDown)  { cycleVolume(); showCard(); }
}

// Ctrl+Alt shortcuts, only while the game window is in front.
bool g_keyWas[5] = {};
void readKeys() {
    if (g_set.keys == 0 || !g_inCar) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool mods = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000);
    const int keys[5] = {VK_SPACE, VK_RIGHT, VK_LEFT, VK_UP, VK_DOWN};
    for (int i = 0; i < 5; ++i) {
        const bool down = mods && (GetAsyncKeyState(keys[i]) & 0x8000);
        if (down && !g_keyWas[i]) {
            if (i == 0) { togglePlay(); g_played = true; }
            else if (i == 1) media::next();
            else if (i == 2) media::prev();
            else if (i == 3) stepVolume(10);
            else stepVolume(-10);
            showCard();
        }
        g_keyWas[i] = down;
    }
}

void tick(double dt, double& timer) {
    g_clock += dt;
    if (g_clock - g_winCheck > 2.0) {
        g_winCheck = g_clock;
        readWindow();
    }
    if (g_clock - g_iniCheck > 0.25) {  // the editor moves the card live: look at the file four times a second
        g_iniCheck = g_clock;
        if (refreshSettings()) {  // edited the INI: show where the card sits now
            g_volPct = -1;
            if (g_clock > 5) g_previewUntil = g_clock + 4.0;
        }
    }
    readButtons();
    readKeys();
    drawCard();

    timer += dt;
    if (timer < 0.25) return;
    timer = 0;

    const media::State st = media::get();
    g_st = st;
    if (strcmp(st.track, g_lastTrack) != 0 || st.status != g_lastStatus) {
        snprintf(g_lastTrack, sizeof g_lastTrack, "%s", st.track);
        g_lastStatus = st.status;
        if (g_inCar) showCard();  // a new song, or played / paused from the app itself
    }

    if (!safeNow()) return;
    const bool inCar = PED::IS_PED_IN_ANY_VEHICLE(PLAYER::PLAYER_PED_ID(), FALSE, FALSE, FALSE) != FALSE;
    // The station stays live outside the car while the engine runs and you are within range,
    // so the music keeps coming from the car like any other radio.
    const bool live = stationPlaying();
    // On foot the station can still be live: a world radio in range, the headphones, or the car you left.
    const bool onStation = live;
    if (onStation && !g_onStation) {  // tuned to Spotify Radio, or got in with it on
        showCard(8.0);
        if (g_set.autoPlay && st.status != media::PLAYING && st.status != media::NOT_RUNNING) media::play();
        g_played = true;
    }
    if (live || !g_played) {
        g_quietSince = -1;
    } else {  // tuned away, engine off or walked out of range: pause after a short grace
        if (g_quietSince < 0) g_quietSince = g_clock;
        if (g_clock - g_quietSince > 1.5) {
            if (g_set.pauseOnLeave && st.status == media::PLAYING) media::pause();
            g_played = false;
            g_quietSince = -1;
        }
    }
    g_inCar = inCar;
    g_onStation = onStation;
}

void cardScript() {
#ifdef LARP_VISE
    g_getPad = (GetPadFn)&getPadState;
#else
    if (HMODULE vh = GetModuleHandleW(L"ViceHook.dll")) g_getPad = (GetPadFn)GetProcAddress(vh, "getPadState");
#endif
    readSettings();
    media::setIni(g_ini);
    media::setSource(media::ANY);  // the station plays whichever app is on the silent output
    media::start();
    logLine("[SpotifyRadio] Player card ready.");
    ULONGLONG last = GetTickCount64();
    double timer = 0;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const double dt = (now - last) / 1000.0;
        last = now;
        tick(dt > 0.5 ? 0.5 : dt, timer);
        scriptWait(0);
    }
}

}  // namespace

// Called from DllMain: the INI is beside the DLL.
void startPlayerCard(HMODULE module) {
    wchar_t path[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(module, path, MAX_PATH);
    if (n && n < MAX_PATH) {
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) { slash[1] = 0; swprintf(g_ini, MAX_PATH, L"%sSpotifyRadio.ini", path); }
    }
    scriptRegister(module, cardScript);
}
