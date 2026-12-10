<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset=".github/assets/vicewave-hero-dark.svg">
    <img src=".github/assets/vicewave-hero-light.svg" width="620" alt="ViceWave">
  </picture>
</p>

<p align="center">
  <a href="https://github.com/Yannam-Builds/ViceWave/releases/tag/v1.0"><img src="https://img.shields.io/badge/download-v1.0-f2f4f6?style=for-the-badge" alt="Download ViceWave v1.0"></a>
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-3C8D72" alt="GPL-3.0 license"></a>
  <a href="#download-and-install"><img src="https://img.shields.io/badge/Windows-x64-4d8edb" alt="Windows x64"></a>
  <a href="#requirements"><img src="https://img.shields.io/badge/LARP-ViceHook%20and%20VISE-6c647a" alt="LARP with ViceHook and VISE"></a>
</p>

<p align="center">
  <a href="#download-and-install">Install</a> ·
  <a href="#the-editor">Editor</a> ·
  <a href="#features">Features</a> ·
  <a href="#controls-in-a-car">Controls</a> ·
  <a href="#settings">Settings</a> ·
  <a href="#build">Build</a> ·
  <a href="#credits">Credits</a>
</p>

ViceWave puts your own music on the LARP car radio. Play Spotify, Spotifast, any other music app or a folder of audio files and it comes out of a real station in the car. The music is louder inside the car and muffled from outside, it keeps playing from the car after you get out with the engine running, and it ducks while characters talk. A small player card shows the cover, song and artist.

