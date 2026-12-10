import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { createHash } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { inflateSync } from 'node:zlib';
import { prepareWkttLogo } from './tools/prepare-wktt-logo.mjs';
import { reencodeChunk } from './tools/reencode-chunk.mjs';
import { detectBuilds, installVise, uninstallVise, gameJournalName } from './builds.mjs';

const packageRoot = path.dirname(fileURLToPath(import.meta.url));
const legacyPlugin = 'SpotifyRadioTrial.dll';
const plugin = 'zSpotifyRadioTrial.dll';
const helpers = ['SpotifySpatialAudio.exe', 'SpotifyRadioMetadata.exe'];
const files = [plugin, ...helpers, 'SpotifyRadio.ini'];
const logs = ['SpotifyRadioDesktop.log', 'SpotifySpatialAudio.log'];
const resources = [
    ['data.rpf', 'e5af629ef458bb7be55cae3dc890c69613c8028060ac765d54a4ccd73991640c'],
    ['data/ttdb/ui/ttdb_ui.ttpf', 'dc983ed7f6b78d1693fa5757f17c03bafb790e851594fdf4d412579b61d867f6'],
];
const exists = filename => fs.existsSync(filename);
const assert = (condition, message) => { if (!condition) throw new Error(message); };

async function hash(filename) {
    const digest = createHash('sha256');
    for await (const bytes of fs.createReadStream(filename)) digest.update(bytes);
    return digest.digest('hex');
}

function requireStopped() {
    if (process.platform !== 'win32') throw new Error('This package requires Windows.');
    const list = spawnSync('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command',
        '(Get-Process -ErrorAction Stop).ProcessName'], {encoding: 'utf8', windowsHide: true});
    assert(list.status === 0, 'Unable to check running programs.');
    const active = list.stdout.split(/\r?\n/).map(name => name.trim()).filter(name =>
        /^(?:larp(?!gpufixer$)\S*|game_scarlett\S*|SpotifySpatialAudio|SpotifyRadioMetadata)$/i.test(name));
    assert(!active.length, 'Setup stopped before making changes. Close LARP and wait for the Spotify Radio helpers to exit. ' +
        'Keep Spotify desktop open for the audio command. Running: ' + [...new Set(active)].join(', ') + '.');
}

function prepareName(original, stage) {
    const offset = 0x7a24010;
    const packed = Buffer.alloc(1408914);
    const fd = fs.openSync(original, 'r');
    try {
        assert(fs.readSync(fd, packed, 0, packed.length, offset) === packed.length, 'Truncated localization chunk.');
    } finally { fs.closeSync(fd); }
    const text = inflateSync(packed);
    const oldName = Buffer.from('WKTT (Sabemos la verdad)\0', 'utf8');
    for (const position of [1521970, 1595087]) {
        assert(text.subarray(position, position + oldName.length).equals(oldName), 'Unexpected Spanish localization.');
        text.fill(0, position, position + oldName.length);
        text.write('Spotify Radio', position, 'utf8');
    }
    const edited = reencodeChunk(packed, text, 24);
    assert(edited.length === packed.length && inflateSync(edited).equals(text), 'Invalid localization output.');
    fs.copyFileSync(original, stage, fs.constants.COPYFILE_EXCL);
    const out = fs.openSync(stage, 'r+');
    try {
        assert(fs.writeSync(out, edited, 0, edited.length, offset) === edited.length, 'Incomplete localization write.');
    } finally { fs.closeSync(out); }
}

function checkOtherModFolders(larp, mods) {
    const folders = [path.join(larp, 'mods'), path.join(larp, 'bin', 'mods')];
    if (process.env.LOCALAPPDATA) folders.push(path.join(process.env.LOCALAPPDATA, 'larp', 'mods'));
    const primary = fs.realpathSync(mods).toLowerCase();
    for (const folder of folders) {
        if (!exists(folder) || fs.realpathSync(folder).toLowerCase() === primary) continue;
        assert([legacyPlugin, plugin].every(name => !exists(path.join(folder, name))),
            'Another LARP mods folder contains Spotify Radio. Remove that duplicate separately: ' + folder);
    }
}

