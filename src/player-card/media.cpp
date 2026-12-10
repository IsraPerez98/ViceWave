// Worker thread that owns all WinRT calls. The game's fibers never wait on Windows: they queue a request and read the
// last state.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <wincodec.h>

#include <math.h>

#include "media.h"
#include "../spatial-radio/FolderBridge.h"

using namespace winrt::Windows::Media::Control;
using PS = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

namespace media {
namespace {

std::thread*      g_thread = nullptr;
std::atomic<bool> g_stop{false};
std::atomic<int>  g_cmd{0};      // bit mask: 1 play, 2 pause, 4 next, 8 prev
std::atomic<int>  g_source{ANY};
std::mutex        g_lock;
State             g_state;
std::atomic<int>  g_wantVol{-1};  // a volume change waiting, 0..100
std::wstring      g_ini;         // SpotifyRadio.ini
std::wstring      g_lastId;      // the app that was playing most recently (worker thread only)

std::wstring lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// Never control the game itself (larp, or the Xbox executable it runs), whatever it registers as.
bool isOwnGame(const std::wstring& id) {
    return id.find(L"larp") != std::wstring::npos || id.find(L"game_scarlett") != std::wstring::npos ||
           id.find(L"victory") != std::wstring::npos || id.find(L"darner") != std::wstring::npos;
}

int kindOf(const std::wstring& id) {
    if (id.find(L"spotifast") != std::wstring::npos) return SPOTIFAST;
    if (id.find(L"spotify") != std::wstring::npos) return SPOTIFY;
    return ANY;
}

std::string friendly(const std::wstring& idIn) {
    const std::wstring id = lower(idIn);
    struct { const wchar_t* key; const char* name; } known[] = {
        {L"spotifast", "Spotifast"}, {L"spotify", "Spotify"}, {L"chrome", "Chrome"}, {L"msedge", "Edge"},
        {L"microsoftedge", "Edge"}, {L"firefox", "Firefox"}, {L"brave", "Brave"}, {L"opera", "Opera"},
        {L"vlc", "VLC"}, {L"stremio", "Stremio"}, {L"zunemusic", "Media Player"}, {L"zunevideo", "Movies & TV"},
        {L"mpc-hc", "MPC-HC"}, {L"foobar", "foobar2000"}, {L"applemusic", "Apple Music"}, {L"youtube", "YouTube"},
        {L"tidal", "TIDAL"}, {L"deezer", "Deezer"}, {L"musicbee", "MusicBee"}, {L"aimp", "AIMP"},
    };
    for (auto& k : known)
        if (id.find(k.key) != std::wstring::npos) return k.name;
    std::wstring s = idIn;
    const size_t cut = s.find_last_of(L"\\!");
    if (cut != std::wstring::npos) s = s.substr(cut + 1);
    if (s.size() > 4 && lower(s.substr(s.size() - 4)) == L".exe") s.resize(s.size() - 4);
    std::string out;
    for (wchar_t c : s) out += (c < 128) ? char(c) : '?';
    if (out.size() > 40) out.resize(40);
    return out.empty() ? "media app" : out;
}

// ---- per-app volume (Windows' volume mixer) ----------------------------------------------------------------------------
// The media session names an app ("spotifast.exe", "Chrome", "SpotifyAB.SpotifyMusic_...!Spotify"); the mixer lists
// audio sessions by process. They are matched by the process's file name. The game's processes are never touched.
std::wstring exeKey(const std::wstring& idLower) {
    std::wstring s = idLower;
    const size_t cut = s.find_last_of(L"\\!");
    if (cut != std::wstring::npos) s = s.substr(cut + 1);
    if (s.size() > 4 && s.substr(s.size() - 4) == L".exe") s.resize(s.size() - 4);
    if (s.find(L"spotifast") != std::wstring::npos) return L"spotifast";
    if (s.find(L"spotify") != std::wstring::npos || idLower.find(L"spotify") != std::wstring::npos) return L"spotify";
    return s;
}

std::wstring processName(DWORD pid) {
    std::wstring out;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t buf[MAX_PATH];
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
            out.assign(buf, n);
            const size_t cut = out.find_last_of(L"\\");
            if (cut != std::wstring::npos) out = out.substr(cut + 1);
            out = lower(out);
            if (out.size() > 4 && out.substr(out.size() - 4) == L".exe") out.resize(out.size() - 4);
        }
        CloseHandle(h);
    }
    return out;
}

