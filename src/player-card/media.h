// Media control through Windows' media session list (the one the volume flyout and media keys use): Spotify,
// Spotifast, browsers (YouTube, Netflix...), VLC and any other app that registers. Kept in its own file so the WinRT
// headers never meet the game SDK headers.
#pragma once

namespace media {

enum Status { NOT_RUNNING = 0, STOPPED = 1, PAUSED = 2, PLAYING = 3 };
enum Source { ANY = 0, SPOTIFY = 1, SPOTIFAST = 2 };

struct State {
    int  status = NOT_RUNNING;
    char app[48] = "";      // the app being controlled, friendly name
    char track[192] = "";   // "Artist - Title"
    char title[160] = "";
    char artist[96] = "";
    char art[260] = "";     // the cover as an image file (UTF-8 path), "" while there is none
    char bg[260] = "";      // the card's background: the cover blurred, darkened, with rounded corners (PNG)
    int  volume = -1;       // the app's own volume in Windows' mixer, 0..100 (-1: not found)
    long long posMs = -1;   // position in the track when this was read, -1 when the app gives no timeline
    long long durMs = -1;
    unsigned long long stamp = 0;  // GetTickCount64() when posMs was read
};

void setIni(const wchar_t* path);  // SpotifyRadio.ini, so [Source] Mode=folder is seen
void start();               // starts the worker thread (once)
void stop();                // asks it to finish and waits for it
void setSource(int s);      // ANY, SPOTIFY or SPOTIFAST
void play();                // these only queue a request; the worker does the waiting
void pause();
void next();
void prev();
void setVolume(int pct);  // the app's volume in Windows' mixer, 0..100 (never the game's)
State get();
enum Icon { ICON_PLAY = 0, ICON_PAUSE = 1, ICON_PREV = 2, ICON_NEXT = 3 };
const char* icon(int i);  // a smooth PNG for the card ("" until the worker has made them)                // the last state the worker saw

}  // namespace media
