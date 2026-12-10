import { inflateSync } from 'node:zlib';

const baseLength = [3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258];
const baseDistance = [1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577];
const lengthExtra = i => i < 8 || i === 28 ? 0 : (i - 4) >> 2;
const distanceExtra = i => i < 4 ? 0 : (i >> 1) - 1;
const reverse = (n, width) => {
    let r = 0;
    for (let i = 0; i < width; i++) r = (r << 1) | ((n >>> i) & 1);
    return r;
};

function tree(lengths) {
    const count = Array(16).fill(0), next = Array(16).fill(0), maps = Array.from({length: 16}, () => new Map());
    for (const n of lengths) if (n) count[n]++;
    for (let n = 1; n < 16; n++) next[n] = (next[n - 1] + count[n - 1]) << 1;
    const entries = lengths.map((n, sym) => {
        if (!n) return null;
        const code = reverse(next[n]++, n);
        maps[n].set(code, sym);
        return [code, n];
    });
    return {entries, maps};
}

export function reencodeChunk(zlib, desired, savingsGoal = 0) {
    const original = inflateSync(zlib);
    if (original.length !== desired.length) throw new Error('Decompressed chunk size changed');
    const input = zlib.subarray(2, -4);
    const output = Buffer.alloc(input.length + 65536);
    let at = 0, to = 0, pos = 0, lastHeader = 0, savings = 0;
    const get = n => {
        let value = 0;
        for (let i = 0; i < n; i++, at++) value |= ((input[at >>> 3] >>> (at & 7)) & 1) << i;
        return value;
    };
    const put = (value, n) => {
        if (to + n > output.length * 8) throw new Error('Compressed output exceeds the working buffer');
        for (let i = 0; i < n; i++, to++) output[to >>> 3] |= ((value >>> i) & 1) << (to & 7);
    };
    const copy = (start, end = at) => {
        for (let i = start; i < end; i++) put((input[i >>> 3] >>> (i & 7)) & 1, 1);
    };
    const getSymbol = t => {
        let code = 0;
        for (let n = 1; n <= 15; n++) {
            code |= get(1) << (n - 1);
            const sym = t.maps[n].get(code);
            if (sym !== undefined) return sym;
        }
        throw new Error('Invalid deflate symbol');
    };
    const putSymbol = (t, s) => {
        if (!t.entries[s]) throw new Error('Symbol unavailable in original block: ' + s);
        put(...t.entries[s]);
    };
    const symbolFor = (bases, value) => {
        let i = bases.length - 1;
        while (bases[i] > value) i--;
        return i;
    };
    const rewrite = (lit, dist, start, count, budget = Infinity) => {
        const cost = Array(count + 1).fill(Infinity), ops = [];
        cost[count] = 0;
        for (let i = count - 1; i >= 0; i--) {
            const p = start + i, literal = lit.entries[desired[p]];
            if (literal) {
                cost[i] = literal[1] + cost[i + 1];
                ops[i] = [1];
            }
            if (count - i < 3) continue;
            const key = desired.subarray(p, p + 3);
            const floor = Math.max(0, p - 32768);
            const window = desired.subarray(floor, p + 2);
            let cursor = p - floor;
            for (let attempt = 0; attempt < 24 && cursor > 0; attempt++) {
                cursor = window.lastIndexOf(key, cursor - 1);
                if (cursor < 0) break;
                const candidate = floor + cursor;
                const delta = p - candidate;
                if (candidate < 0 || delta > 32768) break;
                const ds = symbolFor(baseDistance, delta);
                if (!dist.entries[ds]) continue;
                let length = 3;
                while (i + length < count && length < 258 && desired[p + length] === desired[candidate + length]) length++;
                for (let n = 3; n <= length; n++) {
                    const ls = symbolFor(baseLength, n), entry = lit.entries[257 + ls];
                    if (!entry) continue;
                    const bits = entry[1] + lengthExtra(ls) + dist.entries[ds][1] + distanceExtra(ds) + cost[i + n];
                    if (bits < cost[i]) {
                        cost[i] = bits;
                        ops[i] = [n, ls, ds, delta];
                    }
                }
                if (length === count - i && delta === 1) break;
            }
        }
        if (cost[0] >= budget && Number.isFinite(budget)) return false;
        if (!Number.isFinite(cost[0])) throw new Error('Cannot encode edited token with original alphabet');
        for (let i = 0; i < count;) {
            const [n, ls, ds, delta] = ops[i];
            if (n === 1) putSymbol(lit, desired[start + i]);
            else {
                putSymbol(lit, 257 + ls);
                put(n - baseLength[ls], lengthExtra(ls));
                putSymbol(dist, ds);
                put(delta - baseDistance[ds], distanceExtra(ds));
            }
            i += n;
        }
        return true;
    };
    const fixed = tree(Array.from({length: 288}, (_, i) => i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8));
    const fixedDist = tree(Array(32).fill(5));

    let final;
    do {
        const start = at;
        lastHeader = to;
        final = get(1);
        const type = get(2);
        if (type === 0) {
            at = (at + 7) & ~7;
            const length = get(16), inverse = get(16);
            if ((length ^ inverse) !== 65535) throw new Error('Invalid stored block');
            copy(start, start + 3);
            put(0, (8 - to % 8) % 8);
            put(length, 16);
            put(inverse, 16);
            for (let j = 0; j < length; j++) put(desired[pos++], 8);
            at += length * 8;
            continue;
        }
        let lit = fixed, dist = fixedDist;
        if (type === 2) {
            const nl = get(5) + 257, nd = get(5) + 1, nc = get(4) + 4;
            const order = [16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15];
            const cl = Array(19).fill(0);
            for (let i = 0; i < nc; i++) cl[order[i]] = get(3);
            const ct = tree(cl), lengths = [];
            while (lengths.length < nl + nd) {
                const s = getSymbol(ct);
                if (s < 16) lengths.push(s);
                else {
                    const n = get(s === 16 ? 2 : s === 17 ? 3 : 7) + (s === 18 ? 11 : 3);
                    for (let i = 0; i < n; i++) lengths.push(s === 16 ? lengths.at(-1) : 0);
                }
            }
            lit = tree(lengths.slice(0, nl));
            dist = tree(lengths.slice(nl));
        } else if (type !== 1) throw new Error('Invalid block type');
        copy(start);
        let pending = [];
        const flush = () => {
            if (!pending.length) return;
            const first = pending[0], last = pending.at(-1), before = to;
            const count = last.pos + last.size - first.pos;
            const budget = last.end - first.token;
            if (count <= 192 && rewrite(lit, dist, first.pos, count, budget)) {
                savings += budget - (to - before);
            } else copy(first.token, last.end);
            pending = [];
        };
        const unchanged = (token, size) => {
            if (savings < savingsGoal && size <= 80) {
                pending.push({token, end:at, pos, size});
                if (pos + size - pending[0].pos >= 52) flush();
            } else {
                flush();
                copy(token);
            }
        };
        for (;;) {
            const token = at, s = getSymbol(lit);
            if (s === 256) { flush(); copy(token); break; }
            if (s < 256) {
                if (s === desired[pos]) unchanged(token, 1);
                else { flush(); putSymbol(lit, desired[pos]); }
                pos++;
                continue;
            }
            const l = s - 257, n = baseLength[l] + get(lengthExtra(l)), d = getSymbol(dist);
            const distance = baseDistance[d] + get(distanceExtra(d));
            let same = true;
            for (let j = 0; j < n && same; j++) same = desired[pos + j] === desired[pos + j - distance];
            if (same) unchanged(token, n);
            else { flush(); rewrite(lit, dist, pos, n); }
            pos += n;
        }
    } while (!final);
    if (pos !== desired.length) throw new Error('Deflate tokens did not cover the chunk');

    if (Math.ceil(to / 8) < input.length) {
        // Add valid empty deflate blocks rather than trailing bytes. The
        // compressed byte count in the original archive remains authoritative.
        let pad;
        for (let n = 1; n <= (input.length * 8 - to + 7) / 10 + 2 && !pad; n++) {
            if (Math.ceil((to + n * 10) / 8) === input.length) pad = [n, false];
            else if (Math.ceil((to + (n - 1) * 10 + 3) / 8) + 4 === input.length) pad = [n - 1, true];
        }
        if (!pad) throw new Error('Could not fill the original compressed span exactly');
        output[lastHeader >>> 3] &= ~(1 << (lastHeader & 7));
        for (let j = 0; j < pad[0]; j++) {
            put((!pad[1] && j + 1 === pad[0]) ? 3 : 2, 3);
            putSymbol(fixed, 256);
        }
        if (pad[1]) {
            put(1, 3);
            put(0, (8 - to % 8) % 8);
            put(0, 16);
            put(65535, 16);
        }
    }
    if (Math.ceil(to / 8) !== input.length) {
        throw new Error('Edited deflate stream uses ' + Math.ceil(to / 8) + ' bytes; original span is ' + input.length);
    }
    let a = 1, b = 0;
    for (const c of desired) { a = (a + c) % 65521; b = (b + a) % 65521; }
    const checksum = Buffer.alloc(4);
    checksum.writeUInt32BE(((b << 16) | a) >>> 0);
    const result = Buffer.concat([zlib.subarray(0, 2), output.subarray(0, input.length), checksum]);
    if (!inflateSync(result).equals(desired)) throw new Error('Round-trip validation failed');
    return result;
}
