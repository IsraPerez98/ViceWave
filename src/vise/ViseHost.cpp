// ViseHost.cpp  --  lets the ViceHook-style plugin code run as a VISE .asi (letilav0's VISE, MIT).
//
// The station, spatial bridge and player card were written against the ViceHook SDK: a script function that loops
// with scriptWait(), natives called by 64-bit id, and drawRect / drawText / drawImage for 2D. VISE offers a smaller C
// ABI (vise.h): a tick callback and invoke_native. This file provides the ViceHook functions on top of that:
//
//   scripts       each script runs as a fiber, resumed from VISE's tick; scriptWait() switches back to the tick.
//   natives       nativeInit / nativePush64 / nativeCall go to the host's invoke_native (the 64-bit ids are the same).
//   game base     found by walking the process' memory for the title's PE header (size and timestamp of build 1.0.2.1).
//   drawing       VISE has no drawing call a plugin can rely on, so the card is drawn here: the draw calls of one tick
//                 are collected, then rendered by GDI+ into a click-through, always-on-top layered window that sits
//                 exactly over the game's client area (only the part that changes is drawn).
//   pad           XInput. VISE cannot hide the d-pad from the game, so blockGameInput does nothing.
//
// GPL-3.0-or-later, like the rest of Larp Radio. vise.h is MIT (see src/vise-sdk/LICENSE).
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
using std::min;
using std::max;
#include <objidl.h>
#include <gdiplus.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../vise-sdk/vise.h"
#include "../vicehook-sdk/main.h"

namespace {

constexpr uint32_t kBuildTimestamp = 1794606036;     // game_scarlett_master.exe 1.0.2.1 (0x6AF783D4)
constexpr uint32_t kBuildImageSize = 184995840;

const vise_host_api_v1* g_host = nullptr;
vise_handle_t g_tickHandle{};
std::atomic<bool> g_natives{false};

void hostLog(vise_log_level_t level, const char* text) {
    if (!g_host || !g_host->log) return;
    g_host->log(g_host->ctx, level, vise_str_view_t{text, std::strlen(text)});
}

// ---- scripts as fibers ------------------------------------------------------------------------------------------------
struct Script {
    void (*main)() = nullptr;
    LPVOID fiber = nullptr;
    ULONGLONG wakeAt = 0;
    bool dead = false;
};
std::vector<Script*> g_scripts;
std::vector<void (*)()> g_pending;  // registered from DllMain, started on the first tick
std::mutex g_pendingLock;
thread_local LPVOID tl_home = nullptr;  // the tick's own fiber, which scripts switch back to
LPVOID g_home = nullptr;
Script* g_current = nullptr;

void CALLBACK fiberEntry(LPVOID param) {
    auto* script = static_cast<Script*>(param);
    script->main();   // scripts loop forever; if one returns it is finished
    script->dead = true;
    for (;;) SwitchToFiber(g_home);
}

// ---- natives ----------------------------------------------------------------------------------------------------------
uint64_t g_hash = 0;
vise_native_ctx_v1 g_ctx{};
uint64_t g_return[16]{};

// ---- the game's image ------------------------------------------------------------------------------------------------
uint8_t* g_gameBase = nullptr;
ULONGLONG g_nextScan = 0;

bool headerMatches(const uint8_t* base) {
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.TimeDateStamp == kBuildTimestamp &&
               nt->OptionalHeader.SizeOfImage == kBuildImageSize;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint8_t* findGameBase() {
    if (g_gameBase) return g_gameBase;
    const ULONGLONG now = GetTickCount64();
    if (now < g_nextScan) return nullptr;
    g_nextScan = now + 3000;  // a scan walks the address space: not more than once in a few seconds
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uint8_t* address = static_cast<const uint8_t*>(si.lpMinimumApplicationAddress);
    const uint8_t* end = static_cast<const uint8_t*>(si.lpMaximumApplicationAddress);
    MEMORY_BASIC_INFORMATION mbi;
    while (address < end && VirtualQuery(address, &mbi, sizeof mbi) == sizeof mbi) {
        const uint8_t* base = static_cast<const uint8_t*>(mbi.BaseAddress);
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && mbi.AllocationBase == mbi.BaseAddress &&
            mbi.RegionSize >= kBuildImageSize / 64 && headerMatches(base)) {
            g_gameBase = const_cast<uint8_t*>(base);
            char line[96];
            std::snprintf(line, sizeof line, "Larp Radio: game image found at %p.", static_cast<const void*>(base));
            hostLog(VISE_LOG_INFO, line);
            return g_gameBase;
        }
        if (base + mbi.RegionSize <= address) break;
        address = base + mbi.RegionSize;
    }
    return nullptr;
}

// ---- drawing ----------------------------------------------------------------------------------------------------------
struct Command {
    enum Kind { Rect, Text, Image } kind = Rect;
    float x = 0, y = 0, w = 0, h = 0, size = 0, opacity = 1;
    uint32_t rgba = 0;
    int align = 0, texture = -1;
    std::string text;
};
std::vector<Command> g_frame;       // this tick's draw calls (tick thread only)
std::mutex g_overlayLock;
std::vector<Command> g_shown;       // the last finished frame, for the overlay thread
std::vector<std::pair<std::string, ULONGLONG>> g_toasts;  // text, expires
bool g_frameFresh = false;
HANDLE g_frameEvent = nullptr;
std::thread g_overlayThread;
std::atomic<bool> g_quit{false};

std::mutex g_textureLock;
std::vector<Gdiplus::Bitmap*> g_textures;

std::wstring widen(const char* utf8) {
    if (!utf8 || !*utf8) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    std::wstring out(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), n);
    return out;
}

