// Builds.mjs: finds the LARP-style builds on this PC, and installs Larp Radio into the ones that load VISE plugins.
//
// A build is a folder with a runner (larp.exe, vodka.exe) and a loader that gives mods a way in:
//   ViceHook   mods\ViceHook.dll, mods in mods\ (LARP, LARP Pre-release; Kerosene sits on top of it)
//   VISE       bin\vise\vise_core.dll, .asi plugins in bin\vise\plugins (larp frontier ships VISE)
//   none       nothing loads mods
// The game files Larp Radio changes (data.rpf, ttdb_ui.ttpf) belong to the game folder, not to a build. Several
// builds usually share one game folder, so the patch is kept once there (SpotifyRadio-game.json lists the builds that
// use it) and is taken out again only when the last of them lets go.
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { inflateSync } from 'node:zlib';
import { prepareWkttLogo } from './tools/prepare-wktt-logo.mjs';
import { reencodeChunk } from './tools/reencode-chunk.mjs';

export const gameJournalName = 'SpotifyRadio-game.json';
export const viseModId = 'larp-radio';
export const viseAsi = 'LarpRadioVise.asi';
export const helperFiles = ['SpotifySpatialAudio.exe', 'SpotifyRadioMetadata.exe'];
const gameBuild = '1.0.2.1';
export const resources = [
    ['data.rpf', 'e5af629ef458bb7be55cae3dc890c69613c8028060ac765d54a4ccd73991640c'],
    ['data/ttdb/ui/ttdb_ui.ttpf', 'dc983ed7f6b78d1693fa5757f17c03bafb790e851594fdf4d412579b61d867f6'],
];
const exists = filename => fs.existsSync(filename);
const assert = (condition, message) => { if (!condition) throw new Error(message); };
const read = filename => fs.readFileSync(filename, 'utf8');
const readJson = filename => JSON.parse(read(filename).replace(/^﻿/, ''));

export async function hash(filename) {
    const digest = createHash('sha256');
    for await (const bytes of fs.createReadStream(filename)) digest.update(bytes);
    return digest.digest('hex');
}

function move(from, to, transaction) {
    assert(!exists(to), 'Destination exists: ' + to);
    fs.renameSync(from, to);
    transaction.push([from, to]);
}
function rollback(transaction) {
    for (const [from, to] of transaction.reverse()) fs.renameSync(to, from);
}

// ---- finding builds -----------------------------------------------------------------------------------------------
function firstLine(filename) {
    try { return read(filename).split(/\r?\n/).map(line => line.trim()).find(Boolean) ?? ''; } catch { return ''; }
}

