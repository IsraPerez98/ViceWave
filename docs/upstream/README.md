# Spotify Radio for LARP

**v1.1.3 pre-release · Windows x64 · Alex Guale Muñoz**

Listen to Spotify desktop through the game's native radio selector. This pre-release uses the WKTT slot for Spotify Radio. Music plays in stereo inside the cabin and follows the vehicle outside, with directional audio and distance attenuation.

## Graphical installer

Download and extract `SpotifyRadio-v1.1.3-pre-release.zip`. Open
`SpotifyRadioSetup-experimental.exe` from the extracted folder with LARP closed.
The installer provides English and Spanish controls for install, update, audio setup,
diagnostics, and uninstall. Node.js is bundled privately and requires no separate installation.

[Step-by-step instructions in English and Spanish](INSTALL.txt) · [Installer source](installer/)

The command-line instructions below describe the retained v1.1.2 package.

## What's new in v1.1.2

- The installer supports `mods` and `bin/mods` when ViceHook is installed there. Pass the LARP root to each command.
- The metadata helper recognizes both layouts while validating `larp.exe` and the shared memory signature.
- Audio setup and uninstall can run without ViceHook. Audio setup names any running LARP or helper process that must be closed before retrying.

## What's new in v1.1.1

- Station labels verified in Spanish, English, Italian and French.
- Spotify audio improvements for dropouts and clicks, with positive external test results.
- Updated plugin load order for ViceHook and Windows error 126.
- Improved GSMTC session selection and a periodic fallback for Spotify metadata.

## Features

- Custom station logo and a Spotify Radio label across game languages.
- Track title and artist in the native selector via Windows GSMTC.
- Real-time WASAPI capture of Spotify desktop and spatial playback through XAudio2. No Spotify API key required.
- Automatic pause and resume with the map and pause menu. Tracks paused manually stay paused.
- Playback follows the vehicle's radio state. Changing stations or turning the receiver off silences the mod's audio.
- Adjustable master, cabin and exterior levels in `mods/SpotifyRadio.ini`.

## Requirements

- Windows x64 with support for WASAPI process loopback.
- A working LARP installation with ViceHook and the Xbox Series 1.0.2.1 game build. The installer checks the original game resources before applying its changes. Tested with LarpCity 1.2.4 and ViceHook 0.3.2.
- Node.js on Windows for the installer, plus the Spotify desktop app playing locally on **This computer**.
- A separate playback endpoint whose direct Spotify audio is physically inaudible. The game and the mod's spatial output use your usual Windows speakers or headphones.

The release provides the mod binaries, configuration, installer and uninstaller, patch tools, custom artwork and the English/Spanish `README.txt`. Obtain LARP, ViceHook, Node.js, Spotify and the game separately.

## Install

1. Download `SpotifyRadio-v1.1.2-pre-release.zip` and extract it into a new folder.
2. Close LARP and open PowerShell in the extracted folder. Install the mod using the path to your LARP folder.

   ```powershell
   node .\Install.mjs install "YOUR_LARP_FOLDER"
   ```

   If LARP's `game-dir.txt` is missing or points to the wrong location, add the game folder as the last argument.
3. Start a track in Spotify desktop. In **Settings → System → Sound → Volume mixer**, assign **Spotify only** to a separate output you have verified is inaudible. Keep Windows and LARP on your main output.
4. With LARP closed and Spotify playing, confirm the assigned endpoint.

   ```powershell
   node .\Install.mjs audio "YOUR_LARP_FOLDER"
   ```

5. Launch LARP, enter a vehicle with an active receiver and select **Spotify Radio**. Keep Spotify running in the background.

See [README.txt](README.txt) for the automatic routing option, troubleshooting and the Spanish instructions.

## Update from v1.1.0 or v1.1.1

Close LARP and run the following from the extracted package:

```powershell
node .\Install.mjs update "YOUR_LARP_FOLDER"
```

The updater verifies the old Spotify Radio binaries and replaces the managed plugin with `zSpotifyRadioTrial.dll`. Keep it in the same `mods` or `bin/mods` folder as `ViceHook.dll` so LARP loads ViceHook first. The update preserves your INI and installed game resources.

## Uninstall

Close LARP with Spotify still running and wait for the helpers to exit. In PowerShell, from the extracted release folder, run:

```powershell
node .\Install.mjs uninstall "YOUR_LARP_FOLDER"
```

The uninstaller verifies and restores the two game resources. If you changed Spotify's output manually in Windows, return only that app to its previous output.

## Known limitations

- Testing covered Spanish, English, Italian and French, with external audio testing including Microsoft Store Spotify and SteelSeries Sonar. Other hardware and audio configurations still need broader validation.
- The station uses the WKTT slot.
- The DLL load-order change addresses Windows error 126. External confirmation of the fix is pending.
- If the title or artist stays stale after a track change, switch to another station and return to Spotify Radio. Automatic metadata refresh will be improved in a future version.
- If the helper cannot verify a safe Spotify route, it leaves spatial playback disabled. Automatic routing, device changes and recovery still need wider testing.
- VB-CABLE may provide an alternate endpoint. Compatibility remains unverified and the mod does not install it.

## Build from source

Run `build.cmd` with the Visual Studio desktop C++ tools and a Windows SDK that includes Union Metadata. The script uses the Windows .NET Framework C# compiler for the GSMTC helper and builds the mod files in `build/mods`.

## Instalación y actualización en español

Descarga el ZIP v1.1.2, extráelo y abre PowerShell en la carpeta extraída. Usa la carpeta raíz de LARP, aunque ViceHook esté en `bin/mods`. Cierra LARP y espera a que terminen sus auxiliares.

```powershell
node .\Install.mjs install "CARPETA_DE_LARP"
node .\Install.mjs update "CARPETA_DE_LARP"
node .\Install.mjs audio "CARPETA_DE_LARP"
node .\Install.mjs uninstall "CARPETA_DE_LARP"
```

Usa `install` para una instalación nueva o `update` si ya tienes v1.1.1. Para `audio`, deja Spotify reproduciendo en una salida alternativa silenciosa y LARP cerrado. Usa `uninstall` para retirar el mod y restaurar los recursos originales. El archivo [README.txt](README.txt) incluye los pasos completos y la solución de problemas.

## Credits and license

Special thanks to **Procyron** for reporting the layout and setup problems and verifying the fixes in-game, including audio. Thanks to **Lana** for external testing and technical findings.

LarpCity provides the runtime and mod loader. ViceHook provides game integration. Windows provides WASAPI, XAudio2 and GSMTC. SixNG and Xbox-Radio-Modding were references for the texture format. EarTrumpet's research documents the per-application routing interfaces.

Spotify Radio is licensed under [GPL-3.0-or-later](LICENSE). The release archive contains no original game resources.