It is a mix of two projects. The station, the spatial audio engine, the metadata helper and the original installer come from [Spotify Radio](https://github.com/alexguale0508/LARP-SpotifyRadio) by Alex Guale Muñoz. The player card, the controls, the folder source, the editor and the new installer are added on top. ViceWave is licensed under GPL-3.0-or-later, the same as the original.

## Download and install

Get `ViceWave-Setup.exe` from [ViceWave v1.0](https://github.com/Yannam-Builds/ViceWave/releases/tag/v1.0). `SHA256SUMS.txt` covers the downloads. `ViceWave-1.0.zip` holds the same installer together with the source.

1. Close LARP and run `ViceWave-Setup.exe`. It finds your LARP, LARP Pre-release, vodka and VISE builds by itself. If it misses one, press Add a folder and pick it.
2. Select a build and press Install. The two original files (`data.rpf` and `ttdb_ui.ttpf`) are backed up and hash-checked before anything changes. Builds that share one folder share one patch, and it is only reverted when the last build is removed.
3. To play a music app, press Set up audio, then Open volume mixer. Move only that app to an output you are not listening to, and mute that output. Keep LARP on your usual speakers or headphones. Then press Confirm and test and listen for a few seconds of the song through your usual output. Spotifast is light and needs Spotify Premium. The Spotify desktop app works with Free. A folder of audio files needs none of this.
4. Start LARP, get in a car and tune to Spotify Radio.

The first run from a download folder offers to install ViceWave as an app for the current user: a Start menu entry and an entry in Apps and features, no administrator rights needed. Uninstall restores both original files and removes the mod.

## The editor

Open ViceWave from the Start menu. The Install tab installs and removes ViceWave per build. The Tune tab changes `SpotifyRadio.ini` while LARP runs, so you can fix the card or the volume without restarting.

![The Tune tab: card preview with exact X and Y, size, opacity, volumes and the music source](.github/assets/screenshots/tune.png)

Drag the card on the preview or type its exact X and Y in percent of the window. Position, size and opacity are written when you press Save position, and Revert puts back the last saved values. Sliders and toggles apply at once. The editor runs on `127.0.0.1` only and closes itself when you close its window.

## Features

- **Station.** A real radio station in the LARP car radio, with the original spatial mix: louder inside, muffled outside, ducked under dialogue, still playing from the car after you get out with the engine running.
- **World radios and headphones.** On foot, tune a world radio to the station and it plays from where the radio stands, with the outside mix and within `MaxDistance`. It follows the radio's High, Medium and Low volume setting. On the headphones it plays flat stereo at the inside volume while they are on, and stops when you turn them off or take them off. In a car the car's radio decides what you hear.
- **Any music app.** Spotify, Spotifast, a browser tab, VLC. `SourceApp` takes a list, or leave it blank for any app you send to the silent output.
- **Folder source.** Set `Mode=folder` in `[Source]`, or choose A music folder in the editor, and the station plays the audio files of a folder (mp3, flac, wav, m4a, aac, wma) through the same mixer, with titles and cover art on the card. Shuffle and Subfolders are optional. No silent output and no other app is needed.
- **Player card.** Cover, title, artist and progress over a frosted-glass background. Exact X and Y placement, size and opacity, with live updates.
- **Controls.** Controller and keyboard shortcuts in a car, and a volume control that applies live.
- **Two builds.** `zSpotifyRadioTrial.dll` for ViceHook and `LarpRadioVise.asi` for VISE. Both are compiled from the same station and card code through a small compatibility layer in `src/vise`.
- **Installer and editor.** Finds each build, shares the file patch between builds in one folder, registers itself as an app and edits the settings live.
- **Experimental.** `GameSound=1` in `[Experimental]` only logs what the audio decoder does. Nothing is replaced yet.

## Controls in a car

Controller: hold the right stick in, then press the D-pad.

| Button | Action |
|---|---|
| Up | Play or pause |
| Right | Next song |
| Left | Previous song |
| Down | Volume 100, 75, 50, 25 percent |

Keyboard: Ctrl and Alt together with Space (play or pause), Right (next), Left (previous), Up or Down (volume).

## Settings

Everything is in `SpotifyRadio.ini` in the `mods` folder of the build. The editor writes the same file. Changes under `[Card]` and the folder settings under `[Source]` apply within a second while LARP runs. Other sections need a restart.

| Setting | Values |
|---|---|
| `Mode` | `app` plays the app you send to the silent output. `folder` plays the audio files of a folder. Restart after changing it. |
| `Folder`, `Shuffle`, `Subfolders` | The folder for `Mode=folder`, random order with no repeats until every song has played, and whether folders inside it are included. |
| `SourceApp` | The apps the station plays, for example `Spotify.exe, spotifast.exe, chrome.exe`. Leave blank for any app. |
| `InteriorVolume`, `ExteriorVolume`, `MaxDistance` | Loudness inside, loudness outside, and how far away the car is still audible in metres. |
| `Show` | 0 off, 1 a few seconds after any change, 2 always on the station, 3 always in a car, 4 always. |
| `X`, `Y` | Top-left corner of the card in percent of the window, 0 to 100, decimals allowed. When both are set they replace `Position`, `MoveRight` and `MoveDown`. |
| `Position` | 0 top right, 1 top left, 2 top centre, 3 bottom right, 4 bottom left, 5 bottom centre. |
| `MoveRight`, `MoveDown` | Nudge in percent of the screen. |
| `Size`, `Opacity` | 50 to 200 percent and 20 to 100 percent. |
| `Buttons`, `Keys` | Controller and keyboard shortcuts in a car. 1 on, 0 off. |
| `AutoPlay`, `PauseOnLeave` | Start the music when you tune to the station, and pause it when you tune away, turn the engine off or walk out of range. |

The shipped default puts the card on the left side, a little below the middle, at size 80.

## What changed from Spotify Radio 1.1.3

- Player card with cover art, progress, a frosted-glass look, exact X and Y placement, size and opacity.
- Controller and keyboard shortcuts, plus volume control that applies live.
- Folder source, and `SourceApp` takes a list so any app works, not only Spotify desktop.
- A VISE build next to the ViceHook build.
- The station keeps playing outside the car while the engine runs.
- World radios and the headphones play the station on foot, and a world radio follows its volume setting.
- The metadata helper also accepts `vodka.exe` as the game executable.
- Louder default levels.
- A new station icon, a new installer that finds each build and shares the file patch, and the live editor.
- The per-track notification inside the radio selector is replaced by the card.

## Requirements

Windows x64 with WASAPI process loopback support (Windows 11 or a recent Windows 10), and LARP with ViceHook or a VISE build, on the same game build as the original. The installer checks the original files and refuses anything else. Tested on LARP 1.3.0 with ViceHook 0.3.2. Other setups may need adjusting. The original documentation, including its known limitations, is kept in [docs/upstream](docs/upstream).

World radios, the headphones and the world radio volume were tried in vodka 0.5.0 with ViceHook 0.3.2 on game build 1.0.2.1, not on LARP. Not tried in a live session yet: the VISE build, the folder source, and whether the card lands exactly where the editor preview shows it. If the card sits somewhere else, open an issue and include the lines starting with `Card at` from the log.

## Build

Run `build.cmd` from an x64 Native Tools prompt for Visual Studio. It builds both plugins, the two helpers and a self-test. Then run `installer\Build-LarpRadio.ps1` to build `ViceWave-Setup.exe` and the release zip. The build needs the Visual Studio C++ tools, a Windows SDK with Union Metadata, and Node.js.

## Credits

- **Alex Guale Muñoz**, original author of Spotify Radio: the station, the spatial audio engine, the metadata helper and the original installer.
- Procyron and Lana, credited upstream for testing and findings.
- LarpCity (runtime and mod loader), ViceHook (integration), SixNG and Xbox-Radio-Modding (texture format references), EarTrumpet research (per-app audio routing).
- [VISE](https://github.com/letilav0/VISE) by letilav0 (MIT), used through its header in `src/vise-sdk`.

Spotify is a trademark of Spotify AB. This project is not affiliated with or endorsed by Spotify. The release contains no original game resources.

## License

[GPL-3.0-or-later](LICENSE).