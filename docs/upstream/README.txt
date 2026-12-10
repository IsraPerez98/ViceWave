SPOTIFY RADIO FOR LARP — v1.1.2-pre-release
Alex Guale Muñoz

ENGLISH

Install
1. Download and extract the Windows x64 ZIP into an empty folder. Install Node.js
   if the node command is unavailable. You need a working LARP installation,
   ViceHook.dll in its mods folder, Spotify desktop, and the supported Xbox Series
   1.0.2.1 game build with its original resources. Testing was performed on
   LarpCity 1.2.4 for Windows NVIDIA with ViceHook 0.3.2 on one PC. Other PCs
   and audio configurations still need validation.
2. Close LARP. From PowerShell in the extracted folder, run:
      node .\Install.mjs install "YOUR_LARP_FOLDER"
   If game-dir.txt is missing or points elsewhere, give the game folder too:
      node .\Install.mjs install "YOUR_LARP_FOLDER" "YOUR_GAME_FOLDER"
   Use the LARP root for every command, even if ViceHook is in bin\mods.
   Keep the extracted folder so you can run setup and uninstall later.

Set up Spotify
1. In Spotify desktop, select This computer and play a track. Keep Spotify
   running during play. You can keep it minimized.
2. Open Windows Settings > System > Sound > Volume mixer. Under Apps, set only
   Spotify's output to a separate playback endpoint that you cannot physically
   hear. Keep Windows and LARP on your usual speakers or headphones. A device
   being different from the default does not mean that it is silent.
3. With LARP closed, verify that the song advances in Spotify and you cannot hear
   its direct output. If you can hear it, choose a different endpoint.
4. Keep Spotify playing and LARP closed. Run this from the extracted folder:
      node .\Install.mjs audio "YOUR_LARP_FOLDER"
   The helper finds the assigned endpoint and records it for this installation.
   If setup reports that LARP or a helper is running, close it and retry.
   Repeat this step if you change Spotify's alternate output. Start LARP and
   select Spotify Radio in the WKTT slot.

If you have no suitable alternate output, VB-CABLE is one option to investigate
at https://vb-audio.com/Cable/. It is separate software, not bundled or installed
by the mod. Compatibility with this release has not been verified. If testing it,
make sure its recording output is not monitored through your speakers. A muted
alternate endpoint may also be available for automatic setup if WASAPI can still
capture from it. Leave Spotify on Default for that separate automatic test.

Volume and troubleshooting
- In mods/SpotifyRadio.ini, lower RadioVolume for the overall Spotify level.
  InteriorVolume and ExteriorVolume adjust those positions separately. Restart
  LARP after changing them. For comparison, use a steady track and the same car
  and Windows volume when switching between Spotify Radio and Flash FM.
- No sound? Verify Spotify advances locally, the vehicle can play radio, and
  Spotify Radio is selected. With the game closed, repeat the audio setup command
  and read its output or mods/SpotifySpatialAudio.log.
- Hearing Spotify with the radio off or hearing two copies? With LARP closed,
  make sure Spotify's direct output is silent. Confirm the alternate route again
  before testing. If the helper cannot verify the route, it disables its spatial
  output and leaves Spotify's direct playback to Windows.
- Title or artist stale after a track change? Switch to another station, then return to Spotify Radio.

Update from v1.1.0 or v1.1.1
Close LARP. From the extracted package, run:
      node .\Install.mjs update "YOUR_LARP_FOLDER"
The new zSpotifyRadioTrial.dll must be next to ViceHook.dll in mods or bin\mods.
The updater verifies the installed plugin and preserves your INI and game resources.

Uninstall
1. Close LARP and leave Spotify running until the helpers exit. Automatic routing
   attempts to restore the previous Spotify settings. If a recovery file is
   pending, let the helper recover while Spotify is running before uninstalling.
2. From the extracted folder run:
      node .\Install.mjs uninstall "YOUR_LARP_FOLDER"
   This restores the two backed-up game resources and removes the mod's files.
3. If you selected an alternate output in the mixer yourself, return only
   Spotify's output to Default or to its previous value. Leave the system
   output and the settings of other applications as they were.

Known pre-release limits
- External confirmation of the Windows error 126 fix is pending.
- Spanish, English, Italian and French were tested. Microsoft Store Spotify and SteelSeries Sonar were tested externally.
- Reuses WKTT.
- Automatic track text refresh may fail. Switch stations and return to Spotify Radio to refresh it.
- Playback is local to the Spotify desktop app. An unverified or unavailable
  alternate output disables spatial Spotify. Hot-plug, automatic route recovery
  and VB-CABLE still need end-to-end verification.
- No game archives, LARP, ViceHook or audio drivers are included.

ESPAÑOL

Instalar
1. Descarga y extrae el ZIP para Windows x64 en una carpeta vacía. Instala Node.js
   si el comando node no está disponible. Necesitas LARP funcionando, ViceHook.dll
   en su carpeta mods, Spotify de escritorio y la compilación Xbox Series 1.0.2.1
   compatible con sus recursos originales. Probado en un PC con LarpCity 1.2.4
   para Windows NVIDIA y ViceHook 0.3.2. Otros equipos y configuraciones de
   audio siguen pendientes de validación.