// Reads (set < 0) or sets the volume of every mixer session of the app. Returns the volume found, or -1.
int appVolume(const std::wstring& key, int set) {
    if (key.empty() || isOwnGame(key)) return -1;
    int found = -1;
    winrt::com_ptr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), en.put_void()))) return -1;
    winrt::com_ptr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, dev.put()))) return -1;
    winrt::com_ptr<IAudioSessionManager2> mgr;
    if (FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, mgr.put_void()))) return -1;
    winrt::com_ptr<IAudioSessionEnumerator> list;
    if (FAILED(mgr->GetSessionEnumerator(list.put()))) return -1;
    int n = 0;
    list->GetCount(&n);
    for (int i = 0; i < n; ++i) {
        winrt::com_ptr<IAudioSessionControl> c;
        if (FAILED(list->GetSession(i, c.put()))) continue;
        auto c2 = c.try_as<IAudioSessionControl2>();
        if (!c2) continue;
        DWORD pid = 0;
        if (FAILED(c2->GetProcessId(&pid)) || pid == 0 || pid == GetCurrentProcessId()) continue;
        const std::wstring name = processName(pid);
        if (name.empty() || isOwnGame(name) || name.rfind(key, 0) != 0) continue;
        auto vol = c.try_as<ISimpleAudioVolume>();
        if (!vol) continue;
        if (set >= 0) vol->SetMasterVolume(float(set) / 100.f, nullptr);
        float v = 0;
        if (SUCCEEDED(vol->GetMasterVolume(&v)) && found < 0) found = int(v * 100.f + 0.5f);
    }
    return found;
}

bool isPlaying(GlobalSystemMediaTransportControlsSession const& s) {
    try { return s.GetPlaybackInfo().PlaybackStatus() == PS::Playing; } catch (...) { return false; }
}

// Which session to control. A chosen app (Spotify / Spotifast) is used only if it is there. With "any app":
// the one playing now, else the one that played last, else Windows' own current session, else the first one.
GlobalSystemMediaTransportControlsSession pick(GlobalSystemMediaTransportControlsSessionManager const& mgr) {
    const int want = g_source.load();
    GlobalSystemMediaTransportControlsSession playing{nullptr}, last{nullptr}, first{nullptr};
    for (auto const& s : mgr.GetSessions()) {
        const std::wstring id = lower(std::wstring(s.SourceAppUserModelId()));
        if (isOwnGame(id)) continue;
        if (want != ANY && kindOf(id) != want) continue;
        if (!first) first = s;
        if (!playing && isPlaying(s)) playing = s;
        if (!last && id == g_lastId) last = s;
    }
    if (playing) return playing;
    if (last) return last;
    if (want == ANY) {
        try {
            auto cur = mgr.GetCurrentSession();
            if (cur && !isOwnGame(lower(std::wstring(cur.SourceAppUserModelId())))) return cur;
        } catch (...) {}
    }
    return first;
}

