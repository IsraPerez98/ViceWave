import fs from 'node:fs';
import zlib from 'node:zlib';

const width = 256;
const tileSize = 32768;
const wkttOffset = 169357312;
const wkttKey = 0x1f5a153c36033d58n;
const physical = word => (word & 0x03ffffff) * 256;
const virtual = (a, b) => 0x1000 + (b & 0xfffff) * 0x4000 + (a >>> 30) * 0x1000;
const squaredDistance = (a, b) => (a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2;
const rgb565 = ([r, g, b]) => (Math.round(r * 31 / 255) << 11) |
    (Math.round(g * 63 / 255) << 5) | Math.round(b * 31 / 255);
const rgb888 = n => [(n >>> 11) * 255 / 31, ((n >>> 5) & 63) * 255 / 63, (n & 31) * 255 / 31];

// The S4K 8-byte element equation follows SixNG's gfx10.rs. Physical offsets
// and padding follow Xbox-Radio-Modding's prepare_logo.py.
function s4k(x, y) {
    const bits = [x & 1, y & 1, (y >>> 1) & 1, (x >>> 1) & 1, (x >>> 2) & 1,
        (y >>> 2) & 1, (x >>> 3) & 1, (y >>> 3) & 1, (x >>> 4) & 1];
    return ((y >>> 4) * 2 + (x >>> 5)) * 4096 +
        bits.reduce((offset, bit, i) => offset | (bit << i), 0) * 8;
}

function encode(rgb) {
    if (rgb.length !== width * width * 3) throw new Error('Expected 256 × 256 RGB input.');
    const tiled = Buffer.alloc(tileSize);
    for (let y = 0; y < 64; ++y) {
        for (let x = 0; x < 64; ++x) {
            const pixels = Array.from({length: 16}, (_, i) => {
                const start = ((y * 4 + (i >>> 2)) * width + x * 4 + (i & 3)) * 3;
                return rgb.subarray(start, start + 3);
            });
            let a = pixels[0], b = a, diameter = 0;
            for (const p of pixels) for (const q of pixels) {
                const d = squaredDistance(p, q);
                if (d > diameter) { a = p; b = q; diameter = d; }
            }
            let c0 = rgb565(a), c1 = rgb565(b);
            if (c0 < c1) [c0, c1] = [c1, c0];
            const l = rgb888(c0), r = rgb888(c1);
            const colors = [l, r, l.map((v, i) => (2 * v + r[i]) / 3),
                l.map((v, i) => (v + 2 * r[i]) / 3)];
            let indices = 0;
            for (let i = 0; i < pixels.length; ++i) {
                let best = 0;
                for (let j = 1; c0 !== c1 && j < colors.length; ++j) {
                    if (squaredDistance(pixels[i], colors[j]) < squaredDistance(pixels[i], colors[best])) best = j;
                }
                indices |= best << (i * 2);
            }
            const at = s4k(x, y);
            tiled.writeUInt16LE(c0, at);
            tiled.writeUInt16LE(c1, at + 2);
            tiled.writeUInt32LE(indices >>> 0, at + 4);
        }
    }
    return tiled;
}

function read(fd, length, offset) {
    const data = Buffer.alloc(length);
    if (fs.readSync(fd, data, 0, length, offset) !== length) throw new Error('Truncated archive.');
    return data;
}

function copy(fd, out, start, end) {
    for (let at = start; at < end; at += 8 * 1024 * 1024) {
        fs.writeFileSync(out, read(fd, Math.min(end - at, 8 * 1024 * 1024), at));
    }
}

export function prepareWkttLogo(source, rgbFile, destination) {
    const pixels = encode(fs.readFileSync(rgbFile));
    const fd = fs.openSync(source, 'r');
    let out;
    try {
        const size = fs.fstatSync(fd).size;
        const header = read(fd, 24, 0);
        if (header.toString('ascii', 0, 4) !== 'RDS5') throw new Error('Expected RDS5.');
        const rows = header.readUInt32LE(4) - 1;
        if (rows <= 0 || rows * 8 > size - 24) throw new Error('Invalid chunk table.');
        const table = read(fd, rows * 8, 24);
        const first = physical(table.readUInt32LE(0));
        if (first < 24 + table.length || first >= size) throw new Error('Invalid first chunk.');
        const prefix = read(fd, first, 0);
        const key = Buffer.alloc(8);
        key.writeBigUInt64LE(wkttKey);
        const blocks = [];
        for (let i = 0; i < rows - 1; ++i) {
            const p = i * 8;
            const a = table.readUInt32LE(p), b = table.readUInt32LE(p + 4);
            const nextA = table.readUInt32LE(p + 8), nextB = table.readUInt32LE(p + 12);
            if (virtual(a, b) <= wkttOffset && virtual(nextA, nextB) >= wkttOffset + tileSize) {
                blocks.push({i, a, b, nextA, nextB});
            }
        }
        if (blocks.length !== 1) throw new Error('WKTT texture span is ambiguous.');
        const {i, a, b, nextA, nextB} = blocks[0];
        const start = physical(a), end = physical(nextA), padBefore = b >>> 20;
        if (((a >>> 24) & 0x3c) !== 0x20 || start < first || end > size || end <= start + padBefore) {
            throw new Error('Expected a supported zlib chunk.');
        }
        const current = zlib.inflateSync(read(fd, end - start - padBefore, start));
        const virtualStart = virtual(a, b);
        if (current.length !== virtual(nextA, nextB) - virtualStart) throw new Error('Chunk size mismatch.');
        pixels.copy(current, wkttOffset - virtualStart);
        const packed = zlib.deflateSync(current, {level: 9});
        const pad = (256 - packed.length % 256) % 256;
        const delta = packed.length + pad - (end - start);
        prefix.writeUInt32LE(((b & 0xfffff) | (pad << 20)) >>> 0, 28 + 8 * i);
        for (let j = i + 1; j < rows; ++j) {
            const p = 24 + j * 8, word = prefix.readUInt32LE(p), offset = physical(word);
            if (!offset) continue;
            const units = (offset + delta) / 256;
            if (!Number.isInteger(units) || units <= 0 || units > 0x03ffffff) throw new Error('Bad chunk relocation.');
            prefix.writeUInt32LE(((word & 0xfc000000) | units) >>> 0, p);
        }
        out = fs.openSync(destination, 'wx');
        fs.writeFileSync(out, prefix);
        copy(fd, out, first, start);
        fs.writeFileSync(out, packed);
        fs.writeFileSync(out, Buffer.alloc(pad));
        copy(fd, out, end, size);
        if (fs.fstatSync(out).size !== size + delta) throw new Error('Unexpected output size.');
        return {key: key.readBigUInt64LE().toString(16), originalBytes: size, experimentalBytes: size + delta};
    } finally {
        if (out !== undefined) fs.closeSync(out);
        fs.closeSync(fd);
    }
}