2. Cierra LARP. Abre PowerShell en la carpeta extraída y ejecuta:
      node .\Install.mjs install "CARPETA_DE_LARP"
   Si falta game-dir.txt o apunta a otro sitio, añade la carpeta del juego:
      node .\Install.mjs install "CARPETA_DE_LARP" "CARPETA_DEL_JUEGO"
   Usa la carpeta raíz de LARP en todos los comandos, incluso si ViceHook está en bin\mods.
   Conserva la carpeta extraída para configurar el audio y desinstalar.

Configurar Spotify
1. En Spotify de escritorio elige Este ordenador y reproduce una canción. Deja
   Spotify abierto mientras juegas. Puedes minimizarlo.
2. Entra en Configuración de Windows > Sistema > Sonido > Mezclador de volumen.
   En Aplicaciones, cambia solo la salida de Spotify a un dispositivo distinto
   que no se escuche físicamente. Mantén Windows y LARP en tus altavoces o
   auriculares habituales. Que la salida sea distinta no significa que sea muda.
3. Con LARP cerrado, comprueba que la canción avance y que no oigas el audio
   directo de Spotify. Si se oye, elige otro destino.
4. Con Spotify reproduciendo, ejecuta desde la carpeta extraída:
      node .\Install.mjs audio "CARPETA_DE_LARP"
   El auxiliar encuentra la salida asignada y la guarda para esta instalación.
   Repite el paso si cambias la salida alternativa de Spotify. Abre LARP y
   selecciona Spotify Radio en el puesto de WKTT.

Si no tienes una salida alternativa, puedes evaluar VB-CABLE en
https://vb-audio.com/Cable/. Se obtiene por separado y el mod no lo incluye ni
lo instala. Su compatibilidad todavía está pendiente de prueba. Si lo pruebas,
desactiva la escucha de su salida de grabación por tus altavoces. Si Windows
ofrece una salida alternativa silenciada y WASAPI conserva la captura, también
puedes probar el modo automático dejando Spotify en Predeterminado.

Volumen y problemas comunes
- En mods/SpotifyRadio.ini, baja RadioVolume para reducir el volumen general de
  Spotify. InteriorVolume y ExteriorVolume ajustan cada posición. Reinicia LARP
  tras un cambio. Para comparar el volumen, alterna entre Spotify Radio y Flash
  FM en el mismo coche y con el mismo volumen de Windows.
- ¿No se oye? Comprueba que Spotify reproduzca en el PC, que el vehículo pueda
  emitir y que Spotify Radio esté seleccionada. Con LARP cerrado, repite el
  comando de audio. Revisa su mensaje o mods/SpotifySpatialAudio.log.
- ¿Spotify sigue sonando con la radio apagada o se oye dos veces? Con LARP
  cerrado, verifica que la salida directa de Spotify sea inaudible y vuelve a
  confirmarla. Si la ruta no se puede verificar, el auxiliar desactiva la copia
  espacial y Windows conserva la reproducción directa.
- Si el título o el artista queda desactualizado, cambia de emisora y vuelve a Spotify Radio.

Actualizar desde v1.1.0 o v1.1.1
Cierra LARP. Desde la carpeta del paquete extraído, ejecuta:
      node .\Install.mjs update "CARPETA_DE_LARP"
El nuevo zSpotifyRadioTrial.dll debe estar junto a ViceHook.dll en mods o bin\mods.
El instalador verifica el DLL instalado y conserva el INI y los recursos del juego.

Desinstalar
1. Cierra LARP con Spotify todavía abierto y espera a que salgan los auxiliares.
   El modo automático intenta devolver a Spotify su ruta anterior. Si queda una
   restauración pendiente, permite que el auxiliar recupere la ruta con Spotify
   ejecutándose antes de desinstalar.
2. Desde la carpeta extraída ejecuta:
      node .\Install.mjs uninstall "CARPETA_DE_LARP"
   Restaura los dos recursos originales respaldados y retira los archivos del mod.
3. Si tú cambiaste Spotify en el mezclador, devuelve solo su salida a
   Predeterminado o a su valor anterior. Conserva el resto de salidas y ajustes.

Limitaciones de la pre-release
- Si el comando audio detecta LARP o un auxiliar abierto, cierra ese proceso y vuelve a ejecutarlo con Spotify reproduciendo.
- Queda pendiente confirmar externamente la corrección del error 126 de Windows.
- Se probaron español, inglés, italiano y francés. Spotify de Microsoft Store y SteelSeries Sonar se probaron externamente.
- Reutiliza WKTT.
- La actualización automática de metadatos puede fallar. Cambia de emisora y vuelve a Spotify Radio.
- Usa Spotify de escritorio con reproducción local. Si no se puede verificar la
  salida alternativa, no se activa el audio espacial. Los cambios de dispositivo,
  recuperación automática y VB-CABLE requieren pruebas completas.
- El ZIP no contiene archivos del juego, LARP, ViceHook ni drivers de audio.

Credits / Créditos
LARP, ViceHook, Microsoft WASAPI, XAudio2 and GSMTC, SixNG, Xbox-Radio-Modding
and EarTrumpet's app-routing research. Mod license: GPL-3.0-or-later.

Special thanks to Procyron for reporting these issues and testing the fixes.
Gracias a Procyron por reportar los errores y validar las correcciones.