std::string toUtf8(winrt::hstring const& h) {
    const std::wstring w(h);
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

void publish(const State& s) {
    std::lock_guard<std::mutex> g(g_lock);
    g_state = s;
}

void publishNone(const char* why = "") {
    State s;
    snprintf(s.track, sizeof s.track, "%s", why);
    publish(s);
}

// ---- cover art ---------------------------------------------------------------------------------------------------------
// The session's thumbnail is written once per track to %TEMP%\SpotifyRadio, so ViceHook can load it as a texture.
// ViceHook can't free textures, so the same track always gets the same file, and at most kMaxArt covers are kept.
constexpr size_t kMaxArt = 64;
std::wstring g_artDir;
std::map<std::string, std::string> g_artFiles;  // track key -> file (UTF-8)
int g_artSerial = 0;

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

void prepareArtDir() {
    wchar_t tmp[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, tmp)) return;
    g_artDir = std::wstring(tmp) + L"SpotifyRadio\\";
    CreateDirectoryW(g_artDir.c_str(), nullptr);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_artDir + L"art-*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do { DeleteFileW((g_artDir + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

bool makeCover(const std::wstring& in, const std::wstring& out);

std::string artFor(GlobalSystemMediaTransportControlsSessionMediaProperties const& p, const std::string& key) {
    auto hit = g_artFiles.find(key);
    if (hit != g_artFiles.end()) return hit->second;
    if (g_artDir.empty() || g_artFiles.size() >= kMaxArt) return {};
    using namespace winrt::Windows::Storage::Streams;
    auto ref = p.Thumbnail();
    if (!ref) return {};
    auto stream = ref.OpenReadAsync().get();
    const uint64_t size = stream.Size();
    if (size < 16 || size > (8u << 20)) return {};
    DataReader reader(stream);
    reader.LoadAsync(static_cast<uint32_t>(size)).get();
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    reader.ReadBytes(bytes);
    const wchar_t* ext = L".img";
    if (bytes[0] == 0x89 && bytes[1] == 'P') ext = L".png";
    else if (bytes[0] == 0xFF && bytes[1] == 0xD8) ext = L".jpg";
    else if (bytes[0] == 'B' && bytes[1] == 'M') ext = L".bmp";
    const std::wstring path = g_artDir + L"art-" + std::to_wstring(++g_artSerial) + ext;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    DWORD wrote = 0;
    const BOOL ok = WriteFile(f, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr);
    CloseHandle(f);
    if (!ok || wrote != bytes.size()) return {};
    std::string out = wideToUtf8(path);
    const std::wstring rounded = g_artDir + L"art-" + std::to_wstring(++g_artSerial) + L"-cover.png";
    if (makeCover(path, rounded)) out = wideToUtf8(rounded);
    g_artFiles[key] = out;
    return out;
}

// ---- the card's background: the cover, blurred ------------------------------------------------------------------------
// The middle band of the cover is scaled to the card's shape (kBgW x kBgH, the card is 380 x 112), blurred hard,
// darkened just enough for white text, and given the card's rounded corners in its alpha. Written as a PNG beside the
// cover. Made once per cover.
constexpr int kBgW = 190, kBgH = 56;
std::map<std::string, std::string> g_bgFiles;  // cover file -> background file (UTF-8)

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

// Box blur, radius r, one pass along rows then one along columns, on float RGB.
void boxBlur(std::vector<float>& img, int w, int h, int r) {
    std::vector<float> tmp(img.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                float sum = 0; int n = 0;
                for (int k = -r; k <= r; ++k) { const int xx = x + k < 0 ? 0 : (x + k >= w ? w - 1 : x + k); sum += img[(y * w + xx) * 3 + c]; ++n; }
                tmp[(y * w + x) * 3 + c] = sum / n;
            }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                float sum = 0; int n = 0;
                for (int k = -r; k <= r; ++k) { const int yy = y + k < 0 ? 0 : (y + k >= h ? h - 1 : y + k); sum += tmp[(yy * w + x) * 3 + c]; ++n; }
                img[(y * w + x) * 3 + c] = sum / n;
            }
}

