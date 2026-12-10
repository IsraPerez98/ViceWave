// ViceWave editor: a small local web server and the page it serves. It lists the LARP builds on this PC, installs
// ViceWave into them, and edits the settings files live (the plugins read them again within a second).
// Only this PC can reach it (127.0.0.1) and every request must carry the token printed in the page address.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { randomBytes } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { spawn, spawnSync } from 'node:child_process';
import { detectBuilds } from '../builds.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const engine = path.dirname(here);
const token = randomBytes(16).toString('hex');
const settingsDir = path.join(process.env.APPDATA ?? os.homedir(), 'LarpRadio');
const settingsFile = path.join(settingsDir, 'editor.json');
const exists = p => fs.existsSync(p);
const readSettings = () => { try { return JSON.parse(fs.readFileSync(settingsFile, 'utf8')); } catch { return {folders: []}; } };
const writeSettings = value => { fs.mkdirSync(settingsDir, {recursive: true}); fs.writeFileSync(settingsFile, JSON.stringify(value, null, 2)); };

function defaultFolders() {
    const found = [];
    for (let code = 67; code <= 90; code++) {
        for (const name of ['Games', 'Larp', 'LARP']) {
            const folder = String.fromCharCode(code) + ':\\' + name;
            if (exists(folder)) found.push(folder);
        }
    }
    return found;
}

async function builds() {
    const settings = readSettings();
    const folders = [...new Set([...settings.folders, ...defaultFolders()])];
    return {folders, builds: await detectBuilds(folders)};
}

