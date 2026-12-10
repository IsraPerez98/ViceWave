param(
    [string]$Node = (Get-Command node.exe).Source,
    [string]$Version = '1.0'
)
# Builds LarpRadio-Setup.exe and the shareable zip from this fork.
# Run build.cmd at the repository root first so build\mods is current.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
$mods = Join-Path $root 'build/mods'
foreach ($name in 'zSpotifyRadioTrial.dll','LarpRadioVise.asi','SpotifySpatialAudio.exe','SpotifyRadioMetadata.exe') {
    if (!(Test-Path (Join-Path $mods $name))) { throw "Missing $name. Run build.cmd first." }
}
$work = Join-Path $PSScriptRoot ('build-' + [Guid]::NewGuid().ToString('N'))
$payload = Join-Path $work 'payload'
$engine = Join-Path $payload 'engine'
$null = New-Item -ItemType Directory -Path "$engine/mods","$engine/assets","$engine/tools" -Force
Copy-Item "$root/package/Install.mjs" "$engine/Install.mjs"
Copy-Item "$root/package/builds.mjs" "$engine/builds.mjs"
$null = New-Item -ItemType Directory -Path "$engine/editor/ui" -Force
Copy-Item "$root/package/editor/server.mjs" "$engine/editor/server.mjs"
Copy-Item "$root/package/editor/ui/index.html" "$engine/editor/ui/index.html"
Copy-Item "$root/package/tools/*.mjs" "$engine/tools/"
Copy-Item "$root/assets/SpotifyRadio.rgb" "$engine/assets/"
foreach ($name in 'zSpotifyRadioTrial.dll','LarpRadioVise.asi','SpotifySpatialAudio.exe','SpotifyRadioMetadata.exe') { Copy-Item "$mods/$name" "$engine/mods/" }
Copy-Item "$root/config/SpotifyRadio.ini" "$engine/mods/SpotifyRadio.ini"
Copy-Item "$root/LICENSE" "$engine/LICENSE"
Copy-Item "$PSScriptRoot/LarpRadio-README.txt" "$engine/README.txt"
Copy-Item "$PSScriptRoot/LarpRadio-CREDITS.txt" "$engine/CREDITS.txt"
Copy-Item "$PSScriptRoot/src/audio-setup.mjs" "$engine/audio-setup.mjs"
Copy-Item $Node "$payload/node.exe"
Copy-Item "$PSScriptRoot/third-party/NODE-LICENSE.txt" "$payload/NODE-LICENSE.txt"

$check = Join-Path $engine 'audio-check.exe'
& "$PSScriptRoot/src/Build-AudioCheck.cmd" (Resolve-Path "$root/src/spatial-radio").Path $work $check
if ($LASTEXITCODE -ne 0) { throw 'Could not compile the audio check.' }

# Same engine adapter as the original Build.ps1.
$file = "$engine/Install.mjs"
$text = [IO.File]::ReadAllText($file).Replace("`r`n","`n")
function Replace-Exact([string]$old,[string]$new) {
    if (!$script:text.Contains($old)) { throw "Installer adapter no longer matches: $old" }
    $script:text = $script:text.Replace($old,$new)
}
Replace-Exact "import fs from 'node:fs';" ("import fs from 'node:fs';"+"`n"+"import { runAudioCheck, collectDiagnostics } from './audio-setup.mjs';")
Replace-Exact "['install', 'update', 'audio', 'uninstall']" "['install', 'update', 'audio', 'uninstall', 'status', 'verify-audio', 'scan-audio', 'diagnose']"
Replace-Exact "spawnSync('powershell.exe'," "spawnSync(path.join(process.env.SystemRoot, 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe'),"
Replace-Exact "    requireStopped();`n    const {root: larp, mods, journal} = installationLayout(larpArg);" @'
    const {root: larp, mods, journal} = installationLayout(larpArg);
    if (action === 'status') {
        const installed = exists(journal);
        const game = installed ? JSON.parse(fs.readFileSync(journal, 'utf8')).game :
            (exists(path.join(larp, 'game-dir.txt')) ? fs.readFileSync(path.join(larp, 'game-dir.txt'), 'utf8').trim() : '');
        console.log(JSON.stringify({root: larp, mods, game, installed, viceHook: exists(path.join(mods, 'ViceHook.dll'))}));
        return;
    }
    if (action === 'diagnose') {
        console.log(JSON.stringify(collectDiagnostics(packageRoot, larp, mods, journal), null, 2));
        return;
    }
    if (action === 'scan-audio') {
        const probe = runAudioCheck(packageRoot, mods, '--inventory');
        if (probe.stdout) console.log(probe.stdout.trim());
        assert(probe.status === 0, probe.error?.message ?? 'Could not inspect Windows audio.');
        return;
    }
    requireStopped();
    console.log('@stage:checks');