bool makeBackground(const std::wstring& in, const std::wstring& out) {
    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), wic.put_void()))) return false;
    winrt::com_ptr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(in.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put()))) return false;
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.put()))) return false;
    // Scale the cover to the card's width; the card shows its middle band.
    constexpr int S = kBgW;
    winrt::com_ptr<IWICBitmapScaler> sc;
    if (FAILED(wic->CreateBitmapScaler(sc.put())) || FAILED(sc->Initialize(frame.get(), S, S, WICBitmapInterpolationModeFant))) return false;
    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put())) ||
        FAILED(conv->Initialize(sc.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    std::vector<uint8_t> src(S * S * 4);
    if (FAILED(conv->CopyPixels(nullptr, S * 4, (UINT)src.size(), src.data()))) return false;

    std::vector<float> img(kBgW * kBgH * 3);
    const int top = (S - kBgH) / 2;
    for (int y = 0; y < kBgH; ++y)
        for (int x = 0; x < kBgW; ++x)
            for (int c = 0; c < 3; ++c) img[(y * kBgW + x) * 3 + c] = src[((top + y) * S + x) * 4 + c];
    for (int pass = 0; pass < 3; ++pass) boxBlur(img, kBgW, kBgH, 7);  // three box passes: close to a Gaussian

    // Darken so the average brightness sits near 62 of 255 (at most to 55%), then lift the colour a little.
    double lum = 0;
    for (size_t i = 0; i < img.size(); i += 3) lum += 0.114 * img[i] + 0.587 * img[i + 1] + 0.299 * img[i + 2];
    lum /= (img.size() / 3);
    float k = lum > 1 ? static_cast<float>(62.0 / lum) : 1.0f;
    if (k > 0.55f) k = 0.55f;

    std::vector<uint8_t> px(kBgW * kBgH * 4);
    const float r = 4.0f;  // the card's 8 px corner radius at this size
    for (int y = 0; y < kBgH; ++y)
        for (int x = 0; x < kBgW; ++x) {
            const float* p = &img[(y * kBgW + x) * 3];
            const float g = 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
            for (int c = 0; c < 3; ++c) {
                float v = (g + (p[c] - g) * 1.25f) * k;
                px[(y * kBgW + x) * 4 + c] = static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
            }
            // Rounded corners, with a one-pixel soft edge.
            const float cx = x + 0.5f < r ? r : (x + 0.5f > kBgW - r ? kBgW - r : x + 0.5f);
            const float cy = y + 0.5f < r ? r : (y + 0.5f > kBgH - r ? kBgH - r : y + 0.5f);
            const float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
            float a = r + 0.5f - d;
            a = a < 0 ? 0 : (a > 1 ? 1 : a);
            px[(y * kBgW + x) * 4 + 3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
        }

    winrt::com_ptr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromFilename(out.c_str(), GENERIC_WRITE))) return false;
    winrt::com_ptr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put())) || FAILED(enc->Initialize(stream.get(), WICBitmapEncoderNoCache))) return false;
    winrt::com_ptr<IWICBitmapFrameEncode> fe;
    if (FAILED(enc->CreateNewFrame(fe.put(), nullptr)) || FAILED(fe->Initialize(nullptr))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(fe->SetSize(kBgW, kBgH)) || FAILED(fe->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat32bppBGRA) return false;
    if (FAILED(fe->WritePixels(kBgH, kBgW * 4, (UINT)px.size(), px.data()))) return false;
    return SUCCEEDED(fe->Commit()) && SUCCEEDED(enc->Commit());
}


// ---- smooth images for the card: buttons and the rounded cover -------------------------------------------------------
bool savePng(const std::wstring& out, int w, int h, const std::vector<uint8_t>& px) {
    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), wic.put_void()))) return false;
    winrt::com_ptr<IWICStream> stream;
    if (FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromFilename(out.c_str(), GENERIC_WRITE))) return false;
    winrt::com_ptr<IWICBitmapEncoder> enc;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.put())) || FAILED(enc->Initialize(stream.get(), WICBitmapEncoderNoCache))) return false;
    winrt::com_ptr<IWICBitmapFrameEncode> fe;
    if (FAILED(enc->CreateNewFrame(fe.put(), nullptr)) || FAILED(fe->Initialize(nullptr))) return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(fe->SetSize(w, h)) || FAILED(fe->SetPixelFormat(&fmt)) || fmt != GUID_WICPixelFormat32bppBGRA) return false;
    if (FAILED(fe->WritePixels(h, w * 4, (UINT)px.size(), const_cast<uint8_t*>(px.data())))) return false;
    return SUCCEEDED(fe->Commit()) && SUCCEEDED(enc->Commit());
}