function installationLayout(argument) {
    const selected = fs.realpathSync(argument);
    const root = path.basename(selected).toLowerCase() === 'bin' && exists(path.join(selected, 'larp.exe'))
        ? path.dirname(selected) : selected;
    const bin = path.join(root, 'bin');
    const locations = [root, bin].map(folder => ({
        journal: path.join(folder, 'SpotifyRadio-install.json'),
        mods: path.join(folder, 'mods'),
    }));
    const installed = locations.filter(location => exists(location.journal));
    assert(installed.length <= 1, 'Multiple Spotify Radio installation manifests found. Resolve the duplicate before continuing.');
    if (installed.length) {
        const location = installed[0];
        const manifest = JSON.parse(fs.readFileSync(location.journal, 'utf8'));
        if (manifest.modsFolder !== undefined) {
            assert(['mods', 'bin/mods'].includes(manifest.modsFolder), 'Unsupported mods folder in the installation manifest.');
            location.mods = path.join(root, manifest.modsFolder);
        }
        return {root, ...location};
    }
    const eligible = exists(path.join(bin, 'larp.exe')) ? locations : locations.slice(0, 1);
    const chosen = eligible.find(location => exists(path.join(location.mods, 'ViceHook.dll'))) ?? locations[0];
    return {root, mods: chosen.mods, journal: locations[0].journal};
}

async function update(larp, mods, journal) {
    assert(exists(journal), 'No managed Spotify Radio installation found. Use install for a clean installation.');
    checkOtherModFolders(larp, mods);
    assert(!exists(path.join(mods, 'SpotifyAudioRouteRecovery.ini')),
        'Restore the pending Spotify audio route before updating.');
    const manifest = JSON.parse(fs.readFileSync(journal, 'utf8'));
    const oldPlugin = manifest.mods?.[plugin] ? plugin : legacyPlugin;
    assert(manifest.mods?.[oldPlugin], 'Installation manifest does not identify Spotify Radio.');
    const alternatePlugin = oldPlugin === plugin ? legacyPlugin : plugin;
    assert(!exists(path.join(mods, alternatePlugin)), 'Both DLL filenames are present. Review the extra copy before updating.');
    const outgoing = [oldPlugin, ...helpers];
    for (const name of outgoing) {
        assert(await hash(path.join(mods, name)) === manifest.mods[name], 'Installed file was changed: ' + name);
    }
    const newManifest = {...manifest, mods: {...manifest.mods}};
    delete newManifest.mods[legacyPlugin];
    const incoming = [plugin, ...helpers];
    for (const name of incoming) newManifest.mods[name] = await hash(path.join(packageRoot, 'mods', name));
    requireStopped();

    const staging = fs.mkdtempSync(path.join(larp, '.spotify-radio-update-'));
    const moved = [];
    let cleanupAllowed = true;
    try {
        for (const name of incoming) fs.copyFileSync(path.join(packageRoot, 'mods', name), path.join(staging, name));
        fs.writeFileSync(path.join(staging, 'next.json'), JSON.stringify(newManifest, null, 2), {flag: 'wx'});
        for (const name of outgoing) move(path.join(mods, name), path.join(staging, name + '.old'), moved);
        for (const name of incoming) move(path.join(staging, name), path.join(mods, name), moved);
        move(journal, path.join(staging, 'previous.json'), moved);
        move(path.join(staging, 'next.json'), journal, moved);
    } catch (error) {
        cleanupAllowed = false;
        rollback(moved);
        cleanupAllowed = true;
        throw error;
    } finally {
        if (cleanupAllowed) {
            for (const name of [...incoming, ...outgoing.map(name => name + '.old'), 'next.json', 'previous.json']) {
                const file = path.join(staging, name);
                if (exists(file)) fs.unlinkSync(file);
            }
            fs.rmdirSync(staging);
        }
    }
    console.log('Updated Spotify Radio and preserved your settings.');
}

