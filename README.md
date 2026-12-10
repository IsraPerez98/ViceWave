# Larp Radio

Play Spotify, Spotifast or any music app through a real radio station in the LARP car radio. The music is louder inside the car and muffled from outside, it keeps playing from the car after you get out with the engine running, and it ducks while characters talk. A small player card shows the cover, song and artist.

Larp Radio is a fork of [Spotify Radio](https://github.com/alexguale0508/LARP-SpotifyRadio) by **Alex Guale Muñoz**. The station, the spatial audio engine, the metadata helper and the installer are his work. This fork adds the player card, controller and keyboard controls, volume control, support for any audio app, a new station icon and a redesigned installer. It is licensed under GPL-3.0-or-later, the same as the original.

## Install

1. Download `LarpRadio-1.0.zip` from [Releases](../../releases) and extract it.
2. Close LARP and run `LarpRadio-Setup.exe`. It finds LARP by itself. If it does not, press Browse and pick the LARP folder.
3. Press Install. The two original game files are backed up and hash-checked before anything changes.
4. Play a song in Spotifast (light, needs Spotify Premium) or the Spotify desktop app (works with Free).
5. Press Set up audio, then Open volume mixer. Move only that app to an output you are not listening to, and mute that output. Keep LARP on your usual speakers or headphones.
6. Press Confirm and test and listen for a few seconds of the song through your usual output.
7. Start LARP, get in a car and tune to Spotify Radio.

Uninstall restores both original game files and removes the mod. The full guide is in the zip as `README.txt`.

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

Everything is in `mods\SpotifyRadio.ini`. Changes under `[Card]` apply within two seconds, even while LARP runs.

| Setting | Values |
|---|---|
| `Show` | 0 off, 1 a few seconds after any change, 2 always on the station, 3 always in a car, 4 always |
| `Position` | 0 top right, 1 top left, 2 top centre, 3 bottom right, 4 bottom left, 5 bottom centre |
| `MoveRight`, `MoveDown` | Nudge in percent of the screen |
| `Size` | 50 to 200 percent |
| `SourceApp` | The apps the station plays, for example `Spotify.exe, spotifast.exe, chrome.exe`. Leave blank for any app. |
| `InteriorVolume`, `ExteriorVolume`, `MaxDistance` | Loudness inside, loudness outside, and how far away the car is still audible in metres |

## What changed from Spotify Radio 1.1.3

- Player card with cover art, progress, and a frosted-glass look.
- Controller and keyboard shortcuts, plus volume control that applies live.
- `SourceApp` takes a list, and any app works, not only Spotify desktop.
- The station keeps playing outside the car while the engine runs.
- Louder default levels.
- New station icon and a redesigned installer.
- The per-track notification inside the radio selector is replaced by the card.

## Requirements

Windows x64 with WASAPI process loopback support (Windows 11 or a recent Windows 10), LARP with ViceHook, and the same game build as the original (the installer checks the original files and refuses anything else). Tested on LARP 1.3.0 with ViceHook 0.3.2. Other setups may need adjusting. The original documentation, including its known limitations, is kept in [docs/upstream](docs/upstream).

## Build from source

Run `build.cmd` from an x64 Native Tools prompt for Visual Studio, then `installer\Build-LarpRadio.ps1` to build the installer and the release zip. The build needs the Visual Studio C++ tools, a Windows SDK with Union Metadata, and Node.js.

## Credits

- **Alex Guale Muñoz**, original author of Spotify Radio.
- Procyron and Lana, credited upstream for testing and findings.
- LarpCity (runtime and mod loader), ViceHook (game integration), SixNG and Xbox-Radio-Modding (texture format references), EarTrumpet research (per-app audio routing).

Spotify is a trademark of Spotify AB. This project is not affiliated with or endorsed by Spotify. The release contains no original game resources.

## License

[GPL-3.0-or-later](LICENSE).
