// FolderPlayer.h  --  Larp Radio's own music source: plays the audio files in a folder.
//
// The helper (SpotifySpatialAudio.exe) uses this instead of recording another app when SpotifyRadio.ini has
// [Source] Mode=folder. Windows Media Foundation decodes MP3, FLAC, WAV, M4A, AAC and WMA to 44.1 kHz stereo; the
// helper feeds that into the same spatial mixer the recording path uses. The track, its tags, its cover and its
// position go to the plugin through the shared memory below, and the plugin's skip / play / pause go back the same way.
#pragma once
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <shobjidl.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "FolderBridge.h"

namespace folder_radio {

using Microsoft::WRL::ComPtr;

inline std::wstring lowered(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

inline bool audioFile(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    const auto ext = lowered(name.substr(dot + 1));
    for (const wchar_t* ok : {L"mp3", L"flac", L"wav", L"m4a", L"aac", L"wma", L"mp4"})
        if (ext == ok) return true;
    return false;
}

inline void scan(const std::wstring& dir, bool subfolders, std::vector<std::wstring>& out, int depth = 0) {
    if (dir.empty() || depth > 8) return;
    WIN32_FIND_DATAW fd;
    const HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (subfolders && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) scan(dir + L"\\" + name, true, out, depth + 1);
        } else if (audioFile(name)) {
            out.push_back(dir + L"\\" + name);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end());
}

inline std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
    return out;
}

inline void copyText(char* dst, size_t cap, const std::string& s) {
    size_t n = (std::min)(s.size(), cap - 1);
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;  // not mid-character
    std::memcpy(dst, s.data(), n);
    dst[n] = 0;
}

struct Tags { std::wstring title, artist; };

// Title and artist from the file's own tags (the shell's property store reads ID3, Vorbis comments and MP4 atoms).
inline Tags readTags(const std::wstring& path) {
    Tags t;
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT, IID_PPV_ARGS(&store)))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(store->GetValue(PKEY_Title, &v)) && v.vt == VT_LPWSTR && v.pwszVal) t.title = v.pwszVal;
        PropVariantClear(&v);
        if (SUCCEEDED(store->GetValue(PKEY_Music_Artist, &v))) {
            if (v.vt == VT_LPWSTR && v.pwszVal) t.artist = v.pwszVal;
            else if (v.vt == (VT_VECTOR | VT_LPWSTR) && v.calpwstr.cElems > 0) t.artist = v.calpwstr.pElems[0];
        }
        PropVariantClear(&v);
    }
    if (t.title.empty()) {
        const auto slash = path.find_last_of(L"\\/");
        t.title = path.substr(slash == std::wstring::npos ? 0 : slash + 1);
        const auto dot = t.title.find_last_of(L'.');
        if (dot != std::wstring::npos) t.title.resize(dot);
    }
    return t;
}

// The cover embedded in the file, as a PNG in %TEMP%\LarpRadio named by its content, so one album is one file.
// "" when the file has no cover (the shell then has no thumbnail to give).
inline std::wstring extractCover(const std::wstring& path) {
    ComPtr<IShellItemImageFactory> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) return {};
    HBITMAP hbmp = nullptr;
    if (FAILED(item->GetImage(SIZE{256, 256}, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) return {};
    std::wstring result;
    ComPtr<IWICImagingFactory> wic;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICBitmap> bmp;
        UINT w = 0, h = 0;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &bmp)) && SUCCEEDED(bmp->GetSize(&w, &h)) && w && h) {
            std::vector<uint8_t> px(size_t(w) * h * 4);
            if (SUCCEEDED(bmp->CopyPixels(nullptr, w * 4, (UINT)px.size(), px.data()))) {
                uint64_t hash = 1469598103934665603ull;  // FNV-1a over the pixels
                for (uint8_t b : px) { hash ^= b; hash *= 1099511628211ull; }
                wchar_t tmp[MAX_PATH];
                if (GetTempPathW(MAX_PATH, tmp)) {
                    const std::wstring dir = std::wstring(tmp) + L"LarpRadio\\";
                    CreateDirectoryW(dir.c_str(), nullptr);
                    wchar_t name[48];
                    swprintf(name, 48, L"folder-cover-%016llx.png", static_cast<unsigned long long>(hash));
                    const std::wstring file = dir + name;
                    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        result = file;
                    } else {
                        ComPtr<IWICStream> stream;
                        ComPtr<IWICBitmapEncoder> enc;
                        ComPtr<IWICBitmapFrameEncode> frame;
                        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                        if (SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
                            SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                            SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                            SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
                            SUCCEEDED(frame->SetSize(w, h)) && SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
                            SUCCEEDED(frame->WritePixels(h, w * 4, (UINT)px.size(), px.data())) &&
                            SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit()))
                            result = file;
                    }
                }
            }
        }
    }
    DeleteObject(hbmp);
    return result;
}