struct GameWindow { DWORD pid; long area; HWND hwnd; };
BOOL CALLBACK pickWindow(HWND h, LPARAM l) {
    auto* f = reinterpret_cast<GameWindow*>(l);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != f->pid || !IsWindowVisible(h)) return TRUE;
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    if (wcsncmp(cls, L"LarpRadioOverlay", 16) == 0) return TRUE;
    RECT r;
    if (!GetClientRect(h, &r)) return TRUE;
    const long a = (r.right - r.left) * (r.bottom - r.top);
    if (a > f->area) { f->area = a; f->hwnd = h; }
    return TRUE;
}
HWND gameWindow() {
    GameWindow f{GetCurrentProcessId(), 0, nullptr};
    EnumWindows(pickWindow, reinterpret_cast<LPARAM>(&f));
    return f.area > 10000 ? f.hwnd : nullptr;
}

LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, w, l);
}

Gdiplus::Color toColor(uint32_t rgba, float extra = 1.0f) {
    const float a = (rgba & 0xFF) * extra;
    return Gdiplus::Color(static_cast<BYTE>(a < 0 ? 0 : (a > 255 ? 255 : a + 0.5f)), static_cast<BYTE>((rgba >> 24) & 0xFF),
                          static_cast<BYTE>((rgba >> 16) & 0xFF), static_cast<BYTE>((rgba >> 8) & 0xFF));
}

struct PixelRect { float x0, y0, x1, y1; };