// ---- INI files ---------------------------------------------------------------------------------------------------------
function parseIni(text) {
    const result = {};
    let section = '';
    for (const line of text.split(/\r?\n/)) {
        const head = /^\s*\[([^\]]+)\]/.exec(line);
        if (head) { section = head[1]; result[section] ??= {}; continue; }
        const pair = /^\s*([A-Za-z0-9_.-]+)\s*=\s*(.*?)\s*$/.exec(line);
        if (pair && section && !/^\s*[;#]/.test(line)) result[section][pair[1]] = pair[2];
    }
    return result;
}

// Changes one value and keeps everything else, comments included.
function setIniValue(text, section, key, value) {
    const eol = text.includes('\r\n') ? '\r\n' : '\n';
    const lines = text.split(/\r?\n/);
    let at = -1, end = lines.length;
    for (let i = 0; i < lines.length; i++) {
        const head = /^\s*\[([^\]]+)\]/.exec(lines[i]);
        if (head) {
            if (at >= 0) { end = i; break; }
            if (head[1].toLowerCase() === section.toLowerCase()) at = i;
        }
    }
    if (at < 0) {
        while (lines.length && lines[lines.length - 1] === '') lines.pop();
        lines.push('', '[' + section + ']', key + '=' + value, '');
        return lines.join(eol);
    }
    const pattern = new RegExp('^\\s*' + key.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '\\s*=', 'i');
    for (let i = at + 1; i < end; i++) {
        if (pattern.test(lines[i]) && !/^\s*[;#]/.test(lines[i])) { lines[i] = key + '=' + value; return lines.join(eol); }
    }
    let last = end;
    while (last > at + 1 && lines[last - 1].trim() === '') last--;
    lines.splice(last, 0, key + '=' + value);
    return lines.join(eol);
}

let buildsCache = {at: 0, list: []};
async function knownBuild(root) {
    // Scanning for builds touches the disk; settings are saved many times a second while a value is dragged.
    if (Date.now() - buildsCache.at > 15000 || !buildsCache.list.some(item => item.root.toLowerCase() === String(root).toLowerCase())) {
        buildsCache = {at: Date.now(), list: (await builds()).builds};
    }
    const list = buildsCache.list;
    const build = list.find(item => item.root.toLowerCase() === String(root).toLowerCase());
    if (!build) throw new Error('Unknown build: ' + root);
    return build;
}

const radioIni = build => path.join(build.pluginDir, 'SpotifyRadio.ini');
const customDir = build => path.join(build.root, 'bin', 'vise', 'plugins', 'gta6-custom-radio');

function pickFolder(title) {
    // The owner form has to be visible and active, or the picker opens behind the editor window. An invisible topmost
    // form owns the dialog, and a tap on Alt lets this background process take the foreground.
    const script = "Add-Type -AssemblyName System.Windows.Forms, System.Drawing; " +
        "$f = New-Object System.Windows.Forms.Form; $f.TopMost = $true; $f.ShowInTaskbar = $false; $f.FormBorderStyle = 'None'; " +
        "$f.StartPosition = 'CenterScreen'; $f.Size = New-Object System.Drawing.Size(1, 1); $f.Opacity = 0; $f.Show(); " +
        "[System.Windows.Forms.SendKeys]::SendWait('%'); $f.Activate(); " +
        "$d = New-Object System.Windows.Forms.FolderBrowserDialog; " +
        "$d.Description = '" + String(title ?? 'Choose a folder').replace(/'/g, "''") + "'; $d.ShowNewFolderButton = $false; " +
        "if ($d.ShowDialog($f) -eq 'OK') { $d.SelectedPath }; $f.Close()";
    const run = spawnSync(path.join(process.env.SystemRoot, 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe'),
        ['-NoProfile', '-STA', '-Command', script], {encoding: 'utf8', windowsHide: true});
    return (run.stdout ?? '').trim();
}

function runInstaller(args) {
    return new Promise(resolve => {
        const child = spawn(process.execPath, [path.join(engine, 'Install.mjs'), ...args], {cwd: engine, windowsHide: true});
        let out = '';
        child.stdout.on('data', chunk => { out += chunk; });
        child.stderr.on('data', chunk => { out += chunk; });
        child.on('close', code => resolve({ok: code === 0, output: out.replace(/^@stage:.*$/gm, '').trim()}));
    });
}

// ---- requests --------------------------------------------------------------------------------------------------------
const routes = {
    async 'GET /api/state'() { return builds(); },
    async 'POST /api/folders'({folder}) {
        const settings = readSettings();
        if (folder && !settings.folders.includes(folder)) settings.folders.push(folder);
        writeSettings(settings);
        return builds();
    },
    async 'POST /api/pick'({title}) { return {path: pickFolder(title)}; },
    async 'GET /api/ini'({root}) {
        const build = await knownBuild(root);
        const file = radioIni(build);
        if (!exists(file)) return {file, present: false};
        return {file, present: true, values: parseIni(fs.readFileSync(file, 'utf8'))};
    },
    // One request can carry several values; they are written in a single pass so the plugin sees one change.
    async 'POST /api/ini'({root, section, key, value, values}) {
        const build = await knownBuild(root);
        const file = radioIni(build);
        assert(exists(file), 'ViceWave is not installed in this build.');
        const list = Array.isArray(values) ? values : [{section, key, value}];
        let text = fs.readFileSync(file, 'utf8'), next = text;
        for (const item of list) {
            assert(/^[A-Za-z0-9_]+$/.test(item.section) && /^[A-Za-z0-9_]+$/.test(item.key), 'Bad setting name.');
            assert(!/[\r\n]/.test(String(item.value)), 'Bad value.');
            next = setIniValue(next, item.section, item.key, String(item.value));
        }
        if (next !== text) fs.writeFileSync(file, next);
        return {ok: true};
    },
    async 'POST /api/install'({root, game}) {
        const build = await knownBuild(root);
        const action = build.loader === 'vise' ? 'install-vise' : 'install';
        const target = game || build.game;
        assert(target, 'Choose the game folder first.');
        return runInstaller([action, build.root, target]);
    },
    async 'POST /api/uninstall'({root}) {
        const build = await knownBuild(root);
        return runInstaller([build.loader === 'vise' ? 'uninstall-vise' : 'uninstall', build.root]);
    },
    async 'POST /api/audio'({root}) {
        const build = await knownBuild(root);
        return runInstaller(['audio', build.root]);
    },
    // larp frontier's own Custom Radio (kunaiss): its settings file, the YouTube list and the music folder.
    async 'GET /api/custom'({root}) {
        const build = await knownBuild(root);
        const dir = customDir(build);
        const ini = path.join(dir, 'radio.ini');
        const music = path.join(dir, 'music');
        let link = '';
        try { if (fs.lstatSync(music).isSymbolicLink()) link = fs.readlinkSync(music); } catch { /* no folder yet */ }
        const youtube = path.join(dir, 'youtube.txt');
        const mods = /^[ \t]*vise_mods[ \t]*=[ \t]*(.*?)[ \t]*$/im.exec(build.options && exists(build.options) ? fs.readFileSync(build.options, 'utf8') : '')?.[1] ?? '';
        return {dir, present: exists(ini), ini: exists(ini) ? fs.readFileSync(ini, 'utf8') : '', link,
            youtube: exists(youtube) ? fs.readFileSync(youtube, 'utf8') : '', on: mods.split(',').map(s => s.trim()).includes('gta6-custom-radio')};
    },
    async 'POST /api/custom/ini'({root, key, value}) {
        const build = await knownBuild(root);
        const file = path.join(customDir(build), 'radio.ini');
        assert(exists(file), 'Start the game once with Custom Radio on: it writes its settings file then.');
        assert(/^[A-Za-z0-9_]+$/.test(key) && !/[\r\n]/.test(String(value)), 'Bad setting.');
        const text = fs.readFileSync(file, 'utf8');
        const eol = text.includes('\r\n') ? '\r\n' : '\n';
        const pattern = new RegExp('^(\\s*' + key + '\\s*=).*$', 'im');
        assert(pattern.test(text), 'Unknown setting: ' + key);
        fs.writeFileSync(file, text.replace(pattern, (_, head) => head + value).replace(/\r?\n/g, eol));
        return {ok: true};
    },
    async 'POST /api/custom/youtube'({root, text}) {
        const build = await knownBuild(root);
        const dir = customDir(build);
        assert(exists(dir), 'Start the game once with Custom Radio on first.');
        fs.writeFileSync(path.join(dir, 'youtube.txt'), String(text));
        return {ok: true};
    },
    async 'POST /api/custom/music'({root, folder}) {
        const build = await knownBuild(root);
        const dir = customDir(build);
        assert(exists(dir), 'Start the game once with Custom Radio on first.');
        assert(folder && fs.statSync(folder).isDirectory(), 'That folder does not exist.');
        const music = path.join(dir, 'music');
        if (exists(music)) {
            const stat = fs.lstatSync(music);
            if (stat.isSymbolicLink()) fs.rmdirSync(music);
            else {
                assert(stat.isDirectory() && fs.readdirSync(music).length === 0,
                    'The music folder already holds files. Move them to your own folder first, then choose it.');
                fs.rmdirSync(music);
            }
        }
        fs.symlinkSync(fs.realpathSync(folder), music, 'junction');
        return {ok: true};
    },
    async 'POST /api/custom/station'({root, which}) {
        const build = await knownBuild(root);
        const text = fs.readFileSync(build.options, 'utf8');
        const current = (/^[ \t]*vise_mods[ \t]*=[ \t]*(.*?)[ \t]*$/im.exec(text)?.[1] ?? '').split(',').map(s => s.trim()).filter(Boolean);
        const mods = current.filter(id => id !== 'gta6-custom-radio' && id !== 'larp-radio');
        if (which === 'custom') mods.push('gta6-custom-radio');
        if (which === 'larp') mods.push('larp-radio');
        const line = 'vise_mods = ' + mods.join(',');
        fs.writeFileSync(build.options, /^[ \t]*vise_mods[ \t]*=/im.test(text) ? text.replace(/^[ \t]*vise_mods[ \t]*=.*$/im, line) : text + '\r\n' + line + '\r\n');
        return {ok: true};
    },
};

function assert(condition, message) { if (!condition) throw new Error(message); }

let lastPing = Date.now();
let byeAt = 0;
const server = http.createServer(async (request, response) => {
    try {
        const url = new URL(request.url, 'http://127.0.0.1');
        if (request.headers.host !== '127.0.0.1:' + server.address().port) { response.writeHead(403).end(); return; }
        if (url.pathname === '/' || url.pathname === '/index.html') {
            if (url.searchParams.get('t') !== token) { response.writeHead(403).end('Open the editor from ViceWave.'); return; }
            const page = fs.readFileSync(path.join(here, 'ui', 'index.html'), 'utf8').replace('__TOKEN__', token);
            response.writeHead(200, {'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store'}).end(page);
            return;
        }
        if (url.pathname === '/api/bye' && url.searchParams.get('t') === token) { byeAt = Date.now(); response.writeHead(204).end(); return; }
  if (request.headers['x-token'] !== token) { response.writeHead(403).end(); return; }
        if (url.pathname === '/api/ping') { lastPing = Date.now(); byeAt = 0; response.writeHead(204).end(); return; }
        const handler = routes[request.method + ' ' + url.pathname];
        if (!handler) { response.writeHead(404).end(); return; }
        let body = {};
        if (request.method === 'POST') {
            const chunks = [];
            for await (const chunk of request) chunks.push(chunk);
            body = JSON.parse(Buffer.concat(chunks).toString('utf8') || '{}');
        } else body = Object.fromEntries(url.searchParams);
        const result = await handler(body);
        response.writeHead(200, {'content-type': 'application/json'}).end(JSON.stringify(result));
    } catch (error) {
        response.writeHead(400, {'content-type': 'application/json'}).end(JSON.stringify({error: error.message}));
    }
});

server.listen(0, '127.0.0.1', () => {
    const address = 'http://127.0.0.1:' + server.address().port + '/?t=' + token;
    console.log(address);
    if (!process.argv.includes('--no-open')) {
        const edge = ['ProgramFiles(x86)', 'ProgramFiles'].map(v => path.join(process.env[v] ?? '', 'Microsoft', 'Edge', 'Application', 'msedge.exe')).find(exists);
        if (edge) spawn(edge, ['--app=' + address, '--window-size=1180,780'], {detached: true, stdio: 'ignore'}).unref();
        else spawn('cmd', ['/c', 'start', '', address], {detached: true, stdio: 'ignore'}).unref();
    }
    // The page pings while it is open; when it stops, the editor is closed.
    // A hidden or covered window (a fullscreen game on top) throttles its timers, so missing pings alone do not mean it
// closed. The page says goodbye when it unloads; without one the editor waits half an hour.
setInterval(() => { const now = Date.now(); if ((byeAt && now - byeAt > 8000) || now - lastPing > 30 * 60000) process.exit(0); }, 2000);
});