class Player {
public:
    ~Player() { stopAndJoin(); }

    // Folder and options; safe to call again when the INI changes (the playlist is rebuilt).
    void configure(const std::wstring& folder, bool shuffle, bool subfolders) {
        std::lock_guard<std::mutex> g(m_);
        if (folder == folder_ && shuffle == shuffle_ && subfolders == subfolders_ && started_) return;
        folder_ = folder; shuffle_ = shuffle; subfolders_ = subfolders;
        dirty_ = true;
        jump_ = 0; hasJump_ = true;  // new folder: start over with its first track
    }

    void start() {
        if (started_) return;
        started_ = true;
        thread_ = std::thread([this] { run(); });
    }

    void command(LONG cmd) {
        if (cmd & kPlay) playing_ = true;
        if (cmd & kPause) playing_ = false;
        if (cmd & kNext) { std::lock_guard<std::mutex> g(m_); jump_ = 1; hasJump_ = true; }
        if (cmd & kPrev) { std::lock_guard<std::mutex> g(m_); jump_ = -1; hasJump_ = true; }
    }

    // Up to `frames` stereo frames of music at 44.1 kHz. 0 while paused or when the decoder is behind.
    size_t read(short* out, size_t frames) {
        if (!playing_) return 0;
        std::lock_guard<std::mutex> g(m_);
        const size_t n = (std::min)(frames, ring_.size() / 2);
        for (size_t i = 0; i < 2 * n; ++i) { out[i] = ring_.front(); ring_.pop_front(); }
        played_ += n;
        return n;
    }

    void publish(Bridge& b) {
        std::string title, artist;
        std::wstring cover;
        long long dur;
        size_t count;
        {
            std::lock_guard<std::mutex> g(m_);
            title = title_; artist = artist_; cover = cover_; dur = durMs_; count = list_.size();
        }
        InterlockedExchange(&b.tracks, static_cast<LONG>(count));
        InterlockedExchange(&b.status, count == 0 ? 0 : (playing_ ? 3 : 2));
        InterlockedExchange64(&b.posMs, static_cast<LONG64>(played_.load() * 1000 / 44100));
        InterlockedExchange64(&b.durMs, dur);
        InterlockedExchange64(&b.stamp, static_cast<LONG64>(GetTickCount64()));
        if (title != shownTitle_ || artist != shownArtist_ || cover != shownCover_) {
            InterlockedIncrement(&b.serial);  // odd: being written
            MemoryBarrier();
            copyText(b.title, sizeof b.title, title);
            copyText(b.artist, sizeof b.artist, artist);
            wcsncpy_s(b.cover, cover.c_str(), _TRUNCATE);
            MemoryBarrier();
            InterlockedIncrement(&b.serial);
            shownTitle_ = title; shownArtist_ = artist; shownCover_ = cover;
        }
    }

    // For the radio wheel's song lines.
    void current(std::string& title, std::string& artist) {
        std::lock_guard<std::mutex> g(m_);
        title = title_; artist = artist_;
    }