// Draws a shape into a w x h image with 4 x 4 samples a pixel. paint(u, v) gets the point in the shape's own units
// (size units across) and returns 0 (nothing), 1 (white) or 2 (black).
template <class Paint>
std::vector<uint8_t> renderShape(int w, int h, float size, Paint paint) {
    std::vector<uint8_t> px(w * h * 4);
    const float k = size / w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float a = 0, white = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const int c = paint((x + (sx + 0.5f) / 4) * k, (y + (sy + 0.5f) / 4) * k);
                    if (c) { a += 1; if (c == 1) white += 1; }
                }
            const float v = a > 0 ? 255.0f * white / a : 0;
            uint8_t* o = &px[(y * w + x) * 4];
            o[0] = o[1] = o[2] = static_cast<uint8_t>(v + 0.5f);
            o[3] = static_cast<uint8_t>(255.0f * a / 16 + 0.5f);
        }
    return px;
}

// The play / pause button: a white circle 32 units across with a black glyph. Skip icons: 14 units, white.
int buttonPaint(float u, float v, bool pause) {
    const float dx = u - 16, dy = v - 16;
    if (dx * dx + dy * dy > 16 * 16) return 0;
    if (pause) {
        if (v >= 10 && v <= 22 && ((u >= 11 && u <= 14.5f) || (u >= 17.5f && u <= 21))) return 2;
    } else {
        const float x0 = 12.5f, w = 10, half = 6.5f, ady = fabsf(v - 16);
        if (u >= x0 && ady <= half && u <= x0 + w * (1 - ady / half)) return 2;
    }
    return 1;
}
int nextPaint(float u, float v) {
    const float ady = fabsf(v - 7);
    if (u >= 1 && ady <= 6 && u <= 1 + 9 * (1 - ady / 6)) return 1;
    if (u >= 10.5f && u <= 13 && v >= 1 && v <= 13) return 1;
    return 0;
}

std::string g_icons[4];
std::atomic<bool> g_iconsReady{false};

void makeIcons() {
    if (g_artDir.empty()) return;
    const wchar_t* names[4] = {L"icon-play.png", L"icon-pause.png", L"icon-prev.png", L"icon-next.png"};
    for (int i = 0; i < 4; ++i) {
        std::vector<uint8_t> px;
        int w = 128;
        if (i == 0) px = renderShape(w, w, 32, [](float u, float v) { return buttonPaint(u, v, false); });
        else if (i == 1) px = renderShape(w, w, 32, [](float u, float v) { return buttonPaint(u, v, true); });
        else { w = 56; px = renderShape(w, w, 14, [i](float u, float v) { return nextPaint(i == 2 ? 14 - u : u, v); }); }
        const std::wstring path = g_artDir + names[i];
        if (savePng(path, w, w, px)) g_icons[i] = wideToUtf8(path);
    }
    g_iconsReady.store(true, std::memory_order_release);
}