void overlayMain() {
    Gdiplus::GdiplusStartupInput startup;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &startup, nullptr) != Gdiplus::Ok) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = overlayProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LarpRadioOverlay";
    RegisterClassW(&wc);
    HWND overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                   L"LarpRadioOverlay", L"Larp Radio", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    bool visible = false;
    {
    Gdiplus::Bitmap scratch(1, 1, PixelFormat32bppPARGB);
    Gdiplus::Graphics measure(&scratch);
    while (!g_quit.load()) {
        WaitForSingleObject(g_frameEvent, 200);
        if (g_quit.load()) break;
        std::vector<Command> frame;
        {
            std::lock_guard<std::mutex> lock(g_overlayLock);
            frame = g_shown;
            const ULONGLONG now = GetTickCount64();
            g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(), [now](const auto& t) { return t.second <= now; }), g_toasts.end());
        }
        HWND game = gameWindow();
        const bool foreground = game && (GetForegroundWindow() == game || GetForegroundWindow() == overlay);
        RECT client{};
        POINT origin{0, 0};
        if (game) { GetClientRect(game, &client); ClientToScreen(game, &origin); }
        const float W = static_cast<float>(client.right - client.left), H = static_cast<float>(client.bottom - client.top);
        {   // toasts: a few lines at the top left, under the card's usual spot
            std::lock_guard<std::mutex> lock(g_overlayLock);
            float y = 0.03f;
            for (auto& t : g_toasts) {
                Command c;
                c.kind = Command::Text; c.x = 0.02f; c.y = y; c.size = 0.022f; c.rgba = 0xFFFFFFE6u; c.text = t.first;
                frame.push_back(c);
                y += 0.03f;
            }
        }
        if (!foreground || frame.empty() || W < 100 || H < 100) {
            if (visible) { ShowWindow(overlay, SW_HIDE); visible = false; }
            continue;
        }

        // The area the commands cover, in pixels.
        PixelRect box{1e9f, 1e9f, -1e9f, -1e9f};
        auto grow = [&](float x0, float y0, float x1, float y1) {
            box.x0 = std::min(box.x0, x0); box.y0 = std::min(box.y0, y0);
            box.x1 = std::max(box.x1, x1); box.y1 = std::max(box.y1, y1);
        };
        for (const auto& c : frame) {
            if (c.kind == Command::Text) {
                const std::wstring text = widen(c.text.c_str());
                Gdiplus::FontFamily family(L"Segoe UI");
                Gdiplus::Font font(&family, c.size * H, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                Gdiplus::RectF layout, bounds;
                Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
                measure.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &fmt, &bounds);
                const float tw = bounds.Width + 2, th = bounds.Height + 2;
                const float x = c.x * W - (c.align == 1 ? tw / 2 : (c.align == 2 ? tw : 0));
                grow(x - 1, c.y * H - 1, x + tw + 1, c.y * H + th + 1);
            } else if (c.kind == Command::Image) {
                float w = c.w * W, h = c.h * H;
                if (h <= 0) {
                    std::lock_guard<std::mutex> lock(g_textureLock);
                    if (c.texture >= 0 && c.texture < static_cast<int>(g_textures.size()) && g_textures[c.texture] && g_textures[c.texture]->GetWidth())
                        h = w * g_textures[c.texture]->GetHeight() / g_textures[c.texture]->GetWidth();
                }
                grow(c.x * W, c.y * H, c.x * W + w, c.y * H + h);
            } else {
                grow(c.x * W, c.y * H, (c.x + c.w) * W, (c.y + c.h) * H);
            }
        }
        const int bx = std::max(0, static_cast<int>(std::floor(box.x0))), by = std::max(0, static_cast<int>(std::floor(box.y0)));
        const int bw = std::min(static_cast<int>(W), static_cast<int>(std::ceil(box.x1))) - bx;
        const int bh = std::min(static_cast<int>(H), static_cast<int>(std::ceil(box.y1))) - by;
        if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096) {
            if (visible) { ShowWindow(overlay, SW_HIDE); visible = false; }
            continue;
        }

        HDC screen = GetDC(nullptr);
        HDC memory = CreateCompatibleDC(screen);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib && bits) {
            std::memset(bits, 0, static_cast<size_t>(bw) * bh * 4);
            HGDIOBJ old = SelectObject(memory, dib);
            {
                Gdiplus::Bitmap target(bw, bh, bw * 4, PixelFormat32bppPARGB, static_cast<BYTE*>(bits));
                Gdiplus::Graphics g(&target);
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                g.TranslateTransform(static_cast<float>(-bx), static_cast<float>(-by));
                for (const auto& c : frame) {
                    if ((c.rgba & 0xFF) == 0 && c.kind != Command::Image) continue;
                    if (c.kind == Command::Rect) {
                        Gdiplus::SolidBrush brush(toColor(c.rgba));
                        g.FillRectangle(&brush, c.x * W, c.y * H, c.w * W, c.h * H);
                    } else if (c.kind == Command::Text) {
                        const std::wstring text = widen(c.text.c_str());
                        Gdiplus::FontFamily family(L"Segoe UI");
                        Gdiplus::Font font(&family, c.size * H, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                        Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
                        Gdiplus::RectF bounds;
                        measure.MeasureString(text.c_str(), -1, &font, Gdiplus::PointF(0, 0), &fmt, &bounds);
                        const float x = c.x * W - (c.align == 1 ? bounds.Width / 2 : (c.align == 2 ? bounds.Width : 0));
                        Gdiplus::SolidBrush brush(toColor(c.rgba));
                        g.DrawString(text.c_str(), -1, &font, Gdiplus::PointF(x, c.y * H), &fmt, &brush);
                    } else {
                        Gdiplus::Bitmap* image = nullptr;
                        {
                            std::lock_guard<std::mutex> lock(g_textureLock);
                            if (c.texture >= 0 && c.texture < static_cast<int>(g_textures.size())) image = g_textures[c.texture];
                        }
                        if (!image || !image->GetWidth()) continue;
                        float w = c.w * W, h = c.h * H;
                        if (h <= 0) h = w * image->GetHeight() / image->GetWidth();
                        Gdiplus::ImageAttributes attributes;
                        Gdiplus::ColorMatrix matrix = {1,0,0,0,0, 0,1,0,0,0, 0,0,1,0,0, 0,0,0,c.opacity,0, 0,0,0,0,1};
                        attributes.SetColorMatrix(&matrix, Gdiplus::ColorMatrixFlagsDefault, Gdiplus::ColorAdjustTypeBitmap);
                        attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
                        g.DrawImage(image, Gdiplus::RectF(c.x * W, c.y * H, w, h), 0, 0, static_cast<float>(image->GetWidth()),
                                    static_cast<float>(image->GetHeight()), Gdiplus::UnitPixel, &attributes);
                    }
                }
            }
            POINT position{origin.x + bx, origin.y + by}, source{0, 0};
            SIZE size{bw, bh};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            if (!visible) { ShowWindow(overlay, SW_SHOWNOACTIVATE); visible = true; }
            SetWindowPos(overlay, HWND_TOPMOST, position.x, position.y, bw, bh, SWP_NOACTIVATE);
            UpdateLayeredWindow(overlay, screen, &position, &size, memory, &source, 0, &blend, ULW_ALPHA);
            SelectObject(memory, old);
        }
        if (dib) DeleteObject(dib);
        DeleteDC(memory);
        ReleaseDC(nullptr, screen);
    }
    }   // GDI+ objects end before the shutdown below
    if (overlay) DestroyWindow(overlay);
    Gdiplus::GdiplusShutdown(token);
}

