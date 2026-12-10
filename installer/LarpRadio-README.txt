Larp Radio 1.0
==============

Adds a "Spotify Radio" station to the car radio in LARP. Whatever you play in
Spotify or Spotifast comes out of the car like a real station: louder inside,
muffled from outside, quiet while characters talk. Get out with the engine
running and it keeps playing from the car, panned to where it is and fading
as you walk away. A player card shows the
cover, song, artist and progress whenever something changes.

Larp Radio is a fork of Spotify Radio by Alex Guale Munoz
(https://github.com/alexguale0508/LARP-SpotifyRadio). The station, the audio
engine and the installer are his work. Larp Radio adds the player card, pad and
keyboard controls, volume control, any-app audio and the new station icon.
Licensed under GPL-3.0-or-later, same as the original. See LICENSE.


What you need
-------------
- Windows 10 or 11, 64-bit
- LARP with ViceHook in its mods folder
- Spotifast (lighter, needs Spotify Premium) or the Spotify desktop app
  (works with Free, heavier on low-end PCs)
- A second audio output that you are not listening to, for example the HDMI
  audio of your monitor, or a virtual cable. Larp Radio captures the music from
  there and plays it inside the car instead.


Install
-------
1. Close LARP.
2. Run LarpRadio-Setup.exe. It finds LARP on its own; if not, press Browse
   and pick the LARP folder.
3. Press Install. Your two original game files are backed up and checked
   before anything changes.
4. Play a song in Spotifast or Spotify.
5. Press Set up audio, then Open volume mixer. In the mixer, send ONLY
   Spotifast/Spotify to the silent output. Leave LARP on your normal speakers
   or headphones.
6. Press Confirm and test. You should hear a few seconds of the song. Say yes
   if you heard it.
7. Start LARP, get in a car and tune to Spotify Radio.

Uninstall puts both original game files back and removes the mod.


Controls (while in a car)
-------------------------
Controller: hold the right stick in (RS) and press
  D-pad up      play / pause
  D-pad right   next song
  D-pad left    previous song
  D-pad down    volume 100 / 75 / 50 / 25 %

Keyboard: Ctrl + Alt and
  Space         play / pause
  Right         next song
  Left          previous song
  Up / Down     volume up / down by 10 %


Settings
--------
Open LARP\mods\SpotifyRadio.ini in Notepad. Changes in [Card] apply within two
seconds, even with LARP running.

[Card]
  Show=1        0 off
                1 a few seconds after any change (default)
                2 always while Spotify Radio is the station
                3 always while you are in a car
                4 always, on foot too
  Position=0    0 top right, 1 top left, 2 top centre,
                3 bottom right, 4 bottom left, 5 bottom centre
  MoveRight=0 / MoveDown=0   nudge the card, in percent of the screen
                             (-50 to 50, + is right / down)
  Size=100      50 to 200 percent
  Buttons=1     controller shortcuts on/off
  Keys=1        keyboard shortcuts on/off
  AutoPlay=1    resume music when you tune to the station
  PauseOnLeave=1  pause music once the station goes quiet: you tune away,
                  turn the engine off or walk out of range

[AudioRouting]
  SourceApp=Spotify.exe, spotifast.exe
  The apps the station listens to. Any app that plays audio works: add its
  .exe name to the list, separated by commas (for example
  SourceApp=Spotify.exe, spotifast.exe, chrome.exe, foobar2000.exe) and send
  that app to the silent output in the Volume mixer too. Leave it blank
  (SourceApp=) to play every app you send to the silent output. LARP itself
  is never captured.

[Spatial]
  RadioVolume=1.0   overall station volume (the D-pad also changes this)


Problems
--------
- No sound in the car: check in the Volume mixer that the music app is on the
  silent output and LARP is not. Run Setup again and press Test again.
- Card shows nothing: the music app must be playing, and Show must not be 0.
- Setup says a game file is modified: another mod changed data.rpf or
  ttdb_ui.ttpf. Restore the originals first.
- Setup "Diagnostics" saves a report without song names or personal paths.


Credits
-------
Spotify Radio station, audio engine and installer: Alex Guale Munoz (GPL-3.0)
Player card, controls, any-app audio, Larp Radio packaging: Pranav
Spotify is a trademark of Spotify AB. This mod is not affiliated with Spotify.