function describe(root) {
    const bin = path.join(root, 'bin');
    const has = (...parts) => exists(path.join(root, ...parts));
    const frontier = has('bin', 'launcher.ps1') && has('bin', 'larp.exe');
    const larp = has('series-x.cmd') || has('larp.exe') || has('bin', 'larp.exe');
    const vodka = has('vodka.exe');
    if (!frontier && !larp && !vodka) return null;
    const kind = frontier ? 'frontier' : vodka ? 'vodka' : 'larp';
    let name = path.basename(root), version = '';
    if (has('bin', 'version.json')) {
        try { version = readJson(path.join(bin, 'version.json')).version ?? ''; } catch { /* unreadable */ }
    }
    if (!version && has('BUILD.txt')) version = firstLine(path.join(root, 'BUILD.txt'));
    if (!version && vodka && has('CHANGELOG.md')) {
        const heading = read(path.join(root, 'CHANGELOG.md')).split(/\r?\n/).find(line => /^##\s/.test(line));
        version = heading ? heading.replace(/^##\s*/, '').trim() : '';
    }
    const viceHookMods = ['mods', 'bin/mods'].map(p => path.join(root, p)).find(p => exists(path.join(p, 'ViceHook.dll')));
    const viseDir = [path.join(bin, 'vise'), path.join(root, 'vise')].find(p => exists(path.join(p, 'vise_core.dll')));
    let loader = 'none', pluginDir = '';
    if (viseDir) { loader = 'vise'; pluginDir = path.join(viseDir, 'plugins'); }
    else if (viceHookMods) { loader = 'vicehook'; pluginDir = viceHookMods; }
    let game = '';
    const gameFile = path.join(root, 'game-dir.txt');
    if (exists(gameFile)) game = firstLine(gameFile);
    const journal = [path.join(root, 'SpotifyRadio-install.json'), path.join(bin, 'SpotifyRadio-install.json')].find(exists);
    const viseModFile = path.join(bin, 'vise-mods', 'user', viseModId, 'mod.ini');
    const installed = Boolean(journal) || exists(viseModFile);
    const options = path.join(root, 'options.ini');
    let viseOption = '', viseMods = '';
    if (exists(options)) {
        const text = read(options);
        viseOption = (/^\s*vise\s*=\s*(\S*)/im.exec(text) ?? [])[1] ?? '';
        viseMods = (/^[ \t]*vise_mods[ \t]*=[ \t]*(.*?)[ \t]*$/im.exec(text) ?? [])[1] ?? '';
    }
    return {root, name, kind, version, loader, pluginDir, game, installed,
        options: exists(options) ? options : '', viseOption, viseMods,
        hasKerosene: exists(path.join(pluginDir || root, 'Kerosene.dll')) || exists(path.join(root, 'mods', 'Kerosene.dll'))};
}

export async function gameState(game) {
    if (!game || !exists(path.join(game, 'game_scarlett_master.exe'))) return {state: 'missing'};
    const journalFile = path.join(game, gameJournalName);
    const found = {};
    for (const [name] of resources) {
        const file = path.join(game, name);
        if (!exists(file)) return {state: 'missing'};
        found[name] = await hash(file);
    }
    const stock = resources.every(([name, original]) => found[name] === original);
    if (stock) return {state: 'stock', version: gameBuild};
    if (exists(journalFile)) {
        const journal = readJson(journalFile);
        if (resources.every(([name]) => found[name] === journal.patched?.[name])) return {state: 'patched', users: journal.users ?? []};
    }
    return {state: 'other'};
}

// Every build under the given folders (a folder that is a build, or one that holds builds).
export async function detectBuilds(paths) {
    const roots = new Set();
    for (const given of paths) {
        if (!exists(given)) continue;
        const real = fs.realpathSync(given);
        if (describe(real)) { roots.add(real); continue; }
        for (const entry of fs.readdirSync(real, {withFileTypes: true})) {
            if (!entry.isDirectory() || entry.name.startsWith('_')) continue;
            const child = path.join(real, entry.name);
            if (describe(child)) roots.add(child);
        }
    }
    const builds = [];
    for (const root of roots) {
        const build = describe(root);
        build.gameState = (await gameState(build.game)).state;
        builds.push(build);
    }
    return builds.sort((a, b) => a.name.localeCompare(b.name));
}

// ---- the game files ------------------------------------------------------------------------------------------------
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

// Older installs kept the patch in their own journal (SpotifyRadio-install.json). Builds sharing this game folder
// that have one are recorded as users of the patch, so removing one of them does not undo it for the others.
function legacyOwners(game, beside) {
    const owners = [];
    for (const parent of new Set([path.dirname(beside), beside])) {
        if (!exists(parent)) continue;
        for (const entry of fs.readdirSync(parent, {withFileTypes: true})) {
            if (!entry.isDirectory()) continue;
            const root = path.join(parent, entry.name);
            for (const journal of [path.join(root, 'SpotifyRadio-install.json'), path.join(root, 'bin', 'SpotifyRadio-install.json')]) {
                if (!exists(journal)) continue;
                try {
                    const manifest = readJson(journal);
                    if (manifest.game && fs.realpathSync(manifest.game) === game) owners.push({root, manifest});
                } catch { /* not ours */ }
            }
        }
    }
    return owners;
}

// Makes sure the game folder carries the patch and lists `owner` as a user of it. `requireStopped` is called
// before anything is moved.
export async function acquireGamePatch(game, owner, packageRoot, requireStopped) {
    game = fs.realpathSync(game);
    const journalFile = path.join(game, gameJournalName);
    const current = await gameState(game);
    if (current.state === 'missing') throw new Error('The game folder is missing game_scarlett_master.exe, data.rpf or ttdb_ui.ttpf: ' + game);
    if (current.state === 'patched') {
        const journal = readJson(journalFile);
        if (!journal.users.includes(owner)) journal.users.push(owner);
        fs.writeFileSync(journalFile, JSON.stringify(journal, null, 2));
        return 'shared';
    }
    if (current.state === 'other') {
        // Patched by an older install: adopt it when its own journal agrees.
        const owners = legacyOwners(game, owner);
        for (const {manifest} of owners) {
            let same = true;
            for (const [name] of resources) same = same && await hash(path.join(game, name)) === manifest.patched?.[name];
            if (!same) continue;
            const journal = {game, patched: manifest.patched, users: [...new Set([...owners.map(o => o.root), owner])]};
            fs.writeFileSync(journalFile, JSON.stringify(journal, null, 2), {flag: 'wx'});
            return 'adopted';
        }
        throw new Error('The game files are not the unmodified 1.0.2.1 ones, and no Larp Radio install here accounts for the change.');
    }
    for (const [name] of resources) {
        const file = path.join(game, name);
        assert(!exists(file + '.spotify-radio-original') && !exists(file + '.spotify-radio-stage'),
            'A previous Larp Radio game-file change was left unfinished: ' + name);
    }
    const targets = resources.map(([name, original]) => ({gameFile: path.join(game, name), name, original}));
    const moved = [];
    const patched = {};
    try {
        prepareName(targets[0].gameFile, targets[0].gameFile + '.spotify-radio-stage');
        prepareWkttLogo(targets[1].gameFile, path.join(packageRoot, 'assets', 'SpotifyRadio.rgb'), targets[1].gameFile + '.spotify-radio-stage');
        for (const item of targets) patched[item.name] = await hash(item.gameFile + '.spotify-radio-stage');
        requireStopped();
        for (const item of targets) {
            move(item.gameFile, item.gameFile + '.spotify-radio-original', moved);
            move(item.gameFile + '.spotify-radio-stage', item.gameFile, moved);
        }
        fs.writeFileSync(journalFile, JSON.stringify({game, patched, users: [owner]}, null, 2), {flag: 'wx'});
    } catch (error) {
        rollback(moved);
        throw error;
    } finally {
        for (const item of targets) {
            const stage = item.gameFile + '.spotify-radio-stage';
            if (exists(stage)) fs.unlinkSync(stage);
        }
    }
    return 'patched';
}

// Takes `owner` off the patch; the originals come back only when nobody else uses it.
export async function releaseGamePatch(game, owner, requireStopped) {
    game = fs.realpathSync(game);
    const journalFile = path.join(game, gameJournalName);
    if (!exists(journalFile)) return 'untracked';
    const journal = readJson(journalFile);
    journal.users = (journal.users ?? []).filter(user => user.toLowerCase() !== owner.toLowerCase());
    if (journal.users.length) {
        fs.writeFileSync(journalFile, JSON.stringify(journal, null, 2));
        return 'kept';
    }
    const targets = resources.map(([name, original]) => ({gameFile: path.join(game, name), name, original, patched: journal.patched[name]}));
    for (const item of targets) {
        assert(await hash(item.gameFile + '.spotify-radio-original') === item.original, 'Original backup is invalid: ' + item.name);
        assert(await hash(item.gameFile) === item.patched, 'A game file was changed after the install: ' + item.name);
    }
    requireStopped();
    const moved = [];
    try {
        for (const item of targets) {
            move(item.gameFile, item.gameFile + '.spotify-radio-remove', moved);
            move(item.gameFile + '.spotify-radio-original', item.gameFile, moved);
            assert(await hash(item.gameFile) === item.original, 'Restored game file failed verification: ' + item.name);
        }
    } catch (error) {
        rollback(moved);
        throw error;
    }
    for (const item of targets) fs.unlinkSync(item.gameFile + '.spotify-radio-remove');
    fs.unlinkSync(journalFile);
    return 'restored';
}

// ---- VISE builds -----------------------------------------------------------------------------------------------------
function setOption(text, key, value) {
    const pattern = new RegExp('^([ \\t]*' + key + '[ \\t]*=)[ \\t]*.*$', 'im');
    if (pattern.test(text)) return text.replace(pattern, (_, head) => head + ' ' + value);
    return text.replace(/\s*$/, '\n') + key + ' = ' + value + '\n';
}

function modList(value) {
    return value.split(',').map(item => item.trim()).filter(Boolean);
}

// Larp Radio and kunaiss's Custom Radio both take over a radio station: only one of them may be on.
const rivals = ['gta6-custom-radio'];

export async function installVise(build, packageRoot, requireStopped, game) {
    assert(build.loader === 'vise', 'This build does not load VISE plugins.');
    assert(build.kind === 'frontier', 'Only larp frontier installs are supported for VISE for now.');
    const asi = path.join(packageRoot, 'mods', viseAsi);
    assert(exists(asi), 'This package has no VISE build of Larp Radio.');
    const gameDir = game || build.game;
    assert(gameDir, 'Set the game folder first (game-dir.txt in the build folder).');
    requireStopped();
    const bin = path.join(build.root, 'bin');
    const how = await acquireGamePatch(gameDir, build.root, packageRoot, requireStopped);
    const mod = path.join(bin, 'vise-mods', 'user', viseModId);
    fs.mkdirSync(path.join(mod, 'plugins'), {recursive: true});
    fs.writeFileSync(path.join(mod, 'mod.ini'), [
        'name = Larp Radio',
        'version = 1.1',
        'author = Pranav (Larp Radio), based on Spotify Radio by Alex Guale Munoz',
        'about = A Spotify Radio station in the radio wheel (the Spotify app, or a folder of your own music) with a player card, mixed in 3D from the car and nearby radios. Settings: bin\\vise\\plugins\\SpotifyRadio.ini. Replaces Custom Radio while it is on. Game build 1.0.2.1.',
        ''].join('\r\n'));
    fs.copyFileSync(asi, path.join(mod, 'plugins', viseAsi));
    for (const name of helperFiles) fs.copyFileSync(path.join(packageRoot, 'mods', name), path.join(mod, 'plugins', name));
    // The settings file lives outside the mod: the launcher puts the mod's own files back at every start.
    const ini = path.join(build.pluginDir, 'SpotifyRadio.ini');
    fs.mkdirSync(build.pluginDir, {recursive: true});
    if (!exists(ini)) fs.copyFileSync(path.join(packageRoot, 'mods', 'SpotifyRadio.ini'), ini);
    // Switch the mod layer on.
    let options = read(build.options);
    options = setOption(options, 'vise', 'on');
    const mods = modList(/^[ \t]*vise_mods[ \t]*=[ \t]*(.*?)[ \t]*$/im.exec(options)?.[1] ?? '').filter(id => !rivals.includes(id));
    if (!mods.includes(viseModId)) mods.push(viseModId);
    options = setOption(options, 'vise_mods', mods.join(','));
    fs.writeFileSync(build.options, options);
    if (!exists(path.join(build.root, 'game-dir.txt'))) fs.writeFileSync(path.join(build.root, 'game-dir.txt'), fs.realpathSync(gameDir) + '\r\n');
    return {game: how, mod, ini};
}

export async function uninstallVise(build, requireStopped) {
    assert(build.kind === 'frontier', 'Only larp frontier installs are supported for VISE for now.');
    requireStopped();
    const bin = path.join(build.root, 'bin');
    let options = read(build.options);
    const mods = modList(/^[ \t]*vise_mods[ \t]*=[ \t]*(.*?)[ \t]*$/im.exec(options)?.[1] ?? '').filter(id => id !== viseModId);
    options = setOption(options, 'vise_mods', mods.join(','));
    fs.writeFileSync(build.options, options);
    const mod = path.join(bin, 'vise-mods', 'user', viseModId);
    // The files the launcher copied into bin\vise\plugins: take them out when they are still ours.
    for (const name of [viseAsi, ...helperFiles]) {
        const copy = path.join(build.pluginDir, name), own = path.join(mod, 'plugins', name);
        if (exists(copy) && exists(own) && await hash(copy) === await hash(own)) fs.unlinkSync(copy);
    }
    fs.rmSync(mod, {recursive: true, force: true});
    const result = build.game ? await releaseGamePatch(build.game, build.root, requireStopped) : 'untracked';
    return {game: result};
}