'@
Replace-Exact "    if (action === 'audio') {" "    if (action === 'audio' || action === 'verify-audio') {"
Replace-Exact @'
        const result = spawnSync(helper, ['--confirm-silent-route'], {windowsHide: true});
        const log = path.join(mods, 'SpotifySpatialAudio.log');
        if (exists(log)) console.log(fs.readFileSync(log, 'utf8').trim());
        assert(result.status === 0, result.error?.message ?? 'Could not confirm the Spotify output. See README.txt.');
'@ @'
        console.log('@stage:audio');
        const result = runAudioCheck(packageRoot, mods, action === 'verify-audio' ? '--preview' : '--confirm');
        if (result.stdout) console.log(result.stdout.trim());
        assert(result.status === 0, result.error?.message ?? 'The Spotify audio check did not pass.');
'@
Replace-Exact "        prepareName(targets[0].gameFile," "        console.log('@stage:resources');`n        prepareName(targets[0].gameFile,"
Replace-Exact "    const staging = fs.mkdtempSync(" "    console.log('@stage:files');`n    const staging = fs.mkdtempSync("
Replace-Exact "        const held = fs.mkdtempSync(" "        console.log('@stage:restore');`n        const held = fs.mkdtempSync("
Replace-Exact '/^(?:larp(?!gpufixer$)\S*|' '/^(?:larp(?!gpufixer$|radio)\S*|'
Replace-Exact "'Installed. Launch Spotify desktop and LARP to test the mod.'" "'Installed Larp Radio. Set up audio, then launch LARP.'"
[IO.File]::WriteAllText($file,$text)

$zip = Join-Path $work 'payload.zip'
Compress-Archive -Path "$payload/*" -DestinationPath $zip
$zip = (Resolve-Path $zip).Path
$dist = Join-Path $PSScriptRoot 'dist'
$null = New-Item -ItemType Directory -Path $dist -Force
$exe = Join-Path $dist 'LarpRadio-Setup.exe'
$csc = "$env:WINDIR/Microsoft.NET/Framework64/v4.0.30319/csc.exe"
$src = (Resolve-Path "$PSScriptRoot/src/Setup.cs").Path
$manifest = (Resolve-Path "$PSScriptRoot/src/Setup.manifest").Path
$icon = (Resolve-Path "$PSScriptRoot/LarpRadio.ico").Path
$logo = (Resolve-Path "$PSScriptRoot/LarpRadio-logo.png").Path
& $csc /nologo /warnaserror /optimize+ /target:winexe /platform:x64 /codepage:65001 "/out:$exe" "/win32manifest:$manifest" "/win32icon:$icon" "/resource:$zip,SpotifyRadio.Payload" "/resource:$logo,LarpRadio.Logo" /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll /r:System.Web.Extensions.dll $src
if ($LASTEXITCODE -ne 0) { throw 'Could not compile the setup.' }

$test = Start-Process -FilePath $exe -ArgumentList '--self-test' -WindowStyle Hidden -Wait -PassThru
if ($test.ExitCode -ne 0) { throw "Setup self-test failed: $($test.ExitCode)" }

# Shareable zip: setup, readme, credits, license, source.
$release = Join-Path $dist "LarpRadio-$Version"
if (Test-Path $release) { Remove-Item $release -Recurse -Force }
$null = New-Item -ItemType Directory -Path "$release/source" -Force
Copy-Item $exe $release
Set-Content -Path "$release/Larp Radio Editor.cmd" -Value '@start "" "%~dp0LarpRadio-Setup.exe" --editor' -Encoding ascii
Copy-Item "$PSScriptRoot/LarpRadio-README.txt" "$release/README.txt"
Copy-Item "$PSScriptRoot/LarpRadio-CREDITS.txt" "$release/CREDITS.txt"
Copy-Item "$root/LICENSE" "$release/LICENSE.txt"
Copy-Item "$root/src","$root/config","$root/assets","$root/tools" "$release/source" -Recurse
Copy-Item "$root/build.cmd","$root/package/Install.mjs" "$release/source"
$null = New-Item -ItemType Directory -Path "$release/source/installer/src" -Force
Copy-Item "$PSScriptRoot/src/*" "$release/source/installer/src"
Copy-Item "$PSScriptRoot/Build-LarpRadio.ps1","$PSScriptRoot/LarpRadio.ico","$PSScriptRoot/LarpRadio-logo.png","$PSScriptRoot/LarpRadio-README.txt","$PSScriptRoot/LarpRadio-CREDITS.txt" "$release/source/installer"
$out = Join-Path $dist "LarpRadio-$Version.zip"
if (Test-Path $out) { Remove-Item $out -Force }
Compress-Archive -Path "$release/*" -DestinationPath $out
Remove-Item $work -Recurse -Force
$lines = foreach ($f in $exe,$out) { '{0}  {1}' -f (Get-FileHash $f).Hash.ToLower(), (Split-Path $f -Leaf) }
[IO.File]::WriteAllLines((Join-Path $dist 'SHA256SUMS.txt'), $lines)
$lines