async function main() {
    const [action, larpArg = '.', gameArg] = process.argv.slice(2);
    if (action === 'detect') {
        console.log(JSON.stringify(await detectBuilds(process.argv.slice(3).length ? process.argv.slice(3) : ['.']), null, 2));
        return;
    }
    if (action === 'install-vise' || action === 'uninstall-vise') {
        const root = fs.realpathSync(larpArg);
        const build = (await detectBuilds([root])).find(item => item.root === root);
        assert(build, 'No LARP build found in ' + root);
        const result = action === 'install-vise' ? await installVise(build, packageRoot, requireStopped, gameArg)
            : await uninstallVise(build, requireStopped);
        console.log(JSON.stringify(result));
        console.log(action === 'install-vise' ? 'Installed Larp Radio for VISE. Start the game from its launcher.' : 'Removed Larp Radio from this build.');
        return;
    }
    assert(['install', 'update', 'audio', 'uninstall'].includes(action),
        'Usage: node Install.mjs install|update|audio|uninstall <LARP folder> [game folder]');
    requireStopped();
    const {root: larp, mods, journal} = installationLayout(larpArg);
    if (action === 'install' || action === 'update') {
        const viceHook = path.join(mods, 'ViceHook.dll');
        assert(exists(viceHook), 'ViceHook.dll was not found at: ' + viceHook +
            '. Select the LARP folder that contains this mods folder.');
    }
    if (action === 'update') return update(larp, mods, journal);
    if (action === 'audio') {
        assert(exists(journal), 'Install Spotify Radio first.');
        assert(!exists(path.join(mods, 'SpotifyAudioRouteRecovery.ini')),
            'Restore the pending Spotify route before choosing another one.');
        const helper = path.join(mods, 'SpotifySpatialAudio.exe');
        const manifest = JSON.parse(fs.readFileSync(journal, 'utf8'));
        assert(await hash(helper) === manifest.mods['SpotifySpatialAudio.exe'], 'Installed audio helper was changed.');
        requireStopped();
        const result = spawnSync(helper, ['--confirm-silent-route'], {windowsHide: true});
        const log = path.join(mods, 'SpotifySpatialAudio.log');
        if (exists(log)) console.log(fs.readFileSync(log, 'utf8').trim());
        assert(result.status === 0, result.error?.message ?? 'Could not confirm the Spotify output. See README.txt.');
        return;
    }
    if (action === 'uninstall') {
        assert(exists(journal), 'Installation manifest missing.');
        assert(!exists(path.join(mods, 'SpotifyAudioRouteRecovery.ini')),
            'Spotify route restoration is pending. Start Spotify and allow the mod to recover its saved route first.');
        const manifest = JSON.parse(fs.readFileSync(journal, 'utf8'));
        const installedPlugin = manifest.mods?.[plugin] ? plugin : legacyPlugin;
        assert(manifest.mods?.[installedPlugin], 'Installation manifest does not identify Spotify Radio.');
        const installedFiles = [installedPlugin, ...helpers, 'SpotifyRadio.ini'];
        const game = fs.realpathSync(manifest.game);
        const sharedJournal = path.join(game, gameJournalName);
        const others = exists(sharedJournal)
            ? JSON.parse(fs.readFileSync(sharedJournal, 'utf8')).users.filter(user => user.toLowerCase() !== larp.toLowerCase()) : [];
        const targets = others.length ? [] : resources.map(([name, original]) => ({
            gameFile: path.join(game, name), name, original, patched: manifest.patched[name],
        }));
        for (const item of targets) {
            assert(await hash(item.gameFile + '.spotify-radio-original') === item.original, 'Original backup is invalid.');
            assert(await hash(item.gameFile) === item.patched, 'Game resource was changed after installation.');
            assert(!exists(item.gameFile + '.spotify-radio-remove'), 'A previous uninstall transaction needs recovery.');
        }
        for (const name of [installedPlugin, ...helpers]) {
            const installed = path.join(mods, name);
            if (exists(installed)) assert(await hash(installed) === manifest.mods[name], 'Installed binary was changed.');
        }
        requireStopped();
        const held = fs.mkdtempSync(path.join(larp, '.spotify-radio-remove-'));
        const moved = [];
        try {
            for (const item of targets) {
                move(item.gameFile, item.gameFile + '.spotify-radio-remove', moved);
                move(item.gameFile + '.spotify-radio-original', item.gameFile, moved);
                assert(await hash(item.gameFile) === item.original, 'Restored resource failed verification.');
            }
            for (const name of [...installedFiles, ...logs]) {
                const source = path.join(mods, name);
                if (exists(source)) move(source, path.join(held, name), moved);
            }
            move(journal, path.join(held, 'install.json'), moved);
        } catch (error) {
            rollback(moved);
            throw error;
        }
        for (const item of targets) fs.unlinkSync(item.gameFile + '.spotify-radio-remove');
        if (exists(sharedJournal)) {
            if (others.length) {
                const record = JSON.parse(fs.readFileSync(sharedJournal, 'utf8'));
                record.users = others;
                fs.writeFileSync(sharedJournal, JSON.stringify(record, null, 2));
            } else fs.unlinkSync(sharedJournal);
        }
        for (const name of fs.readdirSync(held)) fs.unlinkSync(path.join(held, name));
        fs.rmdirSync(held);
        console.log(others.length ? 'Uninstalled. The game files stay changed because another build still uses Larp Radio.' : 'Uninstalled. Both original game resources were restored and verified.');
        return;
    }

    assert(!exists(journal), 'Spotify Radio is already installed here.');
    checkOtherModFolders(larp, mods);
    const game = fs.realpathSync(gameArg ?? fs.readFileSync(path.join(larp, 'game-dir.txt'), 'utf8').trim());
    const sharedJournal = path.join(game, gameJournalName);
    const shared = exists(sharedJournal);
    const targets = shared ? [] : resources.map(([name, original]) => ({gameFile: path.join(game, name), name, original}));
    for (const item of targets) {
        assert(await hash(item.gameFile) === item.original, 'Unsupported or modified game resource: ' + item.name);
        assert(!exists(item.gameFile + '.spotify-radio-original') && !exists(item.gameFile + '.spotify-radio-stage'),
            'A previous Spotify Radio resource transaction exists.');
    }
    for (const name of [legacyPlugin, ...files, ...logs, 'SpotifyAudioRouteRecovery.ini']) {
        assert(!exists(path.join(mods, name)), 'Previous Spotify Radio file in mods: ' + name);
    }
    const manifest = {game, modsFolder: path.relative(larp, mods).split(path.sep).join('/'),
        patched: shared ? JSON.parse(fs.readFileSync(sharedJournal, 'utf8')).patched : {}, mods: {}};
    const moved = [], installed = [];
    try {
        prepareName(targets[0].gameFile, targets[0].gameFile + '.spotify-radio-stage');
        prepareWkttLogo(targets[1].gameFile, path.join(packageRoot, 'assets', 'SpotifyRadio.rgb'),
            targets[1].gameFile + '.spotify-radio-stage');
        for (const item of targets) {
            manifest.patched[item.name] = await hash(item.gameFile + '.spotify-radio-stage');
        }
        for (const name of files) manifest.mods[name] = await hash(path.join(packageRoot, 'mods', name));
        requireStopped();
        for (const item of targets) {
            move(item.gameFile, item.gameFile + '.spotify-radio-original', moved);
            move(item.gameFile + '.spotify-radio-stage', item.gameFile, moved);
        }
        for (const name of files) {
            const destination = path.join(mods, name);
            fs.copyFileSync(path.join(packageRoot, 'mods', name), destination, fs.constants.COPYFILE_EXCL);
            installed.push(destination);
        }
        fs.writeFileSync(journal, JSON.stringify(manifest, null, 2), {flag: 'wx'});
        if (shared) {
            const record = JSON.parse(fs.readFileSync(sharedJournal, 'utf8'));
            if (!record.users.includes(larp)) record.users.push(larp);
            fs.writeFileSync(sharedJournal, JSON.stringify(record, null, 2));
        } else {
            fs.writeFileSync(sharedJournal, JSON.stringify({game, patched: manifest.patched, users: [larp]}, null, 2), {flag: 'wx'});
        }
    } catch (error) {
        for (const filename of installed) fs.unlinkSync(filename);
        rollback(moved);
        throw error;
    } finally {
        for (const item of targets) {
            const stage = item.gameFile + '.spotify-radio-stage';
            if (exists(stage)) fs.unlinkSync(stage);
        }
    }
    console.log('Installed. Launch Spotify desktop and LARP to test the mod.');
}

function move(from, to, transaction) {
    assert(!exists(to), 'Destination exists: ' + to);
    fs.renameSync(from, to);
    transaction.push([from, to]);
}

function rollback(transaction) {
    for (const [from, to] of transaction.reverse()) fs.renameSync(to, from);
}

main().catch(error => { console.error(error.message); process.exitCode = 1; });