    bool playing() const { return playing_; }
    size_t trackCount() {
        std::lock_guard<std::mutex> g(m_);
        return list_.size();
    }

private:
    void stopAndJoin() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }

    void rebuild() {
        std::wstring folder;
        bool shuffle, sub;
        {
            std::lock_guard<std::mutex> g(m_);
            folder = folder_; shuffle = shuffle_; sub = subfolders_;
            dirty_ = false;
        }
        std::vector<std::wstring> files;
        scan(folder, sub, files);
        if (shuffle) {
            std::random_device rd;
            std::shuffle(files.begin(), files.end(), std::mt19937(rd()));
        }
        std::lock_guard<std::mutex> g(m_);
        list_ = std::move(files);
        index_ = 0;
    }

    // Moves index_ for a skip. Previous restarts the track when more than 3 s in.
    void applyJump() {
        int jump;
        long long played;
        {
            std::lock_guard<std::mutex> g(m_);
            jump = jump_; hasJump_ = false; jump_ = 0;
            played = played_;
            if (jump == 0 || list_.empty()) return;
            const long long n = static_cast<long long>(list_.size());
            if (jump < 0 && played <= 3 * 44100) index_ = static_cast<size_t>((static_cast<long long>(index_) + n - 1) % n);
            else if (jump > 0) index_ = static_cast<size_t>((static_cast<long long>(index_) + 1) % n);
        }
    }

    void run() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        int failures = 0;
        while (!stop_) {
            if (dirty_) rebuild();
            std::wstring path;
            {
                std::lock_guard<std::mutex> g(m_);
                if (list_.empty()) path.clear(); else path = list_[index_ % list_.size()];
            }
            if (path.empty()) { Sleep(300); continue; }
            if (hasJump_) {
                // A skip that arrived while the decoder was between tracks.
                applyJump();
                std::lock_guard<std::mutex> g(m_);
                if (list_.empty()) continue;
                path = list_[index_ % list_.size()];
            }
            const bool ended = playOne(path);
            if (stop_) break;
            if (!ended) {  // could not open or decode it
                if (++failures >= 3) { Sleep(1000); failures = 0; }
            } else failures = 0;
            if (dirty_) continue;
            if (hasJump_) { applyJump(); continue; }
            std::lock_guard<std::mutex> g(m_);  // it played to the end: next track
            if (!list_.empty()) index_ = (index_ + 1) % list_.size();
        }
        MFShutdown();
        CoUninitialize();
    }

    // Decodes one file into the ring. Returns true when it ended (or was skipped), false when it failed to open.
    bool playOne(const std::wstring& path) {
        ComPtr<IMFAttributes> attrs;
        MFCreateAttributes(&attrs, 1);
        if (attrs) attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, FALSE);
        ComPtr<IMFSourceReader> reader;
        if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &reader))) return false;
        reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
        reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
        ComPtr<IMFMediaType> want;
        MFCreateMediaType(&want);
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        want->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        want->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 44100);
        want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        want->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        want->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 176400);
        if (FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, want.Get()))) return false;

        long long dur = 0;
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &pv)) && pv.vt == VT_UI8)
            dur = static_cast<long long>(pv.uhVal.QuadPart / 10000);
        PropVariantClear(&pv);

        const Tags tags = readTags(path);
        const std::wstring cover = extractCover(path);
        {
            std::lock_guard<std::mutex> g(m_);
            ring_.clear();
            played_ = 0;
            title_ = utf8(tags.title); artist_ = utf8(tags.artist); cover_ = cover; durMs_ = dur;
        }

        const size_t ringCap = 2 * 33000;  // about 0.75 s: short, so skips and track changes feel immediate
        while (!stop_ && !dirty_ && !hasJump_) {
            DWORD flags = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample))) return true;
            if (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) return true;
            if (!sample) continue;
            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf))) continue;
            BYTE* data = nullptr;
            DWORD len = 0;
            if (FAILED(buf->Lock(&data, nullptr, &len))) continue;
            const short* pcm = reinterpret_cast<const short*>(data);
            const size_t count = len / 2;
            size_t done = 0;
            while (done < count && !stop_ && !dirty_ && !hasJump_) {
                {
                    std::lock_guard<std::mutex> g(m_);
                    const size_t room = ring_.size() < ringCap ? ringCap - ring_.size() : 0;
                    const size_t take = (std::min)(room, count - done) & ~size_t(1);  // whole stereo frames
                    if (take) { ring_.insert(ring_.end(), pcm + done, pcm + done + take); done += take; }
                }
                if (done < count) Sleep(8);
            }
            buf->Unlock();
        }
        return true;
    }

    std::mutex m_;
    std::deque<short> ring_;
    std::vector<std::wstring> list_;
    size_t index_ = 0;
    std::wstring folder_;
    bool shuffle_ = true, subfolders_ = true;
    std::string title_, artist_;
    std::wstring cover_;
    long long durMs_ = 0;
    int jump_ = 0;
    std::atomic<bool> hasJump_{false}, dirty_{true}, stop_{false}, playing_{false};
    std::atomic<long long> played_{0};  // stereo frames the mixer has taken from the current track
    bool started_ = false;
    std::thread thread_;
    std::string shownTitle_, shownArtist_;
    std::wstring shownCover_;
};

}  // namespace folder_radio