// ---- the tick ---------------------------------------------------------------------------------------------------------
void VISE_CALL onTick(void*, double) {
    if (!IsThreadAFiber()) tl_home = ConvertThreadToFiber(nullptr);
    else tl_home = GetCurrentFiber();
    g_home = tl_home;
    if (!g_natives.load()) {
        int32_t present = 0;
        if (g_host && g_host->query_capability &&
            g_host->query_capability(g_host->ctx, vise_str_view_t{"natives", 7}, &present) == VISE_OK && present)
            g_natives = true;
    }
    {
        std::lock_guard<std::mutex> lock(g_pendingLock);
        for (auto main : g_pending) {
            auto* s = new Script;
            s->main = main;
            s->fiber = CreateFiber(2u << 20, fiberEntry, s);
            if (s->fiber) g_scripts.push_back(s); else delete s;
        }
        g_pending.clear();
    }
    g_frame.clear();
    const ULONGLONG now = GetTickCount64();
    for (auto* s : g_scripts) {
        if (s->dead || now < s->wakeAt) continue;
        g_current = s;
        SwitchToFiber(s->fiber);
        g_current = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(g_overlayLock);
        g_shown.swap(g_frame);
    }
    if (g_frameEvent) SetEvent(g_frameEvent);
}

}  // namespace

// ---- the ViceHook functions the plugin code calls -------------------------------------------------------------------
extern "C" {

void scriptRegister(HMODULE, void (*main)()) {
    std::lock_guard<std::mutex> lock(g_pendingLock);
    g_pending.push_back(main);
}
void scriptUnregister(HMODULE) {}
void scriptWait(DWORD ms) {
    if (!g_current) { Sleep(ms); return; }
    g_current->wakeAt = GetTickCount64() + ms;
    SwitchToFiber(g_home);
}

void nativeInit(uint64_t id) {
    g_hash = id;
    std::memset(&g_ctx, 0, sizeof g_ctx);
    g_ctx.size = sizeof g_ctx;
}
void nativePush64(uint64_t cell) {
    if (g_ctx.arg_count < VISE_NATIVE_MAX_ARGS) g_ctx.args[g_ctx.arg_count++] = cell;
}
uint64_t* nativeCall() {
    std::memset(g_return, 0, sizeof g_return);
    if (g_host && g_host->invoke_native && g_natives.load() &&
        g_host->invoke_native(g_host->ctx, g_hash, &g_ctx) == VISE_OK) {
        const uint32_t n = std::min<uint32_t>(g_ctx.return_count, VISE_NATIVE_MAX_RETURNS);
        for (uint32_t i = 0; i < n; ++i) g_return[i] = g_ctx.returns[i];
    }
    return g_return;
}
BOOL nativeExists(uint64_t) { return g_natives.load() ? TRUE : FALSE; }

void blockGameInput(uint32_t) {}   // VISE cannot hide input from the game

typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, void*);
BOOL getPadState(VhPad* out) {
    static XInputGetStateFn get = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (HMODULE x = LoadLibraryW(L"xinput1_4.dll")) get = reinterpret_cast<XInputGetStateFn>(GetProcAddress(x, "XInputGetState"));
    }
    std::memset(out, 0, sizeof *out);
    if (!get) return FALSE;
    struct State { DWORD packet; VhPad pad; } state{};
    for (DWORD i = 0; i < 4; ++i) {
        if (get(i, &state) == ERROR_SUCCESS) { *out = state.pad; return TRUE; }
    }
    return FALSE;
}