// The cover, scaled to 176 px (88 at 1080p, twice over) with 8 px rounded corners.
bool makeCover(const std::wstring& in, const std::wstring& out) {
    winrt::com_ptr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), wic.put_void()))) return false;
    winrt::com_ptr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromFilename(in.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put()))) return false;
    winrt::com_ptr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, frame.put()))) return false;
    UINT fw = 0, fh = 0;
    frame->GetSize(&fw, &fh);
    if (!fw || !fh) return false;
    // Fill the square: scale the short side to 176, then take the middle.
    constexpr int S = 176;
    const UINT sw = fw <= fh ? S : (UINT)((double)fw * S / fh + 0.5), sh = fw <= fh ? (UINT)((double)fh * S / fw + 0.5) : S;
    winrt::com_ptr<IWICBitmapScaler> sc;
    if (FAILED(wic->CreateBitmapScaler(sc.put())) || FAILED(sc->Initialize(frame.get(), sw, sh, WICBitmapInterpolationModeFant))) return false;
    winrt::com_ptr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put())) ||
        FAILED(conv->Initialize(sc.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    std::vector<uint8_t> px(S * S * 4);
    WICRect rc{(INT)(sw - S) / 2, (INT)(sh - S) / 2, S, S};
    if (FAILED(conv->CopyPixels(&rc, S * 4, (UINT)px.size(), px.data()))) return false;
    const float r = 8.0f;
    for (int y = 0; y < S; ++y)
        for (int x = 0; x < S; ++x) {
            const float cx = x + 0.5f < r ? r : (x + 0.5f > S - r ? S - r : x + 0.5f);
            const float cy = y + 0.5f < r ? r : (y + 0.5f > S - r ? S - r : y + 0.5f);
            const float d = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
            float a = r + 0.5f - d;
            a = a < 0 ? 0 : (a > 1 ? 1 : a);
            px[(y * S + x) * 4 + 3] = static_cast<uint8_t>(a * 255.0f + 0.5f);
        }
    return savePng(out, S, S, px);
}

std::string backgroundFor(const std::string& cover) {
    if (cover.empty()) return {};
    auto hit = g_bgFiles.find(cover);
    if (hit != g_bgFiles.end()) return hit->second;
    const std::wstring outW = g_artDir + L"art-" + std::to_wstring(++g_artSerial) + L"-bg.png";
    std::string out;
    if (makeBackground(utf8ToWide(cover), outW)) out = wideToUtf8(outW);
    g_bgFiles[cover] = out;  // a cover that can't be read is not tried again
    return out;
}

// ---- folder music ([Source] Mode=folder) ------------------------------------------------------------------------------
// The helper plays a folder itself and tells us the song through "Local\LarpRadioFolder-<pid>"; the card's buttons
// are passed back the same way. Nothing here touches Windows' media session.
bool folderMode() {
    if (g_ini.empty()) return false;
    wchar_t mode[16]{};
    GetPrivateProfileStringW(L"Source", L"Mode", L"app", mode, 16, g_ini.c_str());
    return _wcsicmp(mode, L"folder") == 0;
}

std::string folderArt(const std::string& coverUtf8, std::string& bg) {
    static std::map<std::string, std::pair<std::string, std::string>> done;  // helper's PNG -> rounded cover, background
    bg.clear();
    if (coverUtf8.empty() || g_artDir.empty()) return {};
    auto hit = done.find(coverUtf8);
    if (hit != done.end()) { bg = hit->second.second; return hit->second.first; }
    if (done.size() >= kMaxArt) return {};
    std::string rounded;
    const std::wstring outW = g_artDir + L"art-" + std::to_wstring(++g_artSerial) + L"-cover.png";
    if (makeCover(utf8ToWide(coverUtf8), outW)) rounded = wideToUtf8(outW);
    if (!rounded.empty()) bg = backgroundFor(rounded);
    done[coverUtf8] = {rounded, bg};
    return rounded;
}

void runFolder() {
    prepareArtDir();
    try { makeIcons(); } catch (...) {}
    wchar_t name[80]{};
    swprintf_s(name, L"Local\\LarpRadioFolder-%lu", GetCurrentProcessId());
    folder_radio::Bridge* bridge = nullptr;
    std::string title, artist, art, bg;
    LONG shownSerial = -1;
    while (!g_stop.load()) {
        if (!bridge) {
            if (HANDLE m = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name)) {
                bridge = static_cast<folder_radio::Bridge*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(folder_radio::Bridge)));
                CloseHandle(m);
                if (bridge && bridge->magic != folder_radio::kMagic) { UnmapViewOfFile(bridge); bridge = nullptr; }
            }
        }
        const int cmd = g_cmd.exchange(0);
        State out;
        if (!bridge) {
            snprintf(out.track, sizeof out.track, "%s", "Starting the folder player");
            snprintf(out.title, sizeof out.title, "%s", "Starting...");
            out.status = STOPPED;
        } else {
            LONG bits = 0;
            if (cmd & 1) bits |= folder_radio::kPlay;
            if (cmd & 2) bits |= folder_radio::kPause;
            if (cmd & 4) bits |= folder_radio::kNext;
            if (cmd & 8) bits |= folder_radio::kPrev;
            if (bits) InterlockedOr(&bridge->cmd, bits);

            const LONG serial = bridge->serial;
            if (!(serial & 1) && serial != shownSerial) {
                char t[160], a[96];
                wchar_t cover[260];
                memcpy(t, const_cast<const char*>(bridge->title), sizeof t);
                memcpy(a, const_cast<const char*>(bridge->artist), sizeof a);
                memcpy(cover, const_cast<const wchar_t*>(bridge->cover), sizeof cover);
                MemoryBarrier();
                if (bridge->serial == serial) {
                    t[sizeof t - 1] = 0; a[sizeof a - 1] = 0; cover[259] = 0;
                    title = t; artist = a;
                    try { art = folderArt(wideToUtf8(cover), bg); } catch (...) { art.clear(); bg.clear(); }
                    shownSerial = serial;
                }
            }
            const LONG st = bridge->status;
            if (st == 0) {
                snprintf(out.title, sizeof out.title, "%s", "No music found");
                snprintf(out.artist, sizeof out.artist, "%s", "Set Folder under [Source] in SpotifyRadio.ini");
                snprintf(out.track, sizeof out.track, "%s", "No music found");
                out.status = STOPPED;
            } else {
                out.status = st == 3 ? PLAYING : PAUSED;
                snprintf(out.title, sizeof out.title, "%s", title.c_str());
                snprintf(out.artist, sizeof out.artist, "%s", artist.c_str());
                snprintf(out.track, sizeof out.track, "%s", artist.empty() ? title.c_str() : (artist + " - " + title).c_str());
                snprintf(out.art, sizeof out.art, "%s", art.c_str());
                snprintf(out.bg, sizeof out.bg, "%s", bg.c_str());
                const long long dur = bridge->durMs;
                if (dur > 0) {
                    out.durMs = dur;
                    const long long pos = bridge->posMs;
                    out.posMs = pos < 0 ? 0 : (pos > dur ? dur : pos);
                }
                out.stamp = static_cast<unsigned long long>(bridge->stamp);
            }
        }
        snprintf(out.app, sizeof out.app, "%s", "Music folder");
        out.volume = -1;
        publish(out);
        for (int i = 0; i < 2 && !g_stop.load() && g_cmd.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (bridge) UnmapViewOfFile(bridge);
}

void run() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
        publishNone("media session unavailable");
        return;
    }
    if (folderMode()) {
        try { runFolder(); } catch (...) {}
        try { winrt::uninit_apartment(); } catch (...) {}
        return;
    }
    prepareArtDir();
    try { makeIcons(); } catch (...) {}
    GlobalSystemMediaTransportControlsSessionManager mgr{nullptr};
    std::string lastTrack, lastTitle, lastArtist, lastArt, lastBg, artKey;
    int artTries = 0;
    std::wstring trackOf;  // the app lastTrack belongs to
    std::wstring volOf;    // the app lastVol belongs to
    int lastVol = -1;
    int tick = 0;
    while (!g_stop.load()) {
        try {
            if (!mgr) mgr = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            auto s = pick(mgr);
            if (!s) {
                publishNone();
                g_cmd.store(0);
            } else {
                const std::wstring idRaw(s.SourceAppUserModelId());
                const std::wstring id = lower(idRaw);
                const int cmd = g_cmd.exchange(0);
                if (cmd & 1) s.TryPlayAsync().get();
                if (cmd & 2) s.TryPauseAsync().get();
                if (cmd & 4) s.TrySkipNextAsync().get();
                if (cmd & 8) s.TrySkipPreviousAsync().get();
                int st = STOPPED;
                switch (s.GetPlaybackInfo().PlaybackStatus()) {
                    case PS::Playing: st = PLAYING; g_lastId = id; break;
                    case PS::Paused:  st = PAUSED;  break;
                    default: st = STOPPED; break;
                }
                // The title is read about every second at most, and right after a command or an app change.
                if ((tick % 2) == 0 || cmd || id != trackOf) {
                    auto p = s.TryGetMediaPropertiesAsync().get();
                    lastTitle = toUtf8(p.Title());
                    lastArtist = toUtf8(p.Artist());
                    lastTrack = lastArtist.empty() ? lastTitle : lastArtist + " - " + lastTitle;
                    trackOf = id;
                    const std::string key = wideToUtf8(id) + "\n" + lastTrack;
                    if (key != artKey) { artKey = key; artTries = 0; lastArt.clear(); lastBg.clear(); }
                    // Apps change the title before the cover, so the cover is read from the second look on.
                    if (lastArt.empty() && artTries++ >= 1 && artTries <= 6) {
                        try { lastArt = artFor(p, key); } catch (...) { lastArt.clear(); }
                        if (!lastArt.empty()) lastBg = backgroundFor(lastArt);
                    }
                }
                // The app's mixer volume: set when asked, read about every 2 s (and right after a change).
                const int setTo = g_wantVol.exchange(-1);
                if (setTo >= 0 || (tick % 4) == 0 || id != volOf) {
                    lastVol = appVolume(exeKey(id), setTo);
                    volOf = id;
                }
                State out;
                out.status = st;
                out.volume = lastVol;
                snprintf(out.app, sizeof out.app, "%s", friendly(idRaw).c_str());
                snprintf(out.track, sizeof out.track, "%s", lastTrack.c_str());
                snprintf(out.title, sizeof out.title, "%s", lastTitle.c_str());
                snprintf(out.artist, sizeof out.artist, "%s", lastArtist.c_str());
                snprintf(out.art, sizeof out.art, "%s", lastArt.c_str());
                snprintf(out.bg, sizeof out.bg, "%s", lastBg.c_str());
                // Where the track is. Apps update the timeline only now and then, so it is moved on by the time
                // since the app last updated it.
                try {
                    using namespace std::chrono;
                    auto tl = s.GetTimelineProperties();
                    const long long dur = duration_cast<milliseconds>(tl.EndTime() - tl.StartTime()).count();
                    long long pos = duration_cast<milliseconds>(tl.Position() - tl.StartTime()).count();
                    if (st == PLAYING) {
                        const long long since = duration_cast<milliseconds>(winrt::clock::now() - tl.LastUpdatedTime()).count();
                        if (since > 0 && since < dur) pos += since;
                    }
                    if (dur > 0) {
                        out.durMs = dur;
                        out.posMs = pos < 0 ? 0 : (pos > dur ? dur : pos);
                    }
                } catch (...) {}
                out.stamp = GetTickCount64();
                publish(out);
            }
        } catch (...) {
            // A session went away while it was being read, or the manager was reset: start again.
            mgr = nullptr;
            publishNone();
        }
        ++tick;
        for (int i = 0; i < 4 && !g_stop.load() && g_cmd.load() == 0 && g_wantVol.load() < 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    try { winrt::uninit_apartment(); } catch (...) {}
}

}  // namespace

void start() {
    if (g_thread) return;
    g_stop = false;
    g_cmd = 0;
    g_thread = new std::thread(run);
}

void stop() {
    if (!g_thread) return;
    g_stop = true;
    if (g_thread->joinable()) g_thread->join();
    delete g_thread;
    g_thread = nullptr;
}

void setIni(const wchar_t* path) { g_ini = path ? path : L""; }
void setSource(int s) { g_source = (s >= ANY && s <= SPOTIFAST) ? s : ANY; }
void play()  { g_cmd |= 1; }
void pause() { g_cmd |= 2; }
void next()  { g_cmd |= 4; }
void prev()  { g_cmd |= 8; }
void setVolume(int pct) { g_wantVol = pct < 0 ? 0 : (pct > 100 ? 100 : pct); }

const char* icon(int i) {
    if (i < 0 || i > 3 || !g_iconsReady.load(std::memory_order_acquire)) return "";
    return g_icons[i].c_str();
}

State get() {
    std::lock_guard<std::mutex> g(g_lock);
    return g_state;
}

}  // namespace media