void drawRect(float x, float y, float w, float h, uint32_t rgba) {
    Command c; c.kind = Command::Rect; c.x = x; c.y = y; c.w = w; c.h = h; c.rgba = rgba;
    g_frame.push_back(std::move(c));
}
void drawText(const char* utf8, float x, float y, float size, uint32_t rgba, int align) {
    if (!utf8 || !*utf8) return;
    Command c; c.kind = Command::Text; c.x = x; c.y = y; c.size = size; c.rgba = rgba; c.align = align; c.text = utf8;
    g_frame.push_back(std::move(c));
}
int createTexture(const char* utf8Path) {
    const std::wstring path = widen(utf8Path);
    if (path.empty()) return -1;
    auto* image = Gdiplus::Bitmap::FromFile(path.c_str(), FALSE);
    if (!image || image->GetLastStatus() != Gdiplus::Ok) { delete image; return -1; }
    std::lock_guard<std::mutex> lock(g_textureLock);
    g_textures.push_back(image);
    return static_cast<int>(g_textures.size()) - 1;
}
void drawImage(int texture, float x, float y, float w, float h, float opacity) {
    if (texture < 0) return;
    Command c; c.kind = Command::Image; c.x = x; c.y = y; c.w = w; c.h = h; c.opacity = opacity; c.texture = texture;
    g_frame.push_back(std::move(c));
}
void showNotification(const char* utf8) {
    if (!utf8 || !*utf8) return;
    std::lock_guard<std::mutex> lock(g_overlayLock);
    if (g_toasts.size() >= 5) g_toasts.erase(g_toasts.begin());
    g_toasts.emplace_back(utf8, GetTickCount64() + 4000);
    if (g_frameEvent) SetEvent(g_frameEvent);
}

uint32_t getGameVersion() { return findGameBase() ? kBuildTimestamp : 0; }
uint32_t getHookVersion() { return 0x000100; }
void logLine(const char* utf8) { hostLog(VISE_LOG_INFO, utf8 ? utf8 : ""); }
void* getGameBase() { return findGameBase(); }

// ---- VISE plugin entry ------------------------------------------------------------------------------------------------
VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info) {
    if (!host || !info || host->abi_major != VISE_ABI_MAJOR || host->size < sizeof(vise_host_api_v1) ||
        host->abi_minor < VISE_ABI_MINOR)
        return VISE_ERR_ABI_MISMATCH;
    g_host = host;
    info->size = sizeof *info;
    info->abi_major = VISE_ABI_MAJOR;
    info->abi_minor = VISE_ABI_MINOR;
    info->name = vise_str_view_t{"Larp Radio", 10};
    info->version = vise_str_view_t{"1.1", 3};
    info->author = vise_str_view_t{"Pranav (based on Spotify Radio by Alex Guale Munoz)", 52};
    g_frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_quit = false;
    g_overlayThread = std::thread(overlayMain);
    const vise_status_t status = host->register_tick(host->ctx, onTick, nullptr, &g_tickHandle);
    hostLog(VISE_LOG_INFO, status == VISE_OK ? "Larp Radio (VISE) loaded." : "Larp Radio: could not register a tick.");
    return status;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host) {
    if (host && host->unregister_tick && g_tickHandle.id) host->unregister_tick(host->ctx, g_tickHandle);
    g_quit = true;
    if (g_frameEvent) SetEvent(g_frameEvent);
    if (g_overlayThread.joinable()) g_overlayThread.join();
}

}  // extern "C"
